# YunDesk 硬件外设透传指南（手柄 / 摄像头 / USB 设备）

本文介绍如何在 YunDesk 远程控制会话中使用外设透传能力，以及面向后续内置协议的扩展说明。

## 1. 游戏模式（相对鼠标锁定）— 已内置

在远程控制窗口顶部悬浮控制条中，点击 **手柄图标** 即可开启/退出 **游戏模式**：
- 自动锁定鼠标指针并转发相对位移（适合 3D 游戏、Blender、CAD 视角旋转）。
- 按 `Esc` 键可随时退出游戏模式。

## 2. USB 外设局域网/组网透传（游戏手柄、加密狗、U 盾、摄像头）

在同一局域网或 Tailscale/ZeroTier 组网下，可直接使用仓库自带的 [`scripts/usbip_passthrough.sh`](../scripts/usbip_passthrough.sh) 借助标准 **USB/IP** 协议把本地 USB 设备透传给远端主机：

```bash
# 1) 在插有外设的本地机器列出可透传设备
./scripts/usbip_passthrough.sh list

# 2) 在本地机器导出指定总线 ID（例如 1-2）
sudo ./scripts/usbip_passthrough.sh export 1-2

# 3) 在被控端主机挂载该外设
sudo ./scripts/usbip_passthrough.sh attach <本地IP> 1-2
```

- **Windows 被控端**：可安装开源 [usbipd-win](https://github.com/dorssel/usbipd-win) 或 `usbip-win2` 客户端挂载远端 USB 设备。
- **Linux 主机**：安装 `usbip`（`sudo apt install linux-tools-generic hwdata`）并加载 `vhci-hcd` / `usbip-host` 内核模块即可。

## 3. 虚拟摄像头 / 音频回传

- **音频**：在远程控制条开启声音图标即可实时回传远端系统音频。
- **虚拟摄像头**：在控制端使用 OBS Virtual Camera（或 macOS Continuity Camera）配合局域网 NDI/RTSP 推流，被控端即可直接识别为本地摄像头用于视频会议。

## 4. 后续内置数据通道协议预留（Roadmap）

YunDesk 底层使用 SDL3（已原生支持 Xbox / PlayStation / Switch Pro 手柄事件采集）与 MiniRTC 独立有序/无序数据通道。后续版本计划在现有 `RemoteAction` 控制通道中新增：
- `gamepad_state`：摇杆轴（LX/LY/RX/RY）、扳机（LT/RT）、按键位掩码与震动反馈，Windows 侧通过 ViGEmBus、Linux 侧通过 `uinput` 注入。
- `camera_uplink`：独立低延迟视频上行轨道注入被控端虚拟摄像头。
