---
name: yundesk
description: Autonomously deploy, configure, connect, wake (WoL), inspect, and troubleshoot YunDesk self-hosted & P2P remote desktop across macOS, Windows, Linux (X11 & Wayland), iOS, Android, Browser WebRTC Viewer, CLI, and MCP.
---

# YunDesk (云桌) Agent Skill

YunDesk (`https://github.com/AiyaFun/yundesk`, GPL-3.0-only) is a high-frame-rate (up to 144 FPS H.265 / AV1 / H.264), end-to-end DTLS-SRTP encrypted, 100% self-hostable remote desktop platform supporting **macOS**, **Windows** (including pre-login `SYSTEM` service & GPU-less VM software fallback), **Linux** (X11, Xvfb, and native Wayland / Hyprland / Sway headless), **iOS / iPadOS**, **Android** (controller + rootless 1080p controlled host), **zero-install Browser WebRTC Viewer**, **Terminal CLI (`crossdesk-cli`)**, and **AI Agent MCP (`@chunkdash/crossdesk-mcp`)**.

## Core Security & Privacy Principles (Mandatory)
1. **Reply in the user's language.**
2. **Never expose secrets in arguments, chat logs, or public issues**:
   - Never pass 6-character device access passwords or OS lock-screen passwords via plain command-line flags or shell history. Use hidden TTY prompts, `--password-fd 3`, or local MCP keychain pairing (`crossdesk-mcp setup`).
   - Always redact real server IPs/domains, `YDS-` encrypted server codes, `YD-XXXX-XXXX` one-time cross-server codes, `YDM-` mutual tokens, and 9-digit device IDs as `<redacted>` when drafting bug reports or external diagnostics.
   - Prefer the built-in **`Copy for AI` (`复制 AI 诊断`)** button in the YunDesk stream network panel (or browser viewer), which emits a zero-PII diagnostic snapshot (`YunDesk Diagnostics: v1 (zero-pii)`).

---

## 1. Choosing the Best Connection Mode

Ask or infer the user's topology before configuring:

1. **Zero-Server LAN / VPN / Tailscale Direct Mode (`IP:52888` & Browser Viewer `https://IP:52889`)**:
   - Best when both devices share Wi-Fi, Ethernet, WireGuard, ZeroTier, or **Tailscale**.
   - **Native App / CLI**: Connect directly to `<LAN-or-Tailscale-IP>:52888` using the host's 6-character LAN password.
   - **Zero-Install Browser Viewer**: Open `https://<LAN-or-Tailscale-IP>:52889` on any desktop, iPad, or phone browser on the same LAN/Tailnet, enter the 6-character LAN password, and stream hardware-decoded WebRTC video/audio with zero viewer app installation.
2. **100% Private Self-Hosted Server (`YDS-` Encrypted Server Code)**:
   - Best for cross-internet remote control across arbitrary networks, mobile 4G/5G, and multi-device "My Devices" directory without relying on third-party clouds.
   - Export the configured server as an encrypted `YDS-` token so team members or secondary devices never see raw server IPs/domains on screen.
3. **High-Speed Rail / Symmetric CGNAT (`Tailscale + Domestic Self-Hosted DERP`)**:
   - When roaming across cellular base stations (350 km/h high-speed rail) or double symmetric NAT, deploy a private domestic DERP node in 1 minute:
     ```bash
     sudo DERP_HOST=<VPS_PUBLIC_IP> DERP_PORT=33445 STUN_PORT=3478 REGION_ID=901 REGION_NAME=China-DERP \
       bash scripts/deploy_tailscale_derp.sh
     ```
   - Set `"OmitDefaultRegions": true` in Tailscale ACL `derpMap` (see `docs/TAILSCALE_GUIDE.md`) so traffic never detours through overseas relays.

---

## 2. Self-Hosted Server Deployment (1-Minute Setup)

On a clean Debian/Ubuntu `x86_64` VPS (1C1G+ works, Docker or systemd):

### Option A: Docker Compose (`server/`)
```bash
cd server
sudo bash deploy.sh
```

### Option B: Native systemd (`docs/YUNDESK-AI-DEPLOY.md`)
- Ensure firewall / cloud security group allows:
  - `9099/TCP` (WSS signaling & encrypted `YDS-` / `YD-` coordination)
  - `3478/TCP+UDP` (Coturn STUN/TURN)
  - `50000-60000/UDP` (TURN media relay range)
- Verify health after setup:
  ```bash
  ss -tulpn | grep -E '9099|3478'
  ```

---

## 3. Terminal CLI, Wake-on-LAN & AI Agent (MCP)

### A. CLI Health Check & Wake-on-LAN (`crossdesk-cli`)
```bash
# Inspect CLI capabilities and automation protocol version
crossdesk-cli doctor --json

# Wake a sleeping/powered-off host on the local subnet via UDP magic packet
crossdesk-cli wol AA:BB:CC:DD:EE:FF --broadcast 192.168.1.255 --json

# Interactive terminal remote desktop (Kitty / Sixel / ANSI)
crossdesk-cli view <9-digit-id-or-lan-target> --renderer auto
```
- **Cross-Subnet Peer-Relayed Wake-on-LAN**: When waking an offline machine from a different network in the Desktop GUI (**My Devices -> Card Menu -> Wake on LAN / 远程唤醒**), YunDesk automatically learns each device's MAC & subnet broadcast during its first online session, sends local UDP magic packets, and relays `yundesk_wol_relay` through any currently connected online peer on the target LAN.

### B. Headless Linux (X11 & Pure Wayland) and GPU-less Windows VMs
- **Linux Headless (`docs/HEADLESS.md`)**:
  - Automatically discovers and attaches to an active user **Wayland** (`$XDG_RUNTIME_DIR/wayland-*` on Hyprland, Sway, GNOME, KDE) or **X11** desktop without clobbering `WAYLAND_DISPLAY`:
    ```bash
    crossdesk --headless
    ```
  - On headless **Hyprland** or **Sway** with 0 physical monitors, YunDesk automatically provisions a virtual headless output (`hyprctl output create headless` / `swaymsg create_output`, default `1920x1080` or `--headless-size WxH`). When no desktop is running, it falls back to headless `sway`/`weston` or `Xvfb`.
- **Windows GPU-less Cloud VMs (`Microsoft Basic Render Driver` `0x1414:0x008C`)**:
  - YunDesk automatically detects software-only display adapters (`0x1414:0x008C` / WARP) and 0-output headless VMs, selecting zero-stall **GDI capture + OpenH264 software encoding** immediately on frame 0 without black-screen timeouts.

### C. AI Agent Control via MCP (`apps/mcp/`)
- Launch the MCP server (`@chunkdash/crossdesk-mcp`) so coding agents can observe screens, query accessibility trees, transfer files, and act with live human-in-the-loop pause/takeover supervision:
  ```bash
  node apps/mcp/dist/main.js serve --stdio --panel=browser
  ```

---

## 4. Troubleshooting with `Copy for AI` Diagnostics

Ask the user to open the network status icon in the YunDesk stream toolbar and click **`Copy for AI` (`复制 AI 诊断`)**, then paste the redacted block:

1. **`Hints: relay_active_check_udp_firewall_or_symmetric_nat` (`Transport: turn-relay`)**:
   - Ephemeral outbound/inbound UDP is blocked by local firewall, corporate NAT, or conflicting TUN proxy.
   - Fix in order:
     1. Bypass proxy/TUN interception for YunDesk and Tailscale (`100.64.0.0/10`, `fd7a:115c:a1e0::/48`).
     2. Enable local & router IPv6 or UPnP / NAT-PMP to escape symmetric IPv4 CGNAT.
     3. For LAN/Tailnet peers, verify `TCP 52888` (native LAN) / `TCP 52889` (browser WebRTC viewer) + ephemeral WebRTC `UDP` are permitted by `ufw` / `nftables` / Windows Defender Firewall.
2. **`Hints: high_rtt_above_120ms_check_derp_or_relay_region`**:
   - Traffic is hair-pinning through an overseas TURN or Tailscale DERP relay. Deploy a regional self-hosted YunDesk TURN or domestic Tailscale DERP (`scripts/deploy_tailscale_derp.sh`).
3. **`Hints: hevc_decode_timeout_fallback_active` or `decode_fps_below_50pct_of_target`**:
   - Receiver lacks hardware HEVC decode or GPU is throttled; switch session codec to `H.264` (`settings set codec h264` in headless console or Stream Video Settings).
4. **macOS Permissions / Lock-Screen LoginWindow**:
   - Ensure **Screen Recording** and **Accessibility** permissions are granted to YunDesk in `System Settings -> Privacy & Security`. For pre-login macOS unlock after reboot, enable **Startup & Auto-Login** management from the controller toolbar.
