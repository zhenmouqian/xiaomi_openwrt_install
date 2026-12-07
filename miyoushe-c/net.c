#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include "mbedtls/base64.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/md.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <strings.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

char problem[512];
bool local_tests = false;
int (*mock_https)(const char *, const char *, cJSON *, const char *,
                  Response *) = NULL;
static mbedtls_entropy_context entropy;
static mbedtls_ctr_drbg_context rng;
static mbedtls_x509_crt ca;
static bool ready = false, ca_ready = false;
int fail(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(problem, sizeof problem, fmt, ap);
  va_end(ap);
  return -1;
}
const char *str(const cJSON *o, const char *key) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}
bool nonempty(const char *s) { return s && *s; }
void put(cJSON *o, const char *key, const char *value) {
  cJSON *replacement = cJSON_CreateString(value ? value : "");
  if (!replacement) {
    fprintf(stderr, "内存不足\n");
    exit(1);
  }
  cJSON_DeleteItemFromObjectCaseSensitive(o, key);
  if (!cJSON_AddItemToObject(o, key, replacement)) {
    fprintf(stderr, "内存不足\n");
    exit(1);
  }
}
cJSON *field(cJSON *o, const char *key) {
  return cJSON_GetObjectItemCaseSensitive(o, key);
}
int number(const cJSON *o, const char *key, int fallback) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsNumber(v) ? v->valueint : fallback;
}
bool json_bool(const cJSON *o, const char *key, bool fallback) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsBool(v) ? cJSON_IsTrue(v) : fallback;
}
bool token_ok(const char *s) { return nonempty(s) && !strpbrk(s, "; \t\r\n"); }
bool digits_only(const char *s) {
  if (!nonempty(s))
    return false;
  for (; *s; s++)
    if (*s < '0' || *s > '9')
      return false;
  return true;
}
char *json_print(const cJSON *o) {
  char *s = cJSON_PrintUnformatted(o);
  if (!s) {
    fprintf(stderr, "内存不足\n");
    exit(1);
  }
  return s;
}
int crypto_init(void) {
  if (ready)
    return 0;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&rng);
  mbedtls_x509_crt_init(&ca);
  if (psa_crypto_init() != PSA_SUCCESS)
    return fail("加密初始化失败");
  const char *p = "miyoushe-c";
  if (mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropy,
                            (const unsigned char *)p, strlen(p)))
    return fail("系统随机源不可用");
  ready = true;
  return 0;
}
void crypto_free(void) {
  if (!ready)
    return;
  mbedtls_x509_crt_free(&ca);
  mbedtls_ctr_drbg_free(&rng);
  mbedtls_entropy_free(&entropy);
  mbedtls_psa_crypto_free();
  ready = false;
  ca_ready = false;
}
int random_hex(char *out, size_t bytes) {
  unsigned char b[64];
  if (bytes > sizeof b || crypto_init())
    return -1;
  if (mbedtls_ctr_drbg_random(&rng, b, bytes))
    return fail("随机源失败");
  for (size_t i = 0; i < bytes; i++)
    sprintf(out + 2 * i, "%02x", b[i]);
  out[2 * bytes] = 0;
  return 0;
}
int md5_hex(const char *text, char out[33]) {
  unsigned char digest[16];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_MD5),
                 (const unsigned char *)text, strlen(text), digest))
    return fail("签名失败");
  for (int i = 0; i < 16; i++)
    sprintf(out + 2 * i, "%02x", digest[i]);
  out[32] = 0;
  return 0;
}
char *b64(const unsigned char *data, size_t len) {
  size_t cap = 4 * ((len + 2) / 3) + 1, n = 0;
  unsigned char *out = malloc(cap);
  if (!out) {
    fail("内存不足");
    return NULL;
  }
  if (mbedtls_base64_encode(out, cap, &n, data, len)) {
    free(out);
    fail("Base64 编码失败");
    return NULL;
  }
  out[n] = 0;
  return (char *)out;
}
char *rsa_encrypt(const char *value) {
  const char *key = "MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDDvekdPMHN3AYhm/"
                    "vktJT+"
                    "YJr7cI5DcsNKqdsx5DZX0gDuWFuIjzdwButrIYPNmRJ1G8ybDIF7oDW2eE"
                    "pm5sMbL9zs9ExXCdvqrn51qELbqj0XxtMTIpaCHFSI50PfPpTFV9Xt/"
                    "hmyVwokoOXFlAEgCn+QCgGs52bFoYMtyi+xEQIDAQAB";
  if (crypto_init())
    return NULL;
  unsigned char der[256], cipher[512];
  size_t n = 0, len = 0;
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  int rc = mbedtls_base64_decode(der, sizeof der, &n,
                                 (const unsigned char *)key, strlen(key));
  if (!rc)
    rc = mbedtls_pk_parse_public_key(&pk, der, n);
  if (!rc)
    rc = mbedtls_pk_encrypt(&pk, (const unsigned char *)value, strlen(value),
                            cipher, &len, sizeof cipher,
                            mbedtls_ctr_drbg_random, &rng);
  mbedtls_pk_free(&pk);
  if (rc) {
    fail("手机号 RSA 加密失败");
    return NULL;
  }
  return b64(cipher, len);
}
char *url_escape(const char *value) {
  size_t n = strlen(value);
  if (n > LIMIT / 3) {
    fail("URL 参数过长");
    return NULL;
  }
  char *out = malloc(n * 3 + 1), *p = out;
  if (!out) {
    fail("内存不足");
    return NULL;
  }
  for (const unsigned char *s = (const unsigned char *)value; *s; s++) {
    if (isalnum(*s) || strchr("-_.~", *s))
      *p++ = (char)*s;
    else {
      sprintf(p, "%%%02X", *s);
      p += 3;
    }
  }
  *p = 0;
  return out;
}
void wait_seconds(unsigned s) {
  if (local_tests)
    return;
#ifdef _WIN32
  Sleep(s * 1000);
#else
  sleep(s);
#endif
}
void response_free(Response *r) {
  free(r->body);
  free(r->aigis);
  cJSON_Delete(r->cookies);
  cJSON_Delete(r->json);
  memset(r, 0, sizeof *r);
}
static int certs(void) {
  if (ca_ready)
    return 0;
  const char *paths[] = {getenv("SSL_CERT_FILE"),
                         "/etc/ssl/certs/ca-certificates.crt",
                         "/etc/ssl/cert.pem", NULL};
  for (unsigned i = 0; i < 3; i++) {
    if (paths[i] && mbedtls_x509_crt_parse_file(&ca, paths[i]) >= 0) {
      ca_ready = true;
      return 0;
    }
  }
  return fail("无法加载 CA 证书，请安装 ca-bundle 或设置 "
              "SSL_CERT_FILE；不会关闭证书校验");
}
static char *trim(char *s) {
  while (*s == ' ' || *s == '\t')
    s++;
  size_t n = strlen(s);
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
    s[--n] = 0;
  return s;
}
static int dechunk(const char *in, size_t len, char **out) {
  char *p = malloc(len + 1);
  if (!p)
    return fail("内存不足");
  size_t pos = 0, written = 0;
  while (pos < len) {
    size_t start = pos;
    while (pos + 1 < len && !(in[pos] == '\r' && in[pos + 1] == '\n'))
      pos++;
    if (pos + 1 >= len || pos - start > 64) {
      free(p);
      return fail("HTTP 分块头无效");
    }
    char line[66];
    memcpy(line, in + start, pos - start);
    line[pos - start] = 0;
    char *end;
    errno = 0;
    unsigned long n = strtoul(line, &end, 16);
    if (errno || end == line || (*end && *end != ';')) {
      free(p);
      return fail("HTTP 分块长度无效");
    }
    pos += 2;
    if (n == 0) {
      *out = p;
      p[written] = 0;
      return 0;
    }
    if (n > len - pos || len - pos - n < 2 || in[pos + n] != '\r' ||
        in[pos + n + 1] != '\n') {
      free(p);
      return fail("HTTP 分块数据不完整");
    }
    memcpy(p + written, in + pos, n);
    written += n;
    pos += n + 2;
  }
  free(p);
  return fail("HTTP 分块响应不完整");
}
static int parse_response(char *raw, size_t len, Response *r) {
  char *sep = strstr(raw, "\r\n\r\n");
  if (!sep || sep - raw > 32768)
    return fail("HTTP 响应头异常");
  *sep = 0;
  char *body = sep + 4;
  size_t bodylen = len - (size_t)(body - raw);
  if (sscanf(raw, "HTTP/%*s %d", &r->status) != 1)
    return fail("HTTP 状态无效");
  r->cookies = cJSON_CreateObject();
  bool chunk = false;
  long long expected = -1;
  char *line = strstr(raw, "\r\n");
  while (line) {
    line += 2;
    char *next = strstr(line, "\r\n");
    if (next)
      *next = 0;
    char *colon = strchr(line, ':');
    if (colon) {
      *colon = 0;
      char *v = trim(colon + 1);
      if (!strcasecmp(line, "Transfer-Encoding")) {
        if (strcasecmp(v, "chunked"))
          return fail("不支持的 HTTP 传输编码");
        chunk = true;
      } else if (!strcasecmp(line, "Content-Encoding") &&
                 strcasecmp(v, "identity"))
        return fail("服务器返回了未请求的压缩内容");
      else if (!strcasecmp(line, "Content-Length")) {
        char *end;
        expected = strtoll(v, &end, 10);
        if (*end || expected < 0)
          return fail("HTTP 长度无效");
      } else if (!strcasecmp(line, "x-rpc-aigis")) {
        free(r->aigis);
        r->aigis = strdup(v);
      } else if (!strcasecmp(line, "Set-Cookie")) {
        char *semi = strchr(v, ';');
        if (semi)
          *semi = 0;
        char *eq = strchr(v, '=');
        if (eq) {
          *eq = 0;
          if (token_ok(eq + 1))
            put(r->cookies, trim(v), eq + 1);
        }
      }
    }
    line = next;
  }
  if (chunk)
    return dechunk(body, bodylen, &r->body);
  if (expected >= 0 && (unsigned long long)expected != bodylen)
    return fail("HTTP 响应长度不匹配");
  r->body = malloc(bodylen + 1);
  if (!r->body)
    return fail("内存不足");
  memcpy(r->body, body, bodylen);
  r->body[bodylen] = 0;
  return 0;
}
int https(const char *url, const char *method, cJSON *headers, const char *body,
          Response *r) {
  if (local_tests && mock_https)
    return mock_https(url, method, headers, body, r);
  memset(r, 0, sizeof *r);
  if (strncmp(url, "https://", 8))
    return fail("只允许 HTTPS 请求");
  const char *slash = strchr(url + 8, '/');
  if (!slash)
    return fail("HTTPS 地址缺少路径");
  size_t hn = (size_t)(slash - (url + 8));
  if (hn == 0 || hn > 200 || strpbrk(url, "\r\n"))
    return fail("HTTPS 地址异常");
  char host[201];
  memcpy(host, url + 8, hn);
  host[hn] = 0;
  if (strpbrk(host, ":@"))
    return fail("HTTPS 地址主机无效");
  if (crypto_init() || certs())
    return -1;
  mbedtls_net_context net;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_net_init(&net);
  mbedtls_ssl_init(&ssl);
  mbedtls_ssl_config_init(&conf);
  int rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                       MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT);
  if (rc)
    goto done;
  mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
  mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &rng);
  mbedtls_ssl_conf_read_timeout(&conf, 25000);
  if ((rc = mbedtls_ssl_setup(&ssl, &conf)) ||
      (rc = mbedtls_ssl_set_hostname(&ssl, host)) ||
      (rc = mbedtls_net_connect(&net, host, "443", MBEDTLS_NET_PROTO_TCP)))
    goto done;
#ifndef _WIN32
  struct timeval timeout = {25, 0};
  setsockopt(net.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
  setsockopt(net.fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
#endif
  mbedtls_ssl_set_bio(&ssl, &net, mbedtls_net_send, mbedtls_net_recv,
                      mbedtls_net_recv_timeout);
  do {
    rc = mbedtls_ssl_handshake(&ssl);
  } while (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE);
  if (rc || mbedtls_ssl_get_verify_result(&ssl))
    goto done;
  size_t cap = strlen(slash) + strlen(host) + 512 + (body ? strlen(body) : 0);
  cJSON *h;
  cJSON_ArrayForEach(h, headers) {
    if (!h->string || !cJSON_IsString(h) || strpbrk(h->string, "\r\n:") ||
        strpbrk(h->valuestring, "\r\n")) {
      rc = -1;
      goto done;
    }
    cap += strlen(h->string) + strlen(h->valuestring) + 4;
  }
  char *req = malloc(cap);
  if (!req) {
    rc = -1;
    goto done;
  }
  size_t n = (size_t)snprintf(req, cap,
                              "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: "
                              "close\r\nAccept-Encoding: identity\r\n",
                              method, slash, host);
  cJSON_ArrayForEach(h, headers) {
    n += (size_t)snprintf(req + n, cap - n, "%s: %s\r\n", h->string,
                          h->valuestring);
  }
  if (body)
    n += (size_t)snprintf(req + n, cap - n, "Content-Length: %zu\r\n",
                          strlen(body));
  n += (size_t)snprintf(req + n, cap - n, "\r\n");
  if (body) {
    memcpy(req + n, body, strlen(body));
    n += strlen(body);
  }
  size_t sent = 0;
  while (sent < n) {
    rc = mbedtls_ssl_write(&ssl, (unsigned char *)req + sent, n - sent);
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
      continue;
    if (rc <= 0)
      break;
    sent += (size_t)rc;
  }
  free(req);
  if (sent != n) {
    rc = -1;
    goto done;
  }
  size_t used = 0, allocated = 8192;
  char *raw = malloc(allocated);
  if (!raw) {
    rc = -1;
    goto done;
  }
  for (;;) {
    if (used + 4097 > allocated) {
      size_t more = allocated * 2;
      if (more > LIMIT + 65536)
        more = LIMIT + 65536;
      if (more <= used + 1) {
        rc = -1;
        break;
      }
      char *tmp = realloc(raw, more);
      if (!tmp) {
        rc = -1;
        break;
      }
      raw = tmp;
      allocated = more;
    }
    rc = mbedtls_ssl_read(&ssl, (unsigned char *)raw + used,
                          allocated - used - 1);
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
      continue;
    if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
      rc = 0;
      break;
    }
    if (rc < 0)
      break;
    used += (size_t)rc;
  }
  if (!rc) {
    raw[used] = 0;
    rc = parse_response(raw, used, r);
  }
  free(raw);
done:
  mbedtls_net_free(&net);
  mbedtls_ssl_free(&ssl);
  mbedtls_ssl_config_free(&conf);
  if (rc) {
    response_free(r);
    return fail("HTTPS 请求失败（错误 %d）：检查网络、系统时间和 CA 证书", rc);
  }
  return 0;
}
int api(const char *url, const char *method, cJSON *headers, const char *body,
        Response *r) {
  if (https(url, method, headers, body, r))
    return -1;
  if (r->status != 200)
    return fail("接口 HTTP %d；未自动重试", r->status);
  r->json = cJSON_ParseWithOpts(r->body, NULL, 1);
  if (!cJSON_IsObject(r->json) || !cJSON_IsNumber(field(r->json, "retcode")))
    return fail("接口响应不是有效的 API JSON");
  int code = number(r->json, "retcode", -999999);
  if (code)
    return fail("接口 retcode=%d", code);
  if (!cJSON_IsObject(field(r->json, "data")))
    return fail("接口缺少 data 对象");
  return 0;
}

/* Parser tests do not require network or a live account. */
int net_self_test(void) {
  Response r = {0};
  char raw[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nSet-Cookie: "
               "cookie_token_v2=ct; Path=/; Secure\r\nx-rpc-aigis: "
               "task\r\n\r\n3\r\nabc\r\n0\r\n\r\n";
  if (parse_response(raw, strlen(raw), &r) || strcmp(r.body, "abc") ||
      strcmp(str(r.cookies, "cookie_token_v2"), "ct") ||
      strcmp(r.aigis, "task")) {
    response_free(&r);
    return fail("HTTP 分块测试失败");
  }
  response_free(&r);
  char bad[] = "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nx";
  if (!parse_response(bad, strlen(bad), &r)) {
    response_free(&r);
    return fail("未拒绝截断响应");
  }
  response_free(&r);
  problem[0] = 0;
  return 0;
}
