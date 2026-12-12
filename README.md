# YunDesk（云桌）— 开源自托管跨平台远程桌面

> 100% 自托管（Self-Hosted Only）· 零内置私有服务器 · Mac ↔ Windows ↔ Android ↔ iOS 全平台互联

YunDesk 是基于 [CrossDesk](https://github.com/kunkundi/crossdesk) 与 [MiniRTC](https://github.com/kunkundi/minirtc) 深度增强的开源远程桌面系统。本仓库**不包含任何默认公共服务器或私有域名**，所有用户均可直接下载公开构建产物或自行编译，并连接到自己部署的信令与中继服务器。

---

## 核心特性

- **全平台跨端控制**：支持 **macOS (Apple Silicon)**、**Windows (x64 / ARM64)**、**Linux**、**Android (ARM64)**、**iOS**。
- **对话框双向拖拽直传（零点击）**：
  - **主控 → 被控**：直接将本地文件/图片/PDF/ZIP/视频拖进远端画面里的任意聊天或 AI 对话框（微信 / 飞书 / 浏览器 / AGY 等），自动传输并按光标位置粘贴。
  - **被控 → 主控**：在远程画面里按住被控端文件直接**拖出 YunDesk 窗口边缘**到主控端对话框松手，自动取消原地拖动并直传粘贴进主控端对话框。
- **高分截图与大文件剪贴板互传**：
  - 截图/图片无损直传上限 **20 MB**（支持 Mac ↔ Win 双格式 `PNG + FileURL / CF_HDROP + CF_DIB`，超大图自动分级压缩兜底）。
  - 复制文件（`Cmd+C` / `Ctrl+C`）自动落地同步上限 **512 MB**，直接在对方任意对话框 `Cmd+V` / `Ctrl+V` 即可粘贴。
- **移动端双向文件与对话框联动**：Android 端支持选文件/拖入自动粘贴到桌面端对话框，接收桌面端文件后自动写入剪贴板并一键分享至微信/飞书等应用。
- **增量 OTA 差分引擎（`YDLT1`）**：支持桌面端与 Android APK 二进制差分升级（并自动回退全量包），详见 [scripts/ydlt.py](scripts/ydlt.py)。

---

## 🤖 AI 一键部署服务端（推荐）

如果你使用 **Cursor / Claude Code / Antigravity / Codex / Qiao** 等 AI 编程助手，直接将下方提示词复制给 AI，并提供你的 **Debian / Ubuntu (`x86_64`) VPS** SSH 连接方式，即可自动完成服务端（信令 + Coturn 中继 + TLS 证书）部署与验收：

```text
请在我指定的 Debian / Ubuntu AMD64 VPS 上自托管部署 YunDesk（云桌）服务端。
1. 通过我授权的 SSH 方式登录，核对系统架构（x86_64）与 systemd 状态。
2. 参考仓库文档 docs/YUNDESK-AI-DEPLOY.md 和 docs/SELF_HOSTING.md，安装并启动 yundesk-server（信令，默认 9099/TCP）与 coturn（TURN 中继，默认 3478/TCP+UDP，媒体端口 50000-60000/UDP）。
3. 帮我配置 TLS 证书（优先使用我的域名 + Let's Encrypt；若无域名则生成绑定公网 IP 的自签名根证书，并指引我把根证书导出到客户端信任）。
4. 部署完成后检查 systemctl 状态、监听端口（ss -tulpn）及防火墙放行情况，然后把服务器地址、端口及客户端配置步骤汇总给我。
```

### 手动部署命令（Debian / Ubuntu x86_64）

```bash
sudo apt-get update && sudo apt-get install -y curl openssl ca-certificates
read -r -p '请输入 VPS 公网 IPv4：' VPS_PUBLIC_IP
[[ -n "$VPS_PUBLIC_IP" ]] && curl -fsSLo install-yundesk-server.sh \
  https://raw.githubusercontent.com/AiyaFun/yundesk-public/main/deploy/install-yundesk-server.sh && \
  bash -n install-yundesk-server.sh && \
  sudo bash install-yundesk-server.sh "$VPS_PUBLIC_IP"
```

### 需要放行的防火墙 / 安全组端口

| 服务 | 协议与端口 | 说明 |
| --- | --- | --- |
| 信令服务（WSS） | `9099 / TCP` | 客户端连接与设备上线 |
| Coturn 信令 | `3478 / TCP`、`3478 / UDP` | NAT 穿透与中继协商 |
| TURN 媒体中继 | `50000–60000 / UDP` | 跨网音视频与数据中继 |

更多详细步骤与自签名证书信任指引见：[docs/YUNDESK-AI-DEPLOY.md](docs/YUNDESK-AI-DEPLOY.md) · [docs/SELF_HOSTING.md](docs/SELF_HOSTING.md)。

---

## 📦 客户端下载与自托管配置

> **可以直接使用本仓库 [GitHub Releases](https://github.com/AiyaFun/yundesk/releases) 发布的成品安装包连接你自己的服务器，无需重新编译。**

| 平台 | 下载文件 | 安装与权限说明 |
| --- | --- | --- |
| **macOS (Apple Silicon)** | `yundesk-macos-arm64-v*-opensource.pkg` | 右键 `.pkg` 选择「打开」完成安装（如提示无法验证开发者，请在「系统设置 → 隐私与安全性」点击「仍要打开」，或在终端执行 `xattr -cr /Applications/YunDesk.app`）。打开后建议在主控与被控端均开启 **屏幕录制** 与 **辅助功能** 权限。 |
| **Windows x64 (x86_64)** | `yundesk-win-x64-v*.exe` 或 `yundesk-win-x64-portable-v*.zip` | 双击 `.exe` 安装，或解压便携版运行 `YunDesk.exe`。 |
| **Windows ARM64** | `yundesk-win-arm64-v*.exe` 或 `yundesk-win-arm64-portable-v*.zip` | 适用于高通骁龙 / Windows on ARM 设备，安装方式同 x64。 |
| **Android (ARM64)** | `yundesk-android-arm64-v*.apk` | 直接在手机安装 APK，或执行 `adb install -r yundesk-android-arm64-v*.apk`。 |
| **iOS** | 源码自行签名构建 | iOS 需使用个人或企业 Apple Developer 账号通过 Xcode 构建安装（见下方构建指南）。 |

### 连接你自己的服务器（首次使用必做）

1. **macOS / Windows 桌面端**：
   - 打开 YunDesk → 右上角 **设置 → 自建服务器配置** → 开启开关 → 填入你的服务器域名或公网 IP、信令端口（默认 `9099`）并保存。
   - 若使用自签名证书，请先将 VPS 生成的根证书安装并信任到本机系统证书库。
2. **Android / iOS 移动端**：
   - 打开 App → **设置 → 服务器 → 使用自定义服务器** → 填入相同的服务器地址与端口（默认 `9099`）并保存。
3. **局域网直连（无需服务器）**：
   - 同一局域网内也可直接输入对方内网 IP、端口和 6 位访问密码建立直连。

---

## 🛠️ 从源码自行构建

拉取代码并初始化子模块：

```bash
git clone https://github.com/AiyaFun/yundesk.git
cd yundesk
git submodule update --init --recursive
git -C deps/submodules/minirtc apply ../minirtc-patches/52491b-relay-upgrade-window.patch
```

### 1. macOS (Apple Silicon ARM64)

依赖：Xcode Command Line Tools、[xmake](https://xmake.io/) (`>= 3.1.1`)。

```bash
xmake f -p macosx -a arm64 -m release --target_minver=14.0 --CROSSDESK_VERSION=2.4.7 -y
xmake build crossdesk crossdesk_updater
bash apps/desktop/scripts/macos/pkg_arm64.sh 2.4.7
# 产物位于当前目录：yundesk-macos-arm64-2.4.7.pkg
```

### 2. Windows (x64 & ARM64)

依赖：Visual Studio 2022（C++ 桌面开发组件）、xmake (`>= 3.1.1`)、NSIS（用于打包 `.exe` 安装器）。

```powershell
# x64（如需 ARM64，将 x64 改为 arm64）
xmake f -p windows -a x64 -m release --CROSSDESK_VERSION=2.4.7 --CROSSDESK_PORTABLE=false --USE_CUDA=false -y
xmake build crossdesk
./apps/desktop/scripts/windows/pkg.ps1 -Version "v2.4.7" -Arch x64
```

也可以直接 Fork 本仓库后，在 GitHub Actions 中手动触发 **Build YunDesk Windows (x64 & ARM64)** 自动云端编译。

### 3. Android (ARM64 APK)

依赖：JDK 17、Android SDK + NDK `28.2.13676358`、Python 3、xmake。

```bash
cd apps/android
./gradlew assembleRelease --no-daemon
# 产物：apps/android/app/build/outputs/apk/release/app-release-unsigned.apk
# 使用你自己的 keystore 签名：
apksigner sign --ks your-release.jks --v2-signing-enabled true --v3-signing-enabled true \
  --out yundesk-android-arm64-v2.4.7.apk \
  app/build/outputs/apk/release/app-release-unsigned.apk
```

### 4. iOS（数据线连 Mac 直接构建安装，免费 Apple ID 即可）

依赖：一台 Mac + Xcode（App Store 免费安装）+ 数据线 + 普通 Apple ID（无需付费开发者账号）。

1. 用数据线将 iPhone 连接到 Mac，并在 iPhone 上点击「信任此电脑」。
2. 在 Mac 上克隆仓库并初始化子模块后，用 Xcode 打开 `apps/ios/CrossDeskMobile.xcodeproj`。
3. 选中左侧项目 → **Signing & Capabilities**：
   - 勾选 **Automatically manage signing**
   - **Team** 登录并选择你自己的 Apple ID（Personal Team）
   - **Bundle Identifier** 改成任意不重复的标识（例如 `com.yourname.yundesk`）
4. 在 Xcode 顶部设备栏选择你的 iPhone，按 **`Cmd+R`**（或点击左上角 ▶）即可直接编译安装到手机。
5. 首次打开 App 如提示「不受信任的开发者」，在 iPhone 打开 **设置 → 通用 → VPN 与设备管理**，点信任你的 Apple ID 即可正常使用（免费个人账号签名有效期 7 天，到期重新连线点一次 ▶ 即可续签；付费开发者账号有效期 1 年）。

更多构建细节见：[docs/BUILD.md](docs/BUILD.md) · [docs/BUILD_EN.md](docs/BUILD_EN.md)。

---

## 开源协议

本项目基于 [CrossDesk](https://github.com/kunkundi/crossdesk) 遵循 **GPL-3.0** 协议开源，详见 [LICENSE](LICENSE)。
