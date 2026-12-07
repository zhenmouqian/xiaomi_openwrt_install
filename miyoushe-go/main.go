package main

import (
	"bytes"
	"context"
	"crypto/md5"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"os/signal"
	"strings"
	"time"
)

type Game struct{ ID, Name, Biz, Act, Base, SignGame string }

var games = []Game{
	{"genshin", "原神", "hk4e_cn", "e202311201442471", "https://api-takumi.mihoyo.com/event/luna", "hk4e"},
	{"honkai_sr", "崩坏：星穹铁道", "hkrpg_cn", "e202304121516551", "https://api-takumi.mihoyo.com/event/luna", ""},
	{"zzz", "绝区零", "nap_cn", "e202406242138391", "https://act-nap-api.mihoyo.com/event/luna/zzz", "zzz"},
	{"honkai2", "崩坏学园2", "bh2_cn", "e202203291431091", "https://api-takumi.mihoyo.com/event/luna", ""},
	{"honkai3rd", "崩坏3", "bh3_cn", "e202306201626331", "https://api-takumi.mihoyo.com/event/luna", ""},
	{"tears_of_themis", "未定事件簿", "nxx_cn", "e202202251749321", "https://api-takumi.mihoyo.com/event/luna", ""},
}

type Account struct {
	Name        string   `json:"name"`
	Cookie      string   `json:"cookie"`
	DeviceID    string   `json:"device_id,omitempty"`
	Games       []string `json:"games"`
	SToken      string   `json:"stoken,omitempty"`
	STUID       string   `json:"stuid,omitempty"`
	MID         string   `json:"mid,omitempty"`
	LoginTicket string   `json:"login_ticket,omitempty"`
	DeviceFP    string   `json:"device_fp,omitempty"`
}
type Config struct {
	Accounts []Account `json:"accounts"`
}
type Role struct {
	UID      string `json:"game_uid"`
	Region   string `json:"region"`
	Nickname string `json:"nickname"`
}
type envelope struct {
	Retcode *int            `json:"retcode"`
	Data    json.RawMessage `json:"data"`
}
type apiError int

func (e apiError) Error() string {
	if e == -100 {
		return "Cookie 已失效或不完整，请重新获取"
	}
	return fmt.Sprintf("接口返回错误 retcode=%d", e)
}

type Client struct {
	HTTP      *http.Client
	RolesURL  string
	Refresh   func(context.Context, *Account) error
	refreshed map[*Account]bool
}

func loadConfig(path string) (Config, error) {
	var cfg Config
	f, err := os.Open(path)
	if err != nil {
		return cfg, errors.New("无法打开配置文件，请复制 config.example.json 为 config.json")
	}
	defer f.Close()
	d := json.NewDecoder(io.LimitReader(f, 1024*1024))
	d.DisallowUnknownFields()
	if err := d.Decode(&cfg); err != nil {
		return cfg, errors.New("配置格式错误：必须是合法 JSON，且不能包含未知字段")
	}
	if d.Decode(new(any)) != io.EOF {
		return cfg, errors.New("配置包含多余内容或超过大小限制")
	}
	if len(cfg.Accounts) == 0 {
		return cfg, errors.New("accounts 不能为空")
	}
	for i := range cfg.Accounts {
		a := &cfg.Accounts[i]
		a.Cookie = strings.TrimSpace(a.Cookie)
		if a.Name == "" {
			a.Name = fmt.Sprintf("账号%d", i+1)
		}
		if err := normalizeAuth(a); err != nil {
			return cfg, fmt.Errorf("账号%d：%w", i+1, err)
		}
		if strings.ContainsAny(a.Name+a.DeviceID, "\r\n") {
			return cfg, fmt.Errorf("账号%d：名称及 device_id 不能换行", i+1)
		}
		if len(a.Games) == 0 {
			return cfg, fmt.Errorf("账号%d：games 至少选择一个游戏", i+1)
		}
		seen := map[string]bool{}
		for _, id := range a.Games {
			if _, ok := findGame(id); !ok {
				return cfg, fmt.Errorf("账号%d：存在未知游戏，请用 --list-games 查看", i+1)
			}
			if seen[id] {
				return cfg, fmt.Errorf("账号%d：游戏重复", i+1)
			}
			seen[id] = true
		}
		if a.DeviceID == "" {
			sum := sha256.Sum256([]byte("miyoushe-sign-device:" + a.STUID + ":" + a.Cookie + a.SToken + a.LoginTicket))
			s := hex.EncodeToString(sum[:16])
			a.DeviceID = s[:8] + "-" + s[8:12] + "-" + s[12:16] + "-" + s[16:20] + "-" + s[20:]
		}
	}
	return cfg, nil
}
func findGame(id string) (Game, bool) {
	for _, g := range games {
		if g.ID == id {
			return g, true
		}
	}
	return Game{}, false
}
func ds(timestamp int64, nonce string) string {
	t := fmt.Sprint(timestamp)
	sum := md5.Sum([]byte("salt=4751cb5557bfad5e249e58462c39fb0a&t=" + t + "&r=" + nonce))
	return t + "," + nonce + "," + hex.EncodeToString(sum[:])
}
func (c *Client) request(ctx context.Context, a *Account, g Game, method, endpoint string, payload any) (json.RawMessage, error) {
	data, err := c.requestRaw(ctx, a, g, method, endpoint, payload)
	if errors.Is(err, apiError(-100)) && c.Refresh != nil && hasRenewal(a) {
		if c.refreshed == nil {
			c.refreshed = make(map[*Account]bool)
		}
		if !c.refreshed[a] {
			c.refreshed[a] = true
			if refreshErr := c.Refresh(ctx, a); refreshErr != nil {
				return nil, fmt.Errorf("Cookie 自动更新失败：%w", refreshErr)
			}
			return c.requestRaw(ctx, a, g, method, endpoint, payload)
		}
	}
	return data, err
}
func (c *Client) requestRaw(ctx context.Context, a *Account, g Game, method, endpoint string, payload any) (json.RawMessage, error) {
	var body io.Reader
	if payload != nil {
		b, err := json.Marshal(payload)
		if err != nil {
			return nil, err
		}
		body = bytes.NewReader(b)
	}
	req, err := http.NewRequestWithContext(ctx, method, endpoint, body)
	if err != nil {
		return nil, errors.New("无法构造请求")
	}
	nonce := make([]byte, 3)
	if _, err := rand.Read(nonce); err != nil {
		return nil, errors.New("系统随机源不可用")
	}
	req.Header.Set("DS", ds(time.Now().Unix(), hex.EncodeToString(nonce)))
	req.Header.Set("Cookie", a.Cookie)
	req.Header.Set("Accept", "application/json")
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("x-rpc-app_version", "2.117.0")
	req.Header.Set("x-rpc-client_type", "5")
	req.Header.Set("x-rpc-channel", "miyousheluodi")
	req.Header.Set("x-rpc-device_id", a.DeviceID)
	req.Header.Set("X-Requested-With", "com.mihoyo.hyperion")
	req.Header.Set("Origin", "https://act.mihoyo.com")
	req.Header.Set("Referer", "https://act.mihoyo.com/")
	req.Header.Set("User-Agent", "Mozilla/5.0 (Linux; Android 12) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/103.0.5060.129 Mobile Safari/537.36 miHoYoBBS/2.117.0")
	if g.SignGame != "" {
		req.Header.Set("x-rpc-signgame", g.SignGame)
	}
	resp, err := c.HTTP.Do(req)
	if err != nil {
		return nil, errors.New("HTTPS 请求失败：请检查网络、系统时间和 CA 证书")
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("HTTP %d（本次不重试）", resp.StatusCode)
	}
	const limit = 1024 * 1024
	b, err := io.ReadAll(io.LimitReader(resp.Body, limit+1))
	if err != nil || len(b) > limit {
		return nil, errors.New("接口响应读取失败或过大")
	}
	var e envelope
	if json.Unmarshal(b, &e) != nil || e.Retcode == nil {
		return nil, errors.New("接口响应格式异常")
	}
	if *e.Retcode != 0 {
		return nil, apiError(*e.Retcode)
	}
	if len(e.Data) == 0 || string(e.Data) == "null" {
		return nil, errors.New("接口缺少 data 字段")
	}
	return e.Data, nil
}
func (c *Client) roles(ctx context.Context, a *Account, g Game) ([]Role, error) {
	data, err := c.request(ctx, a, g, "GET", c.RolesURL+"?"+url.Values{"game_biz": {g.Biz}}.Encode(), nil)
	if err != nil {
		return nil, err
	}
	var v struct {
		List *[]Role `json:"list"`
	}
	if json.Unmarshal(data, &v) != nil || v.List == nil {
		return nil, errors.New("角色列表格式异常")
	}
	for _, r := range *v.List {
		if r.UID == "" || r.Region == "" {
			return nil, errors.New("角色信息不完整")
		}
	}
	return *v.List, nil
}
func (c *Client) checkRole(ctx context.Context, a *Account, g Game, r Role, statusOnly bool) (string, error) {
	q := url.Values{"act_id": {g.Act}, "region": {r.Region}, "uid": {r.UID}, "lang": {"zh-cn"}}
	data, err := c.request(ctx, a, g, "GET", g.Base+"/info?"+q.Encode(), nil)
	if err != nil {
		return "", err
	}
	var info struct {
		IsSign    *bool `json:"is_sign"`
		FirstBind bool  `json:"first_bind"`
	}
	if json.Unmarshal(data, &info) != nil || info.IsSign == nil {
		return "", errors.New("签到状态格式异常")
	}
	if *info.IsSign {
		return "今日已签到", nil
	}
	if info.FirstBind {
		return "", errors.New("首次绑定，请先在官方页面手动签到一次")
	}
	if statusOnly {
		return "今日未签到（仅查询）", nil
	}
	data, err = c.request(ctx, a, g, "POST", g.Base+"/sign", map[string]string{"act_id": g.Act, "region": r.Region, "uid": r.UID})
	if errors.Is(err, apiError(-5003)) {
		return "今日已签到", nil
	}
	if err != nil {
		return "", err
	}
	var result struct {
		Success   *int   `json:"success"`
		RiskCode  *int   `json:"risk_code"`
		GT        string `json:"gt"`
		Challenge string `json:"challenge"`
		Risk      *bool  `json:"is_risk"`
	}
	if json.Unmarshal(data, &result) != nil {
		return "", errors.New("签到响应格式异常")
	}
	if (result.Success != nil && *result.Success != 0) || (result.RiskCode != nil && *result.RiskCode != 0) || result.GT != "" || result.Challenge != "" || (result.Risk != nil && *result.Risk) {
		return "", errors.New("触发验证码或风控，请在官方页面手动完成签到")
	}
	// Never infer success from retcode=0 alone: read back the account state.
	data, err = c.request(ctx, a, g, "GET", g.Base+"/info?"+q.Encode(), nil)
	if err != nil {
		return "", fmt.Errorf("签到已提交，但确认失败：%w", err)
	}
	info.IsSign = nil
	if json.Unmarshal(data, &info) != nil || info.IsSign == nil || !*info.IsSign {
		return "", errors.New("签到已提交，但未确认成功，请在官方页面检查")
	}
	return "签到成功（已回查确认）", nil
}
func pause(ctx context.Context) error {
	select {
	case <-time.After(2 * time.Second):
		return nil
	case <-ctx.Done():
		return ctx.Err()
	}
}
func run() int {
	path := flag.String("config", "config.json", "配置文件路径")
	list := flag.Bool("list-games", false, "列出游戏，不联网")
	check := flag.Bool("check-config", false, "只校验配置，不联网")
	status := flag.Bool("status", false, "仅查询角色和签到状态，不提交签到")
	authOnly := flag.Bool("refresh-cookie", false, "获取或刷新并保存 Cookie，不进行游戏签到")
	login := flag.Bool("login", false, "用手机号和短信验证码登录并保存，不进行签到")
	accountIndex := flag.Int("account", 1, "--login 要保存的账号序号，从 1 开始")
	flag.Parse()
	if flag.NArg() != 0 {
		fmt.Fprintln(os.Stderr, "不接受位置参数，请使用 --help")
		return 2
	}
	if *list {
		for _, g := range games {
			fmt.Printf("%-18s %s\n", g.ID, g.Name)
		}
		return 0
	}
	if !*check {
		lock := *path + ".lock"
		if err := os.Mkdir(lock, 0700); err != nil {
			fmt.Fprintln(os.Stderr, "无法获取配置锁：可能有另一个进程正在运行，或配置目录不可写；若上次异常退出，确认无运行进程后删除 config.json.lock 目录")
			return 2
		}
		defer os.Remove(lock)
	}
	if *login {
		if *status || *check || *authOnly {
			fmt.Fprintln(os.Stderr, "--login 不能与查询、配置检查或刷新模式同时使用")
			return 2
		}
		if err := interactiveLogin(*path, *accountIndex, os.Stdin, os.Stdout); err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		return 0
	}
	cfg, err := loadConfig(*path)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 2
	}
	if *check {
		fmt.Printf("配置有效：%d 个账号（未验证 Cookie 有效性）\n", len(cfg.Accounts))
		return 0
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	ctx, cancel := context.WithTimeout(ctx, 10*time.Minute)
	defer cancel()
	tr := http.DefaultTransport.(*http.Transport).Clone()
	tr.MaxIdleConns = 2
	tr.MaxIdleConnsPerHost = 1
	client := &Client{HTTP: &http.Client{Timeout: 25 * time.Second, Transport: tr, CheckRedirect: func(_ *http.Request, _ []*http.Request) error { return http.ErrUseLastResponse }}, RolesURL: "https://api-takumi.mihoyo.com/binding/api/getUserGameRolesByCookie"}
	defer tr.CloseIdleConnections()
	auth := newAuthClient(client.HTTP)
	client.Refresh = func(ctx context.Context, a *Account) error {
		previous := *a
		if err := auth.refresh(ctx, a); err != nil {
			*a = previous
			return err
		}
		if err := saveConfig(*path, cfg); err != nil {
			*a = previous
			return err
		}
		fmt.Printf("[%s] Cookie 已获取/更新并保存\n", a.Name)
		return nil
	}
	failed := 0
	for i := range cfg.Accounts {
		a := &cfg.Accounts[i]
		if *authOnly || !hasGameCookie(a) {
			if err := client.Refresh(ctx, a); err != nil {
				fmt.Printf("[%s] 获取 Cookie 失败：%v\n", a.Name, err)
				failed++
				continue
			}
			if client.refreshed == nil {
				client.refreshed = make(map[*Account]bool)
			}
			client.refreshed[a] = true
		}
		if *authOnly {
			continue
		}
		for _, id := range a.Games {
			if ctx.Err() != nil {
				fmt.Fprintln(os.Stderr, "执行中断或总时间超过十分钟")
				return 1
			}
			g, _ := findGame(id)
			roles, err := client.roles(ctx, a, g)
			if err != nil {
				fmt.Printf("[%s][%s] 失败：%v\n", a.Name, g.Name, err)
				failed++
				continue
			}
			if len(roles) == 0 {
				fmt.Printf("[%s][%s] 未绑定角色，跳过\n", a.Name, g.Name)
			}
			for _, r := range roles {
				if pause(ctx) != nil {
					return 1
				}
				result, err := client.checkRole(ctx, a, g, r, *status)
				if err != nil {
					fmt.Printf("[%s][%s][%s/%s] 失败：%v\n", a.Name, g.Name, r.Region, r.UID, err)
					failed++
				} else {
					fmt.Printf("[%s][%s][%s/%s] %s\n", a.Name, g.Name, r.Region, r.UID, result)
				}
			}
			if pause(ctx) != nil {
				return 1
			}
		}
	}
	if failed > 0 {
		fmt.Printf("完成，%d 项失败\n", failed)
		return 1
	}
	fmt.Println("完成，无失败项")
	return 0
}
func main() { os.Exit(run()) }
