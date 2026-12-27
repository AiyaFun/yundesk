import { RELEASES_API, pickAssets } from '../lib/releases.js';

const $ = (id) => document.getElementById(id);
const store = {
  get(k) { try { return localStorage.getItem(k); } catch { return null; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch { /* 无痕模式下存不了就算了 */ } },
};

/* 语言：不自动跳转（会让搜索引擎只抓到一种语言），只提示一次 */
{
  const bar = $('suggest');
  const map = JSON.parse(bar.dataset.map);
  const match = (tag) => {
    const l = tag.toLowerCase();
    if (/^zh\b/.test(l)) return /hant|tw|hk|mo/.test(l) ? 'zh-TW' : 'zh-CN';
    const base = l.split('-')[0] === 'iw' ? 'he' : l.split('-')[0];
    return Object.keys(map).find((c) => c.toLowerCase() === base);
  };
  const want = (navigator.languages ?? [navigator.language]).map(match).find((c) => c && map[c]);
  if (want && want !== document.documentElement.lang && !store.get('yundesk_lang')) {
    const a = bar.querySelector('a');
    a.href = map[want].path;
    a.lang = want;
    a.dataset.lang = want;
    a.textContent = map[want].text;
    bar.hidden = false;
  }
  bar.querySelector('button').addEventListener('click', () => {
    bar.hidden = true;
    store.set('yundesk_lang', document.documentElement.lang);
  });
  for (const a of document.querySelectorAll('[data-lang]')) {
    a.addEventListener('click', () => store.set('yundesk_lang', a.dataset.lang));
  }
  const menu = document.querySelector('.lang');
  document.addEventListener('click', (e) => { if (!menu.contains(e.target)) menu.open = false; });
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && menu.open) { menu.open = false; menu.querySelector('summary').focus(); }
  });
}

/* 复制 */
for (const b of document.querySelectorAll('[data-copy]')) {
  const label = b.textContent;
  b.addEventListener('click', async () => {
    const source = $(b.dataset.copy);
    try {
      await navigator.clipboard.writeText(source.textContent);
      b.textContent = b.dataset.ok;
      setTimeout(() => { b.textContent = label; }, 1800);
    } catch {
      getSelection().selectAllChildren(source); // 浏览器不让写剪贴板时，至少帮他选中
    }
  });
}

/* 下载：把访客自己的系统排到最前面；滚到这里时再查一次有没有更新的版本 */
{
  const list = $('dl');
  const ua = navigator.userAgent;
  const os = /Android/i.test(ua) ? 'android'
    : /iPhone|iPad|iPod/.test(ua) || (/Mac/.test(ua) && navigator.maxTouchPoints > 1) ? 'ios'
    : /Windows/.test(ua) ? 'win' : /Mac/.test(ua) ? 'mac' : /Linux|X11/.test(ua) ? 'linux' : '';
  const mine = os && list.querySelector(`[data-os="${os}"]`);
  if (mine) {
    mine.classList.add('mine');
    const tag = document.createElement('span');
    tag.className = 'yours';
    tag.textContent = list.dataset.yours;
    mine.querySelector('h3').append(tag);
    list.prepend(mine);
    document.querySelector(`[data-tile="${os}"]`)?.classList.add('mine');
  }
  const watcher = new IntersectionObserver(async (entries) => {
    if (!entries.some((e) => e.isIntersecting)) return;
    watcher.disconnect();
    try {
      const res = await fetch(RELEASES_API);
      if (!res.ok) return;
      for (const [key, a] of Object.entries(pickAssets(await res.json()))) {
        const link = list.querySelector(`[data-asset="${key}"]`);
        link.href = a.url;
        link.querySelector('small').textContent = `${a.version}, ${a.size} MB`;
      }
    } catch { /* 连不上 GitHub 就用构建时的版本，链接一样有效 */ }
  }, { rootMargin: '300px' });
  watcher.observe(list);
}

/* 公共节点登录：接口、字段和 localStorage 键名是线上已有的约定，别改 */
{
  const form = $('login'), msg = $('msg'), sendBtn = $('sendBtn'), verifyBtn = $('verifyBtn');
  const t = JSON.parse(form.dataset.t);
  const say = (text, bad) => { msg.textContent = text; msg.toggleAttribute('data-bad', Boolean(bad)); };
  const post = async (path, body, fallback) => {
    let ok = false, data = {};
    try {
      const r = await fetch(path, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
      data = await r.json();
      ok = r.ok && data.ok;
    } catch { /* 断网或返回的不是 JSON，按失败处理 */ }
    if (!ok) throw new Error(data.message || fallback);
    return data;
  };

  sendBtn.addEventListener('click', async () => {
    const email = $('email').value.trim();
    if (!email) { say(t.needEmail, true); return $('email').focus(); }
    sendBtn.disabled = true;
    try {
      await post('/api/auth/send-code', { email, lang: document.documentElement.lang }, t.failSend);
      say(t.sent);
      $('code').focus();
      let left = 60;
      sendBtn.textContent = `${left}s`;
      const timer = setInterval(() => {
        left -= 1;
        sendBtn.textContent = left > 0 ? `${left}s` : t.send;
        if (left <= 0) { clearInterval(timer); sendBtn.disabled = false; }
      }, 1000);
    } catch (e) {
      sendBtn.disabled = false;
      say(e.message, true);
    }
  });

  form.addEventListener('submit', async (e) => {
    e.preventDefault();
    const email = $('email').value.trim(), code = $('code').value.trim();
    if (!email || code.length !== 6) return say(t.needBoth, true);
    verifyBtn.disabled = true;
    try {
      const j = await post('/api/auth/verify-code', { email, code, device_name: 'Web Portal' }, t.failVerify);
      store.set('yundesk_pub_token', j.token);
      say(t.ok);
    } catch (err) {
      say(err.message, true);
    } finally {
      verifyBtn.disabled = false;
    }
  });
}
