<div align="center">
  <h1>☁️ YunDesk</h1>
  <p><strong>轻量、开源、100% 自建的跨平台远程桌面</strong></p>
  <p>支持 Windows · macOS · Linux · iOS · Android · 浏览器 · 终端 CLI · MCP</p>
  <p>
    <a href="#致谢原作者">🙏 致谢原作者</a> ·
    <a href="#近期更新">🚀 近期更新</a> ·
    <a href="#独家特色">✨ 独家特色</a> ·
    <a href="#p2p-直连与网络配置必读">🌐 P2P 直连与 Full Cone NAT</a> ·
    <a href="docs/TAILSCALE_GUIDE.md">🛰️ Tailscale 一键部署</a> ·
    <a href="#ai-一键部署服务端">🤖 AI 一键部署</a> ·
    <a href="#全平台下载与构建">📦 下载与构建</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Platforms](https://img.shields.io/badge/platform-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20Android%20%7C%20iOS-0f172a?style=flat-square)](#全平台下载与构建)
  [![Self-Hosted](https://img.shields.io/badge/Self--Hosted-100%25%20%E8%87%AA%E5%BB%BA-16a34a?style=flat-square)](#ai-一键部署服务端)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

<a id="致谢原作者"></a>

> **🙏 致谢原作者（Acknowledgments）**：YunDesk 基于优秀的开源远程桌面项目 **[CrossDesk](https://github.com/kunkundi/crossdesk)**（原作者 **DI JUNKUN / kunkundi**，遵循 **GPL-3.0** 开源协议）深度定制与二次开发。衷心感谢原作者及 CrossDesk 社区在 MiniRTC 实时传输、跨平台桌面控制与工程架构上奠定的坚实基础！
>
> **开源声明**：本仓库及 GitHub Releases 中的所有构建产物均**不含任何作者私有服务器地址或私有更新公钥**，开箱即面向**局域网直连**与**自建服务端**场景，所有连接与数据完全掌握在你自己手中。
>
> **🛰️ 动车/弱网与复杂 NAT 推荐方案**：如果你经常在高铁/动车或对称 CGNAT 下远控，推荐配合 **[Tailscale + 国内自建 DERP 一键部署方案](docs/TAILSCALE_GUIDE.md)**（内置一键部署脚本 [`scripts/deploy_tailscale_derp.sh`](scripts/deploy_tailscale_derp.sh)），借助 WireGuard 原生漫游大幅减少基站切换掉线。

---

<a id="近期更新"></a>

## 🚀 近期核心更新（v3.2 → v3.4.1）

近期围绕 **P2P 穿透直连、弱网断网原地保活、极简统一动效、全屏快捷退出与传输控制** 完成了一轮深度升级：

- **🌐 网络协议自由选择 & 多 IP CGNAT 打洞增强（v3.2.8 – v3.4.1）**：桌面端「设置 → 网络设置」新增 **网络协议（自动 IPv4+IPv6 / 仅 IPv4 / 仅 IPv6）** 切换；MiniRTC 底层支持多出口公网 IP（CGNAT IP 池 / 多线宽带）参与 UDP Punch 打洞，Anchor 端自动放行多公网 IP 探测并校验 DTLS 认证探测包。
- **🖥️ 桌面端全屏一键快捷退出 & 快捷键扩展（v3.2.7 – v3.4.1）**：全屏模式下右上角新增半透明悬浮 **「退出全屏」** 胶囊按钮（悬停高亮、一键退出，无需再展开折叠控制条）；macOS 新增 **`Ctrl+Cmd+F`** 与 **`Ctrl+Option+F`** 快捷退出支持（兼容无 Globe/Fn 键的外接键盘）。
- **⏸️ 全端文件传输暂停 / 取消彻底修复（v3.2.7）**：修复桌面端接收态取消遗漏、剪贴板拖拽传输未联动暂停/取消及长文件名按钮命中区偏移；修复 Android 原生文件泵与上传队列未实际暂停/取消以及对端指令误弹聊天提示的问题。
- **🔄 全端弱网/断网原地保画面重连（v3.2.5 – v3.2.6）**：桌面端与 Android 端在网络波动或彻底断网时**不再立刻退出回首页**，保留最后一帧画面并叠加半透明重连卡片；断网期间暂停消耗自动重试次数，联网恢复后自动原地重连。
- **✨ 极简双屏呼吸连接动效全端统一（v3.2.6）**：桌面端连接与等待卡片全面对齐移动端深色磨砂玻璃卡片、双圆角矩形（Dual-Squircle）呼吸光晕与 3px 流光进度条。
- **⚡ 纯 IPv4 蜂窝/对称 NAT 打洞深度修复（v3.2.2 – v3.2.4）**：单 STUN 服务端自动补齐第二公共 STUN 端点解锁 NAT 映射识别；修复 60s relay-upgrade 窗口与 30s 硬编码上限冲突，样本有效期放宽至 45s；蜂窝对称 NAT 实测 5–20 秒不停流自动从中继升级为 P2P 直连。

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

## 🖼️ 产品真实界面截图

> 以下均为 YunDesk 真实编译运行界面截图（演示设备 ID / 内网地址已脱敏）。

### 1. 桌面端主界面 & 局域网 IP 直连模式
<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/desktop-main-zh.png" alt="YunDesk 桌面端主界面" /><br />
      <sub><b>桌面端主界面</b>：本机 ID/密码一键复制、在线状态实时显示、主控/被控近期设备卡片</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/desktop-lan-zh.png" alt="YunDesk 局域网 IP 直连模式" /><br />
      <sub><b>局域网 IP 直连模式</b>：无需公网服务端，输入 IP:端口 与 6 位密码零配置直连</sub>
    </td>
  </tr>
</table>

### 2. 远控桌面窗口（画面 / 帧率 / 横竖屏 / 语音直传设置）& 双栏文件传输
<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/desktop-stream-video-settings-zh.png" alt="YunDesk 远控窗口与画面参数设置" /><br />
      <sub><b>远控窗口与实时控制栏</b>：多屏切换、分辨率/高帧率/画质偏好、远程横竖屏、语音/文本直传与灵敏度调节</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/desktop-files-zh.png" alt="YunDesk 双栏文件传输管理器" /><br />
      <sub><b>双栏文件传输管理器</b>：本机与远端双栏目录浏览、名称筛选、批量双向收发与传输任务管理</sub>
    </td>
  </tr>
</table>

### 3. DeskHub 多设备监控墙 & 网络/编码设置
<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/desktop-deskhub-zh.png" alt="YunDesk DeskHub 多设备监控墙" /><br />
      <sub><b>DeskHub 多设备监控墙</b>：多台设备实时缩略图预览、分组管理、全屏聚焦与批量文件分发</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/desktop-settings-network-zh.png" alt="YunDesk 设置与网络编码选项" /><br />
      <sub><b>设置中心</b>：Slint 渲染器切换、服务器中继开关、视频编码格式（H.264/H.265/AV1）与全局语音直传快捷键</sub>
    </td>
  </tr>
</table>

---

<a id="p2p-直连与网络配置必读"></a>

## 🌐 P2P 直连与网络配置必读（重点）

> [!IMPORTANT]
> **为什么「多个动态公网 IP（多线宽带 / 运营商 CGNAT IP 池）」会走中继、无法纯 IPv4 直连？**
> - 当主控端处于**多出口动态公网 IP 网络**（例如公司多线路由或运营商大池子 CGNAT，访问不同目标 IP 会被随机分配不同的公网 IP）时：
> - 如果被控端路由器默认是 **地址/端口受限型 NAT（Restricted Cone）**，路由器只放行被控端主动发过包的目的 IP；主控端从第 3 个未知动态公网 IP 发来的打洞包会被被控端路由器直接丢弃，因此**纯 IPv4 物理上无法穿透，只能回退 TURN 中继**。
> - 对比之下，普通宽带与单公网 IP 手机蜂窝网络（即便端口随机变化，只要公网 IP 固定）均可通过内置 UDP Punch 在 **5–20 秒内自动升级 P2P 直连**。

### ✅ 彻底实现全场景 P2P 直连的两种推荐方案

#### 方案一（最推荐）：在被控端路由器「开一次 Full Cone NAT」
1. 登录被控端所在路由器管理后台（常见默认地址 `192.168.31.1` / `192.168.1.1` / `192.168.50.1`），按品牌开启 **Full Cone NAT（全锥型 NAT / NAT1）**：
   - **小米 / 红米路由器**：打开「米家 / 小米 Wi-Fi App」或浏览器访问 `192.168.31.1` →「常用设置 / 高级设置」→「NAT 类型」→ 选择 **全锥型 NAT（NAT1 / Full Cone）**（若光猫在做路由拨号，需先将光猫改为**桥接模式**由路由器拨号）。
   - **华硕（ASUS / 梅林）**：`外部网络 (WAN)` → `互联网连接` → `NAT 类型` → 选择 **Full Cone** → 应用。
   - **OpenWrt / ImmortalWrt**：`网络` → `防火墙` → `常规设置` → 勾选 **FullCone NAT**（或安装 `kmod-nft-fullcone` / `luci-app-turboacc` 后开启）→ 保存并应用。
   - **爱快（iKuai）**：`网络设置` → `NAT 转发` / `外网设置` → 开启 **Full Cone NAT（全锥形）**。
   - **TP-Link / 华为 / 运营商光猫**：若光猫在做路由拨号，优先联系运营商或进光猫后台改为**桥接模式（Bridge）**，由主路由器拨号并开启 Full Cone NAT（避免双层 NAT）。
2. **只需配置一次**：开启后，外网主控端无论处于单 IP 蜂窝网、还是**多动态 IP 池 / 多线公司网**，发向被控端活跃 UDP 映射端口的数据包都不会被拦截，**1 秒内直接 P2P 直连**。
3. **安全与日常使用说明**：
   - ✅ Full Cone NAT **仅作用于本机已主动对外建立的活跃 UDP 端口映射**，不会暴露 SSH / SMB 等本地服务；
   - ✅ **完全不影响浏览器、代理软件及 AI 工具（均为 TCP / HTTPS）的出口 IP、地区与指纹**；
   - ❌ **请勿开启 DMZ**（DMZ 会将整机所有 TCP/UDP 端口直接暴露至公网，存在安全风险）。

> **🤖 AI 一键排查与 Full Cone NAT 配置提示词**（复制发给 Claude Code / Cursor / Codex / Antigravity，让 AI 自动诊断并一步步指导开启）：
> ```text
> 请帮我排查 YunDesk 为什么走中继而不是 P2P 直连，并指导我开启 Full Cone NAT：
> 1. 检查本机默认网关与外网 NAT 映射类型（用 STUN 检测端口与公网 IP 变化），判断当前是单 IP、对称 NAT 还是多公网 IP CGNAT；
> 2. 检查本机 YunDesk/CrossDesk 日志（macOS: ~/Library/Logs/CrossDesk/minirtc.log，Windows: %LOCALAPPDATA%\CrossDesk\logs\minirtc.log），分析 ICE 选路与 UDP Punch 结果；
> 3. 根据我的路由器型号（如小米/华硕/OpenWrt/光猫），给出一步步开启 Full Cone NAT（NAT1）或改为光猫桥接的精确操作步骤（不要开 DMZ），并在我开启后重新验证已变成 P2P 直连。
> ```

#### 方案二：使用 IPv6 直连（支持在设置中自由切换）
- YunDesk 桌面端「**设置 → 网络设置 → 网络协议 (IPv4 / IPv6)**」支持自由选择：**`自动 (IPv4 + IPv6)` / `仅 IPv4` / `仅 IPv6`**。
- 当两端网卡均具备公网 IPv6 时，YunDesk 底层 ICE 会直接交换 IPv6 候选地址点对点直连，**100% 绕过多动态 IP 的 IPv4 CGNAT 与受限 NAT**；即使系统代理软件关闭 IPv6，也不影响 YunDesk 走纯 IPv6 直连。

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
