#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
git submodule update --init --recursive
PATCH="deps/submodules/minirtc-patches/52491b-browser-direct-qos-bench.patch"
if [ -f "$PATCH" ] && git -C deps/submodules/minirtc apply --check --ignore-whitespace "../minirtc-patches/52491b-browser-direct-qos-bench.patch" >/dev/null 2>&1; then
  git -C deps/submodules/minirtc apply --ignore-whitespace "../minirtc-patches/52491b-browser-direct-qos-bench.patch"
  git -C deps/submodules/minirtc apply --ignore-whitespace "../minirtc-patches/52491b-stable-video-bitrate.patch"
fi
