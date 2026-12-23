# YunDesk MiniRTC 补丁

从仓库根目录执行以下命令，再构建桌面端或移动端。该补丁的基线为 MiniRTC `52491b3677a87e548585c9d7a61ad03e9392ca44`。同一个工作树只需应用一次。

```sh
git submodule update --init --recursive
git -C deps/submodules/minirtc apply --check ../minirtc-patches/52491b-relay-upgrade-window.patch
git -C deps/submodules/minirtc apply ../minirtc-patches/52491b-relay-upgrade-window.patch
```

自动中继模式下，双方支持新版协商时，从首次选中中继开始最多继续探测直连 60 秒。与只支持原协商的客户端连接时沿用 30 秒。探测继续使用当前 ICE 会话和候选地址，找到更优的直连线路时切换媒体路径。探测窗口结束后，下一次连接会重新收集候选地址。


macOS 桌面构建还需应用下列补丁。每次连接默认信令服务器时向该连接的 TLS 上下文加载应用内的根证书，并验证目标 IP。自建服务器仍使用原来的信任设置。

```sh
git -C deps/submodules/minirtc apply --check ../minirtc-patches/52491b-macos-signaling-ca.patch
git -C deps/submodules/minirtc apply ../minirtc-patches/52491b-macos-signaling-ca.patch
```

被控端直连浏览器 WebRTC 接口（`MiniRtcInitDirectBrowserPeer`）、关键帧 16 包微簇切片高优抢占、Windows 无 GPU 云主机编码器策略与确定性弱网损伤 p99 基准套件需应用下列补丁：

```sh
git -C deps/submodules/minirtc apply --check --ignore-whitespace ../minirtc-patches/52491b-browser-direct-qos-bench.patch
git -C deps/submodules/minirtc apply --ignore-whitespace ../minirtc-patches/52491b-browser-direct-qos-bench.patch
```

稳定画面码率：过滤带宽估计的小幅抖动，避免频繁重配编码器。明显下降立即生效，上升按 1 秒节奏放行。需在上一个补丁之后应用：

```sh
git -C deps/submodules/minirtc apply --ignore-whitespace ../minirtc-patches/52491b-stable-video-bitrate.patch
```

空闲码率下限：画面静止或只有小动画时，排队延时短暂上涨会连续触发几次降速，把目标码率打到空闲吞吐（约 0.3 Mbps），下一次画面变化就会糊。过载的前 0.3 秒限制每一步的降幅，空闲时不低于 1.5 Mbps，过载持续更久则照常按实际吞吐降速，弱网不受影响；同时记录码率骤降和编码器没有输出的帧。需在上一个补丁之后应用：

```sh
git -C deps/submodules/minirtc apply --ignore-whitespace ../minirtc-patches/52491b-idle-bitrate-floor.patch
```
