package main

import (
	"context"
	"crypto/md5"
	"encoding/hex"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestDS(t *testing.T) {
	sum := md5.Sum([]byte("salt=4751cb5557bfad5e249e58462c39fb0a&t=1700000000&r=abcdef"))
	want := "1700000000,abcdef," + hex.EncodeToString(sum[:])
	if got := ds(1700000000, "abcdef"); got != want {
		t.Fatalf("got %s", got)
	}
}
func TestSignFlow(t *testing.T) {
	for _, tc := range []struct {
		name              string
		signed, status    bool
		response          string
		wantErr, wantPost bool
	}{
		{"already", true, false, `{}`, false, false},
		{"status-only", false, true, `{}`, false, false},
		{"success-readback", false, false, `{"retcode":0,"data":{"success":0}}`, false, true},
		{"captcha", false, false, `{"retcode":0,"data":{"success":1,"gt":"captcha"}}`, true, true},
		{"missing-success-readback", false, false, `{"retcode":0,"data":{}}`, false, true},
		{"null-data", false, false, `{"retcode":0,"data":null}`, true, true},
		{"invalid-cookie", false, false, `{"retcode":-100,"data":{}}`, true, true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			posted := false
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				if r.Header.Get("Cookie") != "secret-cookie" || r.Header.Get("DS") == "" || r.Header.Get("x-rpc-signgame") != "hk4e" {
					t.Error("missing auth headers")
				}
				if r.Method == "POST" {
					posted = true
					fmt.Fprint(w, tc.response)
					return
				}
				fmt.Fprintf(w, `{"retcode":0,"data":{"is_sign":%t}}`, tc.signed || posted)
			}))
			defer server.Close()
			c := Client{HTTP: server.Client()}
			g := games[0]
			g.Base = server.URL
			_, err := c.checkRole(context.Background(), &Account{Cookie: "secret-cookie"}, g, Role{UID: "123", Region: "cn_gf01"}, tc.status)
			if (err != nil) != tc.wantErr {
				t.Fatalf("unexpected err: %v", err)
			}
			if posted != tc.wantPost {
				t.Fatalf("posted=%v", posted)
			}
		})
	}
}
func TestUnconfirmedNotSuccess(t *testing.T) {
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method == "POST" {
			fmt.Fprint(w, `{"retcode":0,"data":{}}`)
		} else {
			fmt.Fprint(w, `{"retcode":0,"data":{"is_sign":false}}`)
		}
	}))
	defer s.Close()
	c := Client{HTTP: s.Client()}
	g := games[0]
	g.Base = s.URL
	if _, err := c.checkRole(context.Background(), &Account{}, g, Role{}, false); err == nil {
		t.Fatal("unconfirmed sign reported success")
	}
}
func TestMalformedAndRateLimit(t *testing.T) {
	for _, body := range []string{`{}`, `{"data":{}}`, `{"retcode":0}`, `{"retcode":0,"data":null}`, `not json`} {
		s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { fmt.Fprint(w, body) }))
		c := Client{HTTP: s.Client()}
		_, err := c.request(context.Background(), &Account{}, games[0], "GET", s.URL, nil)
		s.Close()
		if err == nil {
			t.Fatalf("accepted %s", body)
		}
	}
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(429); fmt.Fprint(w, "secret-cookie") }))
	defer s.Close()
	c := Client{HTTP: s.Client()}
	_, err := c.request(context.Background(), &Account{}, games[0], "GET", s.URL, nil)
	if err == nil || !strings.Contains(err.Error(), "429") || strings.Contains(err.Error(), "secret-cookie") {
		t.Fatalf("unexpected error %v", err)
	}
}
func TestConfigValidation(t *testing.T) {
	for _, tc := range []struct {
		body  string
		valid bool
	}{
		{`{"accounts":[{"cookie":"secret","games":["genshin"]}]}`, true},
		{`{"accounts":[]}`, false},
		{`{"accounts":[{"cookie":"secret","games":["invalid"]}]}`, false},
		{`{"accounts":[{"cookie":"secret","games":["genshin","genshin"]}]}`, false},
		{`{"accounts":[{"cookie":"secret","games":[]}]}`, false},
		{`{"accounts":[{"cookie":"secret","games":["genshin"],"typo":true}]}`, false},
		{`{"accounts":[]} {}`, false},
	} {
		p := filepath.Join(t.TempDir(), "config.json")
		if err := os.WriteFile(p, []byte(tc.body), 0600); err != nil {
			t.Fatal(err)
		}
		cfg, err := loadConfig(p)
		if (err == nil) != tc.valid {
			t.Fatalf("%s: %v", tc.body, err)
		}
		if tc.valid {
			again, _ := loadConfig(p)
			if cfg.Accounts[0].DeviceID != again.Accounts[0].DeviceID {
				t.Fatal("unstable device ID")
			}
		}
	}
}
func TestRequestCancellation(t *testing.T) {
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { <-r.Context().Done() }))
	defer s.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Millisecond)
	defer cancel()
	c := Client{HTTP: s.Client()}
	if _, err := c.request(ctx, &Account{}, games[0], "GET", s.URL, nil); err == nil {
		t.Fatal("expected cancellation")
	}
}
