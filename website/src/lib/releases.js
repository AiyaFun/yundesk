// 从 GitHub Releases 里挑每个平台最新的安装包。构建脚本和浏览器端共用。
// 不同平台不一定每个版本都发（例如安卓经常隔几版才发一次），所以逐个平台往回找。
const PATTERNS = {
  macArm: /^yundesk-macos-arm64-v[\d.]+\.pkg$/,
  macX64: /^yundesk-macos-x64-v[\d.]+\.pkg$/,
  winX64: /^yundesk-win-x64-v[\d.]+\.exe$/,
  winArm: /^yundesk-win-arm64-v[\d.]+\.exe$/,
  linuxX64: /^yundesk-linux-amd64-v[\d.]+\.deb$/,
  linuxArm: /^yundesk-linux-arm64-v[\d.]+\.deb$/,
  android: /^yundesk-android-arm64-v[\d.]+\.apk$/,
};

export const RELEASES_API = 'https://api.github.com/repos/AiyaFun/yundesk/releases?per_page=100';

export function pickAssets(releases) {
  const found = {};
  for (const release of releases) {
    if (release.draft || release.prerelease) continue;
    for (const [key, pattern] of Object.entries(PATTERNS)) {
      if (found[key]) continue;
      const asset = release.assets.find((a) => pattern.test(a.name));
      if (asset) {
        found[key] = {
          version: release.tag_name,
          size: Math.round(asset.size / 1e6),
          url: `https://github.com/AiyaFun/yundesk/releases/download/${release.tag_name}/${asset.name}`,
        };
      }
    }
  }
  return found;
}

export const ASSET_KEYS = Object.keys(PATTERNS);
