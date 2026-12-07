package main

import (
	"bytes"
	"context"
	"crypto/md5"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

func cookieFields(cookie string) map[string]string {
	fields := map[string]string{}
	for _, part := range strings.Split(cookie, ";") {
		k, v, ok := strings.Cut(strings.TrimSpace(part), "=")
		if ok && strings.TrimSpace(v) != "" {
			fields[strings.TrimSpace(k)] = strings.TrimSpace(v)
		}
	}
	return fields
}
func first(fields map[string]string, keys ...string) string {
	for _, k := range keys {
		if fields[k] != "" {
			return fields[k]
		}
	}
	return ""
}
func normalizeAuth(a *Account) error {
	f := cookieFields(a.Cookie)
	if a.SToken == "" {
		a.SToken = first(f, "stoken", "stoken_v2")
	}
	if a.STUID == "" {
		a.STUID = first(f, "stuid", "account_id_v2", "ltuid_v2", "account_id", "ltuid", "login_uid")
	}
	if a.MID == "" {
		a.MID = first(f, "mid", "account_mid_v2", "ltmid_v2")
	}
	if a.LoginTicket == "" {
		a.LoginTicket = f["login_ticket"]
	}
	for _, v := range []string{a.Cookie, a.SToken, a.STUID, a.MID, a.LoginTicket, a.DeviceFP} {
		if strings.ContainsAny(v, "\r\n") || strings.Contains(v, "请填写") {
			return errors.New("登录凭证必须为单行，不能保留示例占位文字")
		}
	}
	for _, v := range []string{a.SToken, a.STUID, a.MID, a.LoginTicket} {
		if strings.ContainsAny(v, "; \t") {
			return errors.New("独立凭证字段不能包含空白或分号")
		}
	}
	if a.Cookie == "" && !hasRenewal(a) {
		return errors.New("需提供 Cookie，或 stoken + stuid，或 login_ticket + stuid")
	}
	if hasRenewal(a) && a.STUID == "" {
		return errors.New("自动获取 Cookie 需要 stuid（米游社账号 ID，不是游戏 UID）")
	}
	if strings.HasPrefix(a.SToken, "v2_") && a.MID == "" {
		return errors.New("v2 stoken 还需要 mid")
	}
	return nil
}
func hasRenewal(a *Account) bool { return a.SToken != "" || a.LoginTicket != "" }
func hasGameCookie(a *Account) bool {
	f := cookieFields(a.Cookie)
	return first(f, "cookie_token_v2", "cookie_token") != ""
}
func formatCookie(f map[string]string) string {
	keys := make([]string, 0, len(f))
	for k, v := range f {
		if v != "" {
			keys = append(keys, k)
		}
	}
	sort.Strings(keys)
	parts := make([]string, 0, len(keys))
	for _, k := range keys {
		parts = append(parts, k+"="+f[k])
	}
	return strings.Join(parts, "; ") + ";"
}

// Write to a private sibling file, then replace atomically. Never truncate the
// only saved credentials before a complete replacement is on disk.
func saveConfig(path string, cfg Config) error {
	b, err := json.MarshalIndent(cfg, "", "  ")
	if err != nil {
		return errors.New("无法序列化配置")
	}
	b = append(b, '\n')
	f, err := os.CreateTemp(filepath.Dir(path), ".miyoushe-config-*")
	if err != nil {
		return errors.New("无法保存配置，请检查目录写权限")
	}
	temp := f.Name()
	defer os.Remove(temp)
	fail := func() error { f.Close(); return errors.New("配置保存失败，原配置未替换") }
	if f.Chmod(0600) != nil {
		return fail()
	}
	if _, err = f.Write(b); err != nil {
		return fail()
	}
	if f.Sync() != nil {
		return fail()
	}
	if f.Close() != nil {
		return errors.New("配置文件关闭失败，原配置未替换")
	}
	if os.Rename(temp, path) != nil {
		return errors.New("无法原子替换配置，原配置未替换")
	}
	return nil
}

type AuthClient struct {
	HTTP                              *http.Client
	ExchangeURL, TicketURL, LegacyURL string
	WebBase                           string
}

func newAuthClient(h *http.Client) *AuthClient {
	return &AuthClient{HTTP: h, ExchangeURL: "https://passport-api.mihoyo.com/account/ma-cn-session/app/exchange", TicketURL: "https://api-takumi.mihoyo.com/auth/api/getMultiTokenByLoginTicket", LegacyURL: "https://api-takumi.mihoyo.com/auth/api/getCookieAccountInfoBySToken", WebBase: "https://passport-api.mihoyo.com"}
}
func (c *AuthClient) call(ctx context.Context, a *Account, method, endpoint string, body []byte, passport bool) (json.RawMessage, error) {
	req, err := http.NewRequestWithContext(ctx, method, endpoint, bytes.NewReader(body))
	if err != nil {
		return nil, errors.New("无法构造认证请求")
	}
	req.Header.Set("Accept", "application/json")
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("x-rpc-device_id", a.DeviceID)
	req.Header.Set("x-rpc-app_version", "2.117.0")
	if passport {
		random := make([]byte, 16)
		if _, err := rand.Read(random); err != nil {
			return nil, errors.New("系统随机源不可用")
		}
		timestamp := fmt.Sprint(time.Now().Unix())
		nonce := hex.EncodeToString(random[:3])
		sum := md5.Sum([]byte("salt=JwYDpKvLj6MrMqqYU6jTKF17KNO2PXoS&t=" + timestamp + "&r=" + nonce + "&b=" + string(body) + "&q="))
		req.Header.Set("DS", timestamp+","+nonce+","+hex.EncodeToString(sum[:]))
		for k, v := range map[string]string{"x-rpc-app_id": "bll8iq97cem8", "x-rpc-client_type": "2", "x-rpc-game_biz": "bbs_cn", "x-rpc-sys_version": "12", "x-rpc-sdk_version": "2.44.0", "x-rpc-account_version": "2.44.0", "x-rpc-lifecycle_id": hex.EncodeToString(random), "x-rpc-device_name": "Xiaomi MI 6", "x-rpc-device_model": "Mi 6", "User-Agent": "okhttp/4.9.3"} {
			req.Header.Set(k, v)
		}
		if a.DeviceFP != "" {
			req.Header.Set("x-rpc-device_fp", a.DeviceFP)
		}
	} else {
		req.Header.Set("x-rpc-client_type", "5")
		req.Header.Set("User-Agent", "Mozilla/5.0 miHoYoBBS/2.117.0")
		// Ticket is already in the query; do not send unrelated account cookies.
		if endpoint == c.LegacyURL {
			req.Header.Set("Cookie", "stuid="+a.STUID+"; stoken="+a.SToken+";")
		}
	}
	resp, err := c.HTTP.Do(req)
	if err != nil {
		return nil, errors.New("认证请求失败，请检查网络、系统时间和 CA 证书")
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("认证接口 HTTP %d", resp.StatusCode)
	}
	b, err := io.ReadAll(io.LimitReader(resp.Body, 1024*1024+1))
	if err != nil || len(b) > 1024*1024 {
		return nil, errors.New("认证响应读取失败或过大")
	}
	var e envelope
	if json.Unmarshal(b, &e) != nil || e.Retcode == nil {
		return nil, errors.New("认证响应格式异常")
	}
	if *e.Retcode != 0 {
		return nil, fmt.Errorf("认证失败 retcode=%d，请检查或重新获取初始登录凭证", *e.Retcode)
	}
	if len(e.Data) == 0 || string(e.Data) == "null" {
		return nil, errors.New("认证响应缺少 data")
	}
	return e.Data, nil
}
func validToken(s string) bool { return s != "" && !strings.ContainsAny(s, "; \t\r\n") }
func (c *AuthClient) exchange(ctx context.Context, a *Account, target int) (string, error) {
	// Struct order also determines the exact body used in the passport DS digest.
	body, _ := json.Marshal(struct {
		Target int `json:"dst_token_type"`
		Source struct {
			Token string `json:"token"`
			Type  int    `json:"token_type"`
		} `json:"src_token"`
		MID string `json:"mid"`
	}{target, struct {
		Token string `json:"token"`
		Type  int    `json:"token_type"`
	}{a.SToken, 1}, a.MID})
	data, err := c.call(ctx, a, "POST", c.ExchangeURL, body, true)
	if err != nil {
		return "", err
	}
	var v struct {
		Token struct {
			Token string `json:"token"`
		} `json:"token"`
	}
	if json.Unmarshal(data, &v) != nil || !validToken(v.Token.Token) {
		return "", errors.New("认证响应缺少有效 token")
	}
	return v.Token.Token, nil
}
func (c *AuthClient) refresh(ctx context.Context, a *Account) error {
	if !hasRenewal(a) {
		return errors.New("没有可续期凭证；请提供 stoken + stuid（v2 还需 mid），或有效 login_ticket + stuid")
	}
	next := *a
	fields := cookieFields(a.Cookie)
	if next.SToken == "" {
		endpoint := c.TicketURL + "?" + url.Values{"login_ticket": {next.LoginTicket}, "token_types": {"3"}, "uid": {next.STUID}}.Encode()
		data, err := c.call(ctx, &next, "GET", endpoint, nil, false)
		if err != nil {
			return err
		}
		var v struct {
			List []struct {
				Name  string `json:"name"`
				Token string `json:"token"`
			} `json:"list"`
		}
		if json.Unmarshal(data, &v) != nil {
			return errors.New("login_ticket 换票响应异常")
		}
		for _, t := range v.List {
			if !validToken(t.Token) {
				return errors.New("换票返回无效 token")
			}
			switch t.Name {
			case "stoken":
				next.SToken = t.Token
			case "ltoken":
				fields["ltoken"] = t.Token
				fields["ltuid"] = next.STUID
			}
		}
		if next.SToken == "" {
			return errors.New("login_ticket 换票未返回 stoken，请重新获取初始凭证")
		}
	}
	if strings.HasPrefix(next.SToken, "v2_") {
		if next.MID == "" {
			return errors.New("v2 stoken 需要 mid")
		}
		lt, err := c.exchange(ctx, &next, 2)
		if err != nil {
			if retiredExchange(err) {
				return c.refreshWeb(ctx, a, &next)
			}
			return err
		}
		ct, err := c.exchange(ctx, &next, 4)
		if err != nil {
			if retiredExchange(err) {
				return c.refreshWeb(ctx, a, &next)
			}
			return err
		}
		for k, v := range map[string]string{"ltoken_v2": lt, "ltoken": lt, "ltuid_v2": next.STUID, "ltuid": next.STUID, "ltmid_v2": next.MID, "cookie_token_v2": ct, "cookie_token": ct, "account_id_v2": next.STUID, "account_id": next.STUID, "account_mid_v2": next.MID} {
			fields[k] = v
		}
	} else {
		data, err := c.call(ctx, &next, "GET", c.LegacyURL, nil, false)
		if err != nil {
			if retiredExchange(err) && next.MID != "" {
				return c.refreshWeb(ctx, a, &next)
			}
			return err
		}
		var v struct {
			Token string `json:"cookie_token"`
			UID   string `json:"uid"`
		}
		if json.Unmarshal(data, &v) != nil || !validToken(v.Token) {
			return errors.New("旧版换票响应缺少 CookieToken")
		}
		if v.UID != "" && v.UID != next.STUID {
			return errors.New("换票返回的账号 ID 不匹配，未保存")
		}
		// Remove stale V2 aliases when deliberately using legacy credentials.
		for _, k := range []string{"cookie_token_v2", "account_id_v2", "account_mid_v2", "ltoken_v2", "ltuid_v2", "ltmid_v2"} {
			delete(fields, k)
		}
		fields["cookie_token"] = v.Token
		fields["account_id"] = next.STUID
	}
	for _, k := range []string{"login_ticket", "stoken", "stoken_v2", "stuid", "mid"} {
		delete(fields, k)
	}
	next.LoginTicket = ""
	next.Cookie = formatCookie(fields)
	*a = next
	return nil
}
