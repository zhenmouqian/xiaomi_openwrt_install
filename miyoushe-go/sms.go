package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"crypto/rsa"
	"crypto/x509"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// Public protocol key used by the passport login client. It is not a secret.
const passportPublicKey = "MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDDvekdPMHN3AYhm/vktJT+YJr7cI5DcsNKqdsx5DZX0gDuWFuIjzdwButrIYPNmRJ1G8ybDIF7oDW2eEpm5sMbL9zs9ExXCdvqrn51qELbqj0XxtMTIpaCHFSI50PfPpTFV9Xt/hmyVwokoOXFlAEgCn+QCgGs52bFoYMtyi+xEQIDAQAB"

type SMSClient struct {
	HTTP              *http.Client
	SendURL, LoginURL string
	PublicKey         string
	Solve             func(context.Context, string) (string, error)
}

func newSMSClient(h *http.Client) *SMSClient {
	return &SMSClient{HTTP: h, SendURL: "https://passport-api.mihoyo.com/account/ma-cn-verifier/verifier/createLoginCaptcha", LoginURL: "https://passport-api.mihoyo.com/account/ma-cn-passport/app/loginByMobileCaptcha", PublicKey: passportPublicKey}
}
func encryptPhone(value, key string) (string, error) {
	var der []byte
	if block, _ := pem.Decode([]byte(key)); block != nil {
		der = block.Bytes
	} else {
		var err error
		der, err = base64.StdEncoding.DecodeString(key)
		if err != nil {
			return "", errors.New("登录公钥格式错误")
		}
	}
	parsed, err := x509.ParsePKIXPublicKey(der)
	if err != nil {
		return "", errors.New("无法解析登录公钥")
	}
	pub, ok := parsed.(*rsa.PublicKey)
	if !ok {
		return "", errors.New("登录公钥不是 RSA")
	}
	b, err := rsa.EncryptPKCS1v15(rand.Reader, pub, []byte(value))
	if err != nil {
		return "", errors.New("手机号加密失败")
	}
	return base64.StdEncoding.EncodeToString(b), nil
}
func (c *SMSClient) payload(phone, code string) (map[string]string, error) {
	mobile, err := encryptPhone(phone, c.PublicKey)
	if err != nil {
		return nil, err
	}
	area, err := encryptPhone("+86", c.PublicKey)
	if err != nil {
		return nil, err
	}
	p := map[string]string{"area_code": area, "mobile": mobile}
	if code != "" {
		p["captcha"] = code
		p["action_type"] = "login_by_mobile_captcha"
	}
	return p, nil
}
func (c *SMSClient) call(ctx context.Context, a *Account, endpoint string, payload any) (json.RawMessage, []*http.Cookie, error) {
	b, err := json.Marshal(payload)
	if err != nil {
		return nil, nil, errors.New("无法生成登录请求")
	}
	aigis := ""
	for attempt := 0; attempt < 2; attempt++ {
		req, err := http.NewRequestWithContext(ctx, "POST", endpoint, bytes.NewReader(b))
		if err != nil {
			return nil, nil, errors.New("无法构造短信请求")
		}
		for k, v := range map[string]string{"Content-Type": "application/json", "Accept": "application/json", "User-Agent": "Mozilla/5.0 (Linux; Android 12) miHoYoBBS/2.117.0", "Referer": "https://app.mihoyo.com", "x-rpc-app_version": "2.117.0", "x-rpc-app_id": "bll8iq97cem8", "x-rpc-verify_key": "bll8iq97cem8", "x-rpc-device_id": a.DeviceID, "x-rpc-client_type": "2", "x-rpc-device_name": "Xiaomi MI 6", "x-rpc-device_model": "Mi 6", "x-rpc-sys_version": "12", "x-rpc-channel": "miyousheluodi"} {
			req.Header.Set(k, v)
		}
		if a.DeviceFP != "" {
			req.Header.Set("x-rpc-device_fp", a.DeviceFP)
		}
		if aigis != "" {
			req.Header.Set("x-rpc-aigis", aigis)
		}
		resp, err := c.HTTP.Do(req)
		if err != nil {
			return nil, nil, errors.New("短信登录请求失败，请检查网络、系统时间和 CA 证书")
		}
		data, readErr := io.ReadAll(io.LimitReader(resp.Body, 1024*1024+1))
		resp.Body.Close()
		if readErr != nil || len(data) > 1024*1024 {
			return nil, nil, errors.New("短信响应读取失败或过大")
		}
		if resp.StatusCode != 200 {
			return nil, nil, fmt.Errorf("短信接口 HTTP %d", resp.StatusCode)
		}
		var e envelope
		if json.Unmarshal(data, &e) != nil || e.Retcode == nil {
			return nil, nil, errors.New("短信接口响应格式异常")
		}
		if *e.Retcode == 0 {
			if len(e.Data) == 0 || string(e.Data) == "null" {
				return nil, nil, errors.New("短信响应缺少 data")
			}
			return e.Data, resp.Cookies(), nil
		}
		challenge := resp.Header.Get("x-rpc-aigis")
		if *e.Retcode == -3101 && challenge != "" && attempt == 0 && c.Solve != nil {
			aigis, err = c.Solve(ctx, challenge)
			if err != nil {
				return nil, nil, err
			}
			continue
		}
		if *e.Retcode == -3101 {
			return nil, nil, errors.New("服务端要求人机验证，但未提供可用的验证任务；未绕过验证，也未保存登录")
		}
		return nil, nil, fmt.Errorf("短信接口拒绝请求 retcode=%d；请检查验证码或稍后重试（不会自动重发短信）", *e.Retcode)
	}
	return nil, nil, errors.New("人机验证未通过，请重新登录")
}
func (c *SMSClient) send(ctx context.Context, a *Account, phone string) error {
	p, err := c.payload(phone, "")
	if err != nil {
		return err
	}
	_, _, err = c.call(ctx, a, c.SendURL, p)
	return err
}
func (c *SMSClient) verify(ctx context.Context, a *Account, phone, code string) error {
	p, err := c.payload(phone, code)
	if err != nil {
		return err
	}
	data, cookies, err := c.call(ctx, a, c.LoginURL, p)
	if err != nil {
		return err
	}
	return applyLoginResponse(a, data, cookies)
}
func applyLoginResponse(a *Account, data []byte, cookies []*http.Cookie) error {
	var v struct {
		User struct {
			AID json.RawMessage `json:"aid"`
			MID string          `json:"mid"`
		} `json:"user_info"`
		Token struct {
			Token string `json:"token"`
			Type  int    `json:"token_type"`
		} `json:"token"`
		Tokens []struct {
			Token string `json:"token"`
			Type  int    `json:"token_type"`
		} `json:"tokens"`
	}
	if json.Unmarshal(data, &v) != nil {
		return errors.New("登录响应无法解析")
	}
	var uid string
	if json.Unmarshal(v.User.AID, &uid) != nil {
		var n json.Number
		if json.Unmarshal(v.User.AID, &n) == nil {
			uid = n.String()
		}
	}
	if !digits(uid) || v.User.MID == "" {
		return errors.New("登录响应缺少账号标识，原配置未修改")
	}
	next := *a
	next.STUID = uid
	next.MID = v.User.MID
	next.Cookie = ""
	next.SToken = ""
	next.LoginTicket = ""
	f := map[string]string{}
	for _, cookie := range cookies {
		switch cookie.Name {
		case "cookie_token", "cookie_token_v2", "ltoken", "ltoken_v2":
			if validToken(cookie.Value) {
				f[cookie.Name] = cookie.Value
			}
		}
	}
	tokens := v.Tokens
	if v.Token.Token != "" {
		tokens = append(tokens, v.Token)
	}
	for _, token := range tokens {
		if !validToken(token.Token) {
			return errors.New("登录返回无效 token")
		}
		switch token.Type {
		case 1:
			next.SToken = token.Token
		case 2:
			f["ltoken_v2"] = token.Token
		case 4:
			f["cookie_token_v2"] = token.Token
		}
	}
	if next.SToken == "" && first(f, "cookie_token_v2", "cookie_token") == "" {
		return errors.New("登录成功但响应没有可用凭证，原配置未修改")
	}
	addIdentity(f, &next)
	next.Cookie = formatCookie(f)
	*a = next
	return nil
}
func addIdentity(f map[string]string, a *Account) {
	for _, pair := range [][2]string{{"cookie_token_v2", "cookie_token"}, {"ltoken_v2", "ltoken"}} {
		if f[pair[0]] != "" {
			f[pair[1]] = f[pair[0]]
		}
	}
	for _, key := range []string{"account_id", "account_id_v2", "ltuid", "ltuid_v2"} {
		f[key] = a.STUID
	}
	f["account_mid_v2"] = a.MID
	f["ltmid_v2"] = a.MID
}
func digits(s string) bool {
	if s == "" {
		return false
	}
	for _, c := range s {
		if c < '0' || c > '9' {
			return false
		}
	}
	return true
}
func readPrompt(r *bufio.Reader, out io.Writer, prompt string) (string, error) {
	fmt.Fprint(out, prompt)
	s, err := r.ReadString('\n')
	if err != nil && (err != io.EOF || s == "") {
		return "", errors.New("未读取到输入，登录取消")
	}
	if len(s) > 8192 {
		return "", errors.New("输入过长")
	}
	return strings.TrimSpace(s), nil
}
func loginConfig(path string, index int) (Config, error) {
	var cfg Config
	b, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return cfg, errors.New("无法读取原配置")
	}
	if err == nil {
		if len(b) > 1024*1024 {
			return cfg, errors.New("配置过大")
		}
		d := json.NewDecoder(bytes.NewReader(b))
		d.DisallowUnknownFields()
		if d.Decode(&cfg) != nil || d.Decode(new(any)) != io.EOF {
			return cfg, errors.New("原配置 JSON 无效，未覆盖")
		}
	}
	if index < 1 || index > len(cfg.Accounts)+1 {
		return cfg, errors.New("--account 只能选择已有账号或紧接着的新账号序号")
	}
	if index == len(cfg.Accounts)+1 {
		cfg.Accounts = append(cfg.Accounts, Account{Name: fmt.Sprintf("账号%d", index), Games: []string{"genshin", "honkai_sr", "zzz"}})
	}
	for i := range cfg.Accounts {
		if i == index-1 {
			continue
		}
		if err := normalizeAuth(&cfg.Accounts[i]); err != nil {
			return cfg, fmt.Errorf("其他账号%d配置无效，请先修正", i+1)
		}
	}
	for _, g := range cfg.Accounts[index-1].Games {
		if _, ok := findGame(g); !ok {
			return cfg, errors.New("待登录账号配置了未知游戏")
		}
	}
	if len(cfg.Accounts[index-1].Games) == 0 {
		cfg.Accounts[index-1].Games = []string{"genshin", "honkai_sr", "zzz"}
	}
	return cfg, nil
}
func interactiveLogin(path string, index int, input io.Reader, out io.Writer) error {
	cfg, err := loginConfig(path, index)
	if err != nil {
		return err
	}
	a := &cfg.Accounts[index-1]
	old := *a
	random := make([]byte, 16)
	if _, err := rand.Read(random); err != nil {
		return errors.New("系统随机源不可用")
	}
	a.DeviceID = hex.EncodeToString(random)
	r := bufio.NewReader(input)
	phone, err := readPrompt(r, out, "米游社手机号（中国大陆 +86）：")
	if err != nil {
		return err
	}
	phone = strings.TrimPrefix(phone, "+86")
	if len(phone) != 11 || !strings.HasPrefix(phone, "1") || !digits(phone) {
		return errors.New("手机号格式无效，未发送短信")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Minute)
	defer cancel()
	h := &http.Client{Timeout: 25 * time.Second, CheckRedirect: func(_ *http.Request, _ []*http.Request) error { return http.ErrUseLastResponse }}
	sms := newSMSClient(h)
	sms.Solve = func(ctx context.Context, challenge string) (string, error) {
		return solveCaptcha(ctx, path, r, out, challenge)
	}
	fmt.Fprintln(out, "正在向该手机号发送登录短信……")
	if err := sms.send(ctx, a, phone); err != nil {
		return err
	}
	code, err := readPrompt(r, out, "短信已发送，请输入短信验证码：")
	if err != nil {
		return err
	}
	if !digits(code) || len(code) != 6 {
		return errors.New("验证码应为六位数字，原配置未修改")
	}
	if err := sms.verify(ctx, a, phone, code); err != nil {
		return err
	}
	if !hasGameCookie(a) {
		if err := newAuthClient(h).refresh(ctx, a); err != nil {
			// Preserve a previously usable account if a replacement login cannot yet sign.
			if hasGameCookie(&old) {
				return fmt.Errorf("手机号认证成功，但获取游戏 Cookie 失败；原账号配置保留：%w", err)
			}
			if errSave := saveConfig(path, cfg); errSave != nil {
				return errSave
			}
			return fmt.Errorf("手机号认证成功，登录凭证已保存，但暂未取得可用的游戏 Cookie：%w", err)
		}
	}
	if err := saveConfig(path, cfg); err != nil {
		return err
	}
	fmt.Fprintf(out, "手机号登录成功，账号%d的 Cookie 和可用续期凭证已保存到 %s。未执行游戏签到。\n", index, path)
	return nil
}

// A local HTML page only receives the Geetest challenge, never phone, SMS code
// or account tokens. The person solves the challenge and pastes its result.
func solveCaptcha(ctx context.Context, configPath string, r *bufio.Reader, out io.Writer, raw string) (string, error) {
	var challenge struct {
		Session string          `json:"session_id"`
		Type    int             `json:"mmt_type"`
		Data    json.RawMessage `json:"data"`
	}
	if json.Unmarshal([]byte(raw), &challenge) != nil || challenge.Session == "" {
		return "", errors.New("人机验证任务格式不支持")
	}
	data := challenge.Data
	if len(data) > 0 && data[0] == '"' {
		var s string
		if json.Unmarshal(data, &s) != nil {
			return "", errors.New("验证数据异常")
		}
		data = []byte(s)
	}
	var params map[string]any
	if json.Unmarshal(data, &params) != nil {
		return "", errors.New("无法解析人机验证数据")
	}
	b, _ := json.Marshal(params)
	page := `<!doctype html><meta charset="utf-8"><title>米游社登录人机验证</title><h2>完成验证后，把下方结果复制回终端</h2><div id="captcha"></div><textarea id="result" rows="8" cols="80" readonly></textarea><p>此页面不接收手机号、短信码或账号凭证。</p><script src="https://static.geetest.com/static/tools/gt.js"></script><script src="https://static.geetest.com/v4/gt4.js"></script><script>const p=PARAMETERS;function ready(c){c.appendTo('#captcha');c.onSuccess(function(){document.getElementById('result').value=JSON.stringify(c.getValidate());});}if(p.captcha_id||p.captchaId||p.risk_type){initGeetest4({captchaId:p.captcha_id||p.captchaId||p.gt,product:'float',riskType:p.risk_type},ready);}else{initGeetest({gt:p.gt,challenge:p.challenge,new_captcha:true,offline:false,product:'embed',https:true},ready);}</script>`
	page = strings.Replace(page, "PARAMETERS", string(b), 1)
	f, err := os.CreateTemp(filepath.Dir(configPath), "login-captcha-*.html")
	if err != nil {
		return "", errors.New("无法写入人机验证页面")
	}
	p := f.Name()
	defer os.Remove(p)
	if _, err = f.WriteString(page); err != nil {
		f.Close()
		return "", errors.New("无法保存人机验证页面")
	}
	if f.Close() != nil {
		return "", errors.New("无法关闭人机验证页面")
	}
	fmt.Fprintf(out, "需要手动完成人机验证。请将 %s 下载到电脑，用浏览器打开。完成后复制页面结果，回到此终端粘贴。验证页将在登录结束后删除。\n", p)
	result, err := readPrompt(r, out, "验证结果 JSON：")
	if err != nil {
		return "", err
	}
	if ctx.Err() != nil {
		return "", errors.New("登录已超时，请重新运行")
	}
	var v map[string]string
	if json.Unmarshal([]byte(result), &v) != nil {
		return "", errors.New("验证结果不是 JSON 对象")
	}
	if (v["geetest_validate"] == "" || v["geetest_challenge"] == "" || v["geetest_seccode"] == "") && (v["lot_number"] == "" || v["captcha_output"] == "" || v["pass_token"] == "" || v["gen_time"] == "") {
		return "", errors.New("验证结果缺少必要字段")
	}
	encoded, _ := json.Marshal(v)
	return challenge.Session + ";" + base64.StdEncoding.EncodeToString(encoded), nil
}
