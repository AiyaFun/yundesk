#!/usr/bin/env bash
# ==============================================================================
# YunDesk × Tailscale 国内自建 DERP 中继节点一键部署脚本
# 支持: Ubuntu / Debian / CentOS / Rocky / AlmaLinux (x86_64 & arm64)
#
# 用法:
#   curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/scripts/deploy_tailscale_derp.sh | sudo bash
#   或带环境变量非交互部署:
#   sudo DERP_HOST=1.2.3.4 DERP_PORT=33445 STUN_PORT=3478 REGION_ID=901 REGION_NAME=cn-derp bash scripts/deploy_tailscale_derp.sh
# ==============================================================================
set -euo pipefail

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
CYAN='\033[0;36m'
NC='\033[0m'

info()  { echo -e "${CYAN}[INFO]${NC} $*"; }
ok()    { echo -e "${GREEN}[OK]${NC} $*"; }
warn()  { echo -e "${YELLOW}[WARN]${NC} $*"; }
fatal() { echo -e "${RED}[ERROR]${NC} $*"; exit 1; }

if [[ "${EUID}" -ne 0 ]]; then
  fatal "请使用 root 或 sudo 运行本脚本（例如: sudo bash $0）"
fi

# 1. 自动探测公网 IP（支持用户通过 DERP_HOST 覆盖，可填 IP 或已解析域名）
detect_public_ip() {
  local ip=""
  for url in "https://api.ipify.org" "https://ip.sb" "https://ifconfig.me"; do
    ip=$(curl -fsS --max-time 5 "$url" 2>/dev/null | tr -d '[:space:]' || true)
    if [[ "$ip" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
      echo "$ip"
      return 0
    fi
  done
  return 1
}

DEFAULT_HOST="$(detect_public_ip || true)"
DERP_HOST="${DERP_HOST:-}"
DERP_PORT="${DERP_PORT:-33445}"
STUN_PORT="${STUN_PORT:-3478}"
REGION_ID="${REGION_ID:-901}"
REGION_CODE="${REGION_CODE:-cn}"
REGION_NAME="${REGION_NAME:-China-DERP}"
VERIFY_CLIENTS="${VERIFY_CLIENTS:-false}"
CERT_DIR="${CERT_DIR:-/opt/yundesk-derp/certs}"
CONTAINER_NAME="${CONTAINER_NAME:-yundesk-tailscale-derper}"

if [[ -z "$DERP_HOST" ]]; then
  if [[ -t 0 ]]; then
    read -r -p "请输入服务器公网 IP 或域名 [默认: ${DEFAULT_HOST:-无}]: " input_host
    DERP_HOST="${input_host:-$DEFAULT_HOST}"
  else
    DERP_HOST="$DEFAULT_HOST"
  fi
fi

[[ -n "$DERP_HOST" ]] || fatal "无法自动获取公网 IP，请通过 DERP_HOST=<公网IP或域名> 指定"

IS_IP=false
if [[ "$DERP_HOST" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  IS_IP=true
fi

info "部署参数:"
echo "  DERP_HOST      = ${DERP_HOST} (IP模式: ${IS_IP})"
echo "  DERP_PORT      = ${DERP_PORT} (TCP)"
echo "  STUN_PORT      = ${STUN_PORT} (UDP)"
echo "  REGION_ID      = ${REGION_ID} (${REGION_CODE} / ${REGION_NAME})"
echo "  VERIFY_CLIENTS = ${VERIFY_CLIENTS}"

# 2. 检查并安装 Docker
if ! command -v docker >/dev/null 2>&1; then
  info "未检测到 Docker，正在自动安装..."
  curl -fsSL https://get.docker.com | sh
  systemctl enable --now docker
fi
systemctl start docker >/dev/null 2>&1 || true
ok "Docker 就绪: $(docker --version)"

# 3. 准备自签证书（免备案 IP 模式或自签域名模式）
mkdir -p "${CERT_DIR}"
CERT_FILE="${CERT_DIR}/${DERP_HOST}.crt"
KEY_FILE="${CERT_DIR}/${DERP_HOST}.key"

if [[ ! -f "$CERT_FILE" || ! -f "$KEY_FILE" ]]; then
  info "正在生成 10 年期自签名 TLS 证书（适配 Tailscale DERP IP/域名直连）..."
  if [[ "$IS_IP" == "true" ]]; then
    SAN_EXT="subjectAltName=IP:${DERP_HOST}"
  else
    SAN_EXT="subjectAltName=DNS:${DERP_HOST}"
  fi
  openssl req -x509 -newkey rsa:4096 -sha256 -days 3650 -nodes \
    -keyout "${KEY_FILE}" \
    -out "${CERT_FILE}" \
    -subj "/CN=${DERP_HOST}" \
    -addext "${SAN_EXT}" >/dev/null 2>&1
  ok "证书已生成: ${CERT_FILE}"
else
  ok "复用已有证书: ${CERT_FILE}"
fi

# 4. 放行宿主机防火墙端口（ufw / firewalld）
if command -v ufw >/dev/null 2>&1 && ufw status 2>/dev/null | grep -qi "active"; then
  info "正在通过 ufw 放行 TCP ${DERP_PORT} 与 UDP ${STUN_PORT}..."
  ufw allow "${DERP_PORT}/tcp" >/dev/null 2>&1 || true
  ufw allow "${STUN_PORT}/udp" >/dev/null 2>&1 || true
elif command -v firewall-cmd >/dev/null 2>&1 && systemctl is-active --quiet firewalld; then
  info "正在通过 firewalld 放行 TCP ${DERP_PORT} 与 UDP ${STUN_PORT}..."
  firewall-cmd --permanent --add-port="${DERP_PORT}/tcp" >/dev/null 2>&1 || true
  firewall-cmd --permanent --add-port="${STUN_PORT}/udp" >/dev/null 2>&1 || true
  firewall-cmd --reload >/dev/null 2>&1 || true
fi

# 5. 启动 DERP 容器
IMAGE="fredliang/derper:latest"
info "拉取并启动 ${IMAGE}..."
docker rm -f "${CONTAINER_NAME}" >/dev/null 2>&1 || true

EXTRA_MOUNTS=()
if [[ "${VERIFY_CLIENTS}" == "true" ]]; then
  if [[ -S /var/run/tailscale/tailscaled.sock ]]; then
    EXTRA_MOUNTS+=(-v /var/run/tailscale/tailscaled.sock:/var/run/tailscale/tailscaled.sock)
  else
    warn "VERIFY_CLIENTS=true 但未找到 /var/run/tailscale/tailscaled.sock，请先在本机安装并登录 tailscale。"
  fi
fi

docker run -d \
  --name "${CONTAINER_NAME}" \
  --restart always \
  -p "${DERP_PORT}:${DERP_PORT}/tcp" \
  -p "${STUN_PORT}:${STUN_PORT}/udp" \
  -v "${CERT_DIR}:/app/certs:ro" \
  "${EXTRA_MOUNTS[@]}" \
  -e DERP_CERT_MODE=manual \
  -e DERP_CERT_DIR=/app/certs \
  -e DERP_DOMAIN="${DERP_HOST}" \
  -e DERP_ADDR=":${DERP_PORT}" \
  -e DERP_HTTP_PORT=-1 \
  -e DERP_STUN=true \
  -e DERP_STUN_PORT="${STUN_PORT}" \
  -e DERP_VERIFY_CLIENTS="${VERIFY_CLIENTS}" \
  "${IMAGE}" >/dev/null

sleep 2
if ! docker ps --format '{{.Names}}' | grep -qx "${CONTAINER_NAME}"; then
  docker logs --tail 30 "${CONTAINER_NAME}" || true
  fatal "DERP 容器启动失败，请检查上方日志"
fi

ok "Tailscale 国内自建 DERP 节点已成功启动！"
echo ""
echo -e "${YELLOW}==================== 重要：下一步配置 ====================${NC}"
echo "1. 请在云服务器安全组（阿里云 / 腾讯云 / 华为云等）放行："
echo "   - TCP ${DERP_PORT} (DERP 中继与握手)"
echo "   - UDP ${STUN_PORT} (STUN NAT 穿透)"
echo ""
echo "2. 打开 Tailscale 控制台 → Access Controls (ACL)，将以下 derpMap 合并到 JSON 顶层："
echo ""
if [[ "$IS_IP" == "true" ]]; then
cat <<EOF
"derpMap": {
  "OmitDefaultRegions": true,
  "Regions": {
    "${REGION_ID}": {
      "RegionID": ${REGION_ID},
      "RegionCode": "${REGION_CODE}",
      "RegionName": "${REGION_NAME}",
      "Nodes": [
        {
          "Name": "${REGION_ID}a",
          "RegionID": ${REGION_ID},
          "HostName": "${DERP_HOST}",
          "IPv4": "${DERP_HOST}",
          "DERPPort": ${DERP_PORT},
          "STUNPort": ${STUN_PORT},
          "InsecureForTests": true
        }
      ]
    }
  }
}
EOF
else
cat <<EOF
"derpMap": {
  "OmitDefaultRegions": true,
  "Regions": {
    "${REGION_ID}": {
      "RegionID": ${REGION_ID},
      "RegionCode": "${REGION_CODE}",
      "RegionName": "${REGION_NAME}",
      "Nodes": [
        {
          "Name": "${REGION_ID}a",
          "RegionID": ${REGION_ID},
          "HostName": "${DERP_HOST}",
          "DERPPort": ${DERP_PORT},
          "STUNPort": ${STUN_PORT},
          "InsecureForTests": true
        }
      ]
    }
  }
}
EOF
fi
echo ""
echo "3. 在客户端验证连接状态（确认走直连 via <ip>:port 或低延迟国内 DERP）："
echo "   tailscale netcheck"
echo "   tailscale ping <被控端Tailscale_IP>"
echo ""
echo "4. 在 YunDesk 客户端中，直接输入被控端的 Tailscale 虚拟 IP（100.x.y.z）进行直连即可！"
echo "   （如需防止他人白嫖节点，可在本机安装 tailscale 登录后，以 VERIFY_CLIENTS=true 重跑本脚本）"
echo -e "${YELLOW}==========================================================${NC}"
