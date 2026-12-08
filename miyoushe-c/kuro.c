/* KuroBBS login/game-sign module. GPL-3.0-or-later; see LICENSE-KURO. */
#define _POSIX_C_SOURCE 200809L
#include "app.h"

typedef struct {
  const char *id, *name, *game_id, *fallback_server;
} KuroGame;
static const KuroGame kuro_games[] = {
    {"wuwa", "鸣潮", "3", "76402e5b20be2c39f095a152090afddc"},
    {"pgr", "战双帕弥什", "2", "1000"}};
static const KuroGame *kuro_game(const char *id) {
  for (int i = 0; i < 2; i++)
    if (!strcmp(kuro_games[i].id, id))
      return &kuro_games[i];
  return NULL;
}

/* Form-encode all values, including the JSON string returned by Geetest. */
static char *form_encode(cJSON *form) {
  size_t total = 1;
  cJSON *v;
  cJSON_ArrayForEach(v, form) {
    if (!cJSON_IsString(v) || !v->string) {
      fail("表单字段必须为字符串");
      return NULL;
    }
    total += 3 * (strlen(v->string) + strlen(v->valuestring)) + 2;
  }
  if (total > LIMIT) {
    fail("表单过大");
    return NULL;
  }
  char *body = calloc(total, 1);
  if (!body) {
    fail("内存不足");
    return NULL;
  }
  size_t pos = 0;
  cJSON_ArrayForEach(v, form) {
    char *k = url_escape(v->string), *s = url_escape(v->valuestring);
    if (!k || !s) {
      free(k);
      free(s);
      free(body);
      return NULL;
    }
    pos += (size_t)snprintf(body + pos, total - pos, "%s%s=%s", pos ? "&" : "",
                            k, s);
    free(k);
    free(s);
  }
  return body;
}
static cJSON *kuro_headers(cJSON *a) {
  cJSON *h = cJSON_CreateObject();
  const char *kv[][2] = {
      {"Accept", "application/json, text/plain, */*"},
      {"Content-Type", "application/x-www-form-urlencoded; charset=utf-8"},
      {"osversion", "Android"},
      {"countrycode", "CN"},
      {"model", "MIX 2"},
      {"source", "android"},
      {"lang", "zh-Hans"},
      {"version", "2.2.0"},
      {"versioncode", "2200"},
      {"channelid", "4"},
      {"User-Agent", "okhttp/3.11.0"},
      {"Origin", "https://web-static.kurobbs.com"}};
  for (size_t i = 0; i < sizeof kv / sizeof kv[0]; i++)
    put(h, kv[i][0], kv[i][1]);
  put(h, "devcode", str(a, "devcode"));
  put(h, "distinct_id", str(a, "distinct_id"));
  if (*str(a, "token"))
    put(h, "token", str(a, "token"));
  return h;
}
int kuro_call(cJSON *a, const char *path, cJSON *form, Response *r) {
  memset(r, 0, sizeof *r);
  if (!path || path[0] != '/' || strlen(path) > 180 || strpbrk(path, "\r\n?#"))
    return fail("库街区接口路径无效");
  char url[256];
  snprintf(url, sizeof url, "https://api.kurobbs.com%s", path);
  char *body = form_encode(form);
  if (!body)
    return -1;
  cJSON *h = kuro_headers(a);
  if (!strncmp(path, "/encourage/signIn/", 18)) {
    put(h, "source", "ios");
    put(h, "User-Agent",
        "Mozilla/5.0 (iPhone; CPU iPhone OS 17_3 like Mac OS X) "
        "AppleWebKit/605.1.15 (KHTML, like Gecko) KuroGameBox/2.2.0");
    put(h, "Referer", "https://web-static.kurobbs.com/");
  }
  int rc = https(url, "POST", h, body, r);
  free(body);
  cJSON_Delete(h);
  if (rc)
    return rc;
  if (r->status != 200)
    return fail("库街区 HTTP %d；未自动重试", r->status);
  r->json = cJSON_ParseWithOpts(r->body, NULL, 1);
  if (!cJSON_IsObject(r->json) || !cJSON_IsNumber(field(r->json, "code")))
    return fail("库街区响应缺少有效 code");
  int code = number(r->json, "code", -1);
  if (code == 200)
    return 0;
  if (code == 220)
    return fail("库街区 Token 已失效，请使用 --platform kuro --login 重新登录");
  if (code == 1513)
    return fail("库街区用户信息异常，请检查游戏角色与服务器绑定");
  return fail("库街区接口 code=%d", code);
}
/* Do not change existing credentials on failed login or malformed responses. */
int kuro_apply_login(cJSON *a, const cJSON *data) {
  const char *token = str(data, "token"), *uid = str(data, "userId");
  char numeric[64];
  if (!*uid &&
      cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(data, "userId"))) {
    snprintf(numeric, sizeof numeric, "%.0f",
             cJSON_GetObjectItemCaseSensitive(data, "userId")->valuedouble);
    uid = numeric;
  }
  if (!token_ok(token) || !digits_only(uid))
    return fail("库街区登录响应缺少有效 token 或 userId，原配置未覆盖");
  put(a, "token", token);
  put(a, "user_id", uid);
  return 0;
}
int kuro_validate(cJSON *a, bool require_auth) {
  if (!cJSON_IsObject(a))
    return fail("库街区账号必须是 JSON 对象");
  const char *keys[] = {"name",    "token",       "user_id",
                        "devcode", "distinct_id", NULL};
  for (int i = 0; keys[i]; i++) {
    cJSON *v = field(a, keys[i]);
    if (v && !cJSON_IsString(v))
      return fail("库街区账号的 %s 必须是字符串", keys[i]);
    const char *s = str(a, keys[i]);
    if (strlen(s) > 16384 || strpbrk(s, "\r\n") ||
        (require_auth && strstr(s, "请填写")))
      return fail("库街区凭证不能换行或包含示例占位文字");
  }
  if (require_auth && !token_ok(str(a, "token")))
    return fail("缺少库街区 Token，请先 --platform kuro --login");
  if (*str(a, "user_id") && !digits_only(str(a, "user_id")))
    return fail("user_id 必须是库街区账号 ID，不是游戏角色 ID");
  const char *devices[] = {"devcode", "distinct_id", NULL};
  for (int i = 0; devices[i]; i++) {
    if (!*str(a, devices[i])) {
      char id[41];
      if (random_hex(id, i == 0 ? 20 : 16))
        return -1;
      put(a, devices[i], id);
    } else if (!token_ok(str(a, devices[i])))
      return fail("库街区设备标识含无效字符");
  }
  cJSON *gs = field(a, "games");
  if (!cJSON_IsArray(gs) || !cJSON_GetArraySize(gs))
    return fail("库街区 games 至少选择 wuwa 或 pgr");
  unsigned seen = 0;
  cJSON *g;
  cJSON_ArrayForEach(g, gs) {
    if (!cJSON_IsString(g) || !kuro_game(g->valuestring))
      return fail("库街区游戏仅支持 wuwa（鸣潮）和 pgr（战双）");
    unsigned bit = !strcmp(g->valuestring, "wuwa") ? 1 : 2;
    if (seen & bit)
      return fail("库街区 games 中存在重复游戏");
    seen |= bit;
  }
  cJSON *servers = field(a, "server_ids");
  if (servers) {
    if (!cJSON_IsObject(servers))
      return fail("server_ids 必须是对象");
    cJSON *s;
    cJSON_ArrayForEach(s, servers) {
      if (!kuro_game(s->string) || !cJSON_IsString(s) ||
          !token_ok(s->valuestring))
        return fail("server_ids 配置无效");
    }
  }
  return 0;
}
static int input_line(const char *label, char *out, size_t cap) {
  fputs(label, stdout);
  fflush(stdout);
  if (!fgets(out, (int)cap, stdin))
    return fail("未读取到输入，登录取消");
  size_t n = strlen(out);
  if (n && out[n - 1] != '\n' && !feof(stdin))
    return fail("输入过长");
  while (n && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ' ||
               out[n - 1] == '\t'))
    out[--n] = 0;
  return 0;
}
static int get_geetest(char **result) {
  char id[17];
  if (random_hex(id, 8))
    return -1;
  size_t n = strlen(config_path) + 64;
  char *path = malloc(n);
  if (!path)
    return fail("内存不足");
  snprintf(path, n, "%s.captcha-%s.html", config_path, id);
  FILE *f = fopen(path, "wb");
  if (!f) {
    free(path);
    return fail("无法创建库街区验证页面");
  }
  int written = fprintf(
      f, "<!doctype html><meta "
         "charset=\"utf-8\"><title>库街区短信登录验证</"
         "title><h2>点击验证；完成后复制下方 JSON 回到路由器终端</h2><div "
         "id=\"captcha\"></div><textarea id=\"result\" rows=\"8\" cols=\"80\" "
         "readonly></textarea><p>此页面不含手机号、短信码或账号 "
         "Token。</p><script "
         "src=\"https://static.geetest.com/v4/gt4.js\"></"
         "script><script>initGeetest4({captchaId:'"
         "3f7e2d848ce0cb7e7d019d621e556ce2',product:'float',language:'zho'},"
         "function(c){c.appendTo('#captcha');c.onSuccess(function(){document."
         "getElementById('result').value=JSON.stringify(c.getValidate());});});"
         "</script>");
  int close_rc = fclose(f), rc = 0;
  if (written < 0 || close_rc) {
    remove(path);
    free(path);
    return fail("验证页面保存失败");
  }
  printf("请下载 %s 到电脑，浏览器打开并手动完成图形验证。\n", path);
  char input[8192];
  if (input_line("验证结果 JSON：", input, sizeof input)) {
    rc = -1;
    goto done;
  }
  cJSON *v = cJSON_ParseWithOpts(input, NULL, 1);
  const char *required[] = {"lot_number", "captcha_output", "pass_token",
                            "gen_time", NULL};
  for (int i = 0; required[i]; i++)
    if (!token_ok(str(v, required[i]))) {
      cJSON_Delete(v);
      rc = fail("图形验证结果缺少必需字段");
      goto done;
    }
  if (*str(v, "captcha_id") &&
      strcmp(str(v, "captcha_id"), "3f7e2d848ce0cb7e7d019d621e556ce2")) {
    cJSON_Delete(v);
    rc = fail("图形验证结果不属于库街区登录");
    goto done;
  }
  *result = json_print(v);
  cJSON_Delete(v);
done:
  remove(path);
  free(path);
  return rc;
}
static int kuro_login(cJSON *a) {
  char phone[64], code[32];
  if (input_line("库街区手机号（中国大陆 +86）：", phone, sizeof phone))
    return -1;
  if (!strncmp(phone, "+86", 3))
    memmove(phone, phone + 3, strlen(phone + 3) + 1);
  if (strlen(phone) != 11 || phone[0] != '1' || !digits_only(phone))
    return fail("手机号无效，未发送短信");
  if (input_line("已有官方网页短信验证码可直接输入；回车则由本程序发送：", code,
                 sizeof code))
    return -1;
  Response r = {0};
  int rc = 0;
  cJSON *form = NULL;
  if (!*code) {
    char *gee = NULL;
    if (get_geetest(&gee))
      return -1;
    form = cJSON_CreateObject();
    put(form, "mobile", phone);
    put(form, "geeTestData", gee);
    free(gee);
    rc = kuro_call(a, "/user/getSmsCode", form, &r);
    cJSON_Delete(form);
    form = NULL;
    response_free(&r);
    if (rc)
      return rc;
    if (input_line("短信已发送，请输入六位验证码：", code, sizeof code))
      return -1;
  }
  if (strlen(code) != 6 || !digits_only(code))
    return fail("短信验证码必须为六位数字");
  form = cJSON_CreateObject();
  put(form, "code", code);
  put(form, "mobile", phone);
  put(form, "devCode", str(a, "devcode"));
  put(form, "gameList", "");
  /* Never send a previous account's token during a new phone login. */
  cJSON *unauth = cJSON_Duplicate(a, 1);
  cJSON_DeleteItemFromObjectCaseSensitive(unauth, "token");
  rc = kuro_call(unauth, "/user/sdkLogin", form, &r);
  cJSON_Delete(unauth);
  cJSON_Delete(form);
  memset(phone, 0, sizeof phone);
  memset(code, 0, sizeof code);
  if (!rc)
    rc = kuro_apply_login(a, field(r.json, "data"));
  response_free(&r);
  return rc;
}
static const char *scalar(cJSON *o, const char *key, char *buffer, size_t len) {
  const char *v = str(o, key);
  if (*v)
    return v;
  cJSON *n = field(o, key);
  if (cJSON_IsNumber(n)) {
    snprintf(buffer, len, "%.0f", n->valuedouble);
    return buffer;
  }
  return "";
}
static int account_info(cJSON *a) {
  Response r = {0};
  cJSON *form = cJSON_CreateObject();
  int rc = kuro_call(a, "/user/mineV2", form, &r);
  cJSON_Delete(form);
  if (!rc) {
    char b[64];
    const char *uid =
        scalar(field(field(r.json, "data"), "mine"), "userId", b, sizeof b);
    if (!digits_only(uid))
      rc = fail("库街区用户信息缺少 userId");
    else if (*str(a, "user_id") && strcmp(str(a, "user_id"), uid))
      rc = fail("库街区 Token 对应账号与配置 user_id 不一致，停止操作");
    else if (!*str(a, "user_id")) {
      put(a, "user_id", uid);
      rc = save_config(config_path, config);
    }
  }
  response_free(&r);
  return rc;
}
int kuro_sign_account(cJSON *a, bool status_only) {
  if (account_info(a))
    return -1;
  int failed = 0;
  cJSON *id;
  cJSON_ArrayForEach(id, field(a, "games")) {
    const KuroGame *g = kuro_game(id->valuestring);
    cJSON *form = cJSON_CreateObject();
    put(form, "gameId", g->game_id);
    Response r = {0};
    int rc = kuro_call(a, "/user/role/findRoleList", form, &r);
    cJSON_Delete(form);
    if (rc) {
      response_free(&r);
      return -1;
    }
    cJSON *roles = field(r.json, "data");
    if (!cJSON_IsArray(roles)) {
      response_free(&r);
      return fail("库街区角色列表格式异常");
    }
    if (!cJSON_GetArraySize(roles))
      printf("[%s][%s] 未绑定角色，跳过\n", str(a, "name"), g->name);
    cJSON *role;
    cJSON_ArrayForEach(role, roles) {
      char role_buf[64], server_buf[64];
      const char *uid = scalar(role, "roleId", role_buf, sizeof role_buf),
                 *server =
                     scalar(role, "serverId", server_buf, sizeof server_buf);
      const char *override = str(field(a, "server_ids"), g->id);
      if (*override)
        server = override;
      else if (!*server)
        server = g->fallback_server;
      if (!token_ok(uid) || !token_ok(server)) {
        printf("[%s][%s] 角色信息不完整\n", str(a, "name"), g->name);
        failed++;
        continue;
      }
      printf("[%s][%s][%s/%s] ", str(a, "name"), g->name, server, uid);
      fflush(stdout);
      if (status_only) {
        puts("登录有效、角色已绑定（仅查询，未提交签到；不判定今日签到状态）");
        continue;
      }
      /* Kuro's protocol requires the calendar month in China, independent of
       * host TZ. */
      time_t now = time(NULL) + 8 * 3600;
      struct tm *date = gmtime(&now);
      if (!date) {
        failed++;
        puts("无法获取日期");
        continue;
      }
      char month[3];
      snprintf(month, sizeof month, "%02d", date->tm_mon + 1);
      form = cJSON_CreateObject();
      put(form, "gameId", g->game_id);
      put(form, "serverId", server);
      put(form, "roleId", uid);
      put(form, "userId", str(a, "user_id"));
      put(form, "reqMonth", month);
      Response signed_reply = {0};
      wait_seconds(2);
      rc = kuro_call(a, "/encourage/signIn/v2", form, &signed_reply);
      cJSON_Delete(form);
      int code = number(signed_reply.json, "code", -1);
      if (!rc)
        puts("游戏签到接口返回成功");
      else if (code == 1511)
        puts("今日已签到");
      else {
        printf("失败：%s\n", problem);
        failed++;
      }
      response_free(&signed_reply);
      if (code == 220) {
        response_free(&r);
        return fail("库街区 Token 已失效，请重新登录");
      }
    }
    response_free(&r);
    wait_seconds(2);
  }
  return failed ? fail("库街区 %d 项失败", failed) : 0;
}
int kuro_run(bool login, bool status_only, bool check, int index) {
  config = load_config(config_path, login);
  if (!config) {
    fprintf(stderr, "%s\n", problem);
    return 2;
  }
  cJSON *accounts = field(config, "accounts");
  int count = cJSON_GetArraySize(accounts);
  if (login) {
    if (index < 1 || index > count + 1) {
      fprintf(stderr, "账号序号超出范围\n");
      return 2;
    }
    if (index == count + 1) {
      cJSON *a = cJSON_CreateObject(), *gs = cJSON_CreateArray();
      put(a, "name", "库街区账号");
      cJSON_AddItemToArray(gs, cJSON_CreateString("wuwa"));
      cJSON_AddItemToArray(gs, cJSON_CreateString("pgr"));
      cJSON_AddItemToObject(a, "games", gs);
      cJSON_AddItemToArray(accounts, a);
      count++;
    }
    for (int i = 0; i < count; i++)
      if (kuro_validate(cJSON_GetArrayItem(accounts, i), i != index - 1)) {
        fprintf(stderr, "账号%d：%s\n", i + 1, problem);
        return 2;
      }
    cJSON *a = cJSON_GetArrayItem(
        accounts,
        index - 1); /* Clear only a copy until authentication succeeds. */
    cJSON *next = cJSON_Duplicate(a, 1);
    cJSON_DeleteItemFromObjectCaseSensitive(next, "token");
    cJSON_DeleteItemFromObjectCaseSensitive(next, "user_id");
    int rc = kuro_login(next);
    if (rc) {
      cJSON_Delete(next);
      fprintf(stderr, "库街区登录失败：%s；原配置未覆盖\n", problem);
      return 1;
    }
    cJSON_ReplaceItemInArray(accounts, index - 1, next);
    if (save_config(config_path, config)) {
      fprintf(stderr, "%s\n", problem);
      return 1;
    }
    printf("库街区登录成功，账号%d凭证已保存到 %s。未执行游戏签到。\n", index,
           config_path);
    return 0;
  }
  if (!count) {
    fprintf(stderr, "库街区 accounts 不能为空，请先 --platform kuro --login\n");
    return 2;
  }
  for (int i = 0; i < count; i++)
    if (kuro_validate(cJSON_GetArrayItem(accounts, i), true)) {
      fprintf(stderr, "账号%d：%s\n", i + 1, problem);
      return 2;
    }
  if (check) {
    printf("库街区配置有效：%d 个账号（未联网验证）\n", count);
    return 0;
  }
  int failed = 0;
  for (int i = 0; i < count; i++) {
    cJSON *a = cJSON_GetArrayItem(accounts, i);
    if (!*str(a, "name"))
      put(a, "name", "库街区账号");
    if (kuro_sign_account(a, status_only)) {
      fprintf(stderr, "[%s] %s\n", str(a, "name"), problem);
      failed++;
    }
  }
  printf("库街区执行完成，%d 个账号失败\n", failed);
  return failed ? 1 : 0;
}
