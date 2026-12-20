<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Leichtgewichtiger, quelloffener & 100 % selbst hostbarer High-FPS-Remote-Desktop für alle Plattformen (v3.7.2)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (Controller + Root-freier 1080p-Host) · Web · CLI · AI Agent (MCP) · <strong>12 native UI-Sprachen</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <a href="README_KO.md">한국어</a> ·
    <a href="README_ES.md">Español</a> ·
    <a href="README_RU.md">Русский</a> ·
    <strong>Deutsch</strong> ·
    <a href="README_FR.md">Français</a> ·
    <a href="README_PT.md">Português</a> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.7.2-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>Danksagung</strong>: YunDesk basiert auf dem Open-Source-Projekt <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> (von DI JUNKUN / kunkundi, GPL-3.0).

---

## ✨ Hauptfunktionen & Alleinstellungsmerkmale

- **📱 Android vom Desktop steuern (Ohne Root · 1080p Hardware-HD)**: flüssige Wischgesten, physische Tastatureingabe und direktes Einfügen von Screenshots in die Android-Zwischenablage.
- **🔐 Verschlüsselter Domain-Schutz für eigene Server (`YDS-`-Zugangscodes)**: Server-IP und Domain werden verschlüsselt gespeichert und in der UI maskiert.
- **🔥 Einmaliger Server-übergreifender Code (`YD-XXXX-XXXX`, 10 Min.)**: direkte Verbindung zwischen unabhängigen Self-Hosted-Servern ohne IP-Offenlegung.
- **☁️ Konto-Sync + eigener Server gleichzeitig**: visuelle „Meine Geräte“-Karten (mit Offiziell / Self-Hosted-Badge) und präziser macOS-Ruhezustandsstatus.
- **🔄 Login-Bildschirm-Entsperrung nach Neustart (macOS `LoginWindow` & Windows `SYSTEM`)**: mit strenger OS-Sperrbildschirm-Prüfung, damit Passwörter nie in offene Chatfenster getippt werden.
- **🎯 Drag-and-Drop direkt in Chatfelder, rekursives Ordner-Kopieren (`Cmd+C / Ctrl+C`), 8-MiB-Transfer-Engine & reine Bitmap-Screenshots**.
- **🌍 12 native Oberflächensprachen** auf Desktop, iOS und Android (inkl. Deutsch & RTL-Hebräisch).

---

## ⌨️ Konfliktfreie Remote-Tastatur/IME-Umschaltung & Sofort-Tastatur auf Mobilgeräten

1. **Automatische lokale ASCII-Sperre im Sitzungsfenster** mit sofortiger Wiederherstellung beim Verlassen des Fensters.
2. **1:1-Tastenkürzel-Weiterleitung (220 ms entprellt)**: `Ctrl+Space`, `CapsLock`, `Fn` und `Win+Space` schalten direkt die Eingabemethode des entfernten Rechners um (`<30 ms` Live-Anzeige).
3. **Sofortige Bildschirmtastatur auf iOS/Android (`yundesk_text_focus`)** beim Antippen beliebiger Eingabefelder auf dem Remote-Desktop.

---

## 🤖 Eigener Server mit 1 Befehl oder per KI-Agent (in 1 Minute)

Auf jedem Linux-VPS (ab 1 vCPU / 1 GB RAM) ausführen oder per SSH von Claude Code / Cursor / Antigravity / Codex einrichten lassen (Ports `TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000`):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

Host und Port `9099` unter **Konto & Server → Eigener Server** eintragen und den verschlüsselten **`YDS-`**-Code auf weitere Geräte kopieren.

---

## 📦 Downloads & Build

- 🍎 **iOS / iPadOS (Offizieller App Store)**: **[YunDesk im App Store laden](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: Installer unter **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** herunterladen oder [English README](README_EN.md) lesen.

---

## 💚 Danke für alle GitHub Issues & Unterstützung

Herzlichen Dank an alle, die Fehlerberichte und Vorschläge unter **[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)** teilen! Über einen ⭐ Star oder Unterstützung via WeChat Pay freuen wir uns sehr:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
