# 手机屏（被控 Mac 按手机比例出画面）

手机、平板连接 Mac 时，Mac 上多建一块比例和手机画面区一致的虚拟屏，画面铺满手机。
手机端列出 Mac 上的 App 和窗口，点一个就把它铺满这块屏；断开后窗口归位、虚拟屏撤掉。

只支持 macOS 被控端。实现参考 [Snug](https://github.com/zephyr4123/snug)（MIT）。

## 协议（版本 1）

所有消息是 UTF-8 JSON，走可靠控制流（`kControlStream`），用 `type` 区分。
不认识的字段忽略，缺少的字段按默认值处理。

### 能力

被控端的 `host_info.phone_screen_version`（整数）为 1 或更大时可用。没有这个字段就是不支持，控制端不显示入口，也不发下面的消息。

### 开关手机屏

控制端 → 被控端：

```json
{"type":"yundesk_phone_screen","request_id":7,"enabled":true,"width":393,"height":790,"tablet":false}
```

- `request_id`：1 到 4294967295，每次加一。
- `width`、`height`：画面区的尺寸，单位是点（iOS point、Android dp），按当前拿着的方向报。画面区指真正放远端画面的矩形，扣掉安全区和固定不动的栏；软键盘弹出不算变化。范围 200～4000。
- `tablet`：最短边不小于 600 点时为 true。
- 已经开着时再发一次表示换尺寸（转屏、分屏）。控制端要去抖 300 毫秒，尺寸变化不到 2 点不发。
- `enabled:false` 关闭，不需要尺寸。
- 每次连接都要重新发，被控端不记。

被控端 → 控制端（请求的结果，或者状态自己变了）：

```json
{"type":"yundesk_phone_screen_status","request_id":7,"state":"on","reason":"","width":540,"height":1086}
```

- `state`：`starting`、`on`、`off`。
- `request_id`：对应的请求；被控端自己改变状态时为 0。
- `reason`：只在 `off` 时有值：
  - 空：控制端要求关闭
  - `unavailable`：系统不支持或建屏失败
  - `privacy`：隐私屏开着
  - `other_controller`：还有电脑端在控制
  - `invalid`：参数不对
- 建屏通常要 1～4 秒，控制端 15 秒没等到 `on` 或 `off` 就按失败处理。
- 手机屏开着时，被控端只报一块显示器（序号 0），会重新发 `host_info`。视频流还是 `Display1`，只是分辨率变了；控制端要切到序号 0。

### App 和窗口

控制端 → 被控端：

```json
{"type":"yundesk_apps","request_id":8,"op":"list"}
```

| `op` | 参数 | 作用 |
| :--- | :--- | :--- |
| `list` | 无 | 运行中的 App 和它们的窗口 |
| `installed` | 无 | 本机装的全部 App |
| `icon` | `app_id` | 一个 App 的图标 |
| `open` | `app_id`，可选 `window_id` | 把窗口铺满手机屏。不带 `window_id` 时用这个 App 最近的窗口，没有窗口或没运行就启动它 |
| `new_window` | `app_id` | 新建窗口并铺满 |
| `restore` | 无 | 把手机屏上的窗口放回原位 |
| `close` | `app_id`、`window_id` | 关闭窗口 |
| `quit` | `app_id`，可选 `force:true` | 退出 App |
| `zoom` | `steps`：1 或 -1 | 手机屏上的窗口字号加减一级，只支持终端和代码编辑器 |

`open`、`new_window`、`restore`、`zoom` 要手机屏已经是 `on`；其余随时可用。

被控端 → 控制端，每个请求回一条，`request_id` 和 `op` 原样带回：

```json
{"type":"yundesk_apps_status","request_id":8,"op":"list","ok":true,"error":"",
 "truncated":false,
 "apps":[{"app_id":"com.tencent.xinWeChat","name":"微信","active":true,
          "windows":[{"window_id":"4211","title":"微信","minimized":false,"placed":true,"zoom":false}]}]}
```

- `apps` 按最近使用排序。`placed` 表示正铺在手机屏上，`zoom` 表示能调字号。
- `installed` 的回复用同样的 `apps`，每项只有 `app_id`、`name`、`running`。
- `icon` 的回复带 `app_id` 和 `icon`（64×64 PNG 的 base64）。
- `open`、`new_window` 的回复在窗口铺好后才发，最多 10 秒。
- `error`：`PHONE_SCREEN_OFF`、`ACCESSIBILITY_PERMISSION_REQUIRED`、`NOT_FOUND`、`TIMEOUT`、`UNSUPPORTED`、`INVALID_ARGUMENT`、`BUSY`、`FAILED`。不认识的值按 `FAILED` 处理。
- 单条回复不超过 48 KB，放不下时截断并置 `truncated:true`。
- `app_id`、`window_id` 都是不透明字符串，控制端原样带回。
