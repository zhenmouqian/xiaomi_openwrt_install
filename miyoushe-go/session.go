package main

import (
	"bytes"
	"context"
	"crypto/md5"
	"crypto/rand"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/cookiejar"
	"net/url"
	"strconv"
	"strings"
	"time"
)

func retiredExchange(err error) bool {
	for _, code := range []string{"retcode=-464,", "retcode=-5300,", "retcode=1002,"} {
		if strings.Contains(err.Error(), code) {
			return true
		}
	}
	return false
}

// When direct token exchange is retired, authenticate a new web session using
// the account's own SToken. No displayed QR code or external user login is used.
func (c *AuthClient) refreshWeb(ctx context.Context, dest, next *Account) error {
	fields, err := c.webSession(ctx, next)
	if err != nil {
		return fmt.Errorf("旧换票接口不可用，自动建立网页登录态也失败：%w", err)
	}
	addIdentity(fields, next)
	next.Cookie = formatCookie(fields)
	next.LoginTicket = ""
	*dest = *next
	return nil
}
func (c *AuthClient) webSession(ctx context.Context, a *Account) (map[string]string, error) {
	if a.SToken == "" || a.MID == "" || a.STUID == "" || c.WebBase == "" {
		return nil, errors.New("建立网页登录态需要 stoken、stuid 和 mid")
	}
	jar, _ := cookiejar.New(nil)
	web := *c.HTTP
	web.Jar = jar
	call := func(path string, payload any, app bool) (json.RawMessage, error) {
		b, err := json.Marshal(payload)
		if err != nil {
			return nil, errors.New("无法构造会话请求")
		}
		req, err := http.NewRequestWithContext(ctx, "POST", c.WebBase+path, bytes.NewReader(b))
		if err != nil {
			return nil, errors.New("会话地址无效")
		}
		for k, v := range map[string]string{"Content-Type": "application/json", "Accept": "application/json", "x-rpc-app_id": "bll8iq97cem8", "x-rpc-device_id": a.DeviceID, "x-rpc-client_type": "4", "Origin": "https://user.mihoyo.com", "Referer": "https://user.mihoyo.com/", "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/130.0.0.0 Safari/537.36"} {
			req.Header.Set(k, v)
		}
		h := &web
		if app {
			h = c.HTTP
			req.Header.Set("x-rpc-client_type", "2")
			req.Header.Set("x-rpc-app_version", "2.117.0")
			req.Header.Set("User-Agent", "Mozilla/5.0 (Linux; Android 12) miHoYoBBS/2.117.0")
			req.Header.Set("Cookie", "stuid="+a.STUID+"; stoken="+a.SToken+"; mid="+a.MID+";")
			if a.DeviceFP != "" {
				req.Header.Set("x-rpc-device_fp", a.DeviceFP)
			}
			nonce := make([]byte, 4)
			if _, err := rand.Read(nonce); err != nil {
				return nil, errors.New("系统随机源不可用")
			}
			t := fmt.Sprint(time.Now().Unix())
			r := fmt.Sprint(100000 + binary.BigEndian.Uint32(nonce)%100001)
			sum := md5.Sum([]byte("salt=xV8v4Qu54lUKrEYFZkJhB8cuOh9Asafs&t=" + t + "&r=" + r + "&b=" + string(b) + "&q="))
			req.Header.Set("DS", t+","+r+","+hex.EncodeToString(sum[:]))
		}
		resp, err := h.Do(req)
		if err != nil {
			return nil, errors.New("会话请求失败，请检查网络或重新登录")
		}
		defer resp.Body.Close()
		if resp.StatusCode != 200 {
			return nil, fmt.Errorf("会话接口 HTTP %d", resp.StatusCode)
		}
		data, err := io.ReadAll(io.LimitReader(resp.Body, 1024*1024+1))
		if err != nil || len(data) > 1024*1024 {
			return nil, errors.New("会话响应读取失败")
		}
		var e envelope
		if json.Unmarshal(data, &e) != nil || e.Retcode == nil {
			return nil, errors.New("会话响应格式异常")
		}
		if *e.Retcode != 0 {
			return nil, fmt.Errorf("会话认证失败 retcode=%d，请重新手机号登录", *e.Retcode)
		}
		if len(e.Data) == 0 || string(e.Data) == "null" {
			return nil, errors.New("会话响应缺少 data")
		}
		return e.Data, nil
	}
	data, err := call("/account/ma-cn-passport/web/createQRLogin", struct{}{}, false)
	if err != nil {
		return nil, err
	}
	var ticket struct {
		Ticket string `json:"ticket"`
		URL    string `json:"url"`
	}
	if json.Unmarshal(data, &ticket) != nil || !validToken(ticket.Ticket) {
		return nil, errors.New("会话响应缺少有效 ticket")
	}
	types := []int{4}
	if u, err := url.Parse(ticket.URL); err == nil && u.Query().Get("token_types") != "" {
		types = nil
		for _, s := range strings.Split(u.Query().Get("token_types"), ",") {
			n, err := strconv.Atoi(s)
			if err != nil || (n != 1 && n != 2 && n != 4) {
				return nil, errors.New("会话请求了未知 token 类型")
			}
			types = append(types, n)
		}
	}
	body := struct {
		Ticket string `json:"ticket"`
		Types  []int  `json:"token_types"`
	}{ticket.Ticket, types}
	for _, p := range []string{"/account/ma-cn-passport/app/scanQRLogin", "/account/ma-cn-passport/app/confirmQRLogin"} {
		if _, err := call(p, body, true); err != nil {
			return nil, err
		}
	}
	queryCtx, cancel := context.WithTimeout(ctx, 20*time.Second)
	defer cancel()
	for {
		if queryCtx.Err() != nil {
			return nil, errors.New("网页登录态确认超时")
		}
		data, err = call("/account/ma-cn-passport/web/queryQRLoginStatus", map[string]string{"ticket": ticket.Ticket}, false)
		if err != nil {
			return nil, err
		}
		var state struct {
			Status string `json:"status"`
		}
		if json.Unmarshal(data, &state) != nil {
			return nil, errors.New("会话状态响应异常")
		}
		if state.Status == "Confirmed" {
			break
		}
		if state.Status != "Created" && state.Status != "Scanned" && state.Status != "Init" {
			return nil, errors.New("网页登录态已失效或状态不受支持")
		}
		select {
		case <-queryCtx.Done():
			return nil, errors.New("会话确认超时")
		case <-time.After(time.Second):
		}
	}
	u, _ := url.Parse(c.WebBase + "/account/ma-cn-passport/web/queryQRLoginStatus")
	fields := map[string]string{}
	for _, cookie := range jar.Cookies(u) {
		switch cookie.Name {
		case "cookie_token_v2", "ltoken_v2", "account_id_v2", "account_mid_v2", "ltuid_v2", "ltmid_v2":
			if validToken(cookie.Value) {
				fields[cookie.Name] = cookie.Value
			}
		}
	}
	if fields["cookie_token_v2"] == "" {
		return nil, errors.New("网页登录态未下发游戏 Cookie")
	}
	if uid := fields["account_id_v2"]; uid != "" && uid != a.STUID {
		return nil, errors.New("网页登录态的账号 ID 不匹配")
	}
	return fields, nil
}
