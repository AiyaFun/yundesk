你在 YunDesk（远程桌面）仓库里工作。先完整读 docs/phone-screen.md，协议以它为准，不要改它。
Mac 被控端由别人同时在写（apps/desktop、libs），你不要碰。

规矩：
- 只改你那一端的目录。不提交、不推送、不切分支、不动 git 历史、不联网装新依赖。
- 沿用仓库现有写法和组件，新功能尽量放新文件，对大文件只做小改动。不顺手重构，不改无关代码。
- 对方不支持（没有 host_info.phone_screen_version）时，行为必须和现在完全一样。
- 从网络收到的字段全部校验类型和范围，畸形消息直接丢弃，不能崩溃。
- 不要把服务器地址、密钥、账号写进代码、日志或回复。
- 注释用中文或跟随文件原有语言，只写代码里看不出来的原因。

要做的功能（手机端都一样）：
1. 桥接层
   - 解析并保留 host_info 里的 phone_screen_version。
   - 放行 yundesk_phone_screen_status、yundesk_apps_status 两种回复（现在的白名单会把不认识的 type 丢掉；apps_status 最大 48 KB，注意别被 1024 / 4096 字节的长度限制拦住）。
2. 状态管理（单独的类，纯逻辑，能单元测试）
   - 每台远端设备记一个「手机屏」开关，默认开；第一次连上支持的 Mac 时自动发 enabled:true。只看模式（view only）不自动开、不显示入口。
   - 画面区尺寸变化去抖 300 毫秒再发，变化不到 2 点不发，软键盘弹出不算。
   - 只认当前 request_id 的回复，request_id 为 0 的是对方主动通知，也要认。15 秒超时按失败处理。断开后清空，重连重新发。
   - state 为 on 时切到显示器 0；这期间不自动发送记住的远端横竖屏和分辨率，并隐藏「远端横竖屏切换」入口。
3. 界面
   - 会话菜单里加「手机屏」开关；快捷栏在手机屏开着时加「App」按钮。
   - 点「App」弹出原生面板：上面「运行中 / 全部」两个分段，带搜索。运行中每个 App 一组：图标、名字、窗口数、「新窗口」「退出」，下面列窗口，行尾有关闭按钮；最小化的窗口标「已最小化」，正铺着的有选中标记。「全部」是图标网格。
   - 点窗口或 App 后面板显示进行中，成功就收起，失败在面板里说明原因。退出、关闭要点两次确认；退出 10 秒后 App 还在，提供「强制退出」。
   - 正铺着的窗口 zoom 为 true 时，面板顶部有 A− / A+；有窗口铺着时有「还原窗口」。
   - 面板打开时发 list，每 3 秒刷新一次，关闭后停。图标按 app_id 缓存在内存里，同时最多请求 4 个。
   - 错误文案说清怎么办，例如 ACCESSIBILITY_PERMISSION_REQUIRED：「请在 Mac 的系统设置里给 YunDesk 打开辅助功能权限」。
4. 手势（只在手机屏 on 时生效，off 立即恢复原来的手势）
   - 单指轻点：在手指处左键单击。双击照常。
   - 单指滑动：在手指落点处滚动，内容跟手，松手有惯性，再次触摸立即停。用现有的精确滚动和惯性实现。
   - 长按约 0.35 秒后拖动：左键拖动（选文字）；长按后没移动就松手：右键单击。
   - 双指手势（缩放画面等）、外接鼠标、触控笔、游戏手柄保持现状。
5. 无障碍：新按钮都要有标签，点按区域不小于 44pt / 48dp，支持深色和大字号。

最后给状态管理类和消息解析写单元测试，能跑的都跑，然后用几句话说明：改了哪些文件、测试结果、没验证的部分。

你负责安卓，只能改 apps/android/。
- 入口文件：native/rtc_bridge.cpp（消息白名单在 yundesk_text_focus 附近，发送参考 nToggleRemoteDisplayOrientation）、NativeSession.java、MainActivity.java、SessionControls.java、RemoteVideoView.java。
- MainActivity.java、NativeSession.java、rtc_bridge.cpp 在另一个分支里也有没合的改动，对它们的改动要尽量少、尽量集中。
- 新文件建议：PhoneScreenState.java、RemoteApps.java、RemoteAppsPanel.java。语言用 Java，界面跟随 MobileUi 的现有写法。
- 文案用 L10n.tr("中文")。需要的文案已经在 12 种语言里加好了，直接用 .agent-tasks/ios-strings.txt 里的原文（窗口数用 "{0} 个窗口"）。不要改 localization/ 目录、strings.xml、LocalizationKeys.java；确实缺的，逐行列进 .agent-tasks/android-strings.txt。
- 单元测试放 apps/android/test/unit/，参考里面现有的测试。

重要：你在非交互模式下运行，**不要执行任何终端命令**（不编译、不跑测试、不用 shell 搜索）。一旦请求执行命令，整次运行会被取消，什么都留不下。只用读文件、搜索和编辑文件的工具。编译和测试由别人来做，你把测试写好就行。

iOS 已经写好，行为以它为准，照着翻译成安卓的写法：
- apps/ios/CrossDeskMobile/PhoneScreen/PhoneScreenState.swift（状态管理）
- apps/ios/CrossDeskMobile/PhoneScreen/PhoneMessages.swift（消息校验）
- apps/ios/CrossDeskMobile/PhoneScreen/PhoneAppsModel.swift、PhoneAppsView.swift（面板）
- apps/ios/CrossDeskMobile/PhoneScreen/PhoneSession.swift（接到会话上）
- apps/ios/tests/phone_screen_test.py（测试用例，照着写 Java 版）
特别注意两条：
- 15 秒超时后，要再发一条 enabled:false，免得 Mac 晚一步才建好屏。
- request_id 为 0 的 off 说的是上一次的屏；自己还有请求没等到结果时，只把 on 置为 false，继续等。

先写新文件和测试，再改现有文件，每写完一个文件就保存。
