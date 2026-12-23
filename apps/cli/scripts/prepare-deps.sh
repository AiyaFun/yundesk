#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
git submodule update --init --recursive
for patch in \
  52491b-windows-arm64-codecs.patch \
  52491b-relay-upgrade-window.patch \
  52491b-fast-dtls-ready.patch \
  52491b-secondary-stun-fallback.patch \
  52491b-browser-direct-qos-bench.patch \
  52491b-stable-video-bitrate.patch \
  52491b-idle-bitrate-floor.patch
do
  file="deps/submodules/minirtc-patches/$patch"
  if [ -f "$file" ] && git -C deps/submodules/minirtc apply --check --ignore-whitespace "../minirtc-patches/$patch" >/dev/null 2>&1; then
    git -C deps/submodules/minirtc apply --ignore-whitespace "../minirtc-patches/$patch"
  fi
done
