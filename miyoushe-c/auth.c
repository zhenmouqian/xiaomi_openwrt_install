#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

const char *config_path = "config.json";
cJSON *config = NULL;
cJSON *load_config(const char *path, bool missing_ok) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    if (missing_ok && errno == ENOENT) {
      cJSON *o = cJSON_CreateObject();
      cJSON_AddArrayToObject(o, "accounts");
      return o;
    }
    fail("无法打开配置文件");
    return NULL;
  }
  if (fseek(f, 0, SEEK_END) || ftell(f) < 0 || ftell(f) > LIMIT) {
    fclose(f);
    fail("配置过大或无法读取");
    return NULL;
  }
  long n = ftell(f);
  rewind(f);
  char *s = calloc((size_t)n + 1, 1);
  if (!s) {
    fclose(f);
    fail("内存不足");
    return NULL;
  }
  size_t got = fread(s, 1, (size_t)n, f);
  fclose(f);
  cJSON *o = NULL;
  if (got == (size_t)n)
    o = cJSON_ParseWithLengthOpts(s, (size_t)n + 1, NULL, 1);
  free(s);
  if (!cJSON_IsObject(o) || !cJSON_IsArray(field(o, "accounts"))) {
    cJSON_Delete(o);
    fail("配置必须为包含 accounts 数组的合法 JSON");
    return NULL;
  }
  return o;
}
int save_config(const char *path, cJSON *cfg) {
  char random[17];
  if (random_hex(random, 8))
    return -1;
  size_t n = strlen(path) + 32;
  char *temp = malloc(n);
  if (!temp)
    return fail("内存不足");
  snprintf(temp, n, "%s.tmp-%s", path, random);
  char *text = cJSON_Print(cfg);
  if (!text) {
    free(temp);
    return fail("内存不足");
  }
#ifdef _WIN32
  int fd = _open(temp, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                 _S_IREAD | _S_IWRITE);
#else
  int fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0600);
#endif
  int ok = 0;
  if (fd < 0) {
    free(text);
    free(temp);
    return fail("无法创建配置临时文件，请检查目录写权限");
  }
  size_t len = strlen(text), off = 0;
  while (off < len) {
#ifdef _WIN32
    int w = _write(fd, text + off, (unsigned)(len - off));
#else
    ssize_t w = write(fd, text + off, len - off);
#endif
    if (w <= 0) {
      ok = -1;
      break;
    }
    off += (size_t)w;
  }
#ifdef _WIN32
  if (_commit(fd))
    ok = -1;
  if (_close(fd))
    ok = -1;
  if (!ok && !MoveFileExA(temp, path,
                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    ok = -1;
#else
  if (fsync(fd))
    ok = -1;
  if (close(fd))
    ok = -1;
  if (!ok && rename(temp, path))
    ok = -1;
#endif
  if (ok)
    remove(temp);
  free(text);
  free(temp);
  return ok ? fail("配置保存失败，原配置未替换") : 0;
}
cJSON *parse_cookie(const char *cookie) {
  cJSON *f = cJSON_CreateObject();
  char *s = strdup(cookie ? cookie : ""), *p = s;
  if (!s)
    return f;
  while (p && *p) {
    char *next = strchr(p, ';');
    if (next)
      *next++ = 0;
    while (*p == ' ' || *p == '\t')
      p++;
    char *eq = strchr(p, '=');
    if (eq) {
      *eq = 0;
      char *end = p + strlen(p);
      while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
        *--end = 0;
      char *v = eq + 1;
      while (*v == ' ' || *v == '\t')
        v++;
      end = v + strlen(v);
      while (end > v && (end[-1] == ' ' || end[-1] == '\t'))
        *--end = 0;
      if (*p && *v)
        put(f, p, v);
    }
    p = next;
  }
  free(s);
  return f;
}
char *format_cookie(const cJSON *f) {
  size_t n = 1;
  cJSON *v;
  cJSON_ArrayForEach(v, f) {
    if (cJSON_IsString(v) && nonempty(v->valuestring))
      n += strlen(v->string) + strlen(v->valuestring) + 3;
  }
  if (n > 65536) {
    fail("Cookie 过大");
    return NULL;
  }
  char *s = calloc(n, 1);
  if (!s) {
    fail("内存不足");
    return NULL;
  }
  size_t pos = 0;
  cJSON_ArrayForEach(v, f) {
    if (cJSON_IsString(v) && nonempty(v->valuestring))
      pos += (size_t)snprintf(s + pos, n - pos, "%s=%s; ", v->string,
                              v->valuestring);
  }
  return s;
}
static const char *first(cJSON *f, const char *const *keys) {
  for (; *keys; keys++) {
    const char *s = str(f, *keys);
    if (*s)
      return s;
  }
  return "";
}
bool has_cookie(cJSON *a) {
  cJSON *f = parse_cookie(str(a, "cookie"));
  bool yes =
      nonempty(str(f, "cookie_token_v2")) || nonempty(str(f, "cookie_token"));
  cJSON_Delete(f);
  return yes;
}
bool has_renewal(cJSON *a) {
  return nonempty(str(a, "stoken")) || nonempty(str(a, "login_ticket"));
}
int normalize(cJSON *a, bool require_auth) {
  if (!cJSON_IsObject(a))
    return fail("账号不是 JSON 对象");
  cJSON *f = parse_cookie(str(a, "cookie"));
  const char *const st[] = {"stoken", "stoken_v2", NULL},
                    *const ids[] = {"stuid",      "account_id_v2", "ltuid_v2",
                                    "account_id", "ltuid",         "login_uid",
                                    NULL},
                    *const mids[] = {"mid", "account_mid_v2", "ltmid_v2", NULL};
  if (!*str(a, "stoken") && *first(f, st))
    put(a, "stoken", first(f, st));
  if (!*str(a, "stuid") && *first(f, ids))
    put(a, "stuid", first(f, ids));
  if (!*str(a, "mid") && *first(f, mids))
    put(a, "mid", first(f, mids));
  if (!*str(a, "login_ticket") && *str(f, "login_ticket"))
    put(a, "login_ticket", str(f, "login_ticket"));
  cJSON_Delete(f);
  const char *keys[] = {"name", "cookie",       "device_id", "stoken", "stuid",
                        "mid",  "login_ticket", "device_fp", NULL};
  for (int i = 0; keys[i]; i++) {
    cJSON *v = field(a, keys[i]);
    if (v && !cJSON_IsString(v))
      return fail("账号的 %s 必须是字符串", keys[i]);
    const char *s = str(a, keys[i]);
    if (strlen(s) > 32768 || strpbrk(s, "\r\n") ||
        (require_auth && strstr(s, "请填写")))
      return fail("登录凭证必须为单行，不能保留示例占位文字");
  }
  const char *secret[] = {"stoken", "stuid", "mid", "login_ticket", NULL};
  for (int i = 0; secret[i]; i++)
    if (*str(a, secret[i]) && !token_ok(str(a, secret[i])))
      return fail("独立凭证字段含空白或分号");
  if (require_auth) {
    if (!*str(a, "cookie") && !has_renewal(a))
      return fail("缺少登录凭证，请先使用 --login 手机号登录");
    if (has_renewal(a) && !digits_only(str(a, "stuid")))
      return fail("自动续期需要正确的 stuid");
    if (!strncmp(str(a, "stoken"), "v2_", 3) && !*str(a, "mid"))
      return fail("v2 stoken 需要 mid");
  }
  if (!*str(a, "device_id")) {
    char id[33];
    if (random_hex(id, 16))
      return -1;
    put(a, "device_id", id);
  }
  return 0;
}
void identity(cJSON *f, cJSON *a) {
  if (*str(f, "cookie_token_v2"))
    put(f, "cookie_token", str(f, "cookie_token_v2"));
  if (*str(f, "ltoken_v2"))
    put(f, "ltoken", str(f, "ltoken_v2"));
  const char *keys[] = {"account_id", "account_id_v2", "ltuid", "ltuid_v2",
                        NULL};
  for (int i = 0; keys[i]; i++)
    put(f, keys[i], str(a, "stuid"));
  put(f, "account_mid_v2", str(a, "mid"));
  put(f, "ltmid_v2", str(a, "mid"));
}
static cJSON *auth_headers(cJSON *a) {
  cJSON *h = cJSON_CreateObject();
  put(h, "Content-Type", "application/json");
  put(h, "Accept", "application/json");
  put(h, "x-rpc-app_id", "bll8iq97cem8");
  put(h, "x-rpc-app_version", "2.117.0");
  put(h, "x-rpc-client_type", "2");
  put(h, "x-rpc-device_id", str(a, "device_id"));
  put(h, "User-Agent", "okhttp/4.9.3");
  if (*str(a, "device_fp"))
    put(h, "x-rpc-device_fp", str(a, "device_fp"));
  return h;
}
static int passport_ds(cJSON *h, const char *body, bool x4) {
  char nonce[9], digest[33];
  if (random_hex(nonce, 3))
    return -1;
  char t[32];
  snprintf(t, sizeof t, "%lld", (long long)time(NULL));
  if (x4) {
    unsigned long n = strtoul(nonce, NULL, 16) % 100001 + 100000;
    snprintf(nonce, sizeof nonce, "%lu", n);
  }
  size_t n = strlen(body) + 256;
  char *s = malloc(n);
  if (!s)
    return fail("内存不足");
  snprintf(s, n, "salt=%s&t=%s&r=%s&b=%s&q=",
           x4 ? "xV8v4Qu54lUKrEYFZkJhB8cuOh9Asafs"
              : "JwYDpKvLj6MrMqqYU6jTKF17KNO2PXoS",
           t, nonce, body);
  int rc = md5_hex(s, digest);
  free(s);
  if (rc)
    return rc;
  char value[100];
  snprintf(value, sizeof value, "%s,%s,%s", t, nonce, digest);
  put(h, "DS", value);
  return 0;
}
static int exchange(cJSON *a, int type, char **result) {
  cJSON *body = cJSON_CreateObject(), *src = cJSON_CreateObject();
  cJSON_AddNumberToObject(body, "dst_token_type", type);
  put(src, "token", str(a, "stoken"));
  cJSON_AddNumberToObject(src, "token_type", 1);
  cJSON_AddItemToObject(body, "src_token", src);
  put(body, "mid", str(a, "mid"));
  char *b = json_print(body);
  cJSON_Delete(body);
  cJSON *h = auth_headers(a);
  put(h, "x-rpc-game_biz", "bbs_cn");
  put(h, "x-rpc-sys_version", "12");
  put(h, "x-rpc-sdk_version", "2.44.0");
  put(h, "x-rpc-account_version", "2.44.0");
  put(h, "x-rpc-device_name", "Xiaomi MI 6");
  put(h, "x-rpc-device_model", "Mi 6");
  char lifecycle[33];
  int rc = random_hex(lifecycle, 16);
  put(h, "x-rpc-lifecycle_id", lifecycle);
  if (!rc)
    rc = passport_ds(h, b, false);
  Response r = {0};
  if (!rc)
    rc = api(
        "https://passport-api.mihoyo.com/account/ma-cn-session/app/exchange",
        "POST", h, b, &r);
  if (!rc) {
    const char *t = str(field(field(r.json, "data"), "token"), "token");
    if (!token_ok(t))
      rc = fail("换票响应缺少有效 token");
    else
      *result = strdup(t);
  }
  response_free(&r);
  cJSON_Delete(h);
  free(b);
  return rc;
}
static int web_session(cJSON *a, cJSON **result) {
  cJSON *web = auth_headers(a), *app = auth_headers(a),
        *jar = cJSON_CreateObject();
  put(web, "x-rpc-client_type", "4");
  put(web, "Origin", "https://user.mihoyo.com");
  put(web, "Referer", "https://user.mihoyo.com/");
  put(web, "User-Agent",
      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
      "Chrome/130.0.0.0 Safari/537.36");
  size_t n = strlen(str(a, "stoken")) + strlen(str(a, "stuid")) +
             strlen(str(a, "mid")) + 64;
  char *cookie = malloc(n);
  if (!cookie) {
    cJSON_Delete(web);
    cJSON_Delete(app);
    cJSON_Delete(jar);
    return fail("内存不足");
  }
  snprintf(cookie, n, "stuid=%s; stoken=%s; mid=%s;", str(a, "stuid"),
           str(a, "stoken"), str(a, "mid"));
  put(app, "Cookie", cookie);
  free(cookie);
  const char *root = "https://passport-api.mihoyo.com/account/ma-cn-passport/";
  char url[256];
  snprintf(url, sizeof url, "%sweb/createQRLogin", root);
  Response r = {0};
  int rc = api(url, "POST", web, "{}", &r);
  char *ticket = NULL, *body = NULL;
  cJSON *query = NULL;
  if (rc)
    goto done;
  ticket = strdup(str(field(r.json, "data"), "ticket"));
  if (!token_ok(ticket)) {
    rc = fail("网页登录态缺少 ticket");
    goto done;
  }
  cJSON *ck;
  cJSON_ArrayForEach(ck, r.cookies) put(jar, ck->string, ck->valuestring);
  cJSON *confirm = cJSON_CreateObject(), *types = cJSON_CreateArray();
  put(confirm, "ticket", ticket);
  /* Read only token_types from the returned URL; never follow its host. */
  const char *returned = str(field(r.json, "data"), "url"),
             *p = strstr(returned, "token_types=");
  if (p) {
    p += 12;
    while (*p && *p != '&') {
      char *end;
      long type = strtol(p, &end, 10);
      if (end == p || (type != 1 && type != 2 && type != 4)) {
        cJSON_Delete(confirm);
        cJSON_Delete(types);
        rc = fail("网页登录态请求了未知凭证类型");
        goto done;
      }
      cJSON_AddItemToArray(types, cJSON_CreateNumber(type));
      p = end;
      if (*p == ',')
        p++;
      else if (!strncmp(p, "%2C", 3) || !strncmp(p, "%2c", 3))
        p += 3;
      else
        break;
    }
  }
  if (!cJSON_GetArraySize(types))
    cJSON_AddItemToArray(types, cJSON_CreateNumber(4));
  cJSON_AddItemToObject(confirm, "token_types", types);
  body = json_print(confirm);
  cJSON_Delete(confirm);
  response_free(&r);
  const char *steps[] = {"app/scanQRLogin", "app/confirmQRLogin", NULL};
  for (int i = 0; steps[i]; i++) {
    if (passport_ds(app, body, true)) {
      rc = -1;
      goto done;
    }
    snprintf(url, sizeof url, "%s%s", root, steps[i]);
    rc = api(url, "POST", app, body, &r);
    response_free(&r);
    if (rc)
      goto done;
  }
  query = cJSON_CreateObject();
  put(query, "ticket", ticket);
  free(body);
  body = json_print(query);
  snprintf(url, sizeof url, "%sweb/queryQRLoginStatus", root);
  for (int i = 0; i < 12; i++) {
    char *j = format_cookie(jar);
    if (!j) {
      rc = -1;
      goto done;
    }
    put(web, "Cookie", j);
    free(j);
    rc = api(url, "POST", web, body, &r);
    if (rc)
      goto done;
    cJSON_ArrayForEach(ck, r.cookies) put(jar, ck->string, ck->valuestring);
    const char *status = str(field(r.json, "data"), "status");
    if (!strcmp(status, "Confirmed"))
      break;
    if (strcmp(status, "Created") && strcmp(status, "Scanned") &&
        strcmp(status, "Init")) {
      rc = fail("网页登录态已失效或状态不受支持");
      goto done;
    }
    response_free(&r);
    if (i == 11) {
      rc = fail("网页登录态确认超时");
      goto done;
    }
    wait_seconds(1);
  }
  if (!*str(jar, "cookie_token_v2")) {
    rc = fail("网页登录态未下发游戏 Cookie");
    goto done;
  }
  if (*str(jar, "account_id_v2") &&
      strcmp(str(jar, "account_id_v2"), str(a, "stuid"))) {
    rc = fail("网页登录态账号 ID 不匹配");
    goto done;
  }
  *result = cJSON_CreateObject();
  const char *allowed[] = {"cookie_token_v2",
                           "ltoken_v2",
                           "account_id_v2",
                           "account_mid_v2",
                           "ltuid_v2",
                           "ltmid_v2",
                           NULL};
  for (int i = 0; allowed[i]; i++)
    if (token_ok(str(jar, allowed[i])))
      put(*result, allowed[i], str(jar, allowed[i]));
  identity(*result, a);
  rc = 0;
done:
  response_free(&r);
  cJSON_Delete(web);
  cJSON_Delete(app);
  cJSON_Delete(jar);
  cJSON_Delete(query);
  free(ticket);
  free(body);
  return rc;
}
static bool retired(void) {
  return strstr(problem, "retcode=-464") || strstr(problem, "retcode=-5300") ||
         strstr(problem, "retcode=1002");
}
int refresh(cJSON *a) {
  if (!has_renewal(a))
    return fail("缺少可续期凭证，请先 --login 手机号登录");
  cJSON *next = cJSON_Duplicate(a, 1), *f = parse_cookie(str(a, "cookie"));
  int rc = 0;
  Response r = {0};
  cJSON *h = auth_headers(next);
  char *lt = NULL, *ct = NULL;
  if (!*str(next, "stoken")) {
    char *ticket = url_escape(str(next, "login_ticket")),
         *uid = url_escape(str(next, "stuid"));
    if (!ticket || !uid) {
      free(ticket);
      free(uid);
      rc = -1;
      goto done;
    }
    size_t n = strlen(ticket) + strlen(uid) + 160;
    char *url = malloc(n);
    if (!url) {
      free(ticket);
      free(uid);
      rc = fail("内存不足");
      goto done;
    }
    snprintf(url, n,
             "https://api-takumi.mihoyo.com/auth/api/"
             "getMultiTokenByLoginTicket?login_ticket=%s&token_types=3&uid=%s",
             ticket, uid);
    free(ticket);
    free(uid);
    rc = api(url, "GET", h, NULL, &r);
    free(url);
    if (rc)
      goto done;
    cJSON *t;
    cJSON_ArrayForEach(t, field(field(r.json, "data"), "list")) {
      if (!token_ok(str(t, "token"))) {
        rc = fail("login_ticket 返回无效 token");
        goto done;
      }
      if (!strcmp(str(t, "name"), "stoken"))
        put(next, "stoken", str(t, "token"));
      if (!strcmp(str(t, "name"), "ltoken")) {
        put(f, "ltoken", str(t, "token"));
        put(f, "ltuid", str(next, "stuid"));
      }
    }
    if (!*str(next, "stoken")) {
      rc = fail("login_ticket 未返回 stoken，请重新登录");
      goto done;
    }
    response_free(&r);
  }
  if (!strncmp(str(next, "stoken"), "v2_", 3)) {
    if (!*str(next, "mid")) {
      rc = fail("v2 stoken 需要 mid");
      goto done;
    }
    rc = exchange(next, 2, &lt);
    if (!rc)
      rc = exchange(next, 4, &ct);
    if (rc && retired()) {
      cJSON *web = NULL;
      rc = web_session(next, &web);
      if (!rc) {
        cJSON_Delete(f);
        f = web;
      }
    } else if (!rc) {
      put(f, "ltoken_v2", lt);
      put(f, "cookie_token_v2", ct);
      identity(f, next);
    }
    if (rc)
      goto done;
  } else {
    size_t n = strlen(str(next, "stuid")) + strlen(str(next, "stoken")) + 32;
    char *s = malloc(n);
    if (!s) {
      rc = fail("内存不足");
      goto done;
    }
    snprintf(s, n, "stuid=%s; stoken=%s;", str(next, "stuid"),
             str(next, "stoken"));
    put(h, "Cookie", s);
    free(s);
    rc = api(
        "https://api-takumi.mihoyo.com/auth/api/getCookieAccountInfoBySToken",
        "GET", h, NULL, &r);
    if (rc && retired() && *str(next, "mid")) {
      cJSON *web = NULL;
      rc = web_session(next, &web);
      if (!rc) {
        cJSON_Delete(f);
        f = web;
      }
    } else if (!rc) {
      cJSON *data = field(r.json, "data");
      if (!token_ok(str(data, "cookie_token"))) {
        rc = fail("换票未返回 CookieToken");
        goto done;
      }
      if (*str(data, "uid") && strcmp(str(data, "uid"), str(next, "stuid"))) {
        rc = fail("换票账号 ID 不匹配");
        goto done;
      }
      put(f, "cookie_token", str(data, "cookie_token"));
      put(f, "account_id", str(next, "stuid"));
      cJSON_DeleteItemFromObjectCaseSensitive(f, "cookie_token_v2");
      cJSON_DeleteItemFromObjectCaseSensitive(f, "ltoken_v2");
    }
    if (rc)
      goto done;
  }
  const char *remove_keys[] = {"stoken", "stoken_v2",    "stuid",
                               "mid",    "login_ticket", NULL};
  for (int i = 0; remove_keys[i]; i++)
    cJSON_DeleteItemFromObjectCaseSensitive(f, remove_keys[i]);
  char *s = format_cookie(f);
  if (!s) {
    rc = -1;
    goto done;
  }
  put(next, "cookie", s);
  free(s);
  cJSON_DeleteItemFromObjectCaseSensitive(next, "login_ticket");
  /* All remote steps succeeded. Change the live object only at this point. */
  put(a, "cookie", str(next, "cookie"));
  put(a, "stoken", str(next, "stoken"));
  put(a, "stuid", str(next, "stuid"));
  put(a, "mid", str(next, "mid"));
  cJSON_DeleteItemFromObjectCaseSensitive(a, "login_ticket");
  rc = 0;
done:
  response_free(&r);
  cJSON_Delete(next);
  cJSON_Delete(f);
  cJSON_Delete(h);
  free(lt);
  free(ct);
  return rc;
}
