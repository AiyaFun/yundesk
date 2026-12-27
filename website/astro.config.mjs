import { defineConfig } from 'astro/config';

// 线上 nginx 只确认过「平铺文件」能直接访问（未知路径会回落到首页），
// 所以各语言输出成 /en.html、/ja.html，不用 /en/ 这种目录。
export default defineConfig({
  site: 'https://yundesk-pub.iyunci.cn',
  output: 'static',
  trailingSlash: 'ignore',
  build: { format: 'file', inlineStylesheets: 'always' },
  devToolbar: { enabled: false },
});
