# YunDesk Privacy Policy

Last updated: December 25, 2026

[中文](#中文) | [English](#english)

## 中文

更新日期：2026 年 12 月 25 日

YunDesk 重视您的个人信息与隐私保护。本政策说明 YunDesk 客户端在提供自托管远程桌面服务时如何处理相关信息，以及您如何管理授权与本地数据。请在使用前阅读并了解本政策。

### 一、适用范围

本政策适用于 YunDesk 桌面客户端（macOS、Windows、Linux）、iOS、Android 与鸿蒙移动客户端。

YunDesk 支持自托管部署，移动端亦提供默认公共基础节点以便开箱即用；所有信令协商与中继转发均仅与您当前启用或自行部署的服务器通信。自建服务器的数据保存期限及安全策略由相应服务器运营者负责，本政策重点说明客户端本身的本地与网络数据处理方式。

### 二、我们处理的信息及用途

**设备连接与身份验证。** 为登记设备、验证连接权限、查询在线状态及建立远程连接，客户端会向当前启用的信令服务器传输设备 ID、认证校验信息及在线状态。若您选择使用「官方公共服务」，客户端仅收集您输入的电子邮箱地址用于发送一次性登录验证码及执行公共限流配额管理（不发送任何营销邮件）；您可随时在「设置 → 公共服务账号 → 注销并删除账号」中一键永久删除账号记录。选择「自有服务器部署」无需注册或登录任何邮箱账号。

**必要的网络信息。** 建立点对点连接（P2P）、NAT 穿透及中继转发需要处理 IP 地址、端口等网络通信信息，仅用于建立和维持连接，不会读取设备的定位权限。

**远程会话内容。** 远程连接建立后，软件仅在参与会话的设备之间传输您主动启用的画面、音频、键鼠操作、剪贴板文本与双向文件。会话内容优先端到端直连传输；必要时通过您配置的中继服务器实时转发，中继服务不录像、不归档文件。

**跨设备复制粘贴。** 这项功能默认关闭，仅在您打开后才会工作。打开后，您复制的文字、图片和文件会发送给您的其他设备：登录同一账号的设备，以及您在两边都确认过配对的设备。传输全程加密，默认只在局域网内由设备之间直接完成，不经过我们的服务器，我们看不到内容。为了让同一账号的设备互相识别，账号服务会保存每台设备的公钥和名称，不包含您复制的内容。被密码管理器标记为敏感的内容不会发送。收到的文件存放在 YunDesk 自己的缓存中，会自动清理。您可以随时暂停、关闭单台设备或关闭整个功能。

**不同网络之间的复制粘贴。** 这是桌面端和 Android 端在上述功能里的一个单独开关，默认关闭。打开后，不在同一局域网的设备会通过电脑当前使用的信令服务器找到对方。为此，服务器会处理专供这项功能使用的设备号码或临时名称、登录验证信息、在线状态，以及建立连接所需的 IP 地址和端口，但无法读取您复制的内容。内容在您的设备之间端到端加密。无法直连时，加密后的内容可能经由该服务器的中继实时转发，中继无法解密，也不会保存。

- **使用您自己部署的服务器时**：打开开关即可使用。
- **使用官方服务时**：目前不对普通账号开放，您复制的内容只在局域网内同步，不会经过官方中继。仅官方服务运营者指定的账号例外，而且两台设备都登录该账号时才会连接。登录该账号的 Android 设备在亮屏期间还会定期向官方服务报到，以便服务器按 IP 地址放行；报到只包含账号信息，不包含您复制的内容。

在桌面控制端，仅当您主动开启麦克风透传时才会采集本机麦克风声音，关闭或断开会话即停止采集。

**截图、录屏、文字识别与翻译（macOS 与 Windows 桌面端）。** 这一组功能默认关闭，仅在您于「设置」中打开后才会工作；关闭时不注册快捷键，也不读取您选中的文字。截图、录屏保存在您的电脑上，图片中的文字在您的电脑上离线识别，均不会上传。

**翻译。** 只有在您使用划词翻译、截图翻译或长图翻译时，需要翻译的文字和目标语言才会离开您的电脑，不会发送截图、设备 ID 或账号信息。由谁翻译取决于您在「翻译服务」中的选择：

- **自动**：系统地区不是中国大陆时，文字通过加密连接发送给第三方在线翻译服务 Google 翻译；它没有及时响应或请求失败时，较短的文字也会发送给 MyMemory。系统地区为中国大陆时不使用这两个服务；macOS 26 及以上版本改用系统自带的离线翻译，文字不离开您的电脑，语言包由系统在您同意后从 Apple 下载。
- **Google 翻译**：文字发送给 Google 翻译，失败时较短的文字也会发送给 MyMemory。
- **我的大模型**：文字只发送给您自己填写的服务。该服务由您选择，费用和数据处理以其条款为准。您填写的 API Key 保存在系统的密码库中（macOS 钥匙串或 Windows 凭据管理器），仅用于向该服务发送请求，不会发送给我们。

以上在线服务会同时获知您的 IP 地址，并按各自的隐私政策处理收到的内容。

「选中文字后自动翻译」默认关闭，仅在您明确同意后启用；启用后，您在其他软件中用鼠标选中的文字会自动发送翻译。软件会跳过密码框、常见密码管理器以及链接、纯数字等内容，但无法识别所有敏感信息，处理机密内容时请先关闭。您可随时在菜单栏（Windows 为任务栏通知区域）图标、「截图与翻译设置」或译文窗口中关闭。译文仅暂存于内存，退出软件即清除。不使用翻译功能时，不会向上述服务发送任何文字。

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

Last updated: December 25, 2026

YunDesk respects your privacy. This policy explains how YunDesk clients process information for self-hosted remote desktop sessions and how you manage consent and local data.

### 1. Scope

This policy applies to YunDesk desktop clients (macOS, Windows, Linux) and mobile clients (iOS, Android, HarmonyOS).

YunDesk supports self-hosted deployments and provides a default public community node for out-of-the-box connectivity. Signaling and relay forwarding communicate solely with the server currently configured in your client.

### 2. Information Processed

**Device connection and authentication.** Clients exchange device IDs, authentication credentials, and presence status with the active signaling server to establish remote sessions. If you choose the Official Public Service, your email address is used solely to send one-time login verification codes and enforce public rate-limit quotas (never for marketing or tracking), and you can permanently delete your account at any time in Settings → Public Service Account → Delete Account. Self-Hosted mode requires no email or account.

**Network information.** IP addresses and ports are used solely for peer-to-peer NAT traversal and relay connectivity. Location permissions are never requested.

**Remote session content.** Screens, audio, input events, clipboard text, and bidirectional file transfers are transmitted directly between participating devices whenever possible, or forwarded in real time via your configured relay server without recording or archiving.

**Copy and paste across devices.** This feature is off by default and works only after you turn it on. While it is on, the text, pictures and files you copy are sent to your other devices: those signed in to the same account, and those you have paired by confirming on both sides. Transfers are encrypted and, by default, only go directly between the devices on the local network. They do not pass through our servers, and we cannot see them. So that devices of one account can recognize each other, the account service stores the public key and the name of each device, never what you copy. Contents that a password manager marks as sensitive are not sent. Received files are kept in YunDesk's own cache and removed automatically. You can pause the feature, switch off a single device, or turn it off altogether at any time.

**Copy and paste between networks.** This is a separate switch within the feature above, on desktop and Android, and is off by default. While it is on, devices that are not on the same local network find each other through the signaling server that the computer currently uses. For this the server processes a device number or a temporary name used only for this feature, sign-in credentials, online status, and the IP addresses and ports needed to connect. It cannot read what you copy. Contents are encrypted end to end between your devices. When no direct connection is possible, the encrypted contents may be forwarded in real time by that server's relay, which cannot decrypt them and does not store them.

- **With a server of your own**: available once you turn the switch on.
- **With the official service**: currently not available to ordinary accounts. What you copy is synced on the local network only and never passes through the official relay. The only exception is an account designated by the operator of the official service, and devices connect only if both are signed in to it. While its screen is on, an Android device signed in to that account also reports to the official service regularly, so that the server admits its IP address. These reports contain only account information, never what you copy.

**Screenshots, recording, text recognition and translation (macOS and Windows desktop clients).** These features are off by default and work only after you turn them on in Settings. While they are off, no shortcuts are registered and the text you select is not read. Screenshots and recordings are stored on your computer, and text in pictures is recognized offline on your computer. None of it is uploaded.

**Translation.** Text leaves your computer only when you translate selected text, a screenshot, or a long screenshot. Only the text and the target language are sent, never screenshots, device IDs, or account information. Who translates depends on your choice under “Translation service”:

- **Automatic**: if the region of your system is not mainland China, the text is sent over an encrypted connection to a third-party online service, Google Translate. If it does not respond in time or fails, shorter texts are also sent to MyMemory. If the region is mainland China, neither service is used. On macOS 26 or later the offline translation built into the system is used instead, so the text does not leave your computer; the system downloads the languages from Apple after you agree.
- **Google Translate**: the text is sent to Google Translate and, if that fails, shorter texts also to MyMemory.
- **My AI model**: the text is sent only to the service you enter yourself. You choose that service, and its terms apply to charges and data processing. Your API key is kept in the password store of the system (macOS Keychain or Windows Credential Manager), is used only for requests to that service, and is never sent to us.

These online services also learn your IP address and handle what they receive under their own privacy policies.

Translating text automatically when you select it is off by default and starts only after you agree. While it is on, text you select with the mouse in other applications is sent for translation automatically. Password fields, common password managers, and content such as links and plain numbers are skipped, but not everything sensitive can be recognized, so please turn it off when working with confidential content. You can turn it off at any time from the icon in the menu bar (the notification area on Windows), the Capture & Translate Settings, or the translation window. Translations are kept in memory only and are gone when you quit. If you do not use translation, no text is sent to these services.

**Update checks.** Clients query only your configured update endpoint for release metadata without sending personal identifiers.

YunDesk contains **no ads, no tracking SDKs, no telemetry, and no analytics**.

### 3. Local Storage and Security

Settings, preferences, and connection history stay on your device. Credentials and saved passwords are encrypted via Android Keystore, iOS Keychain (non-iCloud), or HarmonyOS Asset Store. Remote previews are off by default and stored locally only when explicitly enabled. File uploads and downloads use the system document picker without requesting full storage access.

### 4. Consent and Control

Mobile clients require explicit consent before network activity. You may review this policy or withdraw consent at any time in Settings → Privacy.

### 5. Contact

For questions regarding this policy or the YunDesk project, please reach out via:

Project repository: [https://github.com/AiyaFun/yundesk](https://github.com/AiyaFun/yundesk)
