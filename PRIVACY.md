# YunDesk Privacy Policy

Last updated: December 8, 2026

[中文](#中文) | [English](#english)

## 中文

更新日期：2026 年 12 月 8 日

YunDesk 重视您的个人信息与隐私保护。本政策说明 YunDesk 客户端在提供自托管远程桌面服务时如何处理相关信息，以及您如何管理授权与本地数据。请在使用前阅读并了解本政策。

### 一、适用范围

本政策适用于 YunDesk 桌面客户端（macOS、Windows、Linux）、iOS、Android 与鸿蒙移动客户端。

YunDesk 支持自托管部署，移动端亦提供默认公共基础节点以便开箱即用；所有信令协商与中继转发均仅与您当前启用或自行部署的服务器通信。自建服务器的数据保存期限及安全策略由相应服务器运营者负责，本政策重点说明客户端本身的本地与网络数据处理方式。

### 二、我们处理的信息及用途

**设备连接与身份验证。** 为登记设备、验证连接权限、查询在线状态及建立远程连接，客户端会向当前启用的信令服务器传输设备 ID、认证校验信息及在线状态。若您选择使用「官方公共服务」，客户端仅收集您输入的电子邮箱地址用于发送一次性登录验证码及执行公共限流配额管理（不发送任何营销邮件）；您可随时在「设置 → 公共服务账号 → 注销并删除账号」中一键永久删除账号记录。选择「自有服务器部署」无需注册或登录任何邮箱账号。

**必要的网络信息。** 建立点对点连接（P2P）、NAT 穿透及中继转发需要处理 IP 地址、端口等网络通信信息，仅用于建立和维持连接，不会读取设备的定位权限。

**远程会话内容。** 远程连接建立后，软件仅在参与会话的设备之间传输您主动启用的画面、音频、键鼠操作、剪贴板文本与双向文件。会话内容优先端到端直连传输；必要时通过您配置的中继服务器实时转发，中继服务不录像、不归档文件。

在桌面控制端，仅当您主动开启麦克风透传时才会采集本机麦克风声音，关闭或断开会话即停止采集。

**版本检查。** 客户端仅向您配置的自托管更新服务查询最新版本号与安装包校验信息，不携带设备 ID 或个人身份信息。

YunDesk **不包含任何广告投放、广告追踪、第三方统计 SDK 或后台行为分析**，也不会主动上传诊断日志或崩溃报告。

### 三、本地数据保存与安全措施

**客户端本地数据。** 连接配置、界面偏好、最近连接记录及必要运行日志仅保存在您的本机设备上。

- **Android**：本机设备身份、访问密码及您选择记住的锁屏/开机解锁密码均通过 Android Keystore 硬件级密钥加密保存，且不纳入系统云备份。
- **iOS**：凭据与已保存密码保存在系统钥匙串中，不通过 iCloud 钥匙串同步。
- **鸿蒙**：凭据通过系统 Asset Store 加密保存，禁止跨设备同步。

**远程画面预览。** 移动端默认不保存远程画面预览，仅在您在「设置 → 隐私」手动开启后于本机私有缓存中保存，可随时一键清除；关闭预览或撤回授权时会自动清理。

**双向文件传输。** 移动端发送文件与保存从远端下载的文件均通过系统文件选择器完成，无需申请访问整个手机存储空间。

### 四、移动端权限与授权管理

**隐私授权与撤回。** 首次使用移动端前，您需阅读并同意本政策后客户端才会联网。您可随时在「设置 → 隐私 → 隐私与授权」中查阅政策或撤回授权；撤回后客户端立即停止信令连接与版本检查并清除本地预览图。

**系统权限说明。** 移动端仅作为控制端接收远端画面与音频，不采集本机屏幕、摄像头或麦克风；后台保活与画中画仅在您主动建立会话期间生效，断开会话或划掉任务即自动停止。

### 五、数据删除与联系方式

您可随时在应用内删除最近连接记录（同步删除对应已保存密码与预览图），或卸载应用以清除全部本地数据；服务端数据请直接向您所部署的自托管服务器管理员管理或清理。

如对本政策或 YunDesk 开源项目有疑问，请通过项目仓库反馈：

项目主页：[https://github.com/AiyaFun/yundesk](https://github.com/AiyaFun/yundesk)

---

## English

Last updated: December 8, 2026

YunDesk respects your privacy. This policy explains how YunDesk clients process information for self-hosted remote desktop sessions and how you manage consent and local data.

### 1. Scope

This policy applies to YunDesk desktop clients (macOS, Windows, Linux) and mobile clients (iOS, Android, HarmonyOS).

YunDesk supports self-hosted deployments and provides a default public community node for out-of-the-box connectivity. Signaling and relay forwarding communicate solely with the server currently configured in your client.

### 2. Information Processed

**Device connection and authentication.** Clients exchange device IDs, authentication credentials, and presence status with the active signaling server to establish remote sessions. If you choose the Official Public Service, your email address is used solely to send one-time login verification codes and enforce public rate-limit quotas (never for marketing or tracking), and you can permanently delete your account at any time in Settings → Public Service Account → Delete Account. Self-Hosted mode requires no email or account.

**Network information.** IP addresses and ports are used solely for peer-to-peer NAT traversal and relay connectivity. Location permissions are never requested.

**Remote session content.** Screens, audio, input events, clipboard text, and bidirectional file transfers are transmitted directly between participating devices whenever possible, or forwarded in real time via your configured relay server without recording or archiving.

**Update checks.** Clients query only your configured update endpoint for release metadata without sending personal identifiers.

YunDesk contains **no ads, no tracking SDKs, no telemetry, and no analytics**.

### 3. Local Storage and Security

Settings, preferences, and connection history stay on your device. Credentials and saved passwords are encrypted via Android Keystore, iOS Keychain (non-iCloud), or HarmonyOS Asset Store. Remote previews are off by default and stored locally only when explicitly enabled. File uploads and downloads use the system document picker without requesting full storage access.

### 4. Consent and Control

Mobile clients require explicit consent before network activity. You may review this policy or withdraw consent at any time in Settings → Privacy.

### 5. Contact

For questions regarding this policy or the YunDesk project, please reach out via:

Project repository: [https://github.com/AiyaFun/yundesk](https://github.com/AiyaFun/yundesk)
