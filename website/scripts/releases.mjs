// 更新 src/data/releases.json：npm run releases
import { writeFile } from 'node:fs/promises';
import { ASSET_KEYS, RELEASES_API, pickAssets } from '../src/lib/releases.js';

const res = await fetch(RELEASES_API, { headers: { Accept: 'application/vnd.github+json' } });
if (!res.ok) throw new Error(`GitHub 返回 ${res.status}`);
const assets = pickAssets(await res.json());
const missing = ASSET_KEYS.filter((k) => !assets[k]);
if (missing.length) throw new Error(`最近 100 个版本里找不到：${missing.join('、')}`);
await writeFile(new URL('../src/data/releases.json', import.meta.url), JSON.stringify(assets, null, 2) + '\n');
for (const [k, a] of Object.entries(assets)) console.log(k.padEnd(9), a.version, `${a.size} MB`);
