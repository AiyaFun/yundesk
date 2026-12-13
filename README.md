<div align="center">
  <h1>☁️ YunDesk</h1>
  <p><strong>轻量、开源、100% 自建的跨平台远程桌面</strong></p>
  <p>支持 Windows · macOS · Linux · iOS · Android · 浏览器 · 终端 CLI · MCP</p>
  <p>
    <a href="#独家特色">✨ 独家特色</a> ·
    <a href="#对比常见远控">📊 功能对比</a> ·
    <a href="#界面截图">🖼️ 界面截图</a> ·
    <a href="#ai-一键部署服务端">🤖 AI 一键部署</a> ·
    <a href="#全平台下载与构建">📦 下载与构建</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Platforms](https://img.shields.io/badge/platform-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%20%7C%20iOS-0f172a?style=flat-square)](#全平台下载与构建)
  [![Self-Hosted](https://img.shields.io/badge/Self--Hosted-100%25%20%E8%87%AA%E5%BB%BA-16a34a?style=flat-square)](#ai-一键部署服务端)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> **开源声明**：本仓库及 GitHub Releases 中的所有构建产物均**不含任何作者私有服务器地址或私有更新公钥**，开箱即面向**局域网直连**与**自建服务端**场景，所有连接与数据完全掌握在你自己手中。

---

<a id="独家特色"></a>

## ✨ YunDesk 独家特色（其他常见远控没有的能力）

在基础远控（H.265/AV1 低延迟画面、局域网直连、DeskHub 多屏监控、可信设备配对）之上，**YunDesk** 针对跨设备日常协作与高频文件/图片互传做了大量独家工程增强：

### 1. 🎯 双向「光标直拖入对话框」—— 告别繁琐中转文件夹
- **主控 → 被控对话框直达**：直接把本机桌面/文件夹里的图片、视频、ZIP、PDF、Markdown 等任意文件**拖进远控窗口中光标所在的对话框**（微信、飞书、浏览器、Electron / AI 软件），远端自动激活目标窗口、聚焦输入框并完成粘贴发送。
- **被控 → 主控「拖出窗口即传输」**：在被控端选中文件，直接往远控窗口边缘外一拖，系统自动取消远端拖拽并无感拉取文件，直接落入主控端鼠标松手位置的对话框或文件夹，**无需先传到下载目录再手动复制粘贴**。
- **零弹窗打扰**：无需打开额外聊天面板或点选确认，默认开启、一拖即达。

### 2. ♾️ 全格式、无体积限制 + 极简顶部进度条（双向暂停 / 继续 / 取消）
- **解除传输体积限制**：截图、高清图片、压缩包、视频等任意格式文件不再受人为大小上限约束，大文件超时放宽至 3 分钟并自动保活。
- **顶部 4px 细线进度条**：彻底移除遮挡远控画面的大弹窗，改为导航栏正下方一条 4px 进度线 + 右上角紧凑状态胶囊，实时显示 **百分比 · 已传/总大小 · 实时速率**。
- **双向实时控制**：右上角直接提供高对比实色 **`⏸ 暂停 / ▶ 继续`** 与 **`✕ 取消`** 按钮，**主控端或被控端任意一侧点击，两端同步生效**。

### 3. 🖼️ Mac ↔ Windows ↔ 移动端全平台双向剪贴板（文字 + 图片 + 文件）
- **跨系统图片剪贴板无缝同步**：macOS Retina 截图与 Windows 剪贴板图片双向互通，自动处理 PNG / TIFF / DIB / FileURL / CF_HDROP 双格式写入，粘贴到微信、飞书、浏览器、AI 对话框即刻成图。
- **移动端深度适配**：
  - Android / iOS 支持多选任意格式文件直传并自动贴入桌面端当前对话框；
  - 桌面端发文件到手机自动生成系统分享入口，一键转发微信/飞书；
  - 移动端快捷导航栏采用 **两行防遮挡布局**，并内置醒目的红色 **`断开`** 按钮，无需再点进「更多」二级菜单。

### 4. ⚡ 自研 `YDLT1` 端到端二进制增量 OTA 升级
- 桌面端（macOS / Windows）与 Android 均内置 `YDLT1` 二进制差分补丁引擎，配合 Ed25519 签名与 SHA-256 校验。
- 日常版本升级无需重复下载完整 30 MB 安装包，增量补丁通常仅 **12 KB – 1 MB（节省 96%+ 流量与时间）**，校验失败自动无感回退全量包。

```mermaid
flowchart LR
    A["主控端 (Mac / Win / 手机)"] -->|"直接拖入远控窗口光标处"| B["自动聚焦目标对话框并粘贴"]
    B -->|"微信 / 飞书 / 浏览器 / AI 工具"| C["被控端 (Mac / Win)"]
    C -->|"文件拖出远控窗口边缘"| D["自动回传并落入主控端光标位置"]
    D --> A
```

---

<a id="对比常见远控"></a>

## 📊 核心能力对比

| 能力维度 | **YunDesk（本项目）** | 常见商业远控 | 传统开源远控 |
| --- | :---: | :---: | :---: |
| **100% 开源自建 / 无私有云绑定** | ✅ 完全开源自建 | ❌ 闭源依赖云端 | ✅ 支持自建 |
| **限速 / 会员付费墙 / 商业弹窗** | ✅ 零限速、零广告 | ❌ 免费版限速/弹窗 | ✅ 免费无广告 |
| **文件直接拖入对方微信/飞书/AI 对话框** | ✅ 双向光标直拖直贴 | ❌ 仅传文件夹 | ❌ 仅传文件夹 |
| **被控端文件拖出窗口直接落入主控端** | ✅ 支持 | ❌ 不支持 | ❌ 不支持 |
| **Mac ↔ Win 双向截图/图片剪贴板** | ✅ 原生双格式互通 | ⚠️ 部分格式受限 | ⚠️ 多仅支持文本 |
| **文件传输大小限制** | ✅ 无人为体积限制 | ❌ 免费版限速限量 | ⚠️ 易超时中断 |
| **顶部细线进度条 + 双向暂停/取消** | ✅ 4px 细线不挡画面 | ❌ 独立大窗口 | ❌ 独立大窗口 |
| **二进制增量 OTA 升级（`YDLT1`）** | ✅ 补丁小至几十 KB | ❌ 全量下载 | ❌ 手动全量更新 |
| **局域网直连（断网可用）** | ✅ 内置直连模式 | ❌ 依赖公网服务 | ⚠️ 配置较繁琐 |
| **DeskHub 多机监控墙 + 批量分发** | ✅ 免费内置 | ❌ 付费增值功能 | ❌ 需额外扩展 |
| **AI Agent / MCP 远程接管** | ✅ 原生支持 | ❌ 不支持 | ❌ 不支持 |

---

<a id="界面截图"></a>

## 🖼️ 产品界面与独家能力预览

### 1. YunDesk 桌面端主界面 & 顶部极简传输控制栏
<p align="center">
  <img src="docs/images/yundesk-hero-desktop.jpg" width="880" alt="YunDesk 桌面端主界面与顶部传输暂停取消控制栏" /><br />
  <sub><b>纯 YunDesk 桌面体验</b>：统一设备卡片、局域网直连切换，以及远控窗口顶部 4px 细线进度条 + 实色「暂停 / 取消」控制</sub>
</p>

### 2. 双向「光标直拖入对话框」& 拖出窗口即传输
<p align="center">
  <img src="docs/images/yundesk-drag-transfer.jpg" width="880" alt="YunDesk Mac 与 Windows 双向光标直拖入对话框传输" /><br />
  <sub><b>双向无感直传</b>：图片、ZIP、视频、文档直接拖入对方聊天框/AI 对话框自动粘贴；被控端文件拖出窗口边缘即落入主控端</sub>
</p>

### 3. 移动端两行快捷导航 & 一键断开 + YDLT1 增量 OTA
<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/yundesk-mobile-dock.jpg" alt="YunDesk 移动端两行快捷导航与一键断开" /><br />
      <sub><b>移动端快捷操作栏</b>：两行防遮挡布局、醒目红色「断开」直达、多格式文件直发与 96% 省流量增量更新</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/yundesk-deskhub.jpg" alt="YunDesk DeskHub 多设备监控墙" /><br />
      <sub><b>DeskHub 多设备监控墙</b>：macOS / Windows / Linux 多机实时预览、分组管理、群控输入与批量分发</sub>
    </td>
  </tr>
</table>

---

<a id="ai-一键部署服务端"></a>

## 🤖 AI 一键部署自建服务端（可直接落地运行）

本仓库已内置可直接运行的 Docker Compose 编排与自动化部署脚本（[server/compose.yaml](server/compose.yaml)、[server/.env.example](server/.env.example)、[server/deploy.sh](server/deploy.sh)）。

如果你有一台自己的 Linux 云服务器（Ubuntu / Debian / CentOS / Rocky Linux，1 核 1G 以上即可），既可以直接在服务器终端运行一行命令：

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

也可以把下面这段**可执行提示词**直接发给 **Claude Code / Qiao / Codex / Antigravity**（附带你的服务器 SSH 信息），由 AI 全自动完成部署、验收并把客户端配置清单发给你：

```text
请帮我在这台 Linux 服务器上使用 YunDesk 官方仓库的编排文件完成私有自建服务端部署与验收：

1. 环境与脚本部署：
   - 下载并检查 https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh、compose.yaml 和 .env.example 到 /opt/yundesk-server；
   - 执行 sudo bash /opt/yundesk-server/deploy.sh，自动安装 Docker/Compose（如缺失）、探测公网 IP 与内网 IP、生成 32 位随机 TURN 密钥、放行系统防火墙并启动 yundesk_signal（TCP 9099）与 yundesk_coturn（TCP/UDP 3478 + UDP 50000-60000）。

2. 运行状态与健康验收：
   - 执行 docker compose ps、ss -tulnp | grep -E '9099|3478' 与 docker compose logs --tail=30，确认两个容器均为 healthy / running 且无报错；
   - 如若检测到外网 IP 或端口冲突导致启动异常，自动修复 .env 后重新 docker compose up -d 验证。

3. 交付客户端接入清单：
   - 用清晰表格输出我需要填入 YunDesk 桌面端 / 移动端「设置 → 自建服务器」的地址与端口；
   - 明确列出我需要在云厂商控制台「安全组」放行的端口清单（TCP 9099、TCP/UDP 3478、UDP 50000-60000）；
   - 给出从服务器下载自签根证书（scp 命令）并在 macOS / Windows / Linux / iOS 上导入信任的完整命令（如果我有域名，也可以顺便帮我配置 Let's Encrypt 证书免去手动信任步骤）。
```

> **提示**：如果你只在局域网或 Tailscale / WireGuard 内网中使用，**无需部署任何服务端**——直接在主界面左上角切换到「局域网直连模式」，输入对方 `IP:52888` 与 6 位密码即可零配置直连。

---

<a id="全平台下载与构建"></a>

## 📦 全平台下载与自行构建

前往 [GitHub Releases](https://github.com/AiyaFun/yundesk/releases) 下载对应平台的**脱敏自建版**安装包，或按下方步骤从源码构建：

| 平台 | 支持能力 | 下载 / 构建方式 |
| --- | --- | --- |
| **macOS** (Apple Silicon / Intel) | 主控 + 被控 | 下载 `.pkg` 安装包，或参考 [macOS 构建指南](docs/BUILD.md#macos) 编译（首次启动需授予「屏幕录制」与「辅助功能」权限） |
| **Windows** (x64 / ARM64) | 主控 + 被控 | 下载 Releases 中的 `.exe` 安装包或便携 `.zip`；或参考 [Windows 构建指南](docs/BUILD.md#windows) |
| **Android** (arm64-v8a) | 主控端 | 下载已签名 `.apk` 直接安装，或 `cd apps/android && ./gradlew assembleRelease` |
| **iOS / iPadOS** | 主控端 | 用 Xcode 打开 `apps/ios` 工程，连接 iPhone/iPad 选择你自己的 Apple ID 个人免费签名即可真机安装运行（详见 [apps/ios/README.md](apps/ios/README.md)） |
| **Linux** (amd64 / arm64) | 主控 + 被控 | 参考 [Linux 构建指南](docs/BUILD.md#linux) 与 [无头虚拟桌面部署](docs/HEADLESS.md) |
| **终端 CLI / MCP** | 主控端 / Agent | 详见 [CLI 文档](apps/cli/README.md) 与 [MCP 文档](apps/mcp/README.md) |

### 从源码克隆

```bash
git clone --recurse-submodules https://github.com/AiyaFun/yundesk.git
cd yundesk
```

更多详细编译、签名与增量更新发布说明请参阅 [构建文档](docs/BUILD.md) 与 [增量升级器文档](docs/UPDATER.md)。

---

## 📄 开源协议

本项目基于 [GNU General Public License v3.0 (GPL-3.0)](LICENSE) 协议开源。
