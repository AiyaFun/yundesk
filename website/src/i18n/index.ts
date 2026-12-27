import zh, { type Dict } from './zh';
import zhTW from './zh-tw';
import en from './en';
import ja from './ja';
import ko from './ko';
import es from './es';
import ru from './ru';
import de from './de';
import fr from './fr';
import pt from './pt';
import tr from './tr';
import he from './he';

export type { Dict };

export interface Locale {
  code: string; // 写进 <html lang>，也传给登录接口
  path: string;
  name: string;
  dir: 'ltr' | 'rtl';
  dict: Dict;
}

const L = (code: string, path: string, name: string, dict: Dict, dir: 'ltr' | 'rtl' = 'ltr'): Locale =>
  ({ code, path, name, dir, dict });

// 从右往左排的文字里，「2.5 Mbps」「YDS-」这类会被排反，用隔离符包起来
const isolate = (v: any): any => typeof v === 'string'
  ? v.replace(/\d[\d.,–]*\s?(?:GB|Mbps|fps)|YDS-/g, '\u2066$&\u2069')
  : Array.isArray(v) ? v.map(isolate) : Object.fromEntries(Object.entries(v).map(([k, x]) => [k, isolate(x)]));

export const locales: Locale[] = [
  L('zh-CN', '/', '简体中文', zh),
  L('zh-TW', '/zh-tw.html', '繁體中文', zhTW),
  L('en', '/en.html', 'English', en),
  L('ja', '/ja.html', '日本語', ja),
  L('ko', '/ko.html', '한국어', ko),
  L('es', '/es.html', 'Español', es),
  L('ru', '/ru.html', 'Русский', ru),
  L('de', '/de.html', 'Deutsch', de),
  L('fr', '/fr.html', 'Français', fr),
  L('pt', '/pt.html', 'Português', pt),
  L('tr', '/tr.html', 'Türkçe', tr),
  L('he', '/he.html', 'עברית', isolate(he), 'rtl'),
];

// 类型只在编辑器里管用，构建时再查一遍：字段不齐、数组长度不对、留空，都直接报错。
function assertSameShape(base: unknown, other: unknown, where: string): void {
  if (typeof base === 'string') {
    if (typeof other !== 'string' || !other.trim()) throw new Error(`翻译缺失：${where}`);
    return;
  }
  const a = Object.keys(base as object);
  const b = Object.keys((other ?? {}) as object);
  const diff = [...a.filter((k) => !b.includes(k)), ...b.filter((k) => !a.includes(k))];
  if (diff.length) throw new Error(`翻译字段对不上：${where} → ${diff.join(', ')}`);
  for (const k of a) assertSameShape((base as any)[k], (other as any)[k], `${where}.${k}`);
}
for (const l of locales) assertSameShape(zh, l.dict, l.code);
