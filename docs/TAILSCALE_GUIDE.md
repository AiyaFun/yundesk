# YunDesk × Tailscale 动车/弱网直连与国内 DERP 一键部署方案

在**高铁/动车（350 km/h 频繁切基站）、多层对称 CGNAT、校园网/企业网严格防火墙**等极端网络下，公网出口 IP 与 UDP 端口会频繁变化。配合 **Tailscale（WireGuard 组网）+ 国内自建 DERP 中继**，可以显著提升 YunDesk 的穿透成功率与断网漫游体验。

---

## 一、为什么 Tailscale 在动车/弱网下更稳？

| 对比项 | 仅公网 P2P / STUN | YunDesk + Tailscale（国内自建 DERP） |
|---|---|---|
| 基站切换 / IP 变化 | 公网 5 元组变化后需等待 ICE 重建 | **WireGuard 原生漫游**：1 个 RTT 内自动更新外层 endpoint，内层 `100.x.y.z` 虚拟 IP 不变，YunDesk 会话无感保持 |
| 对称 CGNAT 穿透 | 依赖 STUN / UDP Punch / 自建 TURN | Tailscale 内置 disco 打洞 + 国内 DERP 瞬时兜底 |
| 延迟与画质 | 直连最优 | **直连（`via <ip>:port`）** 时与原生 P2P 接近且自带漫游；走**国内 DERP** 延迟通常 20–50 ms |
| 关键前提 | 无 | ⚠️ **必须禁用海外官方 DERP**，否则国内绕行海外（200–400 ms + TCP 队头阻塞）体验反而更差 |

---

## 二、一键部署国内 Tailscale DERP 中继节点（1 分钟）

准备一台国内云服务器（阿里云 / 腾讯云 / 华为云等，1C1G 即可，**无需域名、无需备案**），在服务器上执行：

```bash
# 方式 1：直接通过仓库脚本一键部署（交互式确认公网 IP）
sudo bash scripts/deploy_tailscale_derp.sh

# 方式 2：单行非交互部署（自定义端口与区域名）
sudo DERP_HOST=<你的服务器公网IP> DERP_PORT=33445 STUN_PORT=3478 REGION_ID=901 REGION_NAME=China-DERP \
  bash scripts/deploy_tailscale_derp.sh
```

脚本会自动完成：
1. 自动探测公网 IP 并检测/安装 Docker；
2. 自动生成 10 年期自签名 TLS 证书（支持纯 IP 免备案模式）；
3. 自动放行宿主机 `ufw` / `firewalld` 的 `TCP 33445`（DERP）与 `UDP 3478`（STUN）；
4. 启动持久化容器 `yundesk-tailscale-derper`（`--restart always`）；
5. 直接打印可直接复制的 Tailscale ACL `derpMap` 配置片段。

> **安全提示（防白嫖）**：如果希望 DERP 仅服务你自己的 Tailscale 账号，先在 DERP 服务器上安装并登录 `tailscale up`，然后使用 `VERIFY_CLIENTS=true` 重新运行脚本即可开启客户端身份校验。

---

## 三、配置 Tailscale ACL（禁用海外 DERP，仅走国内节点）

1. 在云服务器控制台安全组放行：**`TCP 33445`** 和 **`UDP 3478`**。
2. 打开 [Tailscale Admin Console → Access Controls](https://login.tailscale.com/admin/acls)，将脚本输出的 `derpMap` 粘贴到 ACL JSON 顶层并保存：

```json
{
  "derpMap": {
    "OmitDefaultRegions": true,
    "Regions": {
      "901": {
        "RegionID": 901,
        "RegionCode": "cn",
        "RegionName": "China-DERP",
        "Nodes": [
          {
            "Name": "901a",
            "RegionID": 901,
            "HostName": "<你的服务器公网IP>",
            "IPv4": "<你的服务器公网IP>",
            "DERPPort": 33445,
            "STUNPort": 3478,
            "InsecureForTests": true
          }
        ]
      }
    }
  }
}
```

> `"OmitDefaultRegions": true` 会彻底屏蔽海外官方 DERP，确保所有设备只走你的国内节点。

---

## 四、与 YunDesk 配合使用

1. **两端安装并登录同一个 Tailscale 账号**：
   - 被控端（家里的 macOS / Windows / Linux）：安装 Tailscale 并登录，记下其虚拟 IP（如 `100.88.12.34`）；
   - 控制端（手机 Android / iOS 或笔记本）：安装 Tailscale 并登录。
2. **验证连通性与直连状态**：
   ```bash
   tailscale netcheck
   tailscale ping 100.88.12.34
   ```
   - 看到 `pong from ... via <公网IP>:端口` 表示 **WireGuard P2P 直连成功**（动车切换基站时 1 个 RTT 自动漫游恢复）；
   - 看到 `via DERP(cn)` 表示正在走你自建的国内低延迟中继。
3. **在 YunDesk 中连接**：
   - **局域网 / IP 直连模式（推荐）**：在 YunDesk 中直接输入被控端的 Tailscale 地址（如 `100.88.12.34` 或 `100.88.12.34:端口`）直连，完全不依赖外部信令服务器；
   - **ID 连接模式**：保持 YunDesk 正常登录，两端同处 Tailscale 虚拟网段内也能显著加快握手与稳定重连。

---

## 五、常见问题

- **Q：手机上同时开了代理 VPN 怎么办？**
  Android / iOS 系统同时只允许一个 VPN 通道。如果需要同时使用，可在路由器（OpenWrt / 软路由）或代理工具的透明组网/分流配置中接入 Tailscale，或在动车远控期间单独开启 Tailscale。
- **Q：如何更新或卸载 DERP 容器？**
  ```bash
  docker rm -f yundesk-tailscale-derper
  rm -rf /opt/yundesk-derp
  ```
