// 检查构建结果，或上线后的网站：
//   npm run check                          查 dist/
//   npm run check:live                     查线上
// 线上 nginx 对不存在的路径也返回 200 和首页内容，所以只看状态码没用，这里比对内容。
import { readFile, access } from 'node:fs/promises';

const base = process.argv[2]?.replace(/\/$/, '');
const dist = new URL('../dist/', import.meta.url);
// 上线核对没过会自动退回，所以网络抖一下先重试，别当成网站坏了
const get = async (path, options, tries = 4) => {
  try {
    const res = await fetch(base + path, { ...options, signal: AbortSignal.timeout(15000) });
    if (res.status >= 500 && tries > 1) throw new Error(`HTTP ${res.status}`);
    return res;
  } catch (e) {
    if (tries <= 1) throw e;
    await new Promise((r) => setTimeout(r, 1500));
    return get(path, options, tries - 1);
  }
};
const read = async (path) => {
  if (!base) return readFile(new URL(path === '/' ? 'index.html' : path.slice(1), dist), 'utf8');
  const res = await get(path, { headers: { 'Cache-Control': 'no-cache' } });
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  return res.text();
};
const problems = [];
const expect = (ok, text) => { if (!ok) problems.push(text); };

const locales = ['zh-CN /', 'zh-TW /zh-tw.html', 'en /en.html', 'ja /ja.html', 'ko /ko.html', 'es /es.html', 'ru /ru.html',
  'de /de.html', 'fr /fr.html', 'pt /pt.html', 'tr /tr.html', 'he /he.html'].map((l) => l.split(' '));
const pages = {};
await Promise.all([...locales.map((l) => l[1]), '/privacy.html', '/terms.html', '/support.html', '/robots.txt', '/sitemap.xml', '/llms.txt']
  .map(async (p) => { try { pages[p] = await read(p); } catch (e) { problems.push(`${p} 打不开：${e.message}`); pages[p] = ''; } }));

const assets = new Set();
for (const [code, path] of locales) {
  const html = pages[path];
  if (!html) continue;
  expect(html.includes(`<html lang="${code}" dir="${code === 'he' ? 'rtl' : 'ltr'}"`), `${path} 语言标记不是 ${code}（可能拿到了首页）`);
  for (const [, other] of locales) expect(html.includes(`href="${other}"`), `${path} 缺少到 ${other} 的语言链接`);
  expect((html.match(/rel="alternate" hreflang=/g) ?? []).length === locales.length + 1, `${path} 的 hreflang 数量不对`);
  for (const id of ['email', 'code', 'sendBtn', 'verifyBtn', 'msg', 'diff', 'compare', 'host', 'download', 'trial']) {
    expect(html.includes(`id="${id}"`), `${path} 缺少 #${id}`);
  }
  expect(html.includes('/main/server/<wbr>deploy.sh') || html.replaceAll('<wbr>', '').includes('AiyaFun/yundesk/main/server/deploy.sh | sudo bash'), `${path} 部署命令不对`);
  expect(!/undefined|\[object Object\]/.test(html), `${path} 有没填上的内容`);
  // 外文页面不该漏出中文（日文、繁体除外；语言名和赞赏码的说明不算）
  if (!['zh-CN', 'zh-TW', 'ja'].includes(code)) {
    const text = html.replace(/<script[\s\S]*?<\/script>|<style[\s\S]*?<\/style>|<ul>[\s\S]*?<\/ul>\s*<\/details>/g, '')
      .replace(/data-map="[^"]*"|简体中文|繁體中文|日本語/g, '');
    const left = text.match(/[\u4e00-\u9fff]+/g);
    expect(!left, `${path} 漏了中文：${left?.slice(0, 5).join('、')}`);
  }
  for (const m of html.matchAll(/(?:src|href)="(\/(?:img|_astro)\/[^"]+|\/[\w-]+\.png)"/g)) assets.add(m[1]);
}
expect(pages['/privacy.html'].includes('December 17, 2026') && pages['/privacy.html'].includes('绝不发送营销邮件'), '/privacy.html 内容不对');
expect(pages['/terms.html'].includes('Acceptable Use'), '/terms.html 内容不对');
expect(pages['/support.html'].includes('Contact Support'), '/support.html 内容不对');
expect(pages['/robots.txt'].startsWith('User-agent'), '/robots.txt 不是文本（可能拿到了首页）');
expect(pages['/sitemap.xml'].startsWith('<?xml'), '/sitemap.xml 不是 XML（可能拿到了首页）');
expect(!/(?:\d{1,3}\.){3}\d{1,3}/.test(Object.values(pages).join('').replace(/<style[\s\S]*?<\/style>|<svg[\s\S]*?<\/svg>/g, '')), '页面里出现了 IP 地址');

await Promise.all(['/logo.png', '/donate-wechat.png', ...assets].map(async (p) => {
  try {
    if (!base) return await access(new URL(p.slice(1), dist));
    const res = await get(p, { method: 'HEAD' });
    if (!res.ok || (res.headers.get('content-type') ?? '').includes('text/html')) throw new Error(`${res.status} ${res.headers.get('content-type')}`);
  } catch (e) { problems.push(`资源 ${p} 有问题：${e.message}`); }
}));

if (problems.length) { console.error(problems.map((p) => `❌ ${p}`).join('\n')); process.exit(1); }
console.log(`✅ ${base ?? 'dist/'}：${locales.length} 种语言、协议页和 ${assets.size} 个资源都正常`);
