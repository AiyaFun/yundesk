#!/usr/bin/env bash
# YunDesk USB/IP 外设透传辅助脚本（支持游戏手柄、加密狗、U 盾、USB 摄像头）
# 用法：
#   ./scripts/usbip_passthrough.sh list
#   sudo ./scripts/usbip_passthrough.sh export <busid>
#   sudo ./scripts/usbip_passthrough.sh attach <host_ip> <busid>
#   sudo ./scripts/usbip_passthrough.sh detach <port>

set -euo pipefail

cmd="${1:-help}"

require_usbip() {
  if ! command -v usbip >/dev/null 2>&1; then
    echo "错误：未找到 usbip 命令。" >&2
    echo "  Debian/Ubuntu: sudo apt install -y usbip hwdata" >&2
    echo "  Windows:       请使用 https://github.com/dorssel/usbipd-win" >&2
    exit 1
  fi
}

case "$cmd" in
  list)
    require_usbip
    usbip list -l
    ;;
  export)
    require_usbip
    busid="${2:-}"
    if [ -z "$busid" ]; then
      echo "用法: sudo $0 export <busid>" >&2
      exit 1
    fi
    modprobe usbip-core 2>/dev/null || true
    modprobe usbip-host 2>/dev/null || true
    if ! pgrep -x usbipd >/dev/null 2>&1; then
      usbipd -D
    fi
    usbip bind -b "$busid"
    echo "已导出 USB 设备 ${busid}，被控端可执行：sudo $0 attach <本机IP> ${busid}"
    ;;
  attach)
    require_usbip
    host="${2:-}"
    busid="${3:-}"
    if [ -z "$host" ] || [ -z "$busid" ]; then
      echo "用法: sudo $0 attach <host_ip> <busid>" >&2
      exit 1
    fi
    modprobe vhci-hcd 2>/dev/null || true
    usbip attach -r "$host" -b "$busid"
    echo "已挂载远端 USB 设备 ${host}:${busid}"
    ;;
  detach)
    require_usbip
    port="${2:-}"
    if [ -z "$port" ]; then
      usbip port
      echo "用法: sudo $0 detach <port>" >&2
      exit 1
    fi
    usbip detach -p "$port"
    ;;
  *)
    echo "YunDesk USB/IP 外设透传辅助脚本"
    echo "  $0 list                     列出本机可透传的 USB 设备"
    echo "  sudo $0 export <busid>      导出本机 USB 设备"
    echo "  sudo $0 attach <ip> <busid> 挂载远端 USB 设备"
    echo "  sudo $0 detach <port>       卸载已挂载的远端 USB 设备"
    ;;
esac
