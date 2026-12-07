package main

import (
	"context"
	"crypto/rand"
	"crypto/rsa"
	"crypto/x509"
	"encoding/base64"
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

func TestSMSPhoneEncryptionAndLogin(t *testing.T) {
	key, err := rsa.GenerateKey(rand.Reader, 2048)
	if err != nil {
		t.Fatal(err)
	}
	der, _ := x509.MarshalPKIXPublicKey(&key.PublicKey)
	requests := 0
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		b, _ := io.ReadAll(r.Body)
		var body map[string]string
		if json.Unmarshal(b, &body) != nil {
			t.Fatal("invalid JSON")
		}
		for field, want := range map[string]string{"mobile": "13800000000", "area_code": "+86"} {
			cipher, _ := base64.StdEncoding.DecodeString(body[field])
			plain, err := rsa.DecryptPKCS1v15(rand.Reader, key, cipher)
			if err != nil || string(plain) != want {
				t.Errorf("%s not correctly encrypted", field)
			}
		}
		if strings.Contains(string(b), "13800000000") {
			t.Error("plaintext phone sent")
		}
		if r.Header.Get("x-rpc-app_id") != "bll8iq97cem8" {
			t.Error("wrong channel")
		}
		if r.URL.Path == "/send" {
			fmt.Fprint(w, `{"retcode":0,"data":{}}`)
			return
		}
		if body["captcha"] != "123456" || body["action_type"] != "login_by_mobile_captcha" {
			t.Error("missing captcha")
		}
		fmt.Fprint(w, `{"retcode":0,"data":{"user_info":{"aid":"123","mid":"mid"},"tokens":[{"token_type":1,"token":"v2_seed"},{"token_type":2,"token":"lt"},{"token_type":4,"token":"ct"}]}}`)
	}))
	defer s.Close()
	sms := newSMSClient(s.Client())
	sms.PublicKey = base64.StdEncoding.EncodeToString(der)
	sms.SendURL = s.URL + "/send"
	sms.LoginURL = s.URL + "/login"
	a := Account{DeviceID: "device"}
	if err := sms.send(context.Background(), &a, "13800000000"); err != nil {
		t.Fatal(err)
	}
	if err := sms.verify(context.Background(), &a, "13800000000", "123456"); err != nil {
		t.Fatal(err)
	}
	if requests != 2 || a.STUID != "123" || a.SToken != "v2_seed" || cookieFields(a.Cookie)["cookie_token"] != "ct" {
		t.Fatal("did not retain login credentials")
	}
	if _, err := encryptPhone("123", passportPublicKey); err != nil {
		t.Fatalf("embedded protocol key invalid: %v", err)
	}
}
func TestSMSAigisRetryAndErrorPreservesAccount(t *testing.T) {
	calls := 0
	s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		calls++
		if calls == 1 {
			w.Header().Set("x-rpc-aigis", `{"session_id":"session","data":"{}"}`)
			fmt.Fprint(w, `{"retcode":-3101,"data":{}}`)
			return
		}
		if r.Header.Get("x-rpc-aigis") != "human-solved" {
			t.Error("missing solved verification")
		}
		fmt.Fprint(w, `{"retcode":-3208,"message":"secret-phone-and-code","data":{}}`)
	}))
	defer s.Close()
	sms := newSMSClient(s.Client())
	sms.LoginURL = s.URL
	sms.Solve = func(_ context.Context, raw string) (string, error) {
		if !strings.Contains(raw, "session") {
			t.Error("missing challenge")
		}
		return "human-solved", nil
	}
	a := Account{Cookie: "cookie_token=old;", SToken: "old-seed"}
	old := a
	err := sms.verify(context.Background(), &a, "13800000000", "123456")
	if err == nil || strings.Contains(err.Error(), "secret-phone") || a.Cookie != old.Cookie || a.SToken != old.SToken || calls != 2 {
		t.Fatalf("error handling failed: %v", err)
	}
}
func TestApplyLoginMissingTokensPreservesOld(t *testing.T) {
	a := Account{Cookie: "cookie_token=old;"}
	if err := applyLoginResponse(&a, []byte(`{"user_info":{"aid":123,"mid":"mid"},"tokens":[]}`), nil); err == nil || a.Cookie != "cookie_token=old;" {
		t.Fatal("empty response destroyed previous credentials")
	}
	if err := applyLoginResponse(&a, []byte(`{"user_info":{"aid":123,"mid":"mid"},"token":{"token_type":1,"token":"seed"}}`), nil); err != nil || a.STUID != "123" || a.SToken != "seed" {
		t.Fatalf("single token response failed: %v", err)
	}
}
func TestLoginAcceptsPlaceholderAndCreatesNewConfig(t *testing.T) {
	p := filepath.Join(t.TempDir(), "config.json")
	cfg, err := loginConfig(p, 1)
	if err != nil || len(cfg.Accounts) != 1 {
		t.Fatal(err)
	}
	os.WriteFile(p, []byte(`{"accounts":[{"name":"我的账号","cookie":"请填写从米游社获取的完整 Cookie","games":["genshin"]}]}`), 0600)
	cfg, err = loginConfig(p, 1)
	if err != nil || cfg.Accounts[0].Games[0] != "genshin" {
		t.Fatalf("placeholder not accepted for login: %v", err)
	}
	if _, err := loginConfig(p, 3); err == nil {
		t.Fatal("accepted missing account index")
	}
	before, _ := os.ReadFile(p)
	if err := interactiveLogin(p, 1, strings.NewReader("invalid\n"), io.Discard); err == nil {
		t.Fatal("invalid phone accepted")
	}
	after, _ := os.ReadFile(p)
	if string(before) != string(after) {
		t.Fatal("invalid login overwrote config")
	}
}
