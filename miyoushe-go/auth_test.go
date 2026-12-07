package main

import (
	"context"
	"crypto/md5"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestV2ExchangeAndPreserveOnFailure(t *testing.T) {
	for _, fail := range []bool{false, true} {
		calls := 0
		s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			b, _ := io.ReadAll(r.Body)
			parts := strings.Split(r.Header.Get("DS"), ",")
			if len(parts) != 3 {
				t.Error("missing DS")
				return
			}
			sum := md5.Sum([]byte("salt=JwYDpKvLj6MrMqqYU6jTKF17KNO2PXoS&t=" + parts[0] + "&r=" + parts[1] + "&b=" + string(b) + "&q="))
			if parts[2] != hex.EncodeToString(sum[:]) {
				t.Error("DS not signed against transmitted body")
			}
			var v struct {
				Target int `json:"dst_token_type"`
			}
			json.Unmarshal(b, &v)
			calls++
			if calls == 1 && v.Target != 2 || calls == 2 && v.Target != 4 {
				t.Error("wrong exchange order")
			}
			if r.Header.Get("Cookie") != "" || r.Header.Get("x-rpc-device_fp") != "test-fp" {
				t.Error("incorrect passport headers")
			}
			if fail && calls == 2 {
				fmt.Fprint(w, `{"retcode":-3260,"message":"secret-token","data":{}}`)
				return
			}
			fmt.Fprintf(w, `{"retcode":0,"data":{"token":{"token":"new-%d"}}}`, v.Target)
		}))
		auth := newAuthClient(s.Client())
		auth.ExchangeURL = s.URL
		a := Account{Cookie: "cookie_token=old; custom=keep; login_ticket=ticket", SToken: "v2_seed", STUID: "123", MID: "mid", DeviceFP: "test-fp"}
		old := a
		err := auth.refresh(context.Background(), &a)
		s.Close()
		if fail {
			if err == nil || strings.Contains(err.Error(), "secret-token") || a.Cookie != old.Cookie {
				t.Fatalf("failure damaged/leaked credentials: %v", err)
			}
			continue
		}
		if err != nil {
			t.Fatal(err)
		}
		f := cookieFields(a.Cookie)
		if f["ltoken"] != "new-2" || f["cookie_token_v2"] != "new-4" || f["cookie_token"] != "new-4" || f["custom"] != "keep" || f["login_ticket"] != "" {
			t.Fatal("incorrect cookie merge")
		}
	}
}
func TestTicketBootstrap(t *testing.T) {
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/ticket" {
			if r.URL.Query().Get("login_ticket") != "ticket" || r.URL.Query().Get("uid") != "123" {
				t.Error("missing ticket parameters")
			}
			fmt.Fprint(w, `{"retcode":0,"data":{"list":[{"name":"stoken","token":"seed"},{"name":"ltoken","token":"lt"}]}}`)
		} else {
			if r.Header.Get("Cookie") != "stuid=123; stoken=seed;" {
				t.Error("missing legacy auth")
			}
			fmt.Fprint(w, `{"retcode":0,"data":{"cookie_token":"ct","uid":"123"}}`)
		}
	}))
	defer s.Close()
	auth := newAuthClient(s.Client())
	auth.TicketURL = s.URL + "/ticket"
	auth.LegacyURL = s.URL + "/legacy"
	a := Account{LoginTicket: "ticket", STUID: "123"}
	if err := auth.refresh(context.Background(), &a); err != nil {
		t.Fatal(err)
	}
	if a.SToken != "seed" || a.LoginTicket != "" || cookieFields(a.Cookie)["cookie_token"] != "ct" || cookieFields(a.Cookie)["ltoken"] != "lt" {
		t.Fatal("bootstrap failed")
	}
}
func TestAutomaticRefreshRetryOnce(t *testing.T) {
	calls, refreshes := 0, 0
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { calls++; fmt.Fprint(w, `{"retcode":-100,"data":{}}`) }))
	defer s.Close()
	c := Client{HTTP: s.Client(), Refresh: func(_ context.Context, a *Account) error { refreshes++; a.Cookie = "cookie_token=new;"; return nil }}
	a := &Account{Cookie: "cookie_token=old;", SToken: "seed", STUID: "123"}
	for i := 0; i < 2; i++ {
		if _, err := c.request(context.Background(), a, games[0], "GET", s.URL, nil); err == nil {
			t.Fatal("should still report rejected auth")
		}
	}
	if calls != 3 || refreshes != 1 {
		t.Fatalf("calls=%d refreshes=%d", calls, refreshes)
	}
}
func TestRefreshThenRetryUsesNewCookie(t *testing.T) {
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if strings.Contains(r.Header.Get("Cookie"), "new") {
			fmt.Fprint(w, `{"retcode":0,"data":{}}`)
		} else {
			fmt.Fprint(w, `{"retcode":-100,"data":{}}`)
		}
	}))
	defer s.Close()
	c := Client{HTTP: s.Client(), Refresh: func(_ context.Context, a *Account) error { a.Cookie = "cookie_token=new;"; return nil }}
	if _, err := c.request(context.Background(), &Account{SToken: "seed"}, games[0], "GET", s.URL, nil); err != nil {
		t.Fatal(err)
	}
}
func TestAuthConfigAndAtomicSave(t *testing.T) {
	for _, tc := range []struct {
		a  Account
		ok bool
	}{
		{Account{SToken: "v2_seed", STUID: "123", MID: "mid"}, true},
		{Account{LoginTicket: "ticket", STUID: "123"}, true},
		{Account{SToken: "v2_seed", STUID: "123"}, false},
		{Account{SToken: "seed"}, false},
		{Account{}, false},
		{Account{Cookie: "login_ticket=ticket; login_uid=123;"}, true},
	} {
		if err := normalizeAuth(&tc.a); (err == nil) != tc.ok {
			t.Fatalf("unexpected validation result: %v", err)
		}
	}
	dir := t.TempDir()
	p := filepath.Join(dir, "config.json")
	cfg := Config{Accounts: []Account{{Name: "账号", Cookie: "cookie_token=old;", Games: []string{"genshin"}}}}
	if err := saveConfig(p, cfg); err != nil {
		t.Fatal(err)
	}
	cfg.Accounts[0].Cookie = "cookie_token=new;"
	if err := saveConfig(p, cfg); err != nil {
		t.Fatal(err)
	}
	got, err := loadConfig(p)
	if err != nil || got.Accounts[0].Cookie != cfg.Accounts[0].Cookie {
		t.Fatalf("roundtrip failed: %v", err)
	}
	entries, _ := os.ReadDir(dir)
	if len(entries) != 1 {
		t.Fatal("leftover credential temp files")
	}
}
