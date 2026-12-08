#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include <errno.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#define RMDIR(p) _rmdir(p)
#else
#include <signal.h>
#include <unistd.h>
#define MKDIR(p) mkdir(p, 0700)
#define RMDIR(p) rmdir(p)
#endif
static char *lock_path;
static void cleanup(void) {
  cJSON_Delete(config);
  config = NULL;
  if (lock_path) {
    RMDIR(lock_path);
    free(lock_path);
    lock_path = NULL;
  }
  crypto_free();
}
static void help(void) {
  puts("米游社 / 库街区游戏签到 C 版\n  --platform NAME     miyoushe（默认）或 "
       "kuro（库街区）\n  --config FILE       配置路径（默认 "
       "config.json）\n  --login             手机号短信登录并保存，不签到\n  "
       "--account N         登录要保存的账号序号（默认 1）\n  --status         "
       "   查询游戏签到状态，不提交签到\n  --refresh-cookie    获取/刷新并保存 "
       "Cookie，不签到\n  --check-config      检查配置，不联网\n  --list-games "
       "       列出游戏\n  --self-test         本地离线自检\n  --help          "
       "    显示帮助");
}
int main(int argc, char **argv) {
  bool login = false, status = false, refresh_only = false, check = false,
       list = false, self = false;
  const char *platform = "miyoushe";
  bool explicit_config = false;
  int index = 1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--platform") && i + 1 < argc)
      platform = argv[++i];
    else if (!strcmp(argv[i], "--config") && i + 1 < argc) {
      config_path = argv[++i];
      explicit_config = true;
    } else if (!strcmp(argv[i], "--account") && i + 1 < argc) {
      char *end;
      long n = strtol(argv[++i], &end, 10);
      if (*end || n < 1 || n > 10000) {
        fprintf(stderr, "账号序号无效\n");
        return 2;
      }
      index = (int)n;
    } else if (!strcmp(argv[i], "--login"))
      login = true;
    else if (!strcmp(argv[i], "--status"))
      status = true;
    else if (!strcmp(argv[i], "--refresh-cookie"))
      refresh_only = true;
    else if (!strcmp(argv[i], "--check-config"))
      check = true;
    else if (!strcmp(argv[i], "--list-games"))
      list = true;
    else if (!strcmp(argv[i], "--self-test"))
      self = true;
    else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
      help();
      return 0;
    } else {
      fprintf(stderr, "未知或缺少参数，使用 --help 查看\n");
      return 2;
    }
  }
  bool kuro = !strcmp(platform, "kuro");
  if (!kuro && strcmp(platform, "miyoushe")) {
    fprintf(stderr, "平台只支持 miyoushe 或 kuro\n");
    return 2;
  }
  if (kuro && !explicit_config)
    config_path = "kuro.json";
  if (kuro && refresh_only) {
    fprintf(stderr, "库街区使用 Token，目前无可靠续期接口；失效后请使用 "
                    "--platform kuro --login 重新登录\n");
    return 2;
  }
  if ((int)login + (int)status + (int)refresh_only + (int)check + (int)list +
          (int)self >
      1) {
    fprintf(stderr, "操作模式不能同时使用\n");
    return 2;
  }
  atexit(cleanup);
  if (list) {
    if (kuro) {
      puts("wuwa               鸣潮\npgr                战双帕弥什");
      return 0;
    }
    for (int i = 0; i < 6; i++)
      printf("%-18s %s\n", games[i].id, games[i].name);
    return 0;
  }
  if (self) {
    local_tests = true;
    int rc = self_test();
    if (!rc)
      rc = kuro_self_test();
    if (rc) {
      fprintf(stderr, "自检失败：%s\n", problem);
      return 1;
    }
    puts("全部离线自检通过");
    return 0;
  }
#ifndef _WIN32
  umask(0077);
  alarm(600);
#endif
  if (!check) {
    lock_path = malloc(strlen(config_path) + 6);
    if (!lock_path)
      return 1;
    sprintf(lock_path, "%s.lock", config_path);
    if (MKDIR(lock_path)) {
      free(lock_path);
      lock_path = NULL;
      fprintf(stderr, "无法获取配置锁：已有进程运行或目录不可写。若上次异常退出"
                      "，确认无进程后删除 config.json.lock 空目录\n");
      return 2;
    }
  }
  if (kuro)
    return kuro_run(login, status, check, index);
  config = load_config(config_path, login);
  if (!config) {
    fprintf(stderr, "%s\n", problem);
    return 2;
  }
  cJSON *accounts = field(config, "accounts");
  int count = cJSON_GetArraySize(accounts);
  if (login) {
    if (index > count + 1) {
      fprintf(stderr, "账号序号只能为已有账号或紧接着的新账号\n");
      return 2;
    }
    if (index == count + 1) {
      cJSON *a = cJSON_CreateObject(), *gs = cJSON_CreateArray();
      put(a, "name", "我的账号");
      for (int i = 0; i < 3; i++)
        cJSON_AddItemToArray(gs, cJSON_CreateString(games[i].id));
      cJSON_AddItemToObject(a, "games", gs);
      cJSON_AddItemToArray(accounts, a);
      count++;
    }
    for (int i = 0; i < count; i++) {
      cJSON *a = cJSON_GetArrayItem(accounts, i);
      if (normalize(a, i != index - 1) || validate_games(a)) {
        fprintf(stderr, "账号%d：%s\n", i + 1, problem);
        return 2;
      }
    }
    cJSON *a = cJSON_GetArrayItem(accounts, index - 1);
    bool old_cookie = has_cookie(a);
    if (sms_login(a, config_path)) {
      fprintf(stderr, "登录失败：%s；原配置未覆盖\n", problem);
      return 1;
    }
    if (!has_cookie(a) && refresh(a)) {
      char reason[512];
      snprintf(reason, sizeof reason, "%s", problem);
      if (old_cookie) {
        fprintf(stderr,
                "手机号认证成功但未取得游戏 Cookie，保留原账号配置：%s\n",
                reason);
        return 1;
      }
      if (save_config(config_path, config)) {
        fprintf(stderr, "凭证保存失败：%s\n", problem);
        return 1;
      }
      fprintf(stderr, "手机号认证成功，凭证已保存，但暂未取得游戏 Cookie：%s\n",
              reason);
      return 1;
    }
    if (save_config(config_path, config)) {
      fprintf(stderr, "保存失败：%s\n", problem);
      return 1;
    }
    printf(
        "手机号登录成功，账号%d的 Cookie 和可用续期凭证已保存。未执行签到。\n",
        index);
    return 0;
  }
  if (!count) {
    fprintf(stderr, "accounts 不能为空，请先 --login\n");
    return 2;
  }
  for (int i = 0; i < count; i++) {
    cJSON *a = cJSON_GetArrayItem(accounts, i);
    if (normalize(a, true) || validate_games(a)) {
      fprintf(stderr, "账号%d：%s\n", i + 1, problem);
      return 2;
    }
  }
  if (check) {
    printf("配置有效：%d 个账号（未验证凭证有效性）\n", count);
    return 0;
  }
  int failed = 0;
  for (int i = 0; i < count; i++) {
    cJSON *a = cJSON_GetArrayItem(accounts, i);
    if (!*str(a, "name")) {
      char name[40];
      snprintf(name, sizeof name, "账号%d", i + 1);
      put(a, "name", name);
    }
    int rc;
    if (refresh_only) {
      rc = refresh(a);
      if (!rc)
        rc = save_config(config_path, config);
      if (!rc)
        printf("[%s] Cookie 已更新并保存\n", str(a, "name"));
    } else
      rc = sign_games(a, status);
    if (rc) {
      fprintf(stderr, "[%s] %s\n", str(a, "name"), problem);
      failed++;
    }
  }
  printf("完成，%d 个账号失败\n", failed);
  return failed ? 1 : 0;
}
