# 用 Qiao 一键部署云桌（AI-assisted deployment）

在自己的 VPS 上安装云桌信令和 Coturn 中继，然后将控制端和被控端接到同一个服务器。公开版的这条安装路线使用 Debian / Ubuntu `amd64`（`x86_64`）和 `systemd`，直接运行服务，无需 Docker。ARM64（包括 NVIDIA DGX Spark）可以作为客户端使用，安装脚本下载的服务端二进制仅适用于 AMD64。[公开 README 的一键部署说明](https://github.com/AiyaFun/yundesk-public#-one-click--ai-self-hosted-deployment--client-installation-guide) · [公开安装脚本](https://github.com/AiyaFun/yundesk-public/blob/main/deploy/install-yundesk-server.sh)

## 部署前确认

- 准备一台可用 SSH 登录且有 `sudo` 或 root 权限的 Debian / Ubuntu AMD64 VPS。用 `uname -m` 和 `ps -p 1 -o comm=` 确认结果分别为 `x86_64` 和 `systemd`。事先确认 SSH 主机指纹、VPS 公网 IPv4 和云防火墙管理权限。
- 优先使用新主机。脚本会写入 `/opt/yundesk`、`/etc/yundesk/server.env`、`/etc/turnserver.conf` 和 `/etc/systemd/system/yundesk-server.service`。已有 YunDesk 或 Coturn 配置时先核对和备份。每次运行都会生成新的 TURN 共享密钥，`systemctl enable --now` 也不会重启已经在运行的服务，因此重复执行前需要安排维护窗口。
- 用终端、凭据输入界面或已配置的 SSH 密钥登录。对外的文档和部署汇报使用占位符，隐去实际服务器地址、设备 ID、访问密码、私钥和 TURN 共享密钥。客户端只需服务地址、端口和适用的证书信任配置。

## 可直接复制给 Qiao

```text
请在我指定的 Debian / Ubuntu AMD64 VPS 上自托管云桌。通过我授权的 SSH 方式登录，先核对系统、架构、systemd 和既有服务。运行公开仓库 AiyaFun/yundesk-public 的 deploy/install-yundesk-server.sh，明确传入这台 VPS 的公网 IPv4。发现已有 YunDesk 或 Coturn 配置时先告诉我覆盖范围和服务影响。

安装后检查 yundesk-server、coturn、实际监听端口和 TLS 证书，再核对云防火墙和主机防火墙。按我的设备平台从公开 Release 选择实际存在的安装包，引导我完成系统安装及权限授权。让控制端和被控端使用同一信令地址和端口，并用被控端当前的设备 ID 验证一次远控连接。如果需要中继，也请用跨网络连接验证中继实际可用。

请汇报已安装的版本、服务状态、所需端口以及连接检查结果。汇报里省略实际服务器地址、设备 ID、密码、私钥和 TURN 共享密钥。
```

## 在 VPS 上安装和验收

SSH 登录 VPS 后运行以下命令。脚本在安装依赖前会调用 `openssl`，因此先安装它。命令中的 `sudo` 用于有 sudo 权限的账号，已经以 root 登录时可省略。

```bash
sudo apt-get update && sudo apt-get install -y curl openssl ca-certificates
read -r -p '请输入 VPS 公网 IPv4：' VPS_PUBLIC_IP
[[ -n "$VPS_PUBLIC_IP" ]] && curl -fsSLo install-yundesk-server.sh \
  https://raw.githubusercontent.com/AiyaFun/yundesk-public/main/deploy/install-yundesk-server.sh &&
  bash -n install-yundesk-server.sh &&
  sudo bash install-yundesk-server.sh "$VPS_PUBLIC_IP"
```

脚本固定下载 `v2.0.12` 的 `yundesk-server-linux-amd64.tar.gz`。服务端与客户端独立发布，客户端从对应平台的 Release 下载。缺省公网 IP 参数时，脚本会向外部 IP 查询服务发请求。脚本以 `hostname -I` 返回的第一个 IP 配置 Coturn 的监听和中继地址。多网卡或 NAT 主机上应确认这个地址正确，并检查公网地址到该内网地址的映射。 [服务端发布资产](https://github.com/AiyaFun/yundesk-public/releases/tag/v2.0.12)

| 用途 | 默认开放端口 |
| --- | --- |
| 云桌信令（WSS） | `9099/TCP` |
| Coturn 监听 | `3478/TCP`、`3478/UDP` |
| TURN 媒体中继 | `50000–60000/UDP` |

在云防火墙或安全组和主机防火墙中允许这些端口，存在 NAT 时配置相应转发。当前脚本不会自动更改防火墙或配置 OTA。若部署时覆盖了 `SIGNAL_PORT` 或 `TURN_PORT`，请使用实际端口和对应的防火墙规则。

```bash
sudo systemctl is-enabled yundesk-server coturn
sudo systemctl is-active yundesk-server coturn
sudo ss -tulpn
sudo journalctl -u yundesk-server -u coturn -n 80 --no-pager
```

确认两个服务都已启用并运行，检查信令端口的 TCP 监听及 TURN 端口的 TCP / UDP 监听。媒体端口由 TURN 会话动态使用，应通过实际中继连接验证。脚本允许证书生成失败后继续运行，所以还要核对信令证书的有效期、IP 或域名匹配和信任链。由获授权的管理员从自己的 VPS 复制公开根证书或使用已受信任的证书链。保管好 `/etc/yundesk/server.env`、`/etc/turnserver.conf` 及证书私钥。脚本附带的证书生成器将传入的公网 IP 写入证书，改用域名须配置覆盖该域名的证书。[证书信任和连接排查](SELF_HOSTING.md#3-配置信任证书)

## 客户端安装和连通检查

按平台在 [公开 Releases](https://github.com/AiyaFun/yundesk-public/releases) 找实际发布的资产。`latest` 可能只含部分平台，截至 2026-12-11，`v2.2.7` 列有 macOS 和 Windows，Android APK 可见于 `v2.2.5`，DGX Spark `.deb` 可见于 `v2.2.3`。安装前核对平台、架构和实际版本，已有客户端时核对升级和签名兼容性。

| 客户端 | 安装方式 |
| --- | --- |
| macOS Apple Silicon | 安装 `yundesk-macos-arm64-v*.pkg`，打开 `/Applications/YunDesk.app`。被控端按需开启屏幕录制和辅助功能权限。 |
| Windows x64 | 运行 `yundesk-win-x64-*.exe`，或将 `yundesk-win-x64-portable-*.zip` 完整解压后运行 `YunDesk.exe`。 |
| Linux ARM64 / NVIDIA DGX Spark | 选择匹配系统的 ARM64 `.deb`。有 Spark 标识的软件包对应 DGX Spark 构建。用 `sudo apt install ./文件名.deb` 安装下载的包。 |
| Android ARM64 | 在手机安装实际发布的 `yundesk-android-arm64-v*.apk`，也可在已授权 USB 调试的设备上用 `adb install -r` 安装对应 APK。 |
| iOS | 按公开 README 克隆源码并在 Xcode 打开 `apps/ios/CrossDeskMobile.xcodeproj`，用适用的签名配置构建到 iPhone。 |

1. **桌面端**进入 **☰ → 设置 → 常规 → 自托管配置**，点击 **编辑**，填写服务器地址和信令端口，确认后打开自托管开关并保存。**Android / iOS** 在 **设置 → 服务器** 中启用 **使用自定义服务器**，填入相同地址与信令端口，按当前版本的界面保存。默认信令端口为 `9099`。
2. 使用脚本生成的证书时，在各设备上按照相应平台支持的方式信任自己服务器的根证书。遇到 TLS 错误时核对证书信任和地址匹配，保留 TLS 校验。 [客户端配置与证书信任](SELF_HOSTING.md)
3. 确认控制端和被控端都已连接同一服务器，使用被控端当前显示的设备 ID 发起真实远控。验证中继时，让两端处于不同网络并确认会话标为中继。看到设备 ID 或包安装成功只能证明其中一部分流程已完成。

需要让 Mac 上的云桌在应用异常退出后重新打开时，请在 Mac 上单独配置 [macOS 守护进程](YUNDESK-WATCHDOG.md)。
