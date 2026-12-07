#define _POSIX_C_SOURCE 200809L
#include "app.h"
extern int net_self_test(void);
extern int apply_login(cJSON *, Response *);
extern int check_role(cJSON *, const Game *, cJSON *, bool, bool *);
#define ASSERT(condition, message)                                             \
  do {                                                                         \
    if (!(condition))                                                          \
      return fail("%s", message);                                              \
  } while (0)
static int scenario, requests, posts, exchanges;
static int reply(Response *r, const char *body) {
  memset(r, 0, sizeof *r);
  r->status = 200;
  r->body = strdup(body);
  r->cookies = cJSON_CreateObject();
  return 0;
}
static int mock(const char *url, const char *method, cJSON *headers,
                const char *body, Response *r) {
  requests++;
  if (strstr(url, "/exchange")) {
    exchanges++;
    ASSERT(nonempty(str(headers, "DS")), "换票缺少 DS");
    cJSON *b = cJSON_Parse(body);
    int type = number(b, "dst_token_type", 0);
    cJSON_Delete(b);
    if (scenario == 8 && type == 4)
      return reply(r, "{\"retcode\":-3260,\"data\":{}}");
    return reply(
        r, type == 2
               ? "{\"retcode\":0,\"data\":{\"token\":{\"token\":\"lt-new\"}}}"
               : "{\"retcode\":0,\"data\":{\"token\":{\"token\":\"ct-new\"}}}");
  }
  if (!strcmp(method, "POST")) {
    posts++;
    ASSERT(body && strstr(body, "act_id"), "签到请求缺少活动 ID");
    if (scenario == 3)
      return reply(
          r, "{\"retcode\":0,\"data\":{\"success\":1,\"gt\":\"captcha\"}}");
    if (scenario == 4)
      return reply(r, "{\"retcode\":-5003,\"data\":{}}");
    if (scenario == 5)
      return reply(r, "{\"retcode\":0,\"data\":null}");
    return reply(r, "{\"retcode\":0,\"data\":{\"success\":0}}");
  }
  ASSERT(!strcmp(str(headers, "x-rpc-signgame"), "hk4e"), "原神请求头缺失");
  if (scenario == 1 || ((scenario == 0) && posts))
    return reply(r, "{\"retcode\":0,\"data\":{\"is_sign\":true}}");
  if (scenario == 6)
    return reply(r, "{\"retcode\":0,\"data\":{}}");
  return reply(r, "{\"retcode\":0,\"data\":{\"is_sign\":false}}");
}
int self_test(void) {
  char md[33];
  ASSERT(!crypto_init(), "随机源初始化失败");
  ASSERT(!md5_hex("abc", md) && !strcmp(md, "900150983cd24fb0d6963f7d28e17f72"),
         "MD5 已知向量失败");
  char *encrypted = rsa_encrypt("13800000000");
  ASSERT(encrypted && strlen(encrypted) == 172, "RSA 公钥/加密长度异常");
  free(encrypted);
  ASSERT(!net_self_test(), "HTTP 解析测试失败");
  cJSON *f = parse_cookie(" cookie_token=old; custom=a=b; login_uid=123; ");
  char *s = format_cookie(f);
  cJSON *round = parse_cookie(s);
  ASSERT(!strcmp(str(round, "custom"), "a=b"), "Cookie 转换丢失等号");
  free(s);
  cJSON_Delete(f);
  cJSON_Delete(round);
  cJSON *a = cJSON_Parse(
      "{\"name\":\"test\",\"cookie\":\"cookie_token=old;\",\"games\":["
      "\"genshin\"],\"stoken\":\"v2_seed\",\"stuid\":\"123\",\"mid\":\"mid\"}");
  ASSERT(!normalize(a, true) && !validate_games(a), "已有 Go 配置不兼容");
  cJSON *role =
      cJSON_Parse("{\"game_uid\":\"123456789\",\"region\":\"cn_gf01\"}");
  mock_https = mock;
  for (scenario = 0; scenario <= 6; scenario++) {
    requests = posts = 0;
    bool renewed = false;
    int rc = check_role(a, &games[0], role, scenario == 2, &renewed);
    bool want_fail = scenario == 3 || scenario == 5 || scenario == 6;
    ASSERT((rc != 0) == want_fail, "签到状态机异常");
    ASSERT(((scenario == 1 || scenario == 2 || scenario == 6) ? posts == 0
                                                              : posts == 1),
           "仅查询/已签到时错误提交签到");
  }
  /* A zero retcode must not become success if read-back remains unsigned. */
  scenario = 7;
  requests = posts = 0;
  bool renewed = false;
  ASSERT(check_role(a, &games[0], role, false, &renewed) != 0,
         "未确认结果被误报成功");
  scenario = 8;
  exchanges = 0;
  ASSERT(refresh(a) != 0 && !strcmp(str(a, "cookie"), "cookie_token=old;"),
         "刷新失败破坏旧凭证");
  scenario = 9;
  ASSERT(!refresh(a), "V2 换票失败");
  f = parse_cookie(str(a, "cookie"));
  ASSERT(!strcmp(str(f, "cookie_token_v2"), "ct-new") &&
             !strcmp(str(f, "ltoken"), "lt-new"),
         "V2 Cookie 别名未同步");
  cJSON_Delete(f);
  mock_https = NULL;
  Response r = {0};
  r.json =
      cJSON_Parse("{\"retcode\":0,\"data\":{\"user_info\":{\"aid\":123,\"mid\":"
                  "\"new-mid\"},\"tokens\":[{\"token_type\":1,\"token\":\"v2_"
                  "sms\"},{\"token_type\":4,\"token\":\"ct-sms\"}]}}");
  r.cookies = cJSON_CreateObject();
  ASSERT(!apply_login(a, &r) && !strcmp(str(a, "stuid"), "123") &&
             !strcmp(str(a, "stoken"), "v2_sms") && has_cookie(a),
         "短信凭证解析失败");
  response_free(&r);
  r.json = cJSON_Parse("{\"retcode\":0,\"data\":{\"user_info\":{\"aid\":123,"
                       "\"mid\":\"mid\"},\"tokens\":[]}}");
  ASSERT(apply_login(a, &r) != 0 && !strcmp(str(a, "stoken"), "v2_sms"),
         "无凭证响应覆盖旧登录");
  response_free(&r);
  char id[17], path[100];
  ASSERT(!random_hex(id, 8), "随机失败");
  snprintf(path, sizeof path, "mys-selftest-%s.json", id);
  cJSON *cfg = cJSON_CreateObject(), *accounts = cJSON_CreateArray();
  cJSON_AddItemToArray(accounts, cJSON_Duplicate(a, 1));
  cJSON_AddItemToObject(cfg, "accounts", accounts);
  ASSERT(!save_config(path, cfg), "配置保存失败");
  cJSON *loaded = load_config(path, false);
  remove(path);
  ASSERT(loaded && !strcmp(str(cJSON_GetArrayItem(field(loaded, "accounts"), 0),
                               "stoken"),
                           "v2_sms"),
         "凭证落盘回读失败");
  cJSON_Delete(loaded);
  cJSON_Delete(cfg);
  cJSON_Delete(a);
  cJSON_Delete(role);
  problem[0] = 0;
  return 0;
}
