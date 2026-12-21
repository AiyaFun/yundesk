<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Escritorio remoto multiplataforma ligero, de código abierto y 100% autoalojable de alta tasa de fotogramas (v3.7.6)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (Controlador + Host 1080p sin Root) · Web · CLI · AI Agent (MCP) · <strong>12 idiomas nativos</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <a href="README_KO.md">한국어</a> ·
    <strong>Español</strong> ·
    <a href="README_RU.md">Русский</a> ·
    <a href="README_DE.md">Deutsch</a> ·
    <a href="README_FR.md">Français</a> ·
    <a href="README_PT.md">Português</a> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.7.6-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>Agradecimientos</strong>: YunDesk está basado y personalizado a partir del proyecto open-source <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> (por DI JUNKUN / kunkundi, bajo GPL-3.0).

---

## ✨ Características principales y exclusivas

- **📱 Control de Android desde PC (Sin Root · 1080p HD por hardware)**: gestos continuos fluidos, entrada de teclado físico y envío directo de capturas al portapapeles/galería del móvil.
- **🔐 Protección cifrada de dominio autoalojado (Códigos `YDS-`)**: oculta tu IP/dominio en disco y en toda la interfaz; comparte tokens `YDS-` sin exponer la dirección real de tu servidor.
- **🔥 Código temporal entre servidores (`YD-XXXX-XXXX`)**: conexión cifrada de un solo uso (10 min) entre distintos servidores autoalojados sin exponer IPs.
- **☁️ Cuenta unificada + Servidor propio y control mutuo en 1 clic**: sincroniza «Mis dispositivos» (con insignias Oficial / Autoalojado) manteniendo tu propio servidor.
- **🔄 Desbloqueo tras reinicio en pantalla de inicio de sesión (Mac `LoginWindow` / Win `SYSTEM`)**: con doble verificación real de bloqueo del SO para nunca escribir contraseñas en chats abiertos.
- **🎯 Arrastrar archivos directo al chat, copia recursiva de carpetas `Cmd+C / Ctrl+C`, motor de 8 MiB y portapapeles de capturas en mapa de bits puro**.
- **🌍 Interfaz nativa en 12 idiomas** en Escritorio, iOS y Android (incluyendo diseño RTL en hebreo).

---

## ⌨️ Cambio fluido de teclado/IME remoto y teclado móvil instantáneo

1. **Bloqueo ASCII local automático**: evita que el IME local intercepte teclas dentro de la ventana remota y restaura tu teclado local al salir.
2. **Atajos enviados directamente al host remoto (220 ms debounce)**: `Ctrl+Space`, `CapsLock`, `Fn` y `Win+Space` cambian el método de entrada remoto con confirmación en `<30 ms`.
3. **Teclado móvil instantáneo (`yundesk_text_focus`)**: al tocar cualquier campo de texto remoto en iOS o Android, el teclado aparece al instante sin sobrescribir capturas copiadas.

---

## 🤖 Despliegue de servidor propio en 1 comando con IA (1 minuto)

Ejecuta este comando en cualquier VPS Linux (1 vCPU / 1 GB RAM+) o pídele a Claude Code / Cursor / Antigravity / Codex que lo despliegue por SSH (abriendo `TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000`):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

Luego introduce tu host y puerto `9099` en **Cuenta y servidor → Servidor autoalojado** y exporta un código cifrado **`YDS-`** para tus demás dispositivos.

---

## 📦 Descargas y compilación

- 🍎 **iOS / iPadOS (App Store oficial)**: **[Descargar YunDesk en el App Store](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: descarga instaladores desde **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** o consulta la [Guía en inglés](README_EN.md).

---

## 💚 Gracias a la comunidad de Issues y patrocinio

¡Muchísimas gracias a cada persona que envía reportes e ideas en **[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)**! Si YunDesk te resulta útil, apóyanos con una ⭐ Star o mediante WeChat Pay:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
