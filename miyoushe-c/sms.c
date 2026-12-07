#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include <errno.h>

static int prompt(const char *label, char *out, size_t cap) {
  fputs(label, stdout);
  fflush(stdout);
  if (!fgets(out, (int)cap, stdin))
    return fail("未读取到输入，登录已取消");
  size_t n = strlen(out);
  if (n && out[n - 1] != '\n' && !feof(stdin))
    return fail("输入过长");
  while (n && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ' ||
               out[n - 1] == '\t'))
    out[--n] = 0;
  return 0;
}
static int solve_captcha(const char *raw, const char *path, char **answer) {
  cJSON *task = cJSON_Parse(raw), *data = field(task, "data"), *params = NULL;
  char *session = strdup(str(task, "session_id"));
  if (cJSON_IsString(data))
    params = cJSON_Parse(data->valuestring);
  else if (cJSON_IsObject(data))
    params = cJSON_Duplicate(data, 1);
  if (!token_ok(session) || !cJSON_IsObject(params)) {
    free(session);
    cJSON_Delete(task);
    cJSON_Delete(params);
    return fail("服务端人机验证任务格式不支持");
  }
  char *json = json_print(params),
       *encoded = b64((const unsigned char *)json, strlen(json));
  free(json);
  if (!encoded) {
    free(session);
    cJSON_Delete(task);
    cJSON_Delete(params);
    return -1;
  }
  char random[17];
  if (random_hex(random, 8)) {
    free(encoded);
    free(session);
    cJSON_Delete(task);
    cJSON_Delete(params);
    return -1;
  }
  size_t n = strlen(path) + 64;
  char *filename = malloc(n);
  if (!filename) {
    free(encoded);
    free(session);
    cJSON_Delete(task);
    cJSON_Delete(params);
    return fail("内存不足");
  }
  snprintf(filename, n, "%s.captcha-%s.html", path, random);
  FILE *f = fopen(filename, "wb");
  int rc = 0;
  if (!f) {
    rc = fail("无法写入人机验证页面");
    goto done;
  }
  int written = fprintf(
      f,
      "<!doctype html><meta "
      "charset=\"utf-8\"><title>米游社登录人机验证</"
      "title><h2>完成验证后复制下方 JSON，粘回终端</h2><div "
      "id=\"captcha\"></div><textarea id=\"result\" rows=\"8\" cols=\"80\" "
      "readonly></textarea><p>此页面不含手机号、短信码或账号凭证。</p><script "
      "src=\"https://static.geetest.com/static/tools/gt.js\"></script><script "
      "src=\"https://static.geetest.com/v4/gt4.js\"></script><script>const "
      "p=JSON.parse(atob('%s'));function "
      "ready(c){c.appendTo('#captcha');c.onSuccess(function(){document."
      "getElementById('result').value=JSON.stringify(c.getValidate());});}if(p."
      "captcha_id||p.captchaId||p.risk_type){initGeetest4({captchaId:p.captcha_"
      "id||p.captchaId||p.gt,product:'float',riskType:p.risk_type},ready);}"
      "else{initGeetest({gt:p.gt,challenge:p.challenge,new_captcha:true,"
      "offline:false,product:'embed',https:true},ready);}</script>",
      encoded);
  int closed = fclose(f);
  if (written < 0 || closed) {
    rc = fail("人机验证页面保存失败");
    goto done;
  }
  printf("需要人机验证。请把 %s "
         "下载到电脑，用浏览器打开并完成验证，再复制页面结果回到本终端。\n",
         filename);
  char result[8192];
  if (prompt("验证结果 JSON：", result, sizeof result)) {
    rc = -1;
    goto done;
  }
  cJSON *v = cJSON_Parse(result);
  bool gt3 = token_ok(str(v, "geetest_validate")) &&
             token_ok(str(v, "geetest_challenge")) &&
             token_ok(str(v, "geetest_seccode"));
  bool gt4 = token_ok(str(v, "lot_number")) &&
             token_ok(str(v, "captcha_output")) &&
             token_ok(str(v, "pass_token")) && token_ok(str(v, "gen_time"));
  if (!gt3 && !gt4) {
    cJSON_Delete(v);
    rc = fail("人机验证结果字段不完整");
    goto done;
  }
  char *s = json_print(v), *b = b64((const unsigned char *)s, strlen(s));
  free(s);
  cJSON_Delete(v);
  if (!b) {
    rc = -1;
    goto done;
  }
  *answer = malloc(strlen(session) + strlen(b) + 2);
  if (!*answer) {
    free(b);
    rc = fail("内存不足");
    goto done;
  }
  sprintf(*answer, "%s;%s", session, b);
  free(b);
done:
  remove(filename);
  free(filename);
  free(encoded);
  free(session);
  cJSON_Delete(task);
  cJSON_Delete(params);
  return rc;
}
static cJSON *sms_headers(cJSON *a) {
  cJSON *h = cJSON_CreateObject();
  const char *keys[][2] = {
      {"Content-Type", "application/json"},
      {"Accept", "application/json"},
      {"User-Agent", "Mozilla/5.0 (Linux; Android 12) miHoYoBBS/2.117.0"},
      {"Referer", "https://app.mihoyo.com"},
      {"x-rpc-app_version", "2.117.0"},
      {"x-rpc-app_id", "bll8iq97cem8"},
      {"x-rpc-verify_key", "bll8iq97cem8"},
      {"x-rpc-client_type", "2"},
      {"x-rpc-device_name", "Xiaomi MI 6"},
      {"x-rpc-device_model", "Mi 6"},
      {"x-rpc-sys_version", "12"},
      {"x-rpc-channel", "miyousheluodi"}};
  for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
    put(h, keys[i][0], keys[i][1]);
  put(h, "x-rpc-device_id", str(a, "device_id"));
  if (*str(a, "device_fp"))
    put(h, "x-rpc-device_fp", str(a, "device_fp"));
  return h;
}
static int sms_request(cJSON *a, const char *url, const char *phone,
                       const char *code, const char *path, Response *r) {
  char *mobile = rsa_encrypt(phone), *area = rsa_encrypt("+86");
  if (!mobile || !area) {
    free(mobile);
    free(area);
    return -1;
  }
  cJSON *body = cJSON_CreateObject();
  put(body, "mobile", mobile);
  put(body, "area_code", area);
  free(mobile);
  free(area);
  if (code) {
    put(body, "captcha", code);
    put(body, "action_type", "login_by_mobile_captcha");
  }
  char *b = json_print(body);
  cJSON_Delete(body);
  cJSON *h = sms_headers(a);
  int rc = api(url, "POST", h, b, r);
  if (rc && number(r->json, "retcode", 0) == -3101) {
    if (nonempty(r->aigis)) {
      char *answer = NULL;
      if (solve_captcha(r->aigis, path, &answer)) {
        rc = -1;
        goto done;
      }
      put(h, "x-rpc-aigis", answer);
      free(answer);
      response_free(r);
      rc = api(url, "POST", h, b, r);
    } else
      rc = fail("服务端要求人机验证，但未返回可用任务，未跳过验证");
  }
done:
  cJSON_Delete(h);
  free(b);
  return rc;
}
static void collect_token(cJSON *fields, cJSON *next, cJSON *token) {
  const char *value = str(token, "token");
  if (!token_ok(value))
    return;
  switch (number(token, "token_type", 0)) {
  case 1:
    put(next, "stoken", value);
    break;
  case 2:
    put(fields, "ltoken_v2", value);
    break;
  case 4:
    put(fields, "cookie_token_v2", value);
    break;
  }
}
int apply_login(cJSON *dest, Response *r) {
  cJSON *data = field(r->json, "data"), *user = field(data, "user_info");
  char aid[64];
  const char *id = str(user, "aid");
  if (*id)
    snprintf(aid, sizeof aid, "%s", id);
  else if (cJSON_IsNumber(field(user, "aid")))
    snprintf(aid, sizeof aid, "%.0f", field(user, "aid")->valuedouble);
  else
    aid[0] = 0;
  if (!digits_only(aid) || !token_ok(str(user, "mid")))
    return fail("登录响应缺少有效账号标识，原配置未修改");
  cJSON *next = cJSON_Duplicate(dest, 1), *f = cJSON_CreateObject();
  put(next, "stuid", aid);
  put(next, "mid", str(user, "mid"));
  put(next, "stoken", "");
  cJSON_DeleteItemFromObjectCaseSensitive(next, "login_ticket");
  cJSON *t;
  cJSON_ArrayForEach(t, field(data, "tokens")) collect_token(f, next, t);
  collect_token(f, next, field(data, "token"));
  const char *cookies[] = {"cookie_token_v2", "cookie_token", "ltoken_v2",
                           "ltoken", NULL};
  for (int i = 0; cookies[i]; i++)
    if (token_ok(str(r->cookies, cookies[i])))
      put(f, cookies[i], str(r->cookies, cookies[i]));
  if (!*str(next, "stoken") && !*str(f, "cookie_token_v2") &&
      !*str(f, "cookie_token")) {
    cJSON_Delete(f);
    cJSON_Delete(next);
    return fail("登录未下发可用凭证，原配置未修改");
  }
  identity(f, next);
  char *s = format_cookie(f);
  cJSON_Delete(f);
  if (!s) {
    cJSON_Delete(next);
    return -1;
  }
  put(next, "cookie", s);
  free(s);
  const char *keys[] = {"stuid", "mid", "stoken", "cookie", NULL};
  for (int i = 0; keys[i]; i++)
    put(dest, keys[i], str(next, keys[i]));
  cJSON_DeleteItemFromObjectCaseSensitive(dest, "login_ticket");
  cJSON_Delete(next);
  return 0;
}
int sms_login(cJSON *a, const char *path) {
  char phone[64], code[32], id[33];
  if (prompt("米游社手机号（中国大陆 +86）：", phone, sizeof phone))
    return -1;
  if (!strncmp(phone, "+86", 3))
    memmove(phone, phone + 3, strlen(phone + 3) + 1);
  if (strlen(phone) != 11 || phone[0] != '1' || !digits_only(phone))
    return fail("手机号格式无效，未发送短信");
  if (random_hex(id, 16))
    return -1;
  put(a, "device_id", id);
  puts("正在发送登录短信……");
  Response r = {0};
  int rc = sms_request(a,
                       "https://passport-api.mihoyo.com/account/ma-cn-verifier/"
                       "verifier/createLoginCaptcha",
                       phone, NULL, path, &r);
  response_free(&r);
  if (rc)
    return rc;
  if (prompt("短信已发送，请输入六位验证码：", code, sizeof code))
    return -1;
  if (strlen(code) != 6 || !digits_only(code))
    return fail("验证码应为六位数字");
  rc = sms_request(a,
                   "https://passport-api.mihoyo.com/account/ma-cn-passport/app/"
                   "loginByMobileCaptcha",
                   phone, code, path, &r);
  memset(phone, 0, sizeof phone);
  memset(code, 0, sizeof code);
  if (!rc)
    rc = apply_login(a, &r);
  response_free(&r);
  return rc;
}
