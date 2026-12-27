#!/usr/bin/env bash
# 在服务器上执行，由 deploy.sh 通过 ssh 传过去，不要单独跑。
# 用法：deploy-remote.sh <网站目录> <版本目录> save|publish|rollback|status [提交]
#
# 同一个域名还跑着客户端信令和 /api/auth/，这里只换静态文件，不碰 nginx；
# 网站目录里的 .well-known 是证书续期用的，任何时候都不动。
set -euo pipefail
ROOT=${1:?} REL=${2:?} ACTION=${3:?} COMMIT=${4:-}

die() { echo "❌ $*" >&2; exit 1; }
[ -s "$ROOT/index.html" ] || die "$ROOT 里没有 index.html，目录不对"
case "$REL/" in "$ROOT"/*) die "版本目录不能放在网站目录里" ;; esac
mkdir -p "$REL"
mkdir "$REL/.lock" 2>/dev/null || die "另一次部署还没结束（$REL/.lock）"
trap 'rmdir "$REL/.lock"' EXIT

files() { (cd "$1" && find . -type f ! -path './.well-known/*' | sort); }

# 先放图片和脚本，再放各语言页面，最后才换首页：中途打开的页面不会缺东西。rsync 每个文件都是写好再改名
put() {
  rsync -a --exclude='*.html' --exclude=/.well-known "$REL/$1/" "$ROOT/" &&
    rsync -a --exclude=/index.html --exclude=/.well-known "$REL/$1/" "$ROOT/" &&
    rsync -a --exclude=/.well-known "$REL/$1/" "$ROOT/"
}

# 从 $1 换回 $2：只删 $1 带来、$2 没有的文件，别的一概不碰
restore() {
  put "$2" || return 1
  comm -23 <(files "$REL/$1") <(files "$REL/$2") | while read -r f; do rm -f "$ROOT/$f"; done
}

case "$ACTION" in
  save)
    # 第一次部署前，把线上原样留一份，永远不自动删
    if [ -e "$REL/current" ]; then echo "已经有版本记录：$(cat "$REL/current")"; exit 0; fi
    old="before-$(date +%Y%m%d%H%M%S)"
    mkdir "$REL/$old"
    rsync -a --exclude=/.well-known "$ROOT/" "$REL/$old/"
    [ "$(files "$ROOT")" = "$(files "$REL/$old")" ] || die "备份和线上文件对不上"
    (cd "$ROOT" && files . | while read -r f; do cmp -s "$f" "$REL/$old/$f" || exit 1; done) || die "备份内容和线上不一致"
    echo "$old" > "$REL/current"
    echo "✅ 线上原样备份到 $REL/$old（$(files "$REL/$old" | wc -l | tr -d ' ') 个文件）"
    ;;
  publish)
    [ -s "$REL/current" ] || die "还没备份，先跑 save"
    [ -s "$REL/$COMMIT/index.html" ] || die "$REL/$COMMIT 没传完整"
    find "$REL/$COMMIT" -type d -exec chmod 755 {} +
    find "$REL/$COMMIT" -type f -exec chmod 644 {} +
    prev=$(cat "$REL/current")
    if ! put "$COMMIT"; then
      restore "$COMMIT" "$prev" || die "换文件失败，还原也没成功，手动从 $REL/$prev 拷回"
      die "换文件失败，已还原成 $prev"
    fi
    [ "$prev" = "$COMMIT" ] || echo "$prev" > "$REL/previous"
    echo "$COMMIT" > "$REL/current"
    # 只清旧版本，最近 5 个、上一版和最初的备份都留着
    (cd "$REL" && ls -1dt */ | tr -d / | grep -v '^before-' | tail -n +6 | while read -r d; do
      [ "$d" = "$prev" ] || rm -rf "./$d"
    done)
    echo "✅ $prev → $COMMIT"
    ;;
  rollback)
    [ -s "$REL/previous" ] || die "没有上一版"
    cur=$(cat "$REL/current") prev=$(cat "$REL/previous")
    [ -s "$REL/$prev/index.html" ] || die "上一版 $prev 不完整"
    restore "$cur" "$prev"
    echo "$prev" > "$REL/current"
    echo "$cur" > "$REL/previous"
    echo "✅ 已退回 $prev（刚才是 $cur）"
    ;;
  status)
    echo "当前：$(cat "$REL/current" 2>/dev/null || echo 没有记录)，上一版：$(cat "$REL/previous" 2>/dev/null || echo 无)"
    (cd "$REL" && ls -1dt */ 2>/dev/null | tr -d /) || true
    ;;
  *) die "不认识的动作 $ACTION" ;;
esac
