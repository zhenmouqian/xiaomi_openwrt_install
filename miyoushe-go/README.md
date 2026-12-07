# 米游社游戏签到（Go / OpenWrt ARM64）

仅包含国服游戏每日签到：原神、崩坏：星穹铁道、绝区零、崩坏学园2、崩坏3、未定事件簿。
使用 Go 标准库，无第三方模块，无 Python、Docker 或常驻服务。每次串行运行，完成后退出。
不包含米游币、社区点赞评论、云游戏、国际服及森空岛。

协议和活动 ID 参考 Womsxd/MihoyoBBSTools（MIT）：
https://github.com/Womsxd/MihoyoBBSTools
上游源码基于获取时版本，具体提交号见 UPSTREAM.txt。活动和签名参数变化后需要更新程序。
程序已通过本地模拟接口测试；未使用真实 Cookie，尚未完成真实签到或路由器上的内存测试。

## 配置

### 推荐：手机号短信登录，无需手填 Cookie

先将新版程序上传并覆盖路由器上的旧程序，再执行：

```sh
chmod 700 /root/miyoushe-sign/miyoushe-sign-linux-arm64
/root/miyoushe-sign/miyoushe-sign-linux-arm64 --config /root/miyoushe-sign/config.json --login
```

按提示输入中国大陆手机号和六位短信验证码。程序不保存手机号和短信码，只保存登录响应提供的账号 ID、设备 ID、Cookie、stoken 等凭证。
配置不存在时会创建；即使当前配置仍是“请填写…”的示例，也可以直接登录。
默认保存到第一个账号，保留它的游戏列表；`--account 2` 可选择第二个账号（或新增紧接着的一个账号）。
首次创建默认选择原神、星铁、绝区零，之后可在 games 中调整。
登录本身不会执行游戏签到，也不会自动重复发送短信。

如果服务端要求滑块/点选等人机验证，程序会在配置同目录生成临时 `login-captcha-*.html`，
将此文件下载到电脑用浏览器打开，完成验证后复制页面中的结果 JSON，粘贴回正在等待的路由器终端。
页面只包含验证任务，不包含手机号、短信验证码或账号 token；需要电脑能访问极验官方脚本。
正常结束后页面自动删除。任务过期需重新登录；不使用第三方验证码代解服务。

也可以在 Windows 上运行相同流程，之后把生成的 config.json 上传到路由器：

```powershell
.\dist\miyoushe-sign-windows-amd64.exe --config config.json --login
```

服务端可能只下发 stoken 而没有游戏 Cookie；程序会尝试换取 Cookie。
旧换票接口返回停用代码时，会用账号自己的 stoken 自动确认一个网页登录会话，获取 Set-Cookie，不需要人手扫码。
如果服务端仍然拒绝，不会假报完整登录成功：新账号会保存已拿到的凭证并提示缺少游戏 Cookie；
若替换已有可用账号，则保留原来的配置，避免丢失原账号凭证。
真实短信登录与风控行为需要使用者实测，本地模拟测试不能证明官方接口对所有账号都可用。

### 手动提供已有凭证

复制 `config.example.json` 为 `config.json`，填写自己的米游社完整 Cookie，并只保留需要的游戏。
多个账号在 accounts 数组中分别添加对象；每个账号自动查询所选游戏绑定的所有角色。
Cookie 不要发给他人，不要提交到 Git。程序不打印 Cookie 或服务端原始响应。
若更换 Cookie 后希望设备 ID 保持不变，可以在账号对象增加 `"device_id": "你已有的设备ID"`。

游戏配置名：

| 配置名 | 游戏 |
| --- | --- |
| genshin | 原神 |
| honkai_sr | 崩坏：星穹铁道 |
| zzz | 绝区零 |
| honkai2 | 崩坏学园2 |
| honkai3rd | 崩坏3 |
| tears_of_themis | 未定事件簿 |

Cookie 获取参照上游文档： https://github.com/Womsxd/MihoyoBBSTools#获取米游社-cookie

### 自动获取、保存和更新 Cookie

无需扫码，但首次仍需提供一种已有登录凭证，不能无凭证登录账号：

- 已有 Cookie：继续使用原来的 config.json；Cookie 包含 stoken、stuid/mid 或 login_ticket/login_uid 时，会自动提取这些字段。
- 已有 stoken：复制 `config.stoken.example.json` 为 config.json。填写 stoken、stuid；`v2_` 开头的 stoken 还必须填写 mid。cookie 可以留空，程序自动换取 Cookie 并保存。
- 有刚登录时的 login_ticket：复制 `config.ticket.example.json` 为 config.json，填写 login_ticket 与 stuid（即 login_uid）。自动兑换 stoken，再获取 Cookie；成功后保存 stoken 并移除短期 login_ticket。该旧接口和凭证的可用性取决于服务端，过期/不可用会报错，不保证新账号仍能取得这种凭证。

stuid 是米游社通行证账号 ID，不是游戏角色 UID；mid 是对应账号的登录标识。
本程序不自动读取其他程序/浏览器的登录信息。支持上述手机号短信登录，不提供账号密码登录或人手扫码登录。
有可续期凭证时，角色查询或签到接口返回 -100 会自动更新 Cookie 并重试该请求一次；每个账号每次运行最多更新一次，避免循环请求。
普通网络错误、验证码不会触发刷新。原有 Cookie 单独使用仍然支持，但不能凭空生成 stoken。
stoken 本身失效后需要手动提供新的凭证，不能保证永久续期。

可先单独获取/刷新并保存，不执行游戏签到：

```sh
./miyoushe-sign --config config.json --refresh-cookie
```

Windows 对应命令：

```powershell
.\dist\miyoushe-sign-windows-amd64.exe --config config.json --refresh-cookie
```

刷新结果以 0600 权限原子写回同一个 config.json，保留游戏和账号配置；失败时不清空已有凭证。
目录必须可写。`--status` 不提交游戏签到，但可能刷新登录凭证并保存配置；`--check-config` 才是完全不联网、不写入。
运行时会创建 config.json.lock 目录防止两个进程同时修改配置，正常退出时移除；
如果被强制结束或路由器断电，确认没有运行进程后手动删除这个空锁目录再运行。

## Windows 测试

在本目录运行（使用 dist 中的编译产物）：

```powershell
Copy-Item config.example.json config.json
# 编辑 config.json，填写 Cookie 和游戏开关
.\dist\miyoushe-sign-windows-amd64.exe --check-config
# 以下会联网，但不提交签到
.\dist\miyoushe-sign-windows-amd64.exe --config config.json --status
# 以下正式提交签到
.\dist\miyoushe-sign-windows-amd64.exe --config config.json
```

`--list-games` 列出游戏；`--check-config` 只检查配置格式，不验证 Cookie。
不指定 --config 时，读取当前工作目录的 config.json。
首次绑定、验证码、风控和 Cookie 失效均提示人工处理；不集成验证码代解服务。
成功提交后回查 is_sign，确认成功才报告“签到成功”。网络失败不自动重发签到请求。
退出码：0 无失败项（含未绑定角色跳过）；1 网络/签到失败或被中断；2 配置错误。
即便查询模式返回 0，仍可能存在“今日未签到”；它只表示查询没有失败。

## 路由器部署

先保证路由器能访问互联网、系统时间正确且 CA 证书可用。不要关闭 HTTPS 证书校验。
把 dist/miyoushe-sign-linux-arm64 和自己填写的 config.json 复制到路由器持久目录
`/root/miyoushe-sign/`，将程序重命名为 `miyoushe-sign`。随后在路由器执行：

```sh
chmod 700 /root/miyoushe-sign
chmod 700 /root/miyoushe-sign/miyoushe-sign
chmod 600 /root/miyoushe-sign/config.json
/root/miyoushe-sign/miyoushe-sign --config /root/miyoushe-sign/config.json --status
# 确认账号和状态正确后正式运行
/root/miyoushe-sign/miyoushe-sign --config /root/miyoushe-sign/config.json
```

需要每天执行时，在 `crontab -e` 添加（路由器本地时间每天 08:15）：

```cron
15 8 * * * /root/miyoushe-sign/miyoushe-sign --config /root/miyoushe-sign/config.json > /tmp/miyoushe-sign.log 2>&1
```

日志在 RAM 的 /tmp 中，每次覆盖、重启消失；配置和程序留在持久存储中。
程序限制单次总时间为十分钟，单次 HTTP 请求为 25 秒。
不要在手动运行时同时启动定时任务；同一配置文件的并行运行会被锁拒绝。

可用 Go 环境变量 `GOMEMLIMIT=16MiB` 降低内存目标，但它是 Go 管理内存的软限制，
不等于进程 RSS 上限；本程序不承诺固定峰值内存。建议在路由器执行期间用 top 观察。

## 从源码编译

PowerShell（go 不在当前 PATH 时，用 `& 'C:\Program Files\Go\bin\go.exe'` 替代 go）：

```powershell
go test ./...
go vet ./...
$env:CGO_ENABLED = '0'
$env:GOOS = 'linux'
$env:GOARCH = 'arm64'
go build -trimpath -ldflags='-s -w' -o dist/miyoushe-sign-linux-arm64 .
$env:GOOS = 'windows'
$env:GOARCH = 'amd64'
go build -trimpath -ldflags='-s -w' -o dist/miyoushe-sign-windows-amd64.exe .
```

ARM64 产物关闭 CGO，无需安装 Go 运行时或额外 libc。
