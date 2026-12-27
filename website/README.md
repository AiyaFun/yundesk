# YunDesk 官网

线上地址：<https://yundesk-pub.iyunci.cn/>。Astro 静态输出，12 种语言，线上只需要 nginx 发静态文件。

## 改内容

- 文案都在 `src/i18n/`。`zh.ts` 是原稿，改了它，其他 11 个文件要一起改；字段对不上，构建会直接报错。
- 配色在 `src/styles/site.css` 开头的变量里，全部取自 LOGO 的青和蓝，不加别的彩色。
- 界面截图在 `public/img/`。手机截图裁自 App Store 上架图（中、繁、英、日、韩、西），其余语言用英文版；桌面截图来自 `docs/images/`。
- 协议页（`src/pages/privacy.astro`、`terms.astro`）的正文改动前要确认，并同步更新日期。
- `/api/auth/send-code`、`/api/auth/verify-code` 的字段和 `yundesk_pub_token` 这个键名是线上约定，别改。

## 构建和检查

```bash
npm ci
npm run releases   # 从 GitHub 更新各平台安装包的版本号和链接
npm run build
npm run check      # 查 dist/：语言标记、语言互链、漏翻、资源是否齐
```

发新版后重新跑一次上面这几步。就算忘了，访客滚到下载区时页面也会自己去 GitHub 查最新版。

## 上线

先设好三个环境变量：`SITE_KEY`（ssh 私钥路径）、`SITE_ROOT`（服务器上的网站目录）、`SITE_RELEASES`（版本目录，不能放在网站目录里）。`known_hosts` 里记的是 IP 时，再设 `SITE_HOST`。然后：

```bash
scripts/deploy.sh check      # 本地构建和检查
scripts/deploy.sh site       # 上线，核对没过会自动退回
scripts/deploy.sh status     # 看线上是哪一版
scripts/deploy.sh rollback   # 退回上一版
```

- 第一次上线前会把线上原样备份成 `before-<时间>`，不会自动删；换文件中途失败会自动还原。
- 同一个域名还跑着客户端信令和 `/api/auth/`，部署只换静态文件，不碰 nginx。脚本会比对上线前后这两样的返回。
- 网站目录里的 `.well-known` 是证书续期用的，不要动。
- 线上 nginx 对不存在的路径也返回 200 和首页内容，所以各语言输出成 `/en.html` 这样的平铺文件，`npm run check:live` 比对的也是内容，不是状态码。
