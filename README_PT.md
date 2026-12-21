<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Área de trabalho remota multiplataforma leve, open-source e 100% auto-hospedável de alto FPS (v3.8.2)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (Controlador + Host 1080p sem Root) · Web · CLI · AI Agent (MCP) · <strong>12 idiomas nativos</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <a href="README_KO.md">한국어</a> ·
    <a href="README_ES.md">Español</a> ·
    <a href="README_RU.md">Русский</a> ·
    <a href="README_DE.md">Deutsch</a> ·
    <a href="README_FR.md">Français</a> ·
    <strong>Português</strong> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.2-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>Agradecimentos</strong>: O YunDesk é construído e personalizado a partir do projeto open-source <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> (por DI JUNKUN / kunkundi, sob GPL-3.0).

---

## ✨ Principais recursos e diferenciais

- **📱 Controle o Android pelo PC (Sem Root · 1080p HD via hardware)**: gestos contínuos suaves, teclado físico e envio direto de capturas de tela para a área de transferência/galeria do celular.
- **🔐 Proteção criptografada de domínio próprio (Códigos `YDS-`)**: armazena IP/domínio criptografado e oculta na interface; compartilhe códigos `YDS-` sem expor o endereço real do servidor.
- **🔥 Código descartável entre servidores (`YD-XXXX-XXXX`, 10 min)**: conexão direta entre servidores próprios distintos sem expor IPs.
- **☁️ Conta unificada + Servidor próprio e acesso mútuo em 1 clique**: sincroniza «Meus dispositivos» (com selos Oficial / Próprio) e status preciso de suspensão no macOS.
- **🔄 Desbloqueio pós-reinicialização na tela de login (macOS `LoginWindow` e Windows `SYSTEM`)**: verificação rigorosa de bloqueio do sistema evita digitar senhas em janelas de chat abertas.
- **🎯 Arrastar arquivos direto para o chat, cópia recursiva de pastas `Cmd+C / Ctrl+C`, motor de 8 MiB e capturas em bitmap puro**.
- **🌍 Interface nativa em 12 idiomas** para Desktop, iOS e Android.

---

## ⌨️ Alternância de teclado/IME remoto e teclado móvel instantâneo

1. **Bloqueio ASCII local automático** ao focar na janela remota, restaurando seu teclado original ao sair.
2. **Atalhos enviados diretamente ao host remoto (220 ms debounce)**: `Ctrl+Space`, `CapsLock`, `Fn` e `Win+Space` alternam o IME remoto com retorno em `<30 ms`.
3. **Teclado instantâneo no iOS/Android (`yundesk_text_focus`)** ao tocar em qualquer campo editável remoto.

---

## 🤖 Implantação de servidor próprio em 1 comando ou via Agente de IA (1 minuto)

Execute em qualquer VPS Linux (1 vCPU / 1 GB RAM+) ou peça ao Claude Code / Cursor / Antigravity / Codex para implantar via SSH (liberando `TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000`):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

Informe o endereço e porta `9099` em **Conta e Servidor → Servidor próprio** e copie o código criptografado **`YDS-`** para seus outros dispositivos.

---

## 📦 Downloads e Compilação

- 🍎 **iOS / iPadOS (App Store oficial)**: **[Baixar YunDesk na App Store](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: baixe em **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** ou veja o [README em inglês](README_EN.md).

---

## 💚 Obrigado à comunidade de Issues & Apoio

Muito obrigado a todos que enviam relatórios de bugs e sugestões em **[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)**! Apoie o projeto com uma ⭐ Star ou via WeChat Pay:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
