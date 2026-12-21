<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>輕量、開源、可 100% 私有自架的全平台高幀率遠端桌面（v3.8.2）</strong></p>
  <p>支援 macOS · Windows · Linux · iOS / iPadOS · Android（主控 + 免 Root 1080p 被控）· Web · 終端 CLI · AI Agent (MCP) · <strong>全端原生 12 種語言</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <strong>繁體中文</strong> ·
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

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.2-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>致謝原作者</strong>：YunDesk 基於優秀的開源遠端桌面專案 <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a>（原作者 DI JUNKUN / kunkundi，遵循 GPL-3.0 協議）深度客製化與二次開發。

---

## ✨ 核心功能與獨家優勢

- **📱 桌面端遠端控制 Android 手機（免 Root · 1080p 硬體高清）**：免 Root 支援 1080p 硬體編碼、連續跟手滑動與慣性捲動、電腦實體鍵盤與中文輸入法直輸、電腦截圖直貼手機剪貼簿與相簿。
- **🔐 自架伺服器網域加密保護（`YDS-` 加密接入碼）**：自架伺服器位址與連接埠落盤加密並在 UI 全程脫敏隱藏，匯出 `YDS-` 加密口令即可跨端零網域暴露匯入。
- **🔥 10 分鐘閱後即焚一次性跨服碼（`YD-XXXX-XXXX`）**：打破不同自架伺服器孤島，無需暴露私有 IP 或更改預設伺服器即可跨服加密直連，臨時連線不留歷史記錄。
- **☁️ 統一帳戶 + 自有伺服器無縫並用 & 免密雙向互控**：保留自有伺服器的同時同步視覺化「我的裝置」（清楚標記「官方公共 / 自有部署」），支援同帳號 `YDM-` 免密互控及 Mac 闔蓋 IOKit 精準離線狀態。
- **🔄 Mac / Win 重啟登入畫面直連解鎖 & 遠端開機自啟管理**：內建 macOS `LoginWindow` 守護代理與 Windows `SYSTEM` 服務，並具備系統真實鎖屏雙重校驗（絕不誤輸密碼至已解鎖對話框）。
- **🎯 雙向游標直拖入對話框 + 整資料夾 `Cmd+C / Ctrl+C` 貼上 + 8 MiB 大滑窗極速傳輸 + 原生純淨位圖截圖剪貼簿**。
- **🌐 零安裝瀏覽器 WebRTC 直連（`https://IP:52889`）& 跨網段遠端開機（Wake-on-LAN）**：開啟區域網路直連即可用任意瀏覽器離線直連遠控（零外部 CDN）；自動記憶網卡 MAC 並支援透過同網在線裝置跨網段代發魔術包喚醒（含 `crossdesk-cli wol`）。
- **🩺 一鍵「複製 AI 診斷」零隱私脫敏報告 + [`SKILL.md`](SKILL.md) & `1440p120` `5.96 ms` p99 極低延遲**：一鍵匯出零 IP/ID 洩露的拓撲診斷報告交給 AI 秒級排障；MiniRTC 內建 16 包微突發搶佔與確定性弱網基準，並原生強化 Windows 無 GPU 虛擬機 0ms 軟編兜底與 Linux 純 Wayland（Sway / Hyprland / wlroots）無頭虛擬螢幕。
- **🌍 全端原生 12 種國際語言**：桌面端、iOS 與 Android 同步內建簡中、繁中、英、日、韓、西、俄、德、法、葡、土、希伯來語（含 RTL 排版）。

---

## ⌨️ 遠端輸入法無縫切換與手機鍵盤互動細節

1. **進入視窗自動鎖定本地 ASCII，離開毫秒級還原**：徹底防止主控電腦彈出本地注音/拼音候選框搶佔按鍵。
2. **快捷鍵 1:1 直通遠端（220ms 防連擊去抖）**：按下 `Ctrl+Space`、`Ctrl+Option+Space`、Mac `中/英 CapsLock`、`Fn` 或 Windows `Win+Space` 直接切換**被控端**輸入法，相容系統輸入法與豆包、搜狗、微信輸入法、Rime，並於 `<30ms` 內即時回顯名稱。
3. **手機點擊任意輸入框秒彈鍵盤 & 剪貼簿快照保護**：透過 Accessibility 焦點探測（`yundesk_text_focus`）零延遲喚醒 iOS / Android 軟鍵盤；注入長句中文時自動於 `160ms` 後還原遠端截圖剪貼簿。

---

## 🤖 AI 一鍵部署私有自架伺服器（1 分鐘落地）

在任意 1 核 1G+ Linux 伺服器執行以下指令（或將指令交給 Claude Code / Cursor / Antigravity / Codex 透過 SSH 自動部署並放行 `TCP 9099`、`TCP/UDP 3478`、`UDP 50000-60000`）：

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

部署完成後於 YunDesk「帳號與伺服器 → 自有伺服器部署」填入位址與連接埠 `9099`，並一鍵複製 **`YDS-` 加密接入碼** 跨端零網域暴露同步。

---

## 📦 全平台下載與安裝

- 🍎 **iOS / iPadOS（App Store 官方已上架）**：**[前往 App Store 下載 YunDesk](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**：前往 **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** 下載安裝包，或參閱 [完整簡體中文主頁](README.md) / [English Guide](README_EN.md)。

---

## 💚 贊賞支援與社群 Issue 回饋致謝

衷心感謝每一位在 **[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)** 提交 Bug 回饋與功能建議的朋友！若 YunDesk 對你有幫助，歡迎點亮 ⭐ Star 或透過下方微信支付掃碼支援長期開源維護：

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
