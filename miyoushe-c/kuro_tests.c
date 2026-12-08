/* Tests for the Kuro module; GPL-3.0-or-later. */
#define _POSIX_C_SOURCE 200809L
#include "app.h"
#define ASSERT(c, m)                                                           \
  do {                                                                         \
    if (!(c))                                                                  \
      return fail("库街区测试：%s", m);                                        \
  } while (0)
static int scenario, calls, sign_posts;
static const char *expected_game = "3";
static int respond(Response *r, const char *body) {
  memset(r, 0, sizeof *r);
  r->status = 200;
  r->body = strdup(body);
  r->cookies = cJSON_CreateObject();
  return 0;
}
static int mock(const char *url, const char *method, cJSON *headers,
                const char *body, Response *r) {
  calls++;
  ASSERT(!strcmp(method, "POST"), "请求方法不是 POST");
  ASSERT(!strcmp(str(headers, "token"), "test-token"), "未传递账号 Token");
  ASSERT(
      strstr(str(headers, "Content-Type"), "application/x-www-form-urlencoded"),
      "Content-Type 错误");
  if (strstr(url, "getSmsCode")) {
    ASSERT(strstr(body, "geeTestData=%7B%22"), "极验 JSON 未进行表单编码");
    return respond(r, "{\"code\":200,\"data\":null}");
  }
  if (strstr(url, "mineV2")) {
    if (scenario == 3)
      return respond(r, "{\"code\":220,\"msg\":\"sensitive-token-phone\"}");
    if (scenario == 6)
      return respond(r,
                     "{\"code\":200,\"data\":{\"mine\":{\"userId\":\"999\"}}}");
    return respond(r, "{\"code\":200,\"data\":{\"mine\":{\"userId\":123}}}");
  }
  if (strstr(url, "findRoleList")) {
    char game_field[32];
    snprintf(game_field, sizeof game_field, "gameId=%s", expected_game);
    ASSERT(strstr(body, game_field), "游戏 ID 错误");
    if (scenario == 4)
      return respond(r, "{\"code\":200,\"data\":{}}");
    if (scenario == 7)
      return respond(r, "{\"code\":200,\"data\":[]}");
    return respond(
        r, "{\"code\":200,\"data\":[{\"roleId\":\"10001\",\"serverId\":\"role-"
           "server\"},{\"roleId\":10002,\"serverId\":\"role-server\"}]}");
  }
  if (strstr(url, "signIn/v2")) {
    sign_posts++;
    ASSERT(strstr(body, "serverId=custom-server"), "未使用指定服务器");
    ASSERT(strstr(body, "reqMonth="), "缺少月份");
    ASSERT(strstr(body, "userId=123"), "缺少社区账号 ID");
    ASSERT(strstr(body, "roleId=1000"), "未使用角色 ID");
    if (scenario == 2)
      return respond(r, "{\"code\":1511,\"data\":null}");
    if (scenario == 5)
      return respond(r, "{\"code\":1513,\"msg\":\"sensitive-token-phone\"}");
    return respond(r, "{\"code\":200,\"data\":{}}");
  }
  return fail("不应调用社区任务或补签接口");
}
int kuro_self_test(void) {
  cJSON *a = cJSON_Parse(
      "{\"name\":\"fixture\",\"token\":\"test-token\",\"user_id\":\"123\","
      "\"games\":[\"wuwa\"],\"server_ids\":{\"wuwa\":\"custom-server\"}}");
  ASSERT(!kuro_validate(a, true), "正常配置被拒绝");
  ASSERT(strlen(str(a, "devcode")) == 40 && strlen(str(a, "distinct_id")) == 32,
         "设备标识生成失败");
  mock_https = mock;
  for (scenario = 0; scenario <= 7; scenario++) {
    calls = sign_posts = 0;
    int rc = kuro_sign_account(a, scenario == 1);
    bool bad = scenario == 3 || scenario == 4 || scenario == 5 || scenario == 6;
    ASSERT((rc != 0) == bad, "成功/过期/异常状态处理错误");
    if (scenario == 1 || scenario == 3 || scenario == 4 || scenario == 6 ||
        scenario == 7)
      ASSERT(sign_posts == 0, "仅查询或错误响应后仍提交了签到");
    else
      ASSERT(sign_posts == 2, "未遍历全部绑定角色");
    ASSERT(!strcmp(str(a, "token"), "test-token"), "失败时清空了旧 Token");
    if (rc)
      ASSERT(!strstr(problem, "sensitive-token-phone"),
             "错误信息泄露服务端原始响应");
  }
  cJSON *pgr = cJSON_Duplicate(a, 1);
  cJSON_ReplaceItemInArray(field(pgr, "games"), 0, cJSON_CreateString("pgr"));
  put(field(pgr, "server_ids"), "pgr", "custom-server");
  expected_game = "2";
  scenario = 0;
  calls = sign_posts = 0;
  ASSERT(!kuro_sign_account(pgr, false) && sign_posts == 2,
         "战双游戏ID或多角色处理失败");
  cJSON_Delete(pgr);
  expected_game = "3";
  cJSON *form = cJSON_CreateObject();
  put(form, "mobile", "13800000000");
  put(form, "geeTestData", "{\"pass_token\":\"human-result\"}");
  Response r = {0};
  ASSERT(!kuro_call(a, "/user/getSmsCode", form, &r), "短信表单处理失败");
  response_free(&r);
  cJSON_Delete(form);
  mock_https = NULL;
  cJSON *data = cJSON_Parse("{\"token\":\"new-token\",\"userId\":456}");
  ASSERT(!kuro_apply_login(a, data) && !strcmp(str(a, "user_id"), "456") &&
             !strcmp(str(a, "token"), "new-token"),
         "数字 userId 登录响应处理失败");
  cJSON_Delete(data);
  data = cJSON_Parse("{\"userId\":456}");
  ASSERT(kuro_apply_login(a, data) != 0 &&
             !strcmp(str(a, "token"), "new-token"),
         "登录失败覆盖了旧凭证");
  cJSON_Delete(data);
  put(a, "token", "bad\nheader");
  ASSERT(kuro_validate(a, true) != 0, "允许凭证换行");
  put(a, "token", "valid");
  cJSON *gs = field(a, "games");
  cJSON_AddItemToArray(gs, cJSON_CreateString("wuwa"));
  ASSERT(kuro_validate(a, true) != 0, "允许重复游戏");
  cJSON_Delete(a);
  problem[0] = 0;
  return 0;
}
