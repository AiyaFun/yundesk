<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Bureau à distance multiplateforme léger, open-source et 100 % auto-hébergeable à haute fluidité (v3.7.3)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (Contrôleur + Hôte 1080p sans Root) · Web · CLI · AI Agent (MCP) · <strong>12 langues natives</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <a href="README_KO.md">한국어</a> ·
    <a href="README_ES.md">Español</a> ·
    <a href="README_RU.md">Русский</a> ·
    <a href="README_DE.md">Deutsch</a> ·
    <strong>Français</strong> ·
    <a href="README_PT.md">Português</a> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.7.3-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>Remerciements</strong> : YunDesk est développé à partir du projet open-source <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> (créé par DI JUNKUN / kunkundi sous licence GPL-3.0).

---

## ✨ Fonctionnalités clés et exclusivités

- **📱 Contrôle d'Android depuis un ordinateur (Sans Root · 1080p HD matériel)** : gestes fluides, saisie clavier physique et collage direct de captures d'écran vers le téléphone.
- **🔐 Protection chiffrée du domaine auto-hébergé (Codes `YDS-`)** : adresse et port chiffrés sur disque et masqués dans l'interface, partageables via un code `YDS-` sans exposer votre IP.
- **🔥 Code inter-serveurs à usage unique (`YD-XXXX-XXXX`, 10 min)** : connexion directe entre différents serveurs auto-hébergés sans exposer d'IP.
- **☁️ Compte unifié + Serveur privé et accès mutuel en 1 clic** : synchronisation visuelle « Mes appareils » (badges Officiel / Auto-hébergé) et détection précise de veille macOS.
- **🔄 Déverrouillage dès l'écran de connexion après redémarrage (macOS `LoginWindow` & Windows `SYSTEM`)** : double vérification de verrouillage OS pour ne jamais saisir le mot de passe dans une fenêtre de chat ouverte.
- **🎯 Glisser-déposer direct dans les boîtes de discussion, copie récursive de dossiers `Cmd+C / Ctrl+C`, moteur 8 Mio et presse-papiers bitmap pur**.
- **🌍 Interface native en 12 langues** sur ordinateur, iOS et Android (dont le français et l'hébreu RTL).

---

## ⌨️ Bascule fluide de méthode de saisie (IME) distante & clavier mobile instantané

1. **Verrouillage ASCII local automatique** à l'entrée dans la fenêtre distante et restauration instantanée à la sortie.
2. **Raccourcis transmis directement à l'hôte distant (anti-rebond 220 ms)** : `Ctrl+Space`, `CapsLock`, `Fn` et `Win+Space` basculent le clavier distant avec retour d'état en `<30 ms`.
3. **Ouverture instantanée du clavier iOS/Android (`yundesk_text_focus`)** dès que vous touchez un champ de saisie distant.

---

## 🤖 Déploiement auto-hébergé en 1 commande ou par Agent IA (1 minute)

Exécutez cette commande sur n'importe quel VPS Linux (1 vCPU / 1 Go RAM+) ou confiez le déploiement SSH à Claude Code / Cursor / Antigravity / Codex (ports `TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000`) :

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

Saisissez ensuite votre hôte et le port `9099` dans **Compte et serveur → Serveur auto-hébergé**, puis copiez le code chiffré **`YDS-`** pour vos autres appareils.

---

## 📦 Téléchargements & Compilation

- 🍎 **iOS / iPadOS (App Store officiel)** : **[Télécharger YunDesk sur l'App Store](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android** : téléchargez les paquets sur **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** ou consultez le [Guide en anglais](README_EN.md).

---

## 💚 Merci aux contributeurs GitHub Issues & Soutien

Un grand merci à toutes celles et ceux qui partagent leurs retours et idées sur **[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)** ! Vous pouvez soutenir le projet avec une ⭐ Star ou via WeChat Pay :

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
