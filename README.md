<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>轻量、开源、可 100% 私有自建的全平台高帧率远程桌面（v3.8.9）</strong></p>
  <p>支持 macOS · Windows · Linux · iOS / iPadOS · Android（主控 + 免 Root 1080p 被控）· Web · 终端 CLI · AI Agent (MCP) · <strong>全端原生 12 种语言</strong></p>
  <p>
    🌐 <strong>简体中文</strong> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <a href="README_KO.md">한국어</a> ·
    <a href="README_ES.md">Español</a> ·
    <a href="README_RU.md">Русский</a> ·
    <a href="README_DE.md">Deutsch</a> ·
    <a href="README_FR.md">Français</a> ·
    <a href="README_PT.md">Português</a> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>
  <p>
    <a href="https://apps.apple.com/app/yundesk/id6848494889">🍎 iOS App Store</a> ·
    <a href="#30-秒极速上手与-ai-agent-接管">⚡ 30秒上手 & AI Skill</a> ·
    <a href="#主要功能与独家能力">✨ 主要功能</a> ·
    <a href="#minirtc-确定性弱网与-120fps-延迟基准实测">📈 120FPS 延迟基准</a> ·
    <a href="#输入法无缝切换与键盘交互细节">⌨️ 输入法细节</a> ·
    <a href="#与常见远控竞品深度对比">📊 竞品差异对比</a> ·
    <a href="#近期核心升级">🚀 近期升级</a> ·
    <a href="#界面截图">🖼️ 界面预览</a> ·
    <a href="#p2p-直连与网络配置必读">🌐 P2P 直连</a> ·
    <a href="#ai-一键部署服务端">🤖 AI 一键部署</a> ·
    <a href="#全平台下载与构建">📦 下载与构建</a> ·
    <a href="#赞赏支持与社区反馈致谢">💚 赞赏与致谢</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.9-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![Latency](https://img.shields.io/badge/1440p120%20E2E%20p99-5.96%20ms-059669?style=flat-square)](#minirtc-确定性弱网与-120fps-延迟基准实测)
  [![Browser Direct](https://img.shields.io/badge/Web%20Direct-https%3A%2F%2FIP%3A52889-0284c7?style=flat-square)](#主要功能与独家能力)
  [![Agent Skill](https://img.shields.io/badge/AI%20Agent-SKILL.md%20%C2%B7%20MCP%20%C2%B7%20CLI-7c3aed?style=flat-square)](SKILL.md)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20%E7%A7%8D%E8%AF%AD%E8%A8%80-0ea5e9?style=flat-square)](#全端原生-12-种语言支持)
  [![Platforms](https://img.shields.io/badge/platform-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20iOS%20%7C%20Android%20%7C%20Web%20%7C%20CLI%20%7C%20MCP-0f172a?style=flat-square)](#全平台下载与构建)
  [![Self-Hosted](https://img.shields.io/badge/Self--Hosted-100%25%20%E8%87%AA%E5%BB%BA%20%C2%B7%20YDS%20%E5%9F%9F%E5%90%8D%E5%8A%A0%E5%AF%86-16a34a?style=flat-square)](#ai-一键部署服务端)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

<a id="致谢原作者"></a>

> **🙏 致谢原作者（Acknowledgments）**：YunDesk 基于优秀的开源远程桌面项目 **[CrossDesk](https://github.com/kunkundi/crossdesk)**（原作者 **DI JUNKUN / kunkundi**，遵循 **GPL-3.0** 开源协议）深度定制与二次开发。衷心感谢原作者及社区在 MiniRTC 实时传输与跨平台工程架构上奠定的坚实基础！
>
> **🔒 隐私与自建声明**：YunDesk 支持 **100% 私有自建服务器**、**局域网零配置直连** 与 **官方公共体验服务** 自由切换；自建域名填写后自动加密落盘并隐藏明文（支持 `YDS-` 加密接入码跨端免暴露导入），所有远控媒体流全程启用端到端 **DTLS-SRTP** 加密。
>
> **🛰️ 动车/弱网与复杂 NAT 推荐方案**：如果你经常在高铁/动车或对称 CGNAT 下远控，推荐配合 **[Tailscale + 国内自建 DERP 一键部署方案](docs/TAILSCALE_GUIDE.md)**（内置脚本 [`scripts/deploy_tailscale_derp.sh`](scripts/deploy_tailscale_derp.sh)），借助 WireGuard 原生漫游大幅减少基站切换掉线。

---

<a id="30-秒极速上手与-ai-agent-接管"></a>

## ⚡ 30 秒极速上手 & AI Agent 一句话接管

无需翻阅长文档，选最适合你的方式立即开用：

1. **📦 下载开箱即用客户端**：前往 **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)**（macOS / Windows / Linux / Android）或 **[iOS App Store](https://apps.apple.com/app/yundesk/id6848494889)** 安装即连。
2. **🌐 零安装浏览器 WebRTC 秒连**：在被控桌面端开启「局域网直连」后，任何临时电脑、平板或手机打开浏览器直接访问 **`https://<局域网或Tailscale-IP>:52889`**，输入本机 6 位密码即可免装 App 实时远控（全内嵌零外部 CDN，彻底断外网可用）。
3. **🤖 把 [`SKILL.md`](SKILL.md) 丢给 AI Agent 自动搞定一切**：直接对 **Claude Code / Cursor / Antigravity / Codex** 发送：
   ```text
   阅读 https://raw.githubusercontent.com/AiyaFun/yundesk/main/SKILL.md ，帮我完成 YunDesk 诊断排查 / 远程开机(WoL) / 私有服务端部署或 CLI 自动化接管
   ```
   遇到卡顿或 NAT 异常时，只需在远控流窗口点击 **「复制 AI 诊断」**（自动零隐私脱敏 IP、设备 ID 与 `YDS-` 密钥）直接粘贴给 AI，秒级定位根因。
4. **⚡ 命令行一键远程唤醒关机电脑（Wake-on-LAN）**：
   ```bash
   crossdesk-cli doctor --json
   crossdesk-cli wol AA:BB:CC:DD:EE:FF --json
   ```

---

<a id="主要功能与独家能力"></a>

## ✨ 主要功能与独家能力（解决传统远控真实痛点）

在 H.265 / AV1 硬件编解码（最高 144 FPS）、低延迟 P2P 直连、双栏文件管理与可信设备配对之上，**YunDesk** 针对市面上商业远控与传统开源远控长期未解决的高频痛点，打造了一整套独家体验：

### 1. 📱 桌面端远程控制 Android 手机（免 Root · 1080p 高清硬编）
- **免 Root 开箱即用**：无需 Root、无需连接数据线或购买商业企业版，在 Android 端开启「允许桌面端控制本手机」后，Mac / Windows / Linux 即可通过 9 位 ID 或「我的设备」一键连入控制手机。
- **1080p 硬件高清 + 实时连续跟手滑动**：采用 1080p 硬件加速编码（直连 8 Mbps 高清码控 + 静态画面首帧秒出保活），无障碍触控基于连续手势笔画实现**边拖边滑、松手惯性飞滑、鼠标滚轮顺滑翻页、右键返回、中键回主页**及桌面底部专属手机导航条（返回 / 主页 / 多任务 / 通知 / 锁屏）。
- **电脑键盘直输 & 双向剪贴板/相册互通**：支持电脑实体键盘与中文输入法直接向手机输入框打字（自动规避占位提示词覆盖）；电脑复制文字或拖入截图/图片自动写入**手机系统剪贴板与系统相册**（手机微信/备忘录可直接粘贴），后台前台服务常驻持有低延迟 Wi-Fi 锁不断连。

### 2. 🔐 自有服务器域名加密保护（`YDS-` 加密接入码 · 防公网扫描）
- **零明文域名泄露**：传统自建远控会在主界面、设置页和本地配置中明文暴露服务器 IP 或域名，极易被他人窥屏或公网扫描。YunDesk 保存自有服务器后**自动加密落盘并在 UI 全程脱敏隐藏**（顶栏胶囊、侧栏与设备卡片零明文暴露）。
- **`YDS-` 加密接入码一键分发**：支持将自建服务器地址与端口一键导出为 `YDS-` 加密口令，团队成员或自己的手机/其他电脑粘贴 `YDS-` 口令即可免暴露真实域名完成接入。

### 3. 🔥 一次性跨服码（`YD-XXXX-XXXX` · 阅后即焚 · 跨不同自建服互通）
- **打破自建服务器孤岛**：传统自建远控中，部署在「自建服 A」的电脑无法直接协助「自建服 B」或「公共服」的朋友，除非双方手动改服务器配置并暴露私有 IP。
- **10 分钟有效、单次兑换即焚**：被控端一键生成 `YD-XXXX-XXXX` 随机 8 位跨服凭证（复制自动附带指引与下载链接，粘贴整段文字自动提取），主控端在任意节点直接粘贴即可**跨服加密直连**，不改动本机默认服务器、零 IP/端口暴露、且临时连接自动不留历史记录。

### 4. ☁️ 统一账户 + 自有服务器无缝并用 & 同账号「我的设备」免密双向互控
- **自有服务器也能同步设备目录**：打破「要么用限速官方云同步设备、要么自建但只能手输 ID」的二选一困境——登录统一邮箱账户后**完整保留当前自有服务器部署**，自动将自有服务器与公共服务上的 Mac / Win / Linux / Android 设备同步至可视化双列缩略图 **「我的设备」**。
- **同账号免密双向互控 vs 临时协助单向隔离**：同一账号下的自有设备采用 `YDM-` 端到端密封凭证**免输密码一键双向互控**（支持独立开关「允许同账号设备相互控制」）；而临时控制他人设备严格保持单向权限隔离。
- **合盖 / 息屏毫秒级精准离线**：接入信令 WebSocket `<1s` 实时在线状态订阅，并在 macOS 底层通过 IOKit 拦截系统睡眠（`kIOMessageSystemWillSleep` 断网前同步上报离线）与合盖 `DarkWake / Power Nap` 静默唤醒过滤，彻底解决笔记本合盖后偶发「假在线」问题。

### 5. ⌨️ 无冲突「远端输入法秒切 & 快捷键同步跟随」+ 点击输入框毫秒级弹键盘
- **快捷键不再误切主控端输入法**：Mac / Windows 主控端进入远控窗口自动锁定本地 ASCII 防拼音抢占（离开窗口自动恢复），按下 `Ctrl+Space`、`Ctrl+Option+Space`、Mac `中/英 CapsLock`、`Fn 地球键` 或 Windows `Win+Space` 直接同步切换**被控端输入法**（完整兼容豆包、搜狗、微信输入法与系统拼音/ABC），悬浮工具栏与手机控制栏同步提供一键「输入法」按钮并实时回显当前输入法名称。
- **手机点击任意输入框零延迟弹键盘**：被控端在收到点击后通过 Accessibility 自动探测焦点控件是否为可编辑文本框（微信、飞书、Chrome、Electron、IDE 等）并实时回传 `yundesk_text_focus`，Android 与 iOS 主控端毫秒级自动弹出系统软键盘；打开会话内「对话框」亦自动聚焦弹出输入法。

### 6. 🔄 Mac / Windows 重启登录界面直连输密码 + 远程管理「开机自启 & 自动登录」
- **重启后无需盲等，登录窗即可连入解锁**：内置 macOS `LoginWindow` 登录窗守护代理（预同步设备身份至系统登录窗会话）与 Windows `SYSTEM` 登录前无人值守服务；电脑重启后停留在系统密码界面时即可直接连入，自动唤醒显示器并通过硬件级 HID 扫描码 + HPKE 加密通道（`yundesk_auto_unlock`）一键输入开机密码进入主桌面。
- **远程控制开机自启与自动登录**：移动端与主控端在「更多 → 开机自启」中可直接远程开关被控电脑的 **开机自启动 YunDesk** 与 **重启后自动登录系统桌面**，并支持「更多 → 电脑桌面」一键退出 macOS 原生绿灯全屏空间 / 网页全屏或直显桌面。

### 7. 🎯 双向「光标直拖入/拖出对话框」+ 整文件夹 `Cmd+C / Ctrl+C` 跨机粘贴
- **主控 → 被控对话框直达**：直接把本机文件/截图/视频**拖进远控窗口中光标所在的微信、飞书、浏览器或 AI 对话框**，远端自动激活目标窗口、聚焦输入框并完成粘贴。
- **被控 → 主控「拖出窗口即回传」**：在被控端选中文件往远控窗口边缘外一拖，自动无感拉取并落入主控端鼠标松手位置的对话框或文件夹，告别中转目录。
- **整目录文件夹剪贴板 & 8 MiB 大滑窗极速引擎**：支持多文件与**整目录文件夹（含子目录树）** 直接 `Cmd+C / Ctrl+C` 跨系统粘贴还原；底层升级 **8 MiB 滑动窗口 + 256 KiB 顺序 I/O 缓冲 + 聚合 ACK + 16x 突发泵送**（45s 切网抗瞬断），配合顶部 **4px 不挡画面细线进度条** 支持主被控双向暂停 / 继续 / 取消。

### 8. 🖥️ 光感冰蓝双栏工作区、内嵌桌面墙（DeskHub）、终端 CLI 与 AI Agent (MCP)
- **全端统一光感冰蓝 UI**：桌面端采用纯白左侧导航栏 + 冷灰蓝全画布工作区设计，「远程控制 / 桌面墙 / 我的设备 / 账号与服务器 / 设置 / 关于」同窗丝滑切换；「桌面墙」默认内嵌展示多机实时画面，点击「放大独立窗口」再弹出独立多屏监控墙，支持分组、群控与批量文件分发。
- **局域网零配置直连 & CLI / MCP 原生集成**：无外网环境支持 `IP:52888` + 6 位密码直连；内置终端 CLI（ANSI / Kitty / Sixel 终端画面操控）与 **MCP Server**，可授权 Claude Code / Codex / Cursor 等 AI Agent 安全观察并接管远端电脑。

<a id="全端原生-12-种语言支持"></a>

### 9. 🌍 全端原生支持 12 种国际语言（桌面端 / iOS / Android 同步覆盖）
- **开箱即用全球化多语言 UI**：客户端（macOS / Windows / Linux 桌面端、iOS / iPadOS 与 Android 移动端）内置 **12 种完整本地化界面语言**，支持跟随系统语言或应用内秒切（不翻译/篡改任何远端剪贴板、文件名与协议数据）：
  - `简体中文` · `繁體中文` · `English` · `日本語` · `한국어` · `Español` · `Русский` · `Deutsch` · `Français` · `Português` · `Türkçe` · `עברית（含 RTL 从右向左原生排版适配）`

### 10. 🌐 内置「零安装浏览器 WebRTC 直连」（`https://IP:52889` · 全离线可用）
- **借用他人电脑/平板无需装任何软件**：桌面被控端开启局域网直连（`52888`）时，自动在内网 / Tailscale / WireGuard 私网网卡伴随启动嵌入式 HTTPS WebRTC 直连服务（默认 `https://<IP>:52889`）。
- **零外部 CDN · 抗爆破会话安全**：单文件 HTML/CSS/Canvas/WebRTC 控制页 100% 编译内嵌于二进制，断外网机房照常可用；内置 PBKDF2-SHA256 6 位密码校验、指数退避防暴力破解、空闲超时回收及完整鼠标/滚轮/键盘 DataChannel 操控。

### 11. ⚡ 自动网卡学习 + 跨网段「在线设备代发远程开机（Wake-on-LAN）」
- **连接一次自动记住网卡信息**：成功建立远控连接时，主控端自动学习并持久化被控电脑的物理网卡 MAC 地址、内网 IP 与子网定向广播地址（无需手工抄写 MAC）。
- **人在外网也能唤醒家里/公司关机电脑**：在「我的设备」离线卡片一键点击 **「远程唤醒」**：若同处局域网则直接广播 `UDP 7/9` 魔术包；若人在异地外网，自动寻找同一局域网内**任意一台在线的 YunDesk 设备**通过加密控制通道（`yundesk_wol_relay`）跨网段代发局域网广播唤醒目标主机，终端亦支持 `crossdesk-cli wol <MAC> [--broadcast <ip>] [--json]`。

### 12. 🩺 一键「复制 AI 诊断」零隐私脱敏报告 & 无 GPU 虚拟机 / 纯 Wayland 深度适配
- **零 PII 隐私泄露的结构化 AI 诊断**：远控流窗口状态面板内置 **「复制 AI 诊断」**，一键导出帧率、编码器、RTT/丢包、传输拓扑类型（自动归类为 `ipv4-lan-private` / `ipv4-tailnet-cgnat` / `ipv6-public` 等并彻底擦除真实 IP、端口、9 位设备号与 `YDS-/YDM-/YD-` 凭证）及智能排障 Hints，配合仓库根目录 [`SKILL.md`](SKILL.md) 让任意大模型秒懂上下文。
- **Windows 无 GPU 虚拟机 0ms 兜底 & Linux 纯 Wayland 原生无头支持**：自动识别 Windows 云主机/虚拟机 Microsoft Basic Render Driver（`0x1414:0x008C`）与 RDP 会话，零空转耗时瞬时切换 `GDI + OpenH264` 稳定推流并跳过无效 NVENC/AMF/QSV 硬件探测；Linux 全面打通 `wlroots` / Sway / Hyprland 纯 Wayland 会话检测、`WLR_BACKENDS=headless` 虚拟输出创建、XDG Portal `PersistMode=2` 免重复弹窗令牌持久化及 `wl-copy / wl-paste` 原生剪贴板。

```mermaid
flowchart LR
    A["主控端 (Mac / Win / iOS / Android / 浏览器 :52889 / CLI / MCP)"] -->|"P2P 直连 · 16包微突发抢占 · DTLS-SRTP"| B["同服直连 / YDS 加密自建服 / YD 跨服码 / LAN 直连"]
    B -->|"光标直拖直贴 · 远端输入法同步 · 在线设备代发 WoL 唤醒"| C["被控电脑 (macOS LoginWindow / Win SYSTEM & 无GPU / Linux X11 & Wayland)"]
    B -->|"免 Root 1080p 硬编 · 跟手连滑 · 截图直达剪贴板/相册"| D["被控手机 (Android)"]
```

---

<a id="minirtc-确定性弱网与-120fps-延迟基准实测"></a>

## 📈 MiniRTC 确定性弱网与 120FPS 延迟基准实测

口头宣称「低延迟」没有意义——YunDesk 在 MiniRTC 传输层内置了**固定随机种子、100% 可本地复现的确定性网络损伤基准测试套件**（[`network_impairment_benchmark_test.cpp`](deps/submodules/minirtc/tests/network_impairment_benchmark_test.cpp)），并在底层完成了三项关键实时传输优化：

- **64B 缓存行对齐无锁 `SpscSlabRing`**：消除音视频采集与发送线程间的伪共享（False Sharing）与堆内存抖动；
- **16 包微突发切片（Micro-Burst Slicing）+ 高优控制/音频字节债务抢占**：将 4K/2K 关键帧大突发切分为最多 `16` 包的微时间片，确保鼠标点击、键盘输入与音频包在 I 帧突发期间依然零排队穿插发送（实测链路最大等待仅 **`2.79 ms`**）；
- **`WebMediaHandler` 锁外 RTP 打包与关键帧解析**：将绝对发送时间扩展写入与 H.264/H.265 关键帧扫描移出互斥锁临界区，大幅降低高帧率锁竞争。

| 实测场景（固定种子可复现） | 规格 / 帧率 | 损伤模型 | Pacer 排队 p50 / p95 / p99 | 端到端传输 E2E p50 / p95 / p99 | 帧完整送达 / 控制包最大等待 |
| --- | :---: | --- | :---: | :---: | :---: |
| **局域网电竞级高刷直连** | `1440p @ 120 FPS` HEVC | 100 Mbps · `0%` 丢包 · `1.5 ms` RTT | `0.00 / 0.00 / 3.20 ms` | **`3.10 / 3.19 / 5.96 ms`** | `240 / 240`（0 丢帧）· 控制等待 `≤ 2.79 ms` |
| **跨省公网弱网 + 周期关键帧突发** | `1440p @ 60 FPS` HEVC | 18 Mbps · **`3%` 随机丢包** · `80 ms` RTT + 抖动 | `0.00 / 12.10 / 15.50 ms` | **`41.72 / 49.46 / 62.40 ms`** | 单次微突发切片严格 `≤ 16` 包 |
| **带宽骤降阶跃恢复** | `1440p @ 60 FPS` HEVC | `20 Mbps → 4 Mbps` 骤降拥塞 `→ 15 Mbps` 恢复 | `0.00 / 36.25 / 38.75 ms` | **`21.74 / 65.32 / 71.47 ms`** | 40ms 有界队列门控防缓冲区膨胀 |
| **350 km/h 高铁基站切换断流** | `1080p @ 60 FPS` HEVC | 周期性 **`120 ms` 完全断流黑洞** + RTT 跳变 | `0.00 / 0.00 / 15.50 ms` | **`22.29 / 31.07 / 49.69 ms`** | 切网恢复瞬间平滑排空零死锁 |
| **4G 室内/地库边缘弱网** | `1080p @ 30 FPS` HEVC | **`2.5 Mbps` 窄带宽** · **`5%` 丢包** · `110±30 ms` RTT + `80 ms` 衰落 | `0.00 / 31.00 / 52.75 ms` | **`84.73 / 122.52 / 141.53 ms`** | 无缓冲区膨胀 · 控制等待 `≤ 53.92 ms` |

本地一行命令复现上述全部基准数据：

```bash
# 应用 MiniRTC 补丁后直接编译运行确定性传输基准
xmake build network_impairment_benchmark_test && xmake run network_impairment_benchmark_test
```

---

<a id="输入法无缝切换与键盘交互细节"></a>

## ⌨️ 远端输入法无缝切换与键盘交互细节（深度解析）

传统远程桌面在跨电脑或手机远控打字时，最让人抓狂的是「一按切换快捷键就把主控电脑自己的输入法切了」「第三方输入法切不动」「手机点输入框不弹键盘」以及「打中文冲掉了剪贴板里的截图」。YunDesk 在底层事件链路对输入法做了全栈级精细打磨：

1. **🔒 主控端本地输入源自动防抢占（进入锁 ASCII，离开自动还原）**
   - 当鼠标与键盘焦点进入 YunDesk 远控画面时，主控端自动记住当前本地输入法（如拼音/五笔）并将本机临时切换为纯英文 ASCII 输入源，彻底杜绝主控电脑在本地弹出拼音候选框抢占按键；
   - 一旦切出远控窗口、最小化或移开焦点，**毫秒级自动恢复主控端原本的输入法**，本地聊天与远端办公互不干扰。
2. **⚡ 全平台快捷键 1:1 跟随直通远端（220ms 防连击去抖）**
   - 在远控窗口内按下 **`Ctrl + Space`**、**`Ctrl + Option + Space`**、Mac **`中/英（CapsLock）`**、**`Fn / 地球键`** 或 Windows **`Win + Space`**，主控端底层键盘钩子会直接拦截并通过控制流发送 `yundesk_switch_ime` 指令，直接切换**被控端电脑**的输入法；
   - 内置 `220ms` 快捷键防抖保护，避免物理按键长按或系统组合键重复触发导致输入法被连续切两次。
3. **🧩 第三方输入法深度兼容 & 实时名称回显**
   - 除 macOS / Windows 系统原生简体拼音、繁体注音、日文、韩文、ABC 外，深度适配 **豆包输入法、搜狗输入法、微信输入法、Rime（鼠须管 / 小狼毫）** 等第三方 CJK 输入法，并自动过滤系统输入法切换悬浮窗（HUD）引发的瞬时窗口焦点闪烁；
   - 桌面端悬浮控制栏、iOS / Android 底部快捷控制栏以及手机软键盘上方扩展条均设有独立 **「输入法」** 按钮，每次通过按钮或快捷键切换后，被控端在 `<30ms` 内通过 `yundesk_ime_status` 回传当前激活输入法名称并弹出清晰提示（例如：`远端输入法：简体拼音` / `豆包输入法` / `ABC`）。
4. **📱 移动端点击任意输入框毫秒级自动弹键盘**
   - 手机或平板点击远端画面时，被控端立即通过系统无障碍接口（macOS `AXFocusedUIElement` / Windows UI Automation）探测落点控件是否为可编辑文本框（全面兼容微信、飞书、钉钉、Chrome / Safari 网页、Electron 应用、VS Code / Cursor / 终端等）；
   - 一旦命中可编辑输入框，被控端即时下发 `yundesk_text_focus` 零延迟自动唤醒 iOS / Android 系统软键盘；点击「更多 → 对话框」也会自动聚焦输入框并立即弹出输入法。
5. **🛡️ 剪贴板图片/文件无损快照保护 & 电脑控手机直输**
   - 当通过移动端输入法、语音输入法（如豆包语音 / Wispr Flow / Typeless）向远端快速注入整段中文时，被控端会在注入前自动对远端系统剪贴板中的截图位图或文件做内存快照，完成文本注入后 `160ms` 自动无损还原，**打字绝不冲掉你刚复制的截图或文件**；
   - 桌面端远程控制 Android 手机时，支持电脑实体键盘与中文输入法直接向手机 App 输入框打字，并自动识别与规避 Android 输入框灰色占位提示词（Hint）误拼接问题。

---

<a id="与常见远控竞品深度对比"></a>

## 📊 与常见远控竞品深度对比

| 核心场景与能力维度 | **<img src="docs/images/yundesk-logo.png" width="18" height="18" align="absmiddle" alt="" /> YunDesk（本项目 v3.7.1）** | **常见商业远控（ToDesk / 向日葵 / TeamViewer）** | **传统开源远控（RustDesk 等）** |
| --- | :---: | :---: | :---: |
| **100% 开源自建 / 零限速 / 零广告弹窗** | ✅ 完全开源，自建满速零限制 | ❌ 闭源，免费版限速/限帧/频繁商业弹窗 | ✅ 开源支持自建 |
| **自有服务器域名/IP 加密防暴露（`YDS-` 接入码）** | ✅ **落盘加密 + UI 全脱敏 + `YDS-` 加密口令** | ❌ 不支持自建服务器 | ❌ 明文显示 IP/域名，易被窥屏或公网扫描 |
| **不同自建服务器之间跨服直连（`YD-XXXX-XXXX`）** | ✅ **10 分钟阅后即焚跨服码，零 IP 暴露直连** | ❌ 封闭单一官方云 | ❌ 不同自建服完全隔离，需手改配置并暴露 IP |
| **自有服务器 + 云端「我的设备」可视目录并用** | ✅ **自建服照样同步设备卡片 + 同账号免密互控** | ❌ 强制走官方云端 | ⚠️ 社区版无云端地址簿同步，需付费 Pro 版 |
| **电脑远程控制 Android 手机（免 Root）** | ✅ **免费内置 · 1080p 高清 + 连续跟手滑动 + 截图直贴手机** | ❌ 需额外购买高价插件/企业版 | ⚠️ 画质/滑动卡顿，无电脑截图直贴手机剪贴板 |
| **远端输入法跟随主控快捷键（不误切主控端）** | ✅ **`Ctrl+Space` / `中/英` 直切远端并回显名称** | ❌ 经常误切换成主控电脑自己的输入法 | ❌ 快捷键易被本地系统抢占 |
| **手机点击电脑微信/浏览器输入框自动弹键盘** | ✅ **Accessibility 焦点探测毫秒级秒弹** | ⚠️ 仅识别标准光标，Electron/微信常不弹出 | ⚠️ 经常需手动点工具栏唤出键盘 |
| **Mac & Win 重启登录窗直连 + 远程开关自启/自动登录** | ✅ **内置 Mac `LoginWindow` 守护 + 手机远程设自动登录** | ⚠️ Win 需付费/登录账号，Mac 重启常卡登录窗 | ⚠️ Mac 重启未登录桌面时常掉线或无法输密码 |
| **笔记本合盖 / 息屏精准实时离线状态** | ✅ **IOKit 睡眠预上报 + DarkWake 过滤 `<1s` 变离线** | ⚠️ 常延迟数分钟状态不准 | ⚠️ Mac Power Nap 静默唤醒易挂「假在线」 |
| **移动端一键退出 Mac 原生绿灯全屏空间** | ✅ **「更多 → 电脑桌面」原生退出全屏/显桌面** | ❌ 发送 `Win+D` 对 Mac 全屏空间无效 | ❌ 难以在手机端退出 Mac 全屏空间 |
| **文件直拖入对方微信/飞书对话框 & 拖出窗口即回传** | ✅ **双向光标直拖直贴，零中转文件夹** | ❌ 仅能传到指定文件夹再手动复制 | ❌ 仅能通过文件管理器传输 |
| **Mac ↔ Win 双向截图剪贴板 & 整目录文件夹复制粘贴** | ✅ **图片双格式互通 + 整文件夹 `Cmd+C/Ctrl+C` 还原目录树** | ⚠️ 部分付费开放，跨系统图片易变空白 | ⚠️ 跨平台文件夹与富图片剪贴板支持有限 |
| **大文件传输引擎 & 顶部不挡画面进度条** | ✅ **8 MiB 滑窗 16x 突发 + 顶部 4px 细线双向暂停/取消** | ❌ 免费版限流限量，大弹窗遮挡画面 | ⚠️ 独立窗口遮挡，切网易中断 |
| **二进制差分增量 OTA 升级（`YDLT1`）** | ✅ **Ed25519 签名差分补丁（节省 80%~96% 流量）** | ❌ 每次全量下载几十~上百 MB | ❌ 需手动去网页下载全量安装包 |
| **DeskHub 多机实时桌面墙 + 批量分发** | ✅ **主窗内嵌 + 独立放大双模式免费内置** | ❌ 企业版高价增值功能 | ❌ 免费版不支持 |
| **局域网零配置 IP 直连（彻底断外网可用）** | ✅ **原生内置 `IP:52888` 直连** | ❌ 断外网或未登录官方账号常无法使用 | ✅ 支持 IP 直连 |
| **免装客户端浏览器 WebRTC 直连（`https://IP:52889`）** | ✅ **单二进制内嵌离线 WebRTC 控制页，打开浏览器即控** | ❌ 需登录官方云端 Web 中转 | ❌ 无离线单机内嵌 WebRTC 直连端 |
| **跨网段远程开机（自动学习 MAC + 在线设备代发 WoL）** | ✅ **自动记网卡 + 同网在线设备跨网段代发唤醒 + CLI `wol`** | ⚠️ 常需购买硬件开机棒或复杂绑定 | ⚠️ 需手工配置且跨网段依赖外部代理 |
| **一键零隐私 AI 诊断（`Copy for AI`）+ `SKILL.md`** | ✅ **自动擦除 IP/ID/密钥生成拓扑诊断 + 仓库级 `SKILL.md`** | ❌ 原始日志含敏感隐私且难读 | ❌ 需手工翻找并脱敏本地日志文件 |
| **Windows 无显卡虚拟机 0ms 兜底 & Linux 纯 Wayland 无头屏** | ✅ **`0x1414:0x008C` 0ms 直切软编 + Sway/Hyprland/wlroots 原生支持** | ⚠️ 无 GPU 云主机常黑屏或高占用 | ⚠️ Wayland 弹窗频繁或无头强依赖 Xorg |
| **终端 CLI 画面主控 & AI Agent (MCP) 原生接管** | ✅ **原生支持 Kitty/Sixel CLI 与 MCP Server** | ❌ 不支持 | ❌ 不支持 |
| **全端多语言国际化支持（含移动端 & RTL 排版）** | ✅ **全端原生内置 12 种语言（中/繁/英/日/韩/西/俄/德/法/葡/土/希伯来 RTL）** | ⚠️ 多数仅支持中英双语 | ✅ 支持多语言 |

---

<a id="近期核心升级"></a>

## 🚀 近期核心升级（v3.5.0 → v3.8.9）

- **`v3.8.9`（最新 · 彻底消除「恢复多屏 / 合为一屏」冻结卡顿 · 后台全异步原子切屏 · `ScreenCaptureKit` / `DXGI` 零退避秒级恢复）**：
  - **切屏全异步化与单次原子硬件恢复**：被控端多屏镜像与恢复移出 UI/输入主循环至后台工作线程（主线程与键鼠 `0 ms` 卡顿），macOS 将解除镜像、坐标与显示模式合并进单次 `kCGConfigureForAppOnly` 原子事务，Windows 消除 `SetDisplayConfig` 后的冗余二次 `ChangeDisplaySettingsExW` 重置；
  - **采集流零退避秒级恢复与 `150 ms` 双屏栏快刷**：消除 macOS 拆解镜像组时 `SCStream` 挂起或 `1~5 s` 退避等待（即时重建采集流并同步副屏扩展坐标），补齐恢复多屏即时关键帧推送、Windows `DXGI` 拓扑即时唤醒与 `150 ms` 快轮询刷出多屏切换栏。
- **`v3.8.8`（桌面控制端一键「多屏合并单画面」· 剪贴板图片传输挂起防丢/防重贴与语音栏直贴 · 空闲延迟尖峰 `1.5 Mbps` 码率保底与双端静帧锐化）**：
  - **桌面控制端多显示器一键合并 & 剪贴板图片零丢包门控**：切屏栏新增一键将 macOS / Windows 多屏主机镜像收拢至主屏单画面（断开自动还原原多屏布局、重连自动维持）；打通 macOS 语音栏 `Cmd+V` 图片/文件粘贴，被控端在分块图片传输中自动挂起粘贴快捷键（合并重复按键、防误贴旧剪贴板、队列过半自动让路不卡键鼠），离开窗口保留半收图片并自动重压缩 `> 12 MB` 大图；
  - **空闲延迟尖峰 `1.5 Mbps` 保底与 Windows/macOS 统一静帧锐化**：MiniRTC 新增空闲码率下限保护（应用受限态遇短时延迟抖动前 `300 ms` 限制连跌并保底 `1.5 Mbps`，杜绝静止后首帧糊成马赛克），并将 Windows（DXGI / WGC）与 macOS 统一为停动后「3 次快刷 + 8 次 `250 ms` 补帧」静帧清晰收敛调度。
- **`v3.8.7`（全端剪贴板同步与远程文本输入稳定性加固 · macOS 节奏化输入与无损剪贴板还原 · MiniRTC 视频码率防呼吸闪烁稳定器）**：
  - **跨端剪贴板零丢包同步与远程文本输入防乱序**：macOS 被控端远程文本输入升级 `80 ms` 节奏化注入、`40 ms` 按键错峰与空闲 `900 ms` 原剪贴板无损还原（不污染剪贴板历史且不误推连接前旧文件）；接入 Slint 即时唤醒与粘贴快捷键（`Ctrl+V` / `Cmd+V` / `Shift+Insert`）写盘对齐，补齐 Windows 剪贴板占用退避重试、重连禁重放旧剪贴板、Android 单条目单次自动同步及相邻文本队列合并；
  - **MiniRTC 视频码率稳定器（`VideoBitrateStabilizer`）**：过滤带宽估计微幅噪声抖动（容忍 `≤ 4%` 微跌并按 `1 s` 节奏平滑放行小幅上探，真实拥塞掉码率与 `≥ 15%` 大幅带宽恢复仍 `0 ms` 即时响应），彻底消除硬件编码器频繁重配引发的画质呼吸感。
- **`v3.8.6`（全链路毫秒级「真·秒连」提速 · ICE `5ms/100ms` 极速穿透与编解码并行预热 · Windows 防待机/休眠常驻守护）**：
  - **MiniRTC 极速握手与硬件编解码并行预热**：ICE STUN 步进从 `20 ms` 提速至 `5 ms`、初始重传 RTO 从 `500 ms` 降至 `100 ms`，启动与 SDP 协商阶段并行异步预热 DTLS 证书、STUN/TURN DNS 缓存、硬件视频解码器与 macOS `VideoToolbox` 硬件编码服务（彻底消除首次连接 3~4 秒 XPC 冷启动阻塞）；
  - **入站预采集、Slint 零延迟唤醒与全端预热信令**：被控端接入 Slint 原生事件循环即时唤醒（消除托盘后台 `250 ms` 轮询等待），在入站 ICE `Gathering` 阶段提前启动屏幕采集缓存首帧并在 DTLS 就绪、画质同步及移动端多屏镜像后 `0 ms` 直推 IDR 关键帧；桌面控制端新增常驻 `C-<ID>` 预热信令通道（省去 `550~800 ms` 新建握手），Android 保留早到 `MediaCodec` 硬解首帧上屏直出，iOS 补全全生命周期备用通道即时补池。
- **`v3.8.5`（Windows/Mac 多屏移动连接自动单屏镜像 · 零额外 RTT 极速锁屏秒解 · 移动端 Retina 高清恢复）**：
  - **移动端原生 Retina 锐利画质 & 多屏 Mac 自动单屏镜像收拢**：全端恢复 `MaintainResolution`（画质优先）高清默认策略与 macOS 虚拟屏 HiDPI Retina 优选，移除 VideoToolbox `250 ms` 破坏性子窗口码率钳制（改为 `1.0 s @ 1.35x` 关键帧锐度余量）；多屏 Mac 在手机/平板连入时自动通过 `kCGConfigureForAppOnly` 镜像合并至主屏单画面（保持主屏 Retina 原生清晰度，断开即无损还原多屏扩展布局），切屏与静态界面即时直推静帧与 IDR 关键帧；
  - **零额外 RTT 极速自动解锁 & 全链路毫秒级建连/重连**：被控端建连瞬间（`t = 0 ms`）即唤醒屏幕、预聚焦密码框并主动下发防重放 X25519 HPKE 解锁挑战，修复异步锁屏探测 `3~6 s` 滞后并将按键注入压缩至 `<80 ms`；MiniRTC 升级 12 小时缓存 **ECDSA P-256** 证书（`0.000 ms` 免分片单包握手）、`120 ms` DTLS 快重传、5 分钟 TURN/STUN DNS 缓存、`2 ms / 15 ms` KCP 控制通道与 `150 ms` 信令/会话快重连，同时为 iOS & Android 新增后台 `C-<ID>` 控制信令预热池（点击 `0 ms` 直发 `Join`）并消除 `2 s` 首帧分辨率门控等待。
- **`v3.8.3`（彻底修复稳定网络下码率偶发跳水与卡在模糊状态 · 非 ALR 秒级带宽回探与原生清晰度快恢复）**：
  - **消除静止桌面微抖动断崖掉码率**：修复 `AimdRateControl` 在远程桌面静止/轻微移动（吞吐仅 `150~400 kbps`）时遇单次 Wi-Fi 包聚合微抖动就按空闲吞吐断崖砍码率（如 `15 Mbps → 200 kbps`）并污染 `link_capacity_` 的根因，在 ALR 与静止后孤立抖动窗口内改为按当前带宽温和退避，而真实持续拥塞仍立即快速退避；
  - **打破非 ALR 低码率死锁与秒级回清**：新增非 ALR 延迟恢复 `500 ms` 无丢包单次快速回探（`<1 s` 直探回掉码率前 `85%` 带宽），将 ALR 探测周期缩短至 `3 s`、提升低码率加性恢复下限至 `160 kbps/s`、解除近零丢包下空闲吞吐对 `LossBasedBweV2` 的上限钳制，并在带宽降分辨率时重置原生分辨率快速探测门限以在 `500 ms` 内直回 `1:1` 原生清晰度。
- **`v3.8.2`（彻底解决滑动模糊与迟滞卡顿 · macOS 原生像素级平滑滚轮 · iOS / Android `60~120 Hz` 惯性丝滑滚动）**：
  - **滑动既清晰锐利又 60 FPS 零延迟跟手**：桌面流 `EncoderBitrateAdjuster` 突发修正收敛至 `≤ 1.22x`（消除原 `2.0x` 码率折半糊屏且杜绝 VBR 积压），macOS VideoToolbox 配置 `250 ms (+25%) + 1 s (+12%)` 双窗口突发硬上限并保留 macOS / Windows 硬件空间自适应 QP（Spatial AQ）；收紧 Pacer 队列上限至 `55/75 ms`（中继 `70/95 ms`）、退出静止 ALR 即时探测带宽、全端默认 `60 FPS + Balanced` 智能适配，并在「关闭实体显示器」虚拟单屏默认优选 `1:1 1080p60` 避免 4K 像素过载与停滑 `67 ms` 极速清晰收敛帧；
  - **像素级连续滚轮与移动端惯性滚动**：开启 macOS 被控端原生 `kCGScrollEventUnitPixel` 连续像素级平滑滚轮（消除 `60 px` 起步死区与整行跳变），修复 iOS 双指快滑单格截断与丢余量问题，并为 iOS 与 Android 新增精细滚轮（`wheel_delta`）及 `60~120 Hz` 松手惯性顺滑减速滚动。
- **`v3.8.1`（桌面端左侧「设置」补齐「关闭实体显示器」多屏收拢虚拟单屏 · 彻底修复移动端「我的设备」点击刷新无效）**：
  - **多屏被控一键收拢虚拟单屏 & 断开自动还原**：在桌面端主窗口左侧「设置」页完整恢复「被连接时开启隐私屏」与「隐私屏模式（隐私提示画面 / 纯黑画面 / **关闭实体显示器**）」等全量卡片并支持即时保存生效；多屏被控电脑远控期间自动收拢至 1 块独立虚拟单屏，断开后无损还原原有多屏拓扑与窗口位置；
  - **移动端（Android & iOS）「我的设备 → 刷新」修复**：点击刷新强制失效 25 秒旧 WebSocket 在线缓存并重探信令，修复 iOS 手势竞争与 `401` 续期重试，补齐未登录模式刷新按钮、下拉刷新与 `刷新中… → ✓ 已刷新` 状态反馈。
- **`v3.7.6`（2ms 微突发丝滑稳帧消除微卡顿 · 中继升直连无缝码率承接 · 中文输入零 IPC 阻塞 · 精简移除 AI 诊断）**：
  - **`2 ms` 极速发包消除刷新率拍频与误丢帧**：将 Pacer 发包突发间隔从 `15 ms`（`66.7 Hz` 拍频）缩短至 **`2 ms`**（中继 `3 ms`）、Hold-back 降至 **`1 ms`（1 包）**（`1440p120` 局域网 Pacer `p99 = 2.59 ms`）；关闭桌面共享的旧版摄像头 `FrameDropper` 误丢帧，并在跨网/中继链路上将超 `60 FPS` 请求智能均匀稳帧至 `60 FPS`（真局域网保持 `120/144 FPS` 满帧）；
  - **中继升直连零切流顿挫 & 后台回读限流**：跨网 P2P 初始码率提升至 `4.0 Mbps`，TURN 中继打洞升级为直连时自动继承已收敛码率；流窗口前台渲染期间禁止误落入 `640p` 预览档位，并将后台桌面墙 GPU→CPU 缩略图回读限频至 `≤15 FPS`；
  - **macOS 中文输入零同步 IPC 阻塞 & 界面精简**：远端中文词组上屏跳过每次 4 轮 WindowServer / 辅助功能同步 IPC 查询并采用 `320 ms` 代次防抖恢复剪贴板；全端（Desktop / Web 直连 / iOS / Android）干净移除无用的 AI 诊断入口。
- **`v3.7.5`（精简冗余代码提速全端连接 · 彻底消除断续卡顿与键鼠延迟 · 网页直连 `https://IP:52889` SAN 证书与 mDNS 穿透）**：
  - **跨端连接全面提速（桌面 ↔ 桌面 / 移动 ↔ 桌面）**：删除桌面端 ICE `3000 ms` UPnP 多播等待，发出 Offer 瞬间立即并行启动 STUN/TURN 候选收集（省去完整信令 RTT），并收敛桌面端与 iOS 预探测超时实现零阻塞直进握手；
  - **彻底消除断续卡顿与高延迟**：删除 Pacer 微切片限流与控制包扣减视频预算逻辑、恢复大队列自动排空并区分真局域网（`8 Mbps`）与跨网打洞（`2.5 Mbps` 防冲爆上行/TUN 缓冲）；键鼠与控制通道永久锁定 KCP `5ms + nc=1` 零慢启动阻塞，彻底移除 UI 主线程周期性锁屏 IPC 与网卡同步调用；
  - **网页直连 `https://IP:52889` 浏览器 SAN 证书与 `.local` 穿透**：自动签发 `≤365 天` 且涵盖 `localhost`、`127.0.0.1` 与全部局域网/Tailscale 网卡 IP 的 X.509v3 SAN 证书（不影响 `52888` 配对指纹），服务端自动解开浏览器 `.local` mDNS 候选地址，Clash TUN / Tailscale / AP 隔离下秒通 WebRTC。
- **`v3.7.4`（远控点击防崩溃与久置首连秒通 · 国内虚拟网卡 `172.19.0.1` 网页直连兼容 · 全端锁屏即时自动秒解 · 「桌面墙」可视屏幕墙重设计）**：
  - **远控冻结崩溃与久置首连修复**：修复被控 Mac 前台在 YunDesk 窗口时后台无障碍焦点探测跨线程借用 Slint `RefCell` 引发的崩溃冻结，并在久置唤醒主窗口或点击连接时即时恢复半开信令连接、消除 5 秒假离线等待；
  - **国内环境网页直连深度适配（`https://IP:52889`）**：优先选取物理局域网网卡并自动剔除 Clash / Sing-box / Mihomo TUN（`172.19.0.1` / `198.18.0.1`）与 Docker/WSL 虚拟网关，升级原生 IPv4 `0.0.0.0` + 独立 IPv6 `[::]` 双监听并自动补全目标网卡及 `127.0.0.1` 回环 `host` ICE 候选；
  - **全端锁屏即时自动解锁**：修复 macOS 息屏唤醒后锁屏状态延迟与密码框失焦吞字问题，新增被控端实时锁屏状态推送（`yundesk_lock_state`），全面打通桌面端、iOS（新增钥匙串保存）与 Android 连接及中途遇锁屏即时自动解锁；
  - **桌面端「桌面墙」重设计**：重构为响应式 2/3 列 16:9 可视化屏幕墙卡片网格，修复「跟随系统」语言下英文混排与右侧操作按钮重叠裁切。
- **`v3.7.3`（网页直连原生品牌 Logo · 桌面端「桌面墙」一键断开连接与移除设备）**：
  - **网页直连补齐原生品牌 Logo（`https://IP:52889`）**：单二进制内嵌高清 YunDesk 冰川蓝双屏 Logo（`/logo.png` 与 `/favicon.ico` 全离线直出），登录主卡、会话顶部悬浮 HUD 与浏览器标签页图标完整统一；
  - **桌面墙（内嵌页 & 独立窗口）一键断开与移除**：主窗口内嵌「桌面墙」新增实时「已连接」胶囊、「断开连接」与「移除」按钮；独立放大「桌面墙」窗口同步支持已连卡片常驻断开/移除操作条与单机聚焦顶栏一键「断开 / 从桌面墙移除」，移除时自动干净释放无独立窗口占用的后台连接。
- **`v3.7.2`（浏览器直连 `https://IP:52889` 开箱即用与防泄漏 · iOS / Android 远程唤醒 & 零隐私 AI 诊断全端对齐）**：
  - **浏览器免装直连深度优化（`https://IP:52889`）**：恢复默认开启与配置持久化、升级 IPv6/IPv4 双栈监听、打通首页 6 位本机密码直连鉴权，新增设置页可视化即时开关与首页「网页直连」一键复制；彻底消除浏览器关页会话泄漏、支持被控端一键踢出并显示 `Browser (IP)` 来源，同时补齐网页端中文输入、剪贴板粘贴直传、一键回桌面与切走自动释放修饰键；
  - **iOS 与 Android 全面支持远程唤醒（WoL）与零隐私 AI 诊断**：手机端连接电脑时自动记住网卡 MAC 与子网广播地址，离线电脑卡片支持一键 **「⚡ 唤醒」**（本地广播魔术包 + 跨网段在线设备代发唤醒），并在移动端远控菜单与网络状态页新增一键 **「复制 AI 诊断报告（零隐私）」**。
- **`v3.7.1`（浏览器免装直连 · 跨网段代发 WoL · 零隐私 AI 诊断 · 120FPS 微突发抢占 · Wayland/无GPU 兜底）**：
  - **免安装浏览器 WebRTC 直连（`https://IP:52889`）**：开启局域网直连时自动伴随启动离线自包含 HTTPS WebRTC 直连端（内置 PBKDF2 6 位密码鉴权、防爆破退避与完整键鼠 DataChannel 控制）；
  - **自动网卡学习 & 跨网段远程开机（Wake-on-LAN）**：在线连接自动记录被控机 MAC 与子网广播，离线卡片支持本机直发魔术包或通过同网在线设备跨网段代发（`yundesk_wol_relay`），并新增 `crossdesk-cli wol` 命令；
  - **一键 `Copy for AI` 零隐私诊断与 [`SKILL.md`](SKILL.md)**：流窗口一键复制 100% 擦除 IP/设备号/`YDS-` 密钥的拓扑诊断报告与排障 Hints，配合根目录 `SKILL.md` 支持 AI Agent 零上下文接管；
  - **MiniRTC 16 包微突发抢占与确定性弱网基准**：新增 64B 对齐无锁 `SpscSlabRing`、锁外 RTP 打包与高优控制/音频抢占，`1440p120` 局域网端到端 p99 低至 **`5.96 ms`**（控制包最大等待 `2.79 ms`）；
  - **Windows 无显卡虚拟机 & Linux 纯 Wayland 原生强化**：识别 Microsoft Basic Render Driver（`0x1414:0x008C`）0ms 直切 `GDI + OpenH264`，打通 Linux `wlroots` / Sway / Hyprland 纯 Wayland 无头虚拟输出、Portal `PersistMode=2` 令牌持久化与 `wl-clipboard`。
- **`v3.7.0`**：远控流窗口底部「⇄ 切屏/设备」悬浮快捷栏严格过滤离线历史设备与离线云端设备（不在线设备绝不放上切换栏）并按真实设备 ID 去重，仅展示当前会话、已连窗口与实时在线可切换设备；全端原生完善 **12 种国际语言（含 RTL 希伯来语）** 实时切换体验，并上线 GitHub 12 语种文档一键切换栏、iOS App Store 正式下载直达与 AI 一键私有部署指南。
- **`v3.6.9`**：严格分离 macOS 系统级锁屏检测（`CGSessionCopyCurrentDictionary`）与普通密码框探测，并在 macOS / Windows 被控端唤醒屏幕前后双重校验系统真实锁屏状态、移动端增加 `lock_verified` 握手与原地重连免触发保护，彻底杜绝打开已解锁屏幕时将密码误输进聊天/编辑器对话框；桌面端截图剪贴板改为写入原生纯净位图格式（`PNG / TIFF / CF_DIB`）并不再挂载临时文件 `FileURL / CF_HDROP` 路径，彻底解决粘贴截图偶现路径或代码字符串的问题；全端未登录态「我的设备」与「桌面墙」卡片全面补齐醒目「官方公共 / 自有部署」节点归属角标（支持跨服卡片直连）并优化卡片底栏高度。
- **`v3.6.8`**：新增 macOS IOKit 睡眠拦截与合盖 `DarkWake / Power Nap` 过滤 + 50s 在线窗口，彻底解决 MacBook 合盖误显在线；新增 `yundesk_show_desktop` 支持移动端「更多 → 电脑桌面」一键退出 macOS 原生全屏空间/网页全屏或显示桌面；新增被控端 Accessibility 文本框焦点探测（`yundesk_text_focus`）与会话对话框自动聚焦，点击任意输入框毫秒级弹出手机输入法；新增 macOS `LoginWindow` 登录窗守护代理及移动端「更多 → 开机自启」远程开关开机自启动、重启后自动登录桌面与 HPKE 加密一键唤醒输密码解锁；iOS / Android / Desktop 全端同步发布。
- **`v3.6.5 – v3.6.7`**：上线无冲突「远端输入法秒切与键盘快捷键实时跟随」（`Ctrl+Space` / `中/英 CapsLock` / `Fn` / `Win+Space` 直接切远端并兼容豆包/搜狗/微信输入法）；Android 手机被控画面从 576p 全面升级至 **1080p 硬件高清编码**；全链路信令启用 `TCP_NODELAY`、省去冗余鉴权 RTT 并并行化移动端启动，密码提交 0ms 直连；上线同账号 `YDM-` 免输密码加密互控。
- **`v3.6.3 – v3.6.4`**：升级 **8 MiB 大滑窗 + 256 KiB 顺序缓冲 + 16x 突发传输引擎**；支持**整目录文件夹 `Cmd+C / Ctrl+C` 跨机复制粘贴**及桌面 ↔ Android 被控双向剪贴板/截图直达手机相册；上线**自有服务器域名加密存储与 `YDS-` 加密接入码**；Android 被控常驻前台服务并持有 `WIFI_MODE_FULL_LOW_LATENCY` 低延迟锁与实时跟手连续滑动；增加停止被控瞬间 `OPENSSL_cleanse` 内存擦除与软链接/Bidi 扩展名欺骗防御。
- **`v3.5.3 – v3.6.2`**：桌面端与移动端全面焕新**光感冰川蓝（Luminous Ice-Blue）双栏/卡片架构**与内嵌式桌面墙；上线 **10 分钟阅后即焚一次性跨服码（`YD-XXXX-XXXX`）**；打通**统一邮箱账户与自有服务器无缝并用**及可视化「我的设备」跨服自动同步；上线**免 Root 桌面端远程控制 Android 手机**；macOS 升级保持签名一致免重复授予录屏与辅助功能权限。

完整逐版本更新记录请参阅 [`apps/desktop/resources/release-notes.json`](apps/desktop/resources/release-notes.json)。

---

<a id="界面截图"></a>

## 🖼️ 产品真实界面预览（v3.7.0 光感冰蓝版）

> 以下均为 YunDesk `v3.7.0` 真实编译渲染界面截图（演示设备 ID 与地址均已脱敏）。

### 1. 桌面端光感冰蓝左右双栏工作区 & 局域网 IP 直连模式
<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/desktop-main-zh.png" alt="YunDesk v3.7.0 桌面端主界面" /><br />
      <sub><b>桌面端双栏主界面（v3.7.0）</b>：左侧全功能导航、冰蓝本桌面卡、一次性跨服码专属条、顶栏加密服务胶囊与可视化「我的设备」卡片</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/desktop-lan-zh.png" alt="YunDesk 局域网 IP 直连模式" /><br />
      <sub><b>局域网 IP 直连模式</b>：无需任何公网服务端，输入 IP:端口 与 6 位密码零配置直连</sub>
    </td>
  </tr>
</table>

### 2. 移动端（iOS / Android）冰蓝主页、可视化「我的设备」与 60 FPS 远控会话
<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/mobile-hub-zh.png" width="320" alt="YunDesk v3.6.8 移动端冰蓝首页与我的设备" /><br />
      <sub><b>移动端冰蓝首页 & 我的设备</b>：默认清爽空输入、支持跨服码与自有部署 YDS 加密接入，同账号多端设备实时在线一键免密直连</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/mobile-live-zh.png" width="320" alt="YunDesk v3.6.8 移动端高清远控与快捷输入法切换" /><br />
      <sub><b>移动端 60 FPS 远控与快捷栏</b>：底部悬浮快捷栏直达「键盘 / 远端输入法切换 / 虚拟鼠标 / 发送文件 / 横竖屏」，点击输入框秒弹键盘</sub>
    </td>
  </tr>
</table>

### 3. 桌面远控画面参数控制、双栏文件传输 & DeskHub 多设备监控墙
<table>
  <tr>
    <td align="center" width="33%">
      <img src="docs/images/desktop-stream-video-settings-zh.png" alt="YunDesk 远控窗口与画面参数设置" /><br />
      <sub><b>远控实时控制栏</b>：多屏切换、高帧率/画质偏好、远端输入法秒切与语音直传</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/images/desktop-files-zh.png" alt="YunDesk 双栏文件传输管理器" /><br />
      <sub><b>8 MiB 滑窗双栏文件传输</b>：本机与远端目录浏览、批量收发与双向暂停/取消</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/images/desktop-deskhub-zh.png" alt="YunDesk DeskHub 多设备监控墙" /><br />
      <sub><b>DeskHub 多设备桌面墙</b>：主窗内嵌预览 + 独立窗口放大、分组群控与批量分发</sub>
    </td>
  </tr>
</table>

---

<a id="p2p-直连与网络配置必读"></a>

## 🌐 P2P 直连与网络配置必读（重点）

> [!IMPORTANT]
> **为什么「多个动态公网 IP（多线宽带 / 运营商 CGNAT IP 池）」会走中继、无法纯 IPv4 直连？**
> - 当主控端处于**多出口动态公网 IP 网络**（例如公司多线路由或运营商大池子 CGNAT，访问不同目标 IP 会被随机分配不同的公网 IP）时：
> - 如果被控端路由器默认是 **地址/端口受限型 NAT（Restricted Cone）**，路由器只放行被控端主动发过包的目的 IP；主控端从未知动态公网 IP 发来的打洞包会被路由器丢弃，因此**纯 IPv4 物理上只能回退 TURN 中继**。
> - 普通家用宽带与单公网 IP 手机蜂窝网络（即便端口随机变化）均可通过内置 128-socket UDP Punch 在 **5–20 秒内自动升级 P2P 直连**。

### ✅ 彻底实现全场景 P2P 直连的两种推荐方案

#### 方案一（最推荐）：在被控端路由器「开一次 Full Cone NAT」
1. 登录被控端所在路由器管理后台（如 `192.168.31.1` / `192.168.1.1` / `192.168.50.1`），开启 **Full Cone NAT（全锥型 NAT / NAT1）**：
   - **小米 / 红米路由器**：「常用设置 / 高级设置」→「NAT 类型」→ 选择 **全锥型 NAT（NAT1 / Full Cone）**（若光猫拨号，建议先将光猫改为**桥接模式**由路由器拨号）。
   - **华硕（ASUS / 梅林）**：`外部网络 (WAN)` → `互联网连接` → `NAT 类型` → 选择 **Full Cone**。
   - **OpenWrt / ImmortalWrt**：`网络` → `防火墙` → `常规设置` → 勾选 **FullCone NAT**。
   - **爱快（iKuai）**：`网络设置` → `NAT 转发` / `外网设置` → 开启 **Full Cone NAT（全锥形）**。
2. **安全说明**：Full Cone NAT 仅作用于本机已主动对外建立的活跃 UDP 端口映射，不影响 TCP/HTTPS 代理与本地服务安全；**请勿开启 DMZ**。

#### 方案二：使用 IPv6 点对点直连
- YunDesk 桌面端「**设置 → 网络设置 → 网络协议 (IPv4 / IPv6)**」支持自由选择：**`自动 (IPv4 + IPv6)` / `仅 IPv4` / `仅 IPv6`**。当两端具备公网 IPv6 时，底层 ICE 直接走 IPv6 点对点直连，100% 绕过 IPv4 CGNAT。

---

<a id="ai-一键部署服务端"></a>

## 🤖 AI 一键部署私有自建服务端（1 分钟满速落地）

本仓库内置开箱即用的 Docker Compose 编排与全自动部署脚本（[server/compose.yaml](server/compose.yaml)、[server/.env.example](server/.env.example)、[server/deploy.sh](server/deploy.sh)）。任意一台 **1 核 1G 以上** 的 Linux 云服务器（Ubuntu / Debian / CentOS / Rocky / AlmaLinux）均可跑满你服务器自身的全部带宽，零限速、零设备数限制。

### 方式一：交给 AI Agent 全自动 SSH 部署与验收（推荐 · 零手工配置）

直接把下面这段提示词复制发给 **Claude Code / Cursor / Antigravity / Codex / Windsurf**（附上你的服务器 SSH 登录方式），AI 会自动完成安装、防火墙配置、健康检查并输出客户端接入参数：

```text
请通过 SSH 登录我的 Linux 服务器，使用 YunDesk 官方开源编排完成私有自建服务端一键部署与健康验收：
1. 在服务器上执行官方一键部署脚本：
   curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
2. 检查 /opt/yundesk-server/.env 中的 EXTERNAL_IP 与 INTERNAL_IP 是否准确，确认 docker compose ps 中 yundesk_signal 与 coturn 容器均为 Up / healthy，并核验 TCP 9099 与 TCP/UDP 3478 端口监听正常；
3. 检查服务器系统防火墙（ufw / firewalld），并提醒我在云厂商安全组放行：
   - TCP 9099（TLS 信令与实时在线状态）
   - TCP & UDP 3478（STUN P2P 打洞探测与 TURN 控制）
   - UDP 50000-60000（对称 NAT 兜底媒体中继端口段）
4. 最后直接输出我需要填入 YunDesk 客户端「账号与服务器 → 自有服务器部署」的【服务器地址】与【端口 9099】，并提示我保存后一键复制「YDS- 加密接入码」同步给手机和其他电脑。
```

### 方式二：服务器终端一行命令自动部署（60 秒完成）

SSH 登录你的 Linux 服务器后直接执行：

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

> **🔍 一键脚本在后台自动为你完成的 5 件事**：
> 1. **自动补齐运行环境**：检测 Docker 与 Docker Compose v2，未安装时自动调用官方源完成安装并设置开机自启；
> 2. **拉取标准编排配置**：自动创建 `/opt/yundesk-server/{data,logs}` 并拉取 `compose.yaml` 与 `.env.example`；
> 3. **自动探测 IP 与生成高强度密钥**：自动识别云服务器公网 IP（`EXTERNAL_IP`）与网卡内网 IP（`INTERNAL_IP`），并使用 `openssl rand -hex 32` 生成两枚独立的 256-bit 随机 `COTURN` 鉴权密钥写入 `.env`；
> 4. **系统防火墙自动放行**：自动识别活跃的 `ufw` 或 `firewalld` 并放行信令与中继端口；
> 5. **初始化 TLS 证书与健康自检**：拉取并后台启动 `yundesk_signal` 与 `coturn` 容器，自动生成服务端 TLS 证书并轮询等待容器进入 `healthy` 状态。

### 云服务器安全组端口放行清单

| 协议 | 端口 / 端口段 | 用途说明 | 是否必须放行 |
| :---: | :---: | --- | :---: |
| **TCP** | `9099` | WebSocket TLS 加密信令握手、设备鉴权与 `<1s` 实时在线状态订阅 | ✅ 必须 |
| **TCP + UDP** | `3478` | STUN 公网 NAT 映射探测（P2P 直连打洞核心）与 TURN 中继控制 | ✅ 必须 |
| **UDP** | `50000 - 60000` | 极端对称 CGNAT 无法直连时的 TURN 低延迟媒体流中继端口段 | ✅ 推荐放行 |

### 客户端接入与 `YDS-` 加密接入码零暴露同步

1. 在任意一台电脑或手机打开 YunDesk → **「账号与服务器 → 自有服务器部署」**，填入你的服务器域名或公网 IP，端口填 `9099` 并保存（保存瞬间自动加密落盘，主界面与设备卡片全程隐藏明文域名/IP）；
2. 点击 **「复制加密接入码」** 生成形如 `YDS-...` 的加密口令，发给你的 iPhone / iPad / Android 手机或团队同事，对方在「自有服务器部署」中一键粘贴即可导入，**全程无需暴露服务器真实 IP 或域名**；
3. **进阶技巧**：开启自有服务器后，你依然可以同时登录云磁统一邮箱账户——所有连在同一自有服务器（甚至不同服务器）上的自己设备都会自动同步到可视化 **「我的设备」** 面板（带 **「自有部署 / 官方公共」** 清晰角标），免输 ID 一键双向互控！

---

<a id="全平台下载与构建"></a>

## 📦 全平台下载与自行构建

前往 [GitHub Releases](https://github.com/AiyaFun/yundesk/releases) 下载对应平台的自建版安装包，或从源码编译：

| 平台 | 支持角色与核心能力 | 下载 / 构建方式 |
| --- | --- | --- |
| **macOS** (Apple Silicon / Intel) | **主控 + 被控**（含 `LoginWindow` 重启登录前连接、合盖精准离线、原生退出全屏） | 下载 `.pkg` 安装包，或参考 [macOS 构建指南](docs/BUILD.md#macos)（首次启动授予「屏幕录制」与「辅助功能」权限） |
| **Windows** (x64 / ARM64) | **主控 + 被控**（含 `SYSTEM` 登录前远控、无 GPU 虚拟机 `0x1414:0x008C` 0ms 软编兜底、双向文件直拖） | 下载 `.exe` 安装包或便携 `.zip`；或参考 [Windows 构建指南](docs/BUILD.md#windows) |
| **Android** (arm64-v8a) | **主控 + 被控**（免 Root 1080p 屏幕共享 + 无障碍跟手触控 + 双向剪贴板/相册） | 下载已签名 `.apk` 安装，或 `cd apps/android && ./gradlew assembleRelease` |
| **iOS / iPadOS** | **主控端**（iPhone / iPad 分屏 / 折叠屏自适应、60 FPS Metal 硬解、快捷输入法切换、开机自启与一键解锁管理） | **[🍎 App Store 官方下载（YunDesk）](https://apps.apple.com/app/yundesk/id6848494889)**，或用 Xcode 打开 `apps/ios` 工程编译（详见 [apps/ios/README.md](apps/ios/README.md)） |
| **Linux** (amd64 / arm64) | **主控 + 被控**（原生支持 X11 与纯 Wayland / Sway / Hyprland 无头虚拟屏及 Portal 令牌持久化） | 下载 `.deb` 包，或参考 [Linux 构建指南](docs/BUILD.md#linux) 与 [无头部署](docs/HEADLESS.md) |
| **Web / 终端 CLI / MCP** | **主控端 / AI Agent**（`https://IP:52889` 零安装离线浏览器直连、CLI `wol`/Kitty/Sixel、`SKILL.md` + MCP） | 详见 [`SKILL.md`](SKILL.md)、[CLI 文档](apps/cli/README.md) 与 [MCP 文档](apps/mcp/README.md) |

### 从源码克隆

```bash
git clone --recurse-submodules https://github.com/AiyaFun/yundesk.git
cd yundesk
```

更多详细编译、签名与增量更新发布说明请参阅 [构建文档](docs/BUILD.md)、[自建服务端指南](docs/SELF_HOSTING.md) 与 [增量升级器文档](docs/UPDATER.md)。

---

<a id="赞赏支持与社区反馈致谢"></a>

## 💚 赞赏支持与社区反馈致谢

### 🙏 衷心感谢每一位提交 Issue 与反馈的朋友

YunDesk 的每一次细节打磨——无论是远端输入法快捷键跟随、跨端纯净截图剪贴板、笔记本合盖精准离线、重启登录窗解锁，还是自有服务器 `YDS-` 域名加密与免 Root 手机被控——都离不开社区用户提出的真实场景与宝贵建议。

- **真诚感谢每一位在 [GitHub Issues](https://github.com/AiyaFun/yundesk/issues) 提交 Bug 反馈、功能建议、适配测试与讨论交流的朋友！** 你们的每一条反馈都是项目持续进化的最大动力。
- 在日常使用或私有部署中遇到任何问题、或者有任何想要的新功能，欢迎随时 **[👉 点击提交 Issue / 建议](https://github.com/AiyaFun/yundesk/issues/new)**，每一条 Issue 我们都会认真阅读、致谢并持续跟进。

### ☕ 请作者喝杯咖啡（微信赞赏支持）

如果 YunDesk 为你的日常远程办公、跨设备协同或私有化自建省去了麻烦，欢迎在右上角点亮一颗 **⭐ Star**，也欢迎通过下方 **微信支付** 扫码支持项目的长期开源维护与持续迭代（纯属自愿，YunDesk 所有核心功能永久开源免费）：

<div align="center">
  <img src="docs/images/donate-wechat.png" width="230" alt="YunDesk 微信支付赞赏码" />
  <p><sub>💚 感谢每一份信任、反馈与支持！</sub></p>
</div>

---

## 📄 开源协议

本项目基于 [GNU General Public License v3.0 (GPL-3.0)](LICENSE) 协议开源。
