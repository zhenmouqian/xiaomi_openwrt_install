package main

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func TestWebSessionRenewal(t *testing.T) {
	for _, wrongID := range []bool{false, true} {
		calls := 0
		s := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			calls++
			switch {
			case strings.HasSuffix(r.URL.Path, "createQRLogin"):
				http.SetCookie(w, &http.Cookie{Name: "session", Value: "web-session", Path: "/"})
				fmt.Fprint(w, `{"retcode":0,"data":{"ticket":"ticket","url":"https://official.invalid/?token_types=4"}}`)
			case strings.HasSuffix(r.URL.Path, "scanQRLogin"), strings.HasSuffix(r.URL.Path, "confirmQRLogin"):
				if !strings.Contains(r.Header.Get("Cookie"), "stoken=seed") || r.Header.Get("DS") == "" {
					t.Error("missing app auth")
				}
				if strings.Contains(r.Header.Get("Cookie"), "web-session") {
					t.Error("web session leaked to app request")
				}
				fmt.Fprint(w, `{"retcode":0,"data":{}}`)
			case strings.HasSuffix(r.URL.Path, "queryQRLoginStatus"):
				if !strings.Contains(r.Header.Get("Cookie"), "web-session") {
					t.Error("web session lost")
				}
				id := "123"
				if wrongID {
					id = "999"
				}
				http.SetCookie(w, &http.Cookie{Name: "cookie_token_v2", Value: "web-ct", Path: "/"})
				http.SetCookie(w, &http.Cookie{Name: "account_id_v2", Value: id, Path: "/"})
				fmt.Fprint(w, `{"retcode":0,"data":{"status":"Confirmed"}}`)
			}
		}))
		auth := newAuthClient(s.Client())
		auth.WebBase = s.URL
		a := Account{SToken: "seed", STUID: "123", MID: "mid"}
		f, err := auth.webSession(context.Background(), &a)
		s.Close()
		if wrongID {
			if err == nil {
				t.Fatal("accepted wrong account cookie")
			}
		} else if err != nil || f["cookie_token_v2"] != "web-ct" || calls != 4 {
			t.Fatalf("session renewal failed: %v", err)
		}
	}
}
