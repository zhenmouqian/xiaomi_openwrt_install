# 米游社游戏签到 C 版

为 ARM64 OpenWrt 编译的独立静态程序，包含 HTTPS、RSA、签名及 JSON 处理。
无需安装 Go、Python、curl、openssl 命令或额外动态库。仍需要系统 CA 证书、正确时间和互联网连接。
不会关闭 HTTPS 证书和主机名验证，不跟随重定向，不发送未配置的社区任务。

保留 Go 版的六款国服游戏签到、多账号、手机号短信登录、Cookie 获取/保存/自动续期、状态查询。
Go 版的 JSON 配置可直接使用，包含自定义游戏列表和设备 ID。程序名不同，可以保留两个版本对照。

## 路由器试运行

仅上传 `dist/miyoushe-sign-c-arm64` 到现有 `/root/miyoushe-sign/`。
先用当前配置测试，不需要重新填 Cookie 或重新登录：

```sh
cd /root/miyoushe-sign
chmod 700 miyoushe-sign-c-arm64
./miyoushe-sign-c-arm64 --self-test
./miyoushe-sign-c-arm64 --config config.json --status
```

状态查询不提交游戏签到，但如果 Cookie 失效且有可续期凭证，会更新并保存配置。
确认正常后正式签到：

```sh
./miyoushe-sign-c-arm64 --config config.json
```

首次或重新登录：

```sh
./miyoushe-sign-c-arm64 --config config.json --login
```

按提示输入中国大陆手机号和六位短信码。手机号、短信码不写入配置。
若需要极验，会在配置文件旁生成临时 HTML，将它下载到电脑浏览器完成验证，复制页面结果回终端。
页面只含验证任务，不含手机号和账号 token。它在正常结束后删除。
默认保存账号 1，可用 `--account 2` 选择账号 2 或新增紧接着的账号。保留该账号原来的游戏列表。
首次没有配置时默认选择原神、星铁、绝区零。

更多命令：

```sh
./miyoushe-sign-c-arm64 --list-games
./miyoushe-sign-c-arm64 --config config.json --check-config
./miyoushe-sign-c-arm64 --config config.json --refresh-cookie
```

配置格式示例见 `config.example.json`。凭证保存采用临时文件、fsync、原子替换；新文件权限 0600。
使用与 Go 版相同的 config.json.lock 目录锁，避免两者同时修改同一配置。
断电/强制终止后若留下锁，确认两个程序都没运行，再删除空锁目录。
Unix 上单次运行限制十分钟；请求接收超时 25 秒。未承诺固定运行内存上限。

## 游戏列表

| 配置名 | 游戏 |
|---|---|
| genshin | 原神 |
| honkai_sr | 崩坏：星穹铁道 |
| zzz | 绝区零 |
| honkai2 | 崩坏学园2 |
| honkai3rd | 崩坏3 |
| tears_of_themis | 未定事件簿 |

每个账号的 games 数组控制启用哪些游戏；没有绑定的角色会跳过。
已签到会跳过；提交签到后回查确认才报告成功。验证码、风控、登录失效会返回错误。
旧换票接口明确返回停用代码时，尝试用账号自己的 stoken 自动建立网页登录态，无需人工扫码。
stoken 本身失效时仍需要重新手机号登录，不能保证永久续期。

## 定时任务

测试通过后再把原来的 cron 命令改成 C 程序名，例如每天本地时间 08:15：

```cron
15 8 * * * /root/miyoushe-sign/miyoushe-sign-c-arm64 --config /root/miyoushe-sign/config.json > /tmp/miyoushe-sign.log 2>&1
```

这里不自动改动路由器或定时任务。日志放 RAM 中，每次覆盖，重启消失。

## 构建与验证

构建电脑需要 Python 3.10+。运行 `py -3 prepare.py` 下载固定版本的 Zig 0.15.2、Mbed TLS 3.6.7、cJSON 1.7.19，并核对 SHA-256。
这些编译工具和源码不用上传到路由器。

```powershell
py -3 prepare.py
# 将下方路径替换为 prepare.py 输出的 Zig 路径
py -3 build.py --zig C:/path/to/zig.exe
py -3 build.py --zig C:/path/to/zig.exe --target x86_64-windows-gnu
.\dist\miyoushe-sign-c-windows.exe --self-test
```

ARM64 产物通过 ELF 头检查：AArch64、静态链接、无 PT_INTERP 或 PT_DYNAMIC。
离线测试覆盖签名向量、RSA、HTTP 分块与截断、配置保存回读、重复签到、仅查询、风控、未确认签到、换票失败保留旧值、短信登录响应解析。
Windows 版用于同源测试；若需在 Windows 联网，须通过 SSL_CERT_FILE 指定 PEM 格式 CA 包，程序不读取 Windows 证书库，也不支持 HTTP 代理。
真实 ARM64 路由器签到和运行内存尚需使用者测试；不要把离线测试当成真实账号已验证。

退出码：0 无失败（包括未绑定角色被跳过），1 请求/签到/登录失败，2 参数或配置错误。
`--status` 返回 0 表示查询无错误，不代表所有游戏都已签到。

## 来源与许可证

游戏协议参考 Womsxd/MihoyoBBSTools（MIT），手机号及网页登录会话协议与现有 Go 实现一致。
程序使用 Mbed TLS（选择 Apache-2.0）和 cJSON（MIT）。许可证及归属见 `dist/licenses/`、`NOTICE.md`。
不包含第三方账号凭证，不调用验证码代解服务。
