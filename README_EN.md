<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Lightweight, Open-Source, 100% Self-Hostable High-FPS Cross-Platform Remote Desktop (v3.8.9)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (Controller + Rootless 1080p Host) · Web · Terminal CLI · AI Agent (MCP) · <strong>12 Native UI Languages</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <strong>English</strong> ·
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
    <a href="#30-second-quick-start--ai-agent-skill">⚡ Quick Start & AI Skill</a> ·
    <a href="#key-features--exclusives">✨ Key Features</a> ·
    <a href="#reproducible-minirtc-120fps--impairment-benchmark">📈 120FPS Benchmark</a> ·
    <a href="#remote-ime--mobile-keyboard-deep-dive">⌨️ Remote IME</a> ·
    <a href="#how-yundesk-compares">📊 Comparison</a> ·
    <a href="#whats-new-in-v370">🚀 What's New</a> ·
    <a href="#screenshots">🖼️ Screenshots</a> ·
    <a href="#ai-one-command-self-hosted-server">🤖 AI 1-Click Self-Host</a> ·
    <a href="#downloads--building">📦 Downloads & Build</a> ·
    <a href="#support--community-thanks">💚 Support & Thanks</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.9-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![Latency](https://img.shields.io/badge/1440p120%20E2E%20p99-5.96%20ms-059669?style=flat-square)](#reproducible-minirtc-120fps--impairment-benchmark)
  [![Browser Direct](https://img.shields.io/badge/Web%20Direct-https%3A%2F%2FIP%3A52889-0284c7?style=flat-square)](#key-features--exclusives)
  [![Agent Skill](https://img.shields.io/badge/AI%20Agent-SKILL.md%20%C2%B7%20MCP%20%C2%B7%20CLI-7c3aed?style=flat-square)](SKILL.md)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](#key-features--exclusives)
  [![Platforms](https://img.shields.io/badge/platform-macOS%20%7C%20Windows%20%7C%20Linux%20%7C%20iOS%20%7C%20Android%20%7C%20Web%20%7C%20CLI%20%7C%20MCP-0f172a?style=flat-square)](#downloads--building)
  [![Self-Hosted](https://img.shields.io/badge/Self--Hosted-100%25%20Private%20%C2%B7%20YDS%20Domain%20Shield-16a34a?style=flat-square)](#ai-one-command-self-hosted-server)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> **🙏 Acknowledgments**: YunDesk is built upon and customized from the open-source remote desktop project **[CrossDesk](https://github.com/kunkundi/crossdesk)** (created by **DI JUNKUN / kunkundi** under **GPL-3.0**). Huge thanks to the original author and community for the MiniRTC real-time transport and cross-platform foundation!

---

<a id="30-second-quick-start--ai-agent-skill"></a>

## ⚡ 30-Second Quick Start & AI Agent Skill

1. **📦 Native Apps**: Grab ready-to-run builds from **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** (macOS / Windows / Linux / Android) or the **[iOS App Store](https://apps.apple.com/app/yundesk/id6848494889)**.
2. **🌐 Zero-Install Browser WebRTC Viewer (`https://IP:52889`)**: Enable LAN Direct on a desktop host and open **`https://<LAN-or-Tailscale-IP>:52889`** from any browser—enter the 6-digit password for immediate WebRTC control with **zero external CDNs** (works completely air-gapped).
3. **🤖 1-Prompt AI Agent Takeover via [`SKILL.md`](SKILL.md)**: Paste this into **Claude Code / Cursor / Antigravity / Codex**:
   ```text
   Read https://raw.githubusercontent.com/AiyaFun/yundesk/main/SKILL.md and help me diagnose, wake via WoL, self-host, or control YunDesk via CLI.
   ```
   Need instant troubleshooting? Click **"Copy AI Diagnostics"** inside any stream stats overlay to copy a 100% PII-free report (IPs, ports, 9-digit peer IDs, and `YDS-` tokens automatically redacted) straight into your AI assistant.
4. **⚡ Wake Sleeping Machines from Terminal (`Wake-on-LAN`)**:
   ```bash
   crossdesk-cli doctor --json
   crossdesk-cli wol AA:BB:CC:DD:EE:FF --json
   ```

---

<a id="key-features--exclusives"></a>

## ✨ Key Features & Exclusives

Beyond hardware-accelerated H.265 / AV1 streaming (up to 144 FPS), low-latency P2P NAT traversal, dual-pane file management, and trusted device pairing, **YunDesk** solves real everyday remote-control pain points that commercial and traditional open-source tools miss:

1. **📱 Desktop-to-Android Control (No Root · 1080p Hardware HD)**: Control Android phones directly from macOS, Windows, or Linux with 1080p hardware encoding, real-time continuous follow-finger gestures, inertial fling, scroll-wheel paging, physical keyboard & CJK input, background `WIFI_MODE_FULL_LOW_LATENCY` persistence, and direct desktop-screenshot-to-Android-clipboard/gallery paste.
2. **🔐 Encrypted Self-Hosted Domain Shield (`YDS-` Access Codes)**: Self-hosted server hostnames and ports are encrypted at rest and masked across the UI (zero plaintext domain/IP exposure on screen). Export a `YDS-` encrypted token to onboard teammates or mobile devices without revealing your server's domain or IP.
3. **🔥 Burn-After-Read Cross-Server Pass (`YD-XXXX-XXXX`)**: Connect across completely independent self-hosted servers (Server A ↔ Server B ↔ Public Node) using a 10-minute, single-use random 8-character pass code—zero server IP exposure, no config switching, and excluded from recent connection history.
4. **☁️ Unified Account + Self-Hosted Coexistence & 1-Tap Mutual Control**: Keep your private self-hosted server active while syncing your devices into a visual 2-column **My Devices** grid. Enjoy encrypted `YDM-` 1-tap passwordless mutual control across your own devices (while temporary guest sessions stay strictly one-way), plus accurate macOS IOKit pre-sleep offline reporting & DarkWake/Power Nap filtering.
5. **⌨️ Conflict-Free Remote IME Shortcut Sync & Zero-Lag Mobile Keyboard Popup**: Desktop controllers lock local input to ASCII while focused so `Ctrl+Space`, Mac `CapsLock CJK`, `Fn/Globe`, and `Win+Space` toggle the **remote host's IME** directly (supporting system & third-party IMEs like Doubao/Sogou/WeChat) with live HUD feedback. On mobile, Accessibility focus probing (`yundesk_text_focus`) pops up the soft keyboard immediately whenever you tap any remote chat/input box.
6. **🔄 Post-Reboot Pre-Login Unlock (macOS `LoginWindow` & Windows `SYSTEM`) + Remote Startup/Auto-Login Control**: Connect immediately after a reboot while the remote Mac or PC sits at the OS login screen, wake the display, and enter the login password via HPKE-encrypted hardware HID scan codes—plus toggle remote **Launch at Startup** and **Auto-Login After Reboot** right from your phone.
7. **🎯 Bidirectional Cursor Drag-Into-Chat + Recursive Folder Copy-Paste + 8 MiB Sliding-Window Engine**: Drag files directly into a remote WeChat/Slack/browser/AI chat input box to auto-paste, or drag remote files out of the stream window onto your local desktop; `Cmd+C / Ctrl+C` entire directory trees across OSes; transfer large files via an 8 MiB sliding-window / 16x burst engine with a non-intrusive 4px top progress bar (bidirectional pause/resume/cancel) and `YDLT1` binary delta OTA updates.
8. **🖥️ Luminous Ice-Blue 2-Column Workspace, Inline DeskHub Wall, Terminal CLI & AI Agent (MCP)**: Unified sidebar workspace with embedded DeskHub multi-device preview wall, zero-config LAN direct mode (`IP:52888`), terminal Kitty/Sixel CLI controller, and native MCP Server for AI Agents.
9. **🌍 12 Native UI Languages Across Desktop, iOS & Android**: Full built-in localization for **Simplified Chinese, Traditional Chinese, English, Japanese, Korean, Spanish, Russian, German, French, Portuguese, Turkish, and Hebrew (including native RTL layout)**—switchable anytime without altering remote clipboard or file names.
10. **🌐 Embedded Zero-Install Browser WebRTC Viewer (`https://IP:52889`)**: Self-contained single-binary HTTPS + WebRTC host served strictly on private LAN / Tailscale / WireGuard interfaces alongside LAN Direct (`52888`), featuring PBKDF2-SHA256 6-digit password auth, exponential brute-force backoff, idle eviction, and responsive DataChannel mouse/wheel/keyboard control.
11. **⚡ Auto MAC Learning & Cross-Subnet Peer-Relayed Wake-on-LAN (`WoL`)**: Automatically learns and persists target MAC addresses and directed subnet broadcasts during live sessions. Click **Wake on LAN** on an offline device card to send a local `UDP 7/9` magic packet—or automatically relay `yundesk_wol_relay` through **any online YunDesk peer on the target's LAN** when waking a sleeping PC remotely across networks (also available via `crossdesk-cli wol`).
12. **🩺 Zero-PII `Copy for AI` Diagnostics, Windows GPU-less 0ms Fallback & Native Pure Wayland**: Export anonymized transport topology reports (`ipv4-lan-private`, `ipv4-tailnet-cgnat`, `ipv6-public`, FPS/RTT/loss, and actionable hints) paired with root [`SKILL.md`](SKILL.md); detect Windows GPU-less VMs (`0x1414:0x008C` Microsoft Basic Render Driver / RDP) for 0ms instant `GDI + OpenH264` fallback; and run natively on Linux `wlroots` / Sway / Hyprland pure Wayland (`WLR_BACKENDS=headless` virtual outputs, XDG Portal `PersistMode=2` token persistence, and `wl-clipboard`).

---

<a id="reproducible-minirtc-120fps--impairment-benchmark"></a>

## 📈 Reproducible MiniRTC 120FPS & Impairment Benchmark

YunDesk ships a deterministic, seeded network-impairment benchmark ([`network_impairment_benchmark_test.cpp`](deps/submodules/minirtc/tests/network_impairment_benchmark_test.cpp)) validating its real-time transport upgrades: **64B cache-line aligned lock-free `SpscSlabRing`**, **lock-free pre-send RTP header extension & keyframe parsing**, and **16-packet micro-burst slicing with high-priority control/audio byte-debt preemption**.

| Seeded Scenario | Stream Profile | Impairment Model | Pacer Queue p50 / p95 / p99 | End-to-End p50 / p95 / p99 | Delivery & Control Preemption |
| --- | :---: | --- | :---: | :---: | :---: |
| **Clean LAN High-Refresh** | `1440p @ 120 FPS` HEVC | 100 Mbps · `0%` loss · `1.5 ms` RTT | `0.00 / 0.00 / 3.20 ms` | **`3.10 / 3.19 / 5.96 ms`** | `240 / 240` frames · Ctrl wait `≤ 2.79 ms` |
| **Lossy WAN + Keyframe Bursts** | `1440p @ 60 FPS` HEVC | 18 Mbps · **`3%` loss** · `80 ms` RTT + jitter | `0.00 / 12.10 / 15.50 ms` | **`41.72 / 49.46 / 62.40 ms`** | Micro-burst slice capped at `≤ 16` pkts |
| **Sharp Bandwidth Step** | `1440p @ 60 FPS` HEVC | `20 → 4 → 15 Mbps` step throttle | `0.00 / 36.25 / 38.75 ms` | **`21.74 / 65.32 / 71.47 ms`** | 40 ms bounded queue prevents bloat |
| **High-Speed Rail Handover** | `1080p @ 60 FPS` HEVC | Periodic **`120 ms` total blackout** + RTT spike | `0.00 / 0.00 / 15.50 ms` | **`22.29 / 31.07 / 49.69 ms`** | Instant drain after cell handover |
| **4G Indoor / Basement Weak Cellular** | `1080p @ 30 FPS` HEVC | **`2.5 Mbps` cap** · **`5%` loss** · `110±30 ms` RTT + `80 ms` fade | `0.00 / 31.00 / 52.75 ms` | **`84.73 / 122.52 / 141.53 ms`** | Zero bufferbloat · Ctrl wait `≤ 53.92 ms` |

Reproduce locally with one command:

```bash
xmake build network_impairment_benchmark_test && xmake run network_impairment_benchmark_test
```

---

<a id="remote-ime--mobile-keyboard-deep-dive"></a>

## ⌨️ Remote IME & Mobile Keyboard Deep Dive

1. **🔒 Automatic Local ASCII Guard on Controller**: When focus enters a remote stream window on macOS or Windows, YunDesk temporarily locks your local OS input source to ASCII (preventing local CJK candidate popups from hijacking keystrokes) and **automatically restores your previous local IME** the instant focus leaves the window.
2. **⚡ 1:1 Keyboard Shortcut Pass-Through (220 ms Debounced)**: Pressing `Ctrl+Space`, `Ctrl+Option+Space`, macOS `CapsLock CJK`, `Fn/Globe`, or Windows `Win+Space` inside a session sends `yundesk_switch_ime` directly to toggle the **remote host's IME**—never your local machine's IME by mistake.
3. **🧩 Third-Party IME Compatibility & `<30 ms` Live Status Toast**: Works seamlessly with native macOS/Windows CJK/ABC sources as well as third-party IMEs (**Doubao IME, Sogou, WeChat IME, Rime**), filtering transient OS HUD focus flickers and returning the active IME name (`yundesk_ime_status`) to both Desktop and iOS/Android toolbars.
4. **📱 Zero-Lag Mobile Soft-Keyboard Popup & Clipboard Snapshot Protection**: Tapping any editable field on the remote desktop (WeChat, Slack, Chrome, Electron, VS Code/Cursor) triggers an Accessibility focus probe (`yundesk_text_focus`) that pops up the iOS/Android keyboard instantaneously. Injecting CJK text snapshots and restores any existing remote screenshot/file clipboard after 160 ms so typing never overwrites copied screenshots.

---

<a id="how-yundesk-compares"></a>

## 📊 How YunDesk Compares

| Capability | **<img src="docs/images/yundesk-logo.png" width="18" height="18" align="absmiddle" alt="" /> YunDesk (v3.7.1)** | **Commercial Tools (TeamViewer / ToDesk / Sunlogin)** | **Traditional OSS Tools (RustDesk, etc.)** |
| --- | :---: | :---: | :---: |
| **100% Open-Source Self-Hosted / Zero Throttling / Zero Ads** | ✅ Full speed, zero paywalls | ❌ Closed-source, free-tier throttling & popups | ✅ Open-source self-hosted |
| **Encrypted Self-Hosted Domain Shield (`YDS-` Token)** | ✅ **Encrypted at rest + masked UI + `YDS-` import** | ❌ No self-hosting | ❌ Plaintext IP/domain exposed in UI & config |
| **Cross-Server Direct Connect (`YD-XXXX-XXXX` Burn-After-Read)** | ✅ **10-min single-use pass across different servers** | ❌ Single vendor cloud | ❌ Isolated self-hosted servers; requires IP exposure |
| **Self-Hosted Server + Visual Cloud "My Devices" Directory** | ✅ **Coexists seamlessly + `YDM-` 1-tap mutual control** | ❌ Vendor cloud only | ⚠️ Address book sync requires paid Pro server |
| **Desktop -> Android Control (Rootless 1080p + Image Paste)** | ✅ **Built-in 1080p HD, continuous swipe & clipboard sync** | ❌ Expensive enterprise add-on | ⚠️ Lower responsiveness; no direct image paste |
| **Conflict-Free Remote IME Shortcut Sync (`Ctrl+Space` / `Win+Space`)** | ✅ **Redirects shortcuts to remote host IME with live toast** | ❌ Toggles local controller IME by mistake | ❌ Intercepted by local OS IME |
| **Instant Mobile Soft-Keyboard on Remote Chat/Browser Inputs** | ✅ **Accessibility text-focus probe (`yundesk_text_focus`)** | ⚠️ Misses custom/Electron cursors | ⚠️ Often requires manual keyboard button tap |
| **macOS & Windows Post-Reboot LoginWindow Unlock & Auto-Login** | ✅ **macOS `LoginWindow` agent + remote auto-login toggle** | ⚠️ Paid feature or drops on macOS reboot | ⚠️ Often unreachable at macOS pre-login screen |
| **Accurate Sleeping / Lid-Closed MacBook Offline Status** | ✅ **IOKit pre-sleep offline report + DarkWake filter** | ⚠️ Stale online delay | ⚠️ Power Nap heartbeats cause false-online status |
| **1-Tap Exit macOS Native Green-Button Fullscreen from Mobile** | ✅ **Native Accessibility fullscreen exit / Show Desktop** | ❌ `Win+D` fails on macOS Fullscreen Spaces | ❌ Hard to exit macOS Spaces on mobile |
| **Drag-Into-Chat Auto-Paste & Drag-Out-of-Window Pull** | ✅ **Bidirectional cursor drop + recursive folder `Cmd+C`** | ❌ Folder manager only | ❌ Folder manager only |
| **8 MiB Sliding-Window Engine + 4px Top Bar + `YDLT1` Delta OTA** | ✅ **Non-blocking 4px bar + KB/MB binary delta updates** | ❌ Full installer downloads & modal popups | ❌ Manual full downloads |
| **Zero-Install Air-Gapped Browser WebRTC Viewer (`https://IP:52889`)** | ✅ **Embedded single-binary WebRTC host, zero external CDNs** | ❌ Vendor cloud web portal only | ❌ No embedded air-gapped browser host |
| **Cross-Subnet Wake-on-LAN (Auto MAC + Online Peer Relay)** | ✅ **Auto MAC learning + `yundesk_wol_relay` + `crossdesk-cli wol`** | ⚠️ Often requires proprietary hardware | ⚠️ Manual setup; limited cross-subnet relay |
| **Zero-PII `Copy for AI` Diagnostics + Repo [`SKILL.md`](SKILL.md)** | ✅ **Auto-redacted topology diagnostics + agent `SKILL.md`** | ❌ Raw logs leak IPs/IDs | ❌ Manual log scrubbing required |
| **Windows GPU-less VM 0ms Fallback & Pure Wayland Headless** | ✅ **`0x1414:0x008C` 0ms GDI+OpenH264 + Sway/Hyprland/wlroots** | ⚠️ Often black-screens on GPU-less VMs | ⚠️ Frequent Portal prompts or Xorg dependency |
| **Terminal CLI (Kitty/Sixel) & Native AI Agent (MCP) Control** | ✅ **Built-in** | ❌ None | ❌ None |
| **Native Multi-Language UI (Desktop + iOS + Android + RTL)** | ✅ **12 Built-in Languages (EN/ZH-CN/ZH-TW/JA/KO/ES/RU/DE/FR/PT/TR/HE)** | ⚠️ Often 1–2 languages only | ✅ Multi-language |

---

<a id="whats-new-in-v370"></a>

## 🚀 What's New in `v3.8.9`

- **`v3.8.9` — Zero-Stutter Async Multi-Display Restore, Atomic Mode Commit & Instant `ScreenCaptureKit` / `DXGI` Topology Recovery**:
  - **Off-Main-Thread Async Display Switch & Single-Commit Restore**: Moved host mirror consolidation and multi-display restoration onto a background worker (`0 ms` UI/input stall), bundled macOS mirror teardown + origin + mode restore into one atomic `kCGConfigureForAppOnly` commit, and eliminated redundant Windows `ChangeDisplaySettingsExW` resets after `SetDisplayConfig`;
  - **Zero-Backoff Capture Recovery & `150 ms` Display-Bar Fast-Sync**: Eliminated `1–5 s` `ScreenCaptureKit` backoff/suspended stalls after mirror teardown by immediately recreating suspended `SCStream` sessions and refreshing secondary slot bounds, paired with instant keyframe delivery, Windows `DXGI` `RequestTopologyRefresh()`, and `150 ms` fast `host_info` sync.
- **`v3.8.8` — Desktop Multi-Display Merge-as-One, In-Flight Image Paste Gate & Idle Delay-Spike Bitrate Floor + Unified Still-Frame Sharpening**:
  - **Desktop Multi-Display Merge & Zero-Drop Image Paste Gate**: Added a 1-click button beside the display switcher for desktop controllers to mirror all displays of a macOS or Windows host onto the primary display (restoring layout on disconnect); forwarded image/file `Cmd+V` pastes from the macOS voice bar, held host paste shortcuts while chunked images are in flight (coalescing duplicate presses, never pasting stale clipboard contents, and yielding before input-queue contention), preserved mid-transfer images across window switches, and auto-recompressed `> 12 MB` images;
  - **1.5 Mbps Idle Delay-Spike Floor & Windows/macOS Still-Frame Sharpening**: Bounded initial `300 ms` delay-spike decreases and maintained a `1.5 Mbps` floor while application-limited (preventing `~300 kbps` post-idle blur while keeping full congestion backoff), and unified Windows (`DXGI` / `WGC`) with macOS on a shared `3 quick + 8 × 250 ms` post-motion still-frame sharpening schedule.
- **`v3.8.7` — Cross-Platform Clipboard Sync, Remote Text Input & Video Bitrate Stability Hardening**:
  - **Paced Remote Text Input & Resilient Clipboard Sync**: Upgraded macOS host text injection with `80 ms` paste pacing, `40 ms` key ordering guard, transient pasteboard markers, and `900 ms` idle pasteboard restoration; wired instant Slint runtime wakeups with paste-chord (`Ctrl+V` / `Cmd+V` / `Shift+Insert`) pending-clipboard synchronization, Windows `OpenClipboard` retry backoff, reconnect stale-clipboard suppression, single-shot per-clip Android focus sync, and queued plain-text input coalescing;
  - **MiniRTC Video Bitrate Stabilizer**: Added `VideoBitrateStabilizer` to filter minor BWE jitter (`≤ 4%` micro-dips and `1 s`-paced minor increases) while passing real congestion drops and `≥ 15%` recoveries immediately, eliminating hardware encoder reconfiguration quality pulsing.
- **`v3.8.6` — Full-Stack Sub-Second Instant Connection Acceleration, `5ms/100ms` ICE Pacing, Parallel Codec Prewarm & Windows Host Power Guard**:
  - **MiniRTC Fast ICE & Parallel Codec Prewarm**: Tightened ICE STUN pacing (`Ta = 5 ms`) and initial RTO (`100 ms`), while asynchronously pre-warming cached ECDSA DTLS certificates, STUN/TURN DNS, receiver hardware video decoders, and macOS `VideoToolbox` hardware encoder XPC sessions in parallel with ICE/DTLS;
  - **Host ICE-Gathering Pre-Capture, Zero-Delay Slint Wakeup & Full-Client Signaling Prewarm**: Added atomic Slint event-loop wakeups (eliminating `250 ms` background/tray polling delays), pre-started screen capture during inbound ICE `Gathering` for `0 ms` cached Frame #0 IDR delivery upon DTLS readiness, video-settings sync, and mobile multi-display mirror consolidation, added pre-warmed `C-<ID>` standby controller signaling peers on Desktop (`550–800 ms` saved per connect), and retained early `MediaCodec` hardware keyframes on Android.
- **`v3.8.5` — Windows & macOS Multi-Display Auto-Mirror, Mobile Retina HD Sharpness & Zero-RTT Instant Auto-Unlock**:
  - **Mobile Retina HD & Multi-Monitor Auto-Mirror**: Restored `MaintainResolution` (Quality Priority) + High quality defaults with automatic config migration, macOS virtual display HiDPI Retina priority, and VideoToolbox `1.0 s @ 1.35x` IDR sharpness headroom; multi-display Macs automatically mirror onto the primary Retina screen via `kCGConfigureForAppOnly` during mobile sessions (restoring exact extended topology on disconnect) with instant `ScreenCaptureKit` static-frame delivery;
  - **Zero-RTT Auto-Unlock & Ultra-Fast Handshake/Reconnect**: Host proactively wakes displays, pre-focuses `LockScreenUI`, and pushes a single-use X25519 HPKE unlock challenge at `t = 0 ms` of `Connected` (`< 80 ms` injection, fixing the `3–6 s` stale async lock poll); MiniRTC upgrades to a 12h cached **ECDSA P-256** DTLS certificate (`0.000 ms`, single-MTU flight), `120 ms` DTLS initial retransmit, 5m TURN/STUN DNS cache, `2 ms / 15 ms` interactive KCP, `150 ms` WebSocket/session reconnect, pre-warmed `C-<ID>` mobile controller signaling (`0 ms` tap-to-Join), and zero-wait first-frame delivery.
- **`v3.8.3` — Eliminate Random Bitrate Cliff-Drops & Blurry Lock-In on Stable Networks**:
  - **Idle-Throughput Cliff-Drop Guard**: Fixed `AimdRateControl` collapsing target bitrate by 95%+ down to idle desktop send rate (e.g. `15 Mbps → 200 kbps`) and poisoning `link_capacity_` on an isolated Wi-Fi packet-aggregation jitter spike during or right after static/low-motion desktop viewing, while retaining immediate throughput-based backoff on sustained multi-RTT congestion;
  - **Sub-Second Non-ALR Drop Probe Recovery & 1:1 Native Sharpness Restore**: Resolved the low-bitrate blurry deadlock where active scrolling filled a depressed sub-Mbps budget (preventing ALR entry) and `ProbeController::RequestProbe` ignored non-ALR drops or self-cancelled via conflicting 5s timeout/cooldown windows; added settled `500 ms` zero-loss non-ALR drop recovery probing (`< 1 s` recovery to `85%` pre-drop capacity), shortened ALR probing interval to `3 s`, raised the sub-`2.5 Mbps` additive recovery floor to `160 kbps/s`, unclamped `LossBasedBweV2` from idle acked throughput on `≤ 0.5%` loss links, and reset `native_resolution_probe_attempted` on bandwidth resolution downgrades for `500 ms` direct restoration to `1:1` native sharpness.
- **`v3.8.2` — Razor-Sharp & Zero-Lag 60FPS+ Scrolling, macOS Native Continuous Pixel Wheel & iOS/Android 60–120Hz Inertial Momentum Scrolling**:
  - **Crisp & Ultra-Low-Latency Video**: Bounded `ScreenContent` `EncoderBitrateAdjuster` utilization to `≤ 1.22x` (preventing `2.0x` bitrate-halving blur without VBR queue bloat), configured macOS VideoToolbox with dual-window `DataRateLimits` (`250 ms @ 1.25x` + `1 s @ 1.12x`) while keeping native macOS/Windows Spatial Adaptive QP active, tightened Pacer admission/queue limits to `55/75 ms` (`70/95 ms` on relay), defaulted sessions across Desktop/iOS/Android to `60 FPS + Balanced` adaptation (`1:1 1080p60` on isolated virtual displays to avoid 4K pixel overload), and added `67 ms` post-scroll settle refresh on macOS `ScreenCaptureKit`;
  - **Pixel-Smooth & Inertial Scrolling**: Enabled macOS native continuous pixel scrolling (`kCGScrollEventUnitPixel`), fixed iOS two-finger scroll multi-notch truncation and remainder loss, and added precise `wheel_delta` forwarding plus `60–120 Hz` post-lift inertial momentum scrolling across iOS & Android.
- **`v3.8.1` — Full Privacy Screen ("Turn Off Physical Displays" Virtual Single-Screen Isolation) & Mobile Refresh Fix**:
  - **Multi-Monitor → Single Virtual Display on Connect & Auto-Restore on Disconnect**: Restored the complete `Privacy screen on connect` and `Privacy screen mode` (`Privacy cover` / `Pure black` / **`Turn off physical displays`**), autostart, clipboard, and security controls directly inside the Desktop sidebar `Settings` page with instant persistence;
  - **Mobile (Android & iOS) "My Devices → Refresh" Fix**: Force-invalidates stale 25s WebSocket presence cache on refresh, resolves iOS window tap gesture competition & HTTP `401` forced token refresh retry, and adds pull-to-refresh, signed-out Refresh button, and `Refreshing… → ✓ Refreshed` feedback.
- **`v3.7.6` — 2ms Pacer Micro-Cadence for Silky-Smooth Motion, Seamless Relay→P2P Bitrate Handoff, Zero-IPC macOS CJK Typing & Cleaner UI**:
  - **`2 ms` Pacer Cadence & Smart WAN 60FPS Pacing**: Reduced non-relay Pacer burst interval from `15 ms` (`66.7 Hz` phase beating) to **`2 ms`** (`3 ms` on relay) and hold-back window to **`1 ms` (`1` packet)** (`2.59 ms` Pacer p99 at `1440p120` LAN); disabled legacy webcam `FrameDropper` false drops on `ScreenContent` and evenly paced `>60 FPS` requests to `60 FPS` over WAN/Relay while keeping full `120/144 FPS` on true LAN;
  - **Seamless Relay→P2P Bitrate Handoff & Background Readback Throttling**: Raised fresh WAN P2P start bitrate to `4.0 Mbps` and preserved converged mid-session BWE across live TURN→P2P upgrades; prevented active stream windows from dropping to `640p` preview bounds and throttled background DeskHub GPU→CPU readback to `≤ 15 FPS`;
  - **Zero-IPC macOS CJK Typing & UI Streamlining**: Skipped 4 synchronous WindowServer/Accessibility IPC queries per CJK phrase on macOS hosts with `320 ms` generation-debounced pasteboard restore, and removed unused AI Diagnostics buttons across Desktop, Web Direct, iOS, and Android.
- **`v3.7.5` — Streamlined Hot Paths & Faster Cross-Platform Handshake, Zero Intermittent Stutter / Ultra-Low Input Latency & Browser Direct (`https://IP:52889`) SAN TLS + mDNS Unmasking**:
  - **Faster Cross-Platform Connection Speed**: Removed the `3000 ms` Desktop UPnP SSDP discovery stall, parallelized Trickle ICE STUN/TURN candidate gathering immediately upon sending SDP Offer, and tightened Desktop/iOS pre-connect probe fallback;
  - **Zero Intermittent Stutter & Ultra-Low Latency**: Removed pacer micro-slice throttling and control-byte video debt starvation, restored bounded large-queue draining (`drain_large_queues=true`), capped non-LAN WAN `srflx/prflx` initial bitrate at `2.5 Mbps` (keeping `8 Mbps` on true LAN), locked interactive KCP channels (`mouse`/`keyboard`/`control`) to `5ms + nc=1` permanently, and moved macOS WindowServer IPC & NIC route checks off the main UI thread;
  - **Browser WebRTC Direct (`https://IP:52889`) SAN Certificate & mDNS Fix**: Auto-generates a dedicated `≤365-day` X.509v3 SAN certificate covering `localhost`, `127.0.0.1`, `::1`, and all active LAN/Tailscale IPs without altering port `52888` fingerprints, and unmasks browser `.local` mDNS ICE candidates via the authenticated HTTPS socket IP.
- **`v3.7.4` — Remote-Click Freeze & Long-Idle Recovery Fix, China TUN Browser Direct (`https://IP:52889`) Compatibility, Instant Lock-Screen Auto-Unlock & Visual Desktop Wall Grid Redesign**:
  - **Freeze & Long-Idle Reconnect Fix**: Eliminated background macOS Accessibility focus probes racing Slint `RefCell` when YunDesk is focused, and added instant signaling liveness resume on window wake/connect with fast fallback to fresh session sockets;
  - **China TUN & Dual-Listener Browser Direct (`https://IP:52889`)**: Prioritized physical LAN NICs over virtual Clash/Sing-box/Mihomo TUN (`172.19.0.1` / `198.18.0.1`) and Docker/WSL gateways, bound independent native IPv4 (`0.0.0.0`) + IPv6 (`[::]`) listeners, and synthesized exact-interface & `127.0.0.1` loopback host ICE candidates;
  - **Instant Lock-Screen Auto-Unlock Across All Platforms**: Fixed macOS post-wake lock-state delay and password-box focus reveal with paced HID keystrokes, added live host `yundesk_lock_state` push notifications, and wired automatic HPKE v2 lock-screen unlock across Desktop, iOS (Keychain persistence), and Android (120ms trigger);
  - **Visual Desktop Wall Grid Redesign**: Redesigned inline Desktop Wall into a responsive 2/3-column 16:9 monitor grid with clean localized badges and non-overlapping action buttons.
- **`v3.7.3` — Browser WebRTC Direct Brand Logo & Favicon + Desktop Wall / DeskHub 1-Click Disconnect & Remove**:
  - **Embedded Brand Logo on Browser Direct (`https://IP:52889`)**: Offline-embedded 128x128 Retina YunDesk Ice-Blue dual-squircle logo (`/logo.png` & `/favicon.ico`) across the login card, live HUD control bar, and browser tab icon;
  - **DeskHub Wall 1-Click Disconnect & Remove**: Added live `Connected` badges, `Disconnect`, and `Remove` buttons on inline Desktop Wall cards, persistent action bars on connected standalone DeskHub tiles, and explicit `Disconnect` + `Remove from DeskHub` actions in the focused-device top bar (automatically tearing down DeskHub-only background streams on removal).
- **`v3.7.2` — Out-of-the-Box Browser WebRTC Direct (`https://IP:52889`) Hardening & Full iOS / Android Wake-on-LAN + Zero-PII AI Diagnostics Parity**:
  - **Turnkey Browser Direct (`https://IP:52889`) & Lifecycle Fix**: Default-enabled INI persistence, IPv6/IPv4 dual-stack bind, direct 6-character home password sync, live Settings toggle + Home `Web Direct` 1-click copy, zero zombie session slot leaks on tab close, host-side `Disconnect` kick + `Browser (IP)` labels, plus CJK/Unicode text input, paste forwarding, Show Desktop, and blur key release;
  - **iOS & Android Wake-on-LAN + Zero-PII AI Diagnostics**: Automatic remote MAC/subnet learning on connect, 1-tap offline **`⚡ Wake`** cards (local UDP magic packets + cross-subnet peer-relayed wake), and 1-tap **`Copy AI Diagnostics (Zero-PII)`** in both mobile session menus and Network Status panels.
- **`v3.7.1` — Embedded Browser WebRTC Viewer (`https://IP:52889`), Peer-Relayed Wake-on-LAN, Zero-PII AI Diagnostics & 120FPS Micro-Burst Preemption**:
  - **Zero-Install Browser Direct (`https://IP:52889`)**: Embedded HTTPS + WebRTC viewer bound strictly to private LAN / Tailscale / WireGuard interfaces with PBKDF2 auth, brute-force backoff, and zero external CDN requests;
  - **Auto MAC Learning & Cross-Subnet Wake-on-LAN**: Automatic MAC/subnet learning on connect, 1-click local magic packet or cross-subnet peer-relayed wake (`yundesk_wol_relay`), plus `crossdesk-cli wol`;
  - **Zero-PII `Copy for AI` & [`SKILL.md`](SKILL.md)**: 1-click anonymized stream diagnostics (all IPs, ports, peer IDs, and `YDS-/YDM-/YD-` tokens scrubbed) paired with root `SKILL.md` for AI agents;
  - **MiniRTC 16-Packet Micro-Burst Preemption & Seeded Benchmark**: Lock-free 64B-aligned `SpscSlabRing`, lock-free RTP pre-packetization, and high-priority control/audio preemption delivering **`5.96 ms` E2E p99** at `1440p120` (`≤ 2.79 ms` control link wait);
  - **Windows GPU-less VM & Pure Wayland Hardening**: 0ms instant `GDI + OpenH264` fallback on Microsoft Basic Render Driver (`0x1414:0x008C`), plus native Linux `wlroots` / Sway / Hyprland virtual headless output, XDG Portal `PersistMode=2` token persistence, and `wl-clipboard` support.
- **Online-Only In-Session Quick-Switch Bar & 12-Language Native UI/Docs (`v3.7.0`)**: The floating in-session `⇄ Switch Screen/Device` bar strictly filters out all offline history/cloud devices and deduplicates by peer ID (only active/connected/online devices appear); completed native 12-language client localization (including RTL Hebrew) alongside a 12-language GitHub documentation switcher, official iOS App Store link, and AI 1-click self-hosted deployment guide.
- **Strict OS Lock-Screen Guard (`v3.6.9`, Zero Password Leakage Into Open Dialogs)**: Separated macOS OS-level session lock verification (`CGSessionCopyCurrentDictionary`) from ordinary password inputs, enforced pre-challenge and post-wake OS lock-screen verification on macOS and Windows hosts, and gated mobile auto-unlock on `lock_verified: true` while skipping mid-session reconnects.
- **Pure-Bitmap Screenshot Clipboard & "My Devices" Official / Self-Hosted Badges**: Published pure native bitmap clipboard formats (`PNG / TIFF / CF_DIB`) without temporary `FileURL / CF_HDROP` paths for screenshots, and added clear **Official Public / Self-Hosted** server badges with persisted cross-server routing on all **My Devices** cards.
- **Sleeping Mac Offline Accuracy, Show Desktop, Instant Text-Focus Keyboard & Post-Reboot Login (`v3.6.8`)**: macOS IOKit sleep interception + DarkWake filtering, `yundesk_show_desktop` native Fullscreen exit, Accessibility `yundesk_text_focus` zero-lag mobile IME popup, and macOS `LoginWindow` pre-login daemon + remote auto-login controls.

See [`apps/desktop/resources/release-notes.json`](apps/desktop/resources/release-notes.json) for full release history.

---

<a id="screenshots"></a>

## 🖼️ Interface Preview (v3.7.0 Luminous Ice-Blue UI)

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/desktop-main-en.png" alt="YunDesk v3.7.0 Desktop 2-Column Workspace" /><br />
      <sub><b>Desktop 2-Column Workspace (v3.7.0)</b>: Sidebar navigation, Ice-Blue local card, One-Time Cross-Server Code bar, encrypted server pill & visual My Devices</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/desktop-lan-en.png" alt="YunDesk Zero-Config LAN Direct Mode" /><br />
      <sub><b>Zero-Config LAN Direct Mode</b>: Connect directly via IP:52888 and 6-digit password without any signaling server</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/mobile-hub-en.png" width="320" alt="YunDesk v3.6.8 Mobile Home & My Devices" /><br />
      <sub><b>Mobile Ice-Blue Home & My Devices</b>: YDS encrypted server shield, Cross-Server Pass & 1-tap passwordless cloud devices</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/mobile-live-en.png" width="320" alt="YunDesk v3.6.8 60 FPS Mobile Session" /><br />
      <sub><b>60 FPS Metal Session & Quick Dock</b>: 1-tap Remote IME switching, trackpad virtual mouse & instant text-focus keyboard</sub>
    </td>
  </tr>
</table>

---

<a id="ai-one-command-self-hosted-server"></a>

## 🤖 AI One-Command Self-Hosted Server (1-Minute Setup)

Deploy your own unrestricted signaling & TURN relay server on any Linux VPS (1 vCPU / 1 GB RAM+) using [`server/deploy.sh`](server/deploy.sh), [`server/compose.yaml`](server/compose.yaml), and [`server/.env.example`](server/.env.example).

### Option A: Paste Into Your AI Agent (Claude Code / Cursor / Antigravity / Codex)

```text
SSH into my Linux server and deploy the official YunDesk self-hosted server end-to-end:
1. Run: curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
2. Verify EXTERNAL_IP / INTERNAL_IP in /opt/yundesk-server/.env, confirm yundesk_signal and coturn are healthy in `docker compose ps`, and verify TCP 9099 + TCP/UDP 3478 are listening.
3. Remind me to allow TCP 9099, TCP/UDP 3478, and UDP 50000-60000 in my cloud security group, then print the exact Host and Port (9099) to enter in YunDesk -> Account & Server -> Self-Hosted Server (so I can export a YDS- encrypted access code for my iPhone, Android, and laptops).
```

### Option B: 1-Line Terminal Command on Your Linux Server

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

The script automatically installs Docker if needed, detects public/private IPs, generates 256-bit random `COTURN` secrets, configures `ufw` / `firewalld` (**TCP 9099**, **TCP/UDP 3478**, **UDP 50000–60000**), starts `yundesk_signal` + `coturn`, and waits until health checks pass. Enter your server in **Account & Server → Self-Hosted Server**, then copy the **`YDS-` encrypted access code** to onboard iOS, Android, and desktop devices with zero plaintext domain exposure. See [Self-Hosting Guide](docs/SELF_HOSTING_EN.md).

---

<a id="downloads--building"></a>

## 📦 Downloads & Building

- 🍎 **iOS / iPadOS (Official App Store)**: **[Download YunDesk on the App Store](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: Download installers & signed APKs from **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)**

Or build from source:

```bash
git clone --recurse-submodules https://github.com/AiyaFun/yundesk.git
cd yundesk
```

See [Build Guide (English)](docs/BUILD_EN.md), [User Guide](docs/USER_GUIDE_EN.md), [CLI Guide](apps/cli/README.md), and [MCP Guide](apps/mcp/README.md).

---

<a id="support--community-thanks"></a>

## 💚 Support & Community Feedback Thanks

### 🙏 Thank You to Everyone Submitting Issues & Feedback

Every quality-of-life improvement in YunDesk—from conflict-free remote IME shortcut syncing and pure-bitmap screenshot paste to accurate sleeping-Mac presence, post-reboot pre-login unlock, and `YDS-` domain encryption—is driven by real-world feedback from our users.

- **Huge thanks to every single person who submits bug reports, feature ideas, compatibility notes, and discussions in [GitHub Issues](https://github.com/AiyaFun/yundesk/issues)!**
- Found an edge case or have an idea that would make YunDesk even better? **[👉 Open an Issue anytime](https://github.com/AiyaFun/yundesk/issues/new)**—every submission is read with gratitude and actively tracked.

### ☕ Sponsor via WeChat Pay

If YunDesk saves you time or powers your self-hosted workflow, please consider giving the repository a **⭐ Star** or supporting ongoing open-source development via **WeChat Pay** below (100% optional—all core features remain free and open-source forever):

<div align="center">
  <img src="docs/images/donate-wechat.png" width="230" alt="Sponsor YunDesk via WeChat Pay" />
  <p><sub>💚 Thank you for your stars, issues, and support!</sub></p>
</div>

---

## 📄 License

Licensed under the [GNU General Public License v3.0 (GPL-3.0)](LICENSE).
