#ifndef MYS_APP_H
#define MYS_APP_H
#include "cJSON.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LIMIT (1024U * 1024U)
extern char problem[512];
int fail(const char *fmt, ...);
const char *str(const cJSON *o, const char *key);
void put(cJSON *o, const char *key, const char *value);
bool nonempty(const char *s);
bool token_ok(const char *s);
bool digits_only(const char *s);
int number(const cJSON *o, const char *key, int fallback);
bool json_bool(const cJSON *o, const char *key, bool fallback);
cJSON *field(cJSON *o, const char *key);
char *json_print(const cJSON *o);
int crypto_init(void);
void crypto_free(void);
int random_hex(char *out, size_t bytes);
int md5_hex(const char *text, char out[33]);
char *b64(const unsigned char *data, size_t len);
char *rsa_encrypt(const char *value);
char *url_escape(const char *value);
void wait_seconds(unsigned seconds);
typedef struct {
  int status;
  char *body;
  char *aigis;
  cJSON *cookies;
  cJSON *json;
} Response;
void response_free(Response *r);
int https(const char *url, const char *method, cJSON *headers, const char *body,
          Response *r);
extern int (*mock_https)(const char *, const char *, cJSON *, const char *,
                         Response *);
int api(const char *url, const char *method, cJSON *headers, const char *body,
        Response *r);
int save_config(const char *path, cJSON *cfg);
cJSON *load_config(const char *path, bool missing_ok);
int normalize(cJSON *a, bool require_auth);
cJSON *parse_cookie(const char *s);
char *format_cookie(const cJSON *fields);
bool has_cookie(cJSON *a);
bool has_renewal(cJSON *a);
void identity(cJSON *fields, cJSON *a);
int refresh(cJSON *a);
int sms_login(cJSON *a, const char *config_path);
extern bool local_tests;
extern const char *config_path;
extern cJSON *config;
typedef struct {
  const char *id, *name, *biz, *act, *base, *signgame;
} Game;
extern const Game games[6];
const Game *game_find(const char *id);
int validate_games(cJSON *a);
int sign_games(cJSON *a, bool status_only);
int self_test(void);
int kuro_run(bool login, bool status_only, bool check, int account_index);
int kuro_self_test(void);
int kuro_validate(cJSON *account, bool require_auth);
int kuro_call(cJSON *account, const char *path, cJSON *form,
              Response *response);
int kuro_sign_account(cJSON *account, bool status_only);
int kuro_apply_login(cJSON *account, const cJSON *data);
#endif
