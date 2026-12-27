#!/usr/bin/env bash
# 官网部署：新版本先传到服务器的版本目录，再按「资源 → 页面 → 首页」的顺序换上去；上线后自动核对，不对就退回上一版。
#   scripts/deploy.sh check      本地构建和检查，不连服务器
#   scripts/deploy.sh site       check 通过后上线
#   scripts/deploy.sh status     看线上是哪一版
#   scripts/deploy.sh rollback   退回上一版
# 要先设好：SITE_KEY（ssh 私钥路径）、SITE_ROOT（网站目录）、SITE_RELEASES（版本目录，不能在网站目录里）；
#           SITE_HOST 选填，known_hosts 里记的是 IP 时填 IP
# 沙盒连不了 22 端口，在终端里跑。
set -euo pipefail
cd "$(dirname "$0")/.."

SITE=https://yundesk-pub.iyunci.cn
HOST=${SITE_HOST:-yundesk-pub.iyunci.cn}

check() {
  echo "== 本地构建和检查"
  [ -z "$(git status --porcelain -- .)" ] || { echo "❌ website/ 有没提交的改动，线上版本要对得上一个提交"; exit 1; }
  ASTRO_TELEMETRY_DISABLED=1 npm run -s build >/dev/null
  npm run -s check
}

connect() {
  : "${SITE_KEY:?先设 SITE_KEY}" "${SITE_ROOT:?先设 SITE_ROOT}" "${SITE_RELEASES:?先设 SITE_RELEASES}"
  SSH="ssh -i $SITE_KEY -o BatchMode=yes -o ConnectTimeout=10 -o ControlMaster=auto -o ControlPath=$HOME/.ssh/cm-%r@%h:%p -o ControlPersist=60"
}
remote() { $SSH "root@$HOST" bash -s -- "$SITE_ROOT" "$SITE_RELEASES" "$@" < scripts/deploy-remote.sh; }

# 同一个域名上的登录接口和客户端信令，上线前后必须一样
others() {
  for p in /healthz /api/auth/me; do
    curl -s -m 10 -o /dev/null -w "$p %{http_code} " "$SITE$p" || true
  done
  curl -s -m 10 --http1.1 -o /dev/null -w "信令 %{http_code}\n" -H 'Connection: Upgrade' -H 'Upgrade: websocket' \
    -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' "$SITE/" || true
}

case "${1:-}" in
  check) check ;;
  site)
    check
    connect
    commit=$(git rev-parse --short HEAD)
    # 核对要用 node 取线上页面；这台机器取不到的话，上线后一定误判，所以先试
    node -e 'fetch(process.argv[1]).then(async (r) => process.exit((await r.text()).trim() === "ok" ? 0 : 1), () => process.exit(1))' "$SITE/healthz" \
      || { echo "❌ node 连不上 $SITE，没动线上"; exit 1; }
    before=$(others); echo "== 上线前：$before"
    remote save
    echo "== 上传 $commit"
    # 不用 -a：别把本机的用户编号带到服务器上
    rsync -rlptz --delete -e "$SSH" dist/ "root@$HOST:$SITE_RELEASES/$commit/"
    remote publish "$commit"
    echo "== 核对线上"
    after=$(others); echo "上线后：$after"
    if [ "$before" != "$after" ] || ! npm run -s check:live; then
      echo "❌ 线上核对没过，自动退回"
      remote rollback
      exit 1
    fi
    ;;
  status) connect; remote status ;;
  rollback) connect; remote rollback; others ;;
  *) sed -n '2,10p' "$0"; exit 1 ;;
esac
