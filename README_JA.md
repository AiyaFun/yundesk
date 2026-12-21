<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>軽量・オープンソース・100% セルフホスト可能な高フレームレート全プラットフォーム対応リモートデスクトップ (v3.8.1)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android（操作＋Root不要 1080p 被操作）· Web · CLI · AI Agent (MCP) · <strong>全端末ネイティブ 12 言語対応</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <strong>日本語</strong> ·
    <a href="README_KO.md">한국어</a> ·
    <a href="README_ES.md">Español</a> ·
    <a href="README_RU.md">Русский</a> ·
    <a href="README_DE.md">Deutsch</a> ·
    <a href="README_FR.md">Français</a> ·
    <a href="README_PT.md">Português</a> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.1-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>謝辞</strong>：YunDesk はオープンソースプロジェクト <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a>（作者 DI JUNKUN / kunkundi、GPL-3.0）をベースにカスタマイズ開発されています。

---

## ✨ 主な機能と独自の強み

- **📱 PCからAndroidスマホを遠隔操作（Root不要・1080p ハードウェアHD）**：滑らかな連続スワイプ操作、物理キーボード＆日本語/中国語入力、PCスクショのスマホクリップボード・アルバム直接貼り付けに対応。
- **🔐 自社サーバーのドメイン暗号化保護（`YDS-` アクセスコード）**：サーバーアドレスとポートを暗号化保存しUI上で完全マスク。`YDS-` 暗号化コードでIPやドメインを露出せず安全に共有。
- **🔥 10分間有効・使い捨てクロスサーバーコード（`YD-XXXX-XXXX`）**：異なるセルフホストサーバー間でもIP非公開でワンタイム暗号化直結。
- **☁️ アカウント同期＋セルフホスト併用＆ワンタップ相互接続**：自社サーバーを維持したまま「マイデバイス」（公式 / 自社ホストバッジ付き）を自動同期し、スリープ状態もIOKitで正確に反映。
- **🔄 Mac / Win 再起動後のログイン画面直結＆ロック画面検証**：macOS `LoginWindow` エージェントと厳格なOSロック状態検証により、解除済みチャット欄へのパスワード誤入力を完全防止。
- **🎯 チャット欄への直接ドラッグ貼り付け・フォルダ丸ごと `Cmd+C / Ctrl+C` 転送・8 MiB 高速エンジン・純粋ビットマップスクショ貼り付け**。
- **🌍 12言語ネイティブUI対応**：日本語・英語・簡体字・繁体字・韓国語・スペイン語・ロシア語・ドイツ語・フランス語・ポルトガル語・トルコ語・ヘブライ語(RTL)を全端末に内蔵。

---

## ⌨️ リモートIME（入力方式）シームレス切替とモバイルキーボード詳細

1. **ローカルASCII自動ロック＆フォーカス解除時の自動復元**：リモート画面操作中は手元PCのIME候補窓の割り込みを防止し、ウィンドウを離れると瞬時に元のIMEへ復元。
2. **ショートカットの1:1リモート転送（220ms デバウンス）**：`Ctrl+Space`、`Ctrl+Option+Space`、Mac `英数/かな・中/英`、`Fn`、Windows `Win+Space` でリモート側のIMEを直接切替（システムIMEおよびサードパーティIME対応、`yundesk_ime_status` で30ms以内に名称通知）。
3. **スマホでの入力欄タップ即時キーボード表示＆クリップボード保護**：Accessibilityフォーカス検知（`yundesk_text_focus`）によりタップ即座にソフトキーボードを表示し、テキスト注入時も既存のスクショクリップボードを160ms後に自動復元。

---

## 🤖 AI ワンコマンド・セルフホストサーバー構築（約1分）

任意の Linux VPS（1 vCPU / 1 GB RAM以上）で以下の1行を実行（または Claude Code / Cursor / Antigravity / Codex にSSH実行させて `TCP 9099`、`TCP/UDP 3478`、`UDP 50000-60000` を開放）：

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

構築後、YunDesk の「アカウントとサーバー → 自社サーバー」にホストとポート `9099` を入力し、**`YDS-` 暗号化アクセスコード**をコピーして各端末へ安全にインポートできます。

---

## 📦 ダウンロード＆ビルド

- 🍎 **iOS / iPadOS（App Store 公式配信中）**：**[App Store で YunDesk をダウンロード](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**：**[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** からインストーラーを入手、または [English README](README_EN.md) / [简体中文主页](README.md) をご参照ください。

---

## 💚 コミュニティ Issue への感謝とサポート

**[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)** でバグ報告や機能提案を寄せてくださる皆様に心より感謝いたします！プロジェクトが役立ちましたら ⭐ Star や下記 WeChat Pay での応援をぜひお願いします：

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
