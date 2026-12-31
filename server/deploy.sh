#!/usr/bin/env bash
set -euo pipefail

DEPLOY_DIR="${YUNDESK_DEPLOY_DIR:-/opt/yundesk-server}"
RAW_BASE="https://raw.githubusercontent.com/AiyaFun/yundesk/main/server"

echo "==> [1/5] 检查 Docker 与 Docker Compose..."
if ! command -v docker >/dev/null 2>&1; then
  echo "未检测到 Docker，正在自动安装..."
  curl -fsSL https://get.docker.com | sh
  systemctl enable --now docker || true
fi
if ! docker compose version >/dev/null 2>&1; then
  echo "ERROR: 需要 Docker Compose v2 插件，请先升级 Docker 后重试。" >&2
  exit 1
fi

echo "==> [2/5] 准备部署目录 ${DEPLOY_DIR}..."
mkdir -p "${DEPLOY_DIR}/data" "${DEPLOY_DIR}/logs"
cd "${DEPLOY_DIR}"

if [ ! -f compose.yaml ]; then
  curl -fsSL "${RAW_BASE}/compose.yaml" -o compose.yaml
fi
if [ ! -f .env.example ]; then
  curl -fsSL "${RAW_BASE}/.env.example" -o .env.example
fi

echo "==> [3/5] 自动探测公网 / 内网 IP 并生成 .env..."
if [ ! -f .env ]; then
  cp .env.example .env
  EXT_IP="${EXTERNAL_IP:-$(curl -fsSL --max-time 8 https://api.ipify.org || curl -fsSL --max-time 8 https://ifconfig.me)}"
  INT_IP="${INTERNAL_IP:-$(ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") print $(i+1)}' | head -n1)}"
  INT_IP="${INT_IP:-$EXT_IP}"
  AUTH_SECRET="$(openssl rand -hex 32)"
  NONCE_SECRET="$(openssl rand -hex 32)"

  sed -i.bak \
    -e "s|^EXTERNAL_IP=.*|EXTERNAL_IP=${EXT_IP}|" \
    -e "s|^INTERNAL_IP=.*|INTERNAL_IP=${INT_IP}|" \
    -e "s|^COTURN_AUTH_SECRET=.*|COTURN_AUTH_SECRET=${AUTH_SECRET}|" \
    -e "s|^COTURN_STATELESS_NONCE_SECRET=.*|COTURN_STATELESS_NONCE_SECRET=${NONCE_SECRET}|" \
    .env && rm -f .env.bak
  echo "已生成 .env: EXTERNAL_IP=${EXT_IP}, INTERNAL_IP=${INT_IP}"
else
  echo "保留现有 .env 配置。"
fi

# 读取配置用于展示
# shellcheck disable=SC1091
source .env

echo "==> [4/5] 放行系统防火墙端口..."
SIGNAL_PORT="${YUNDESK_SIGNAL_PORT:-9099}"
TURN_PORT="${COTURN_PORT:-3478}"
if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
  if [ -n "${ALLOWED_CIDRS:-}" ]; then
    echo "启用接入白名单 ALLOWED_CIDRS=${ALLOWED_CIDRS}..."
    IFS=',' read -ra CIDRS <<< "${ALLOWED_CIDRS}"
    for cidr in "${CIDRS[@]}"; do
      cidr="$(echo "${cidr}" | xargs)"
      [ -z "${cidr}" ] && continue
      ufw allow from "${cidr}" to any port "${SIGNAL_PORT}" proto tcp || true
      ufw allow from "${cidr}" to any port "${TURN_PORT}" proto tcp || true
      ufw allow from "${cidr}" to any port "${TURN_PORT}" proto udp || true
    done
  else
    ufw allow "${SIGNAL_PORT}/tcp" || true
    ufw allow "${TURN_PORT}/tcp" || true
    ufw allow "${TURN_PORT}/udp" || true
  fi
  ufw allow "${MIN_PORT:-50000}:${MAX_PORT:-60000}/udp" || true
elif command -v firewall-cmd >/dev/null 2>&1 && firewall-cmd --state >/dev/null 2>&1; then
  if [ -n "${ALLOWED_CIDRS:-}" ]; then
    echo "启用接入白名单 ALLOWED_CIDRS=${ALLOWED_CIDRS}..."
    IFS=',' read -ra CIDRS <<< "${ALLOWED_CIDRS}"
    for cidr in "${CIDRS[@]}"; do
      cidr="$(echo "${cidr}" | xargs)"
      [ -z "${cidr}" ] && continue
      firewall-cmd --permanent --add-rich-rule="rule family='ipv4' source address='${cidr}' port port='${SIGNAL_PORT}' protocol='tcp' accept" || true
      firewall-cmd --permanent --add-rich-rule="rule family='ipv4' source address='${cidr}' port port='${TURN_PORT}' protocol='tcp' accept" || true
      firewall-cmd --permanent --add-rich-rule="rule family='ipv4' source address='${cidr}' port port='${TURN_PORT}' protocol='udp' accept" || true
    done
  else
    firewall-cmd --permanent --add-port="${SIGNAL_PORT}/tcp" || true
    firewall-cmd --permanent --add-port="${TURN_PORT}/tcp" || true
    firewall-cmd --permanent --add-port="${TURN_PORT}/udp" || true
  fi
  firewall-cmd --permanent --add-port="${MIN_PORT:-50000}-${MAX_PORT:-60000}/udp" || true
  firewall-cmd --reload || true
fi

echo "==> [5/5] 拉取镜像并启动 YunDesk 服务端..."
docker compose config -q
docker compose pull
docker compose up -d

echo "等待服务端初始化证书与健康检查..."
for i in $(seq 1 20); do
  if docker ps --filter "name=yundesk_signal" --filter "health=healthy" --format '{{.Names}}' | grep -q yundesk_signal; then
    break
  fi
  sleep 2
done

docker compose ps

ROOT_CRT="${YUNDESK_DATA_DIR:-/opt/yundesk-server/data}/certs/api.crossdesk.cn_root.crt"
SERVER_CRT="${YUNDESK_DATA_DIR:-/opt/yundesk-server/data}/certs/api.crossdesk.cn.crt"
CERT_SHA256=""
if [ -f "${SERVER_CRT}" ] && command -v openssl >/dev/null 2>&1; then
  CERT_SHA256="$(openssl x509 -in "${SERVER_CRT}" -noout -fingerprint -sha256 2>/dev/null | sed 's/^[^=]*=//' || true)"
elif [ -f "${ROOT_CRT}" ] && command -v openssl >/dev/null 2>&1; then
  CERT_SHA256="$(openssl x509 -in "${ROOT_CRT}" -noout -fingerprint -sha256 2>/dev/null | sed 's/^[^=]*=//' || true)"
fi
echo ""
echo "============================================================"
echo " ✅ YunDesk 自建服务端部署完成！"
echo "============================================================"
echo " 服务器地址 : ${EXTERNAL_IP}"
echo " 信令端口   : ${YUNDESK_SIGNAL_PORT:-9099} (TCP)"
echo " 中继端口   : ${COTURN_PORT:-3478} (TCP/UDP)"
echo " 媒体端口段 : ${MIN_PORT:-50000}-${MAX_PORT:-60000} (UDP)"
echo " 根证书路径 : ${ROOT_CRT}"
if [ -n "${CERT_SHA256}" ]; then
echo " 证书指纹   : ${CERT_SHA256}"
fi
echo "------------------------------------------------------------"
echo " 【重要】请务必完成以下两步："
echo " 1. 在云厂商控制台「安全组」放行：TCP ${YUNDESK_SIGNAL_PORT:-9099}、TCP/UDP ${COTURN_PORT:-3478}、UDP ${MIN_PORT:-50000}-${MAX_PORT:-60000}"
echo "    （若希望单端口 443 反代部署，可参考 server/caddy-single-port.example）"
echo " 2. 客户端信任服务端证书（二选一）："
if [ -n "${CERT_SHA256}" ]; then
echo "    方式 A（免装根证书，推荐）：客户端启动前设置环境变量指纹固定"
echo "      YUNDESK_SERVER_CERT_SHA256=${CERT_SHA256}"
fi
echo "    方式 B（导入系统根证书，或替换为绑定域名的 Let's Encrypt 证书）："
echo "    scp root@${EXTERNAL_IP}:${ROOT_CRT} ./yundesk_root.crt"
echo "    - macOS   : sudo security add-trusted-cert -d -r trustRoot -k /Library/Keychains/System.keychain ./yundesk_root.crt"
echo "    - Windows : certutil -addstore \"Root\" .\\yundesk_root.crt   (管理员 PowerShell)"
echo "    - Linux   : sudo cp ./yundesk_root.crt /usr/local/share/ca-certificates/ && sudo update-ca-certificates"
echo "============================================================"
