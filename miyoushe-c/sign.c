#include "app.h"
const Game games[6] = {
    {"genshin", "原神", "hk4e_cn", "e202311201442471",
     "https://api-takumi.mihoyo.com/event/luna", "hk4e"},
    {"honkai_sr", "崩坏：星穹铁道", "hkrpg_cn", "e202304121516551",
     "https://api-takumi.mihoyo.com/event/luna", ""},
    {"zzz", "绝区零", "nap_cn", "e202406242138391",
     "https://act-nap-api.mihoyo.com/event/luna/zzz", "zzz"},
    {"honkai2", "崩坏学园2", "bh2_cn", "e202203291431091",
     "https://api-takumi.mihoyo.com/event/luna", ""},
    {"honkai3rd", "崩坏3", "bh3_cn", "e202306201626331",
     "https://api-takumi.mihoyo.com/event/luna", ""},
    {"tears_of_themis", "未定事件簿", "nxx_cn", "e202202251749321",
     "https://api-takumi.mihoyo.com/event/luna", ""}};
const Game *game_find(const char *id) {
  for (int i = 0; i < 6; i++)
    if (!strcmp(id, games[i].id))
      return &games[i];
  return NULL;
}
int validate_games(cJSON *a) {
  cJSON *list = field(a, "games");
  if (!cJSON_IsArray(list) || !cJSON_GetArraySize(list))
    return fail("games 至少选择一个游戏");
  unsigned seen = 0;
  cJSON *v;
  cJSON_ArrayForEach(v, list) {
    if (!cJSON_IsString(v))
      return fail("games 必须为字符串数组");
    const Game *g = game_find(v->valuestring);
    if (!g)
      return fail("未知游戏，使用 --list-games 查看");
    unsigned bit = 1U << (g - games);
    if (seen & bit)
      return fail("游戏重复");
    seen |= bit;
  }
  return 0;
}
static cJSON *headers(cJSON *a, const Game *g) {
  cJSON *h = cJSON_CreateObject();
  put(h, "Content-Type", "application/json");
  put(h, "Accept", "application/json");
  put(h, "x-rpc-app_version", "2.117.0");
  put(h, "x-rpc-client_type", "5");
  put(h, "x-rpc-channel", "miyousheluodi");
  put(h, "x-rpc-device_id", str(a, "device_id"));
  put(h, "X-Requested-With", "com.mihoyo.hyperion");
  put(h, "Origin", "https://act.mihoyo.com");
  put(h, "Referer", "https://act.mihoyo.com/");
  put(h, "User-Agent",
      "Mozilla/5.0 (Linux; Android 12) AppleWebKit/537.36 "
      "Chrome/103.0.5060.129 Mobile Safari/537.36 miHoYoBBS/2.117.0");
  if (*g->signgame)
    put(h, "x-rpc-signgame", g->signgame);
  put(h, "Cookie", str(a, "cookie"));
  char nonce[13], t[32], input[180], digest[33], ds[100];
  if (random_hex(nonce, 3)) {
    cJSON_Delete(h);
    return NULL;
  }
  snprintf(t, sizeof t, "%lld", (long long)time(NULL));
  snprintf(input, sizeof input,
           "salt=4751cb5557bfad5e249e58462c39fb0a&t=%s&r=%s", t, nonce);
  if (md5_hex(input, digest)) {
    cJSON_Delete(h);
    return NULL;
  }
  snprintf(ds, sizeof ds, "%s,%s,%s", t, nonce, digest);
  put(h, "DS", ds);
  return h;
}
static int call(cJSON *a, const Game *g, const char *method, const char *url,
                const char *body, Response *r, bool *renewed) {
  cJSON *h = headers(a, g);
  if (!h)
    return -1;
  int rc = api(url, method, h, body, r);
  cJSON_Delete(h);
  if (rc && number(r->json, "retcode", 0) == -100 && !*renewed &&
      has_renewal(a)) {
    *renewed = true;
    response_free(r);
    if (refresh(a) || save_config(config_path, config))
      return -1;
    printf("[%s] Cookie 已更新并保存\n", str(a, "name"));
    h = headers(a, g);
    if (!h)
      return -1;
    rc = api(url, method, h, body, r);
    cJSON_Delete(h);
  }
  return rc;
}
int check_role(cJSON *a, const Game *g, cJSON *role, bool status_only,
               bool *renewed) {
  const char *uid = str(role, "game_uid"), *region = str(role, "region");
  if (!token_ok(uid) || !token_ok(region))
    return fail("角色信息不完整");
  char *u = url_escape(uid), *reg = url_escape(region);
  if (!u || !reg) {
    free(u);
    free(reg);
    return -1;
  }
  size_t n = strlen(g->base) + strlen(u) + strlen(reg) + strlen(g->act) + 100;
  char *url = malloc(n);
  if (!url) {
    free(u);
    free(reg);
    return fail("内存不足");
  }
  snprintf(url, n, "%s/info?act_id=%s&region=%s&uid=%s&lang=zh-cn", g->base,
           g->act, reg, u);
  free(u);
  free(reg);
  Response r = {0};
  int rc = call(a, g, "GET", url, NULL, &r, renewed);
  if (rc)
    goto done;
  cJSON *data = field(r.json, "data");
  if (!cJSON_IsBool(field(data, "is_sign"))) {
    rc = fail("签到状态格式异常");
    goto done;
  }
  if (json_bool(data, "is_sign", false)) {
    puts("今日已签到");
    goto done;
  }
  if (json_bool(data, "first_bind", false)) {
    rc = fail("首次绑定，请先在官方页面手动签到一次");
    goto done;
  }
  if (status_only) {
    puts("今日未签到（仅查询）");
    goto done;
  }
  response_free(&r);
  cJSON *b = cJSON_CreateObject();
  put(b, "act_id", g->act);
  put(b, "region", region);
  put(b, "uid", uid);
  char *body = json_print(b);
  cJSON_Delete(b);
  size_t sn = strlen(g->base) + 8;
  char *signurl = malloc(sn);
  if (!signurl) {
    free(body);
    rc = fail("内存不足");
    goto done;
  }
  snprintf(signurl, sn, "%s/sign", g->base);
  wait_seconds(2);
  rc = call(a, g, "POST", signurl, body, &r, renewed);
  free(body);
  free(signurl);
  if (rc && number(r.json, "retcode", 0) == -5003) {
    rc = 0;
    puts("今日已签到");
    goto done;
  }
  if (rc)
    goto done;
  data = field(r.json, "data");
  if (number(data, "success", 0) != 0 || number(data, "risk_code", 0) != 0 ||
      json_bool(data, "is_risk", false) || *str(data, "gt") ||
      *str(data, "challenge")) {
    rc = fail("触发验证码或风控，请在官方页面手动签到");
    goto done;
  }
  response_free(&r);
  rc = call(a, g, "GET", url, NULL, &r, renewed);
  if (rc)
    goto done;
  data = field(r.json, "data");
  if (!cJSON_IsTrue(field(data, "is_sign"))) {
    rc = fail("签到已提交但未确认成功，请在官方页面检查");
    goto done;
  }
  puts("签到成功（已回查确认）");
done:
  response_free(&r);
  free(url);
  return rc;
}
int sign_games(cJSON *a, bool status_only) {
  int failed = 0;
  bool renewed = false;
  if (!has_cookie(a)) {
    renewed = true;
    if (refresh(a) || save_config(config_path, config))
      return -1;
  }
  cJSON *id;
  cJSON_ArrayForEach(id, field(a, "games")) {
    const Game *g = game_find(id->valuestring);
    if (!g)
      return fail("未知游戏");
    char url[256];
    snprintf(url, sizeof url,
             "https://api-takumi.mihoyo.com/binding/api/"
             "getUserGameRolesByCookie?game_biz=%s",
             g->biz);
    Response r = {0};
    int rc = call(a, g, "GET", url, NULL, &r, &renewed);
    if (rc) {
      printf("[%s][%s] 失败：%s\n", str(a, "name"), g->name, problem);
      response_free(&r);
      failed++;
      continue;
    }
    cJSON *roles = field(field(r.json, "data"), "list");
    if (!cJSON_IsArray(roles)) {
      response_free(&r);
      printf("[%s] 角色列表格式异常\n", g->name);
      failed++;
      continue;
    }
    if (!cJSON_GetArraySize(roles))
      printf("[%s][%s] 未绑定角色，跳过\n", str(a, "name"), g->name);
    cJSON *role;
    cJSON_ArrayForEach(role, roles) {
      wait_seconds(2);
      printf("[%s][%s][%s/%s] ", str(a, "name"), g->name, str(role, "region"),
             str(role, "game_uid"));
      fflush(stdout);
      if (check_role(a, g, role, status_only, &renewed)) {
        printf("失败：%s\n", problem);
        failed++;
      }
    }
    response_free(&r);
    wait_seconds(2);
  }
  return failed ? fail("%d 项失败", failed) : 0;
}
