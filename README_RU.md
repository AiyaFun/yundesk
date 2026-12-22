<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Лёгкий кроссплатформенный удалённый рабочий стол с открытым исходным кодом и 100% поддержкой собственного сервера (v3.8.5)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (управление + 1080p хост без Root) · Web · CLI · AI Agent (MCP) · <strong>12 встроенных языков интерфейса</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <a href="README_KO.md">한국어</a> ·
    <a href="README_ES.md">Español</a> ·
    <strong>Русский</strong> ·
    <a href="README_DE.md">Deutsch</a> ·
    <a href="README_FR.md">Français</a> ·
    <a href="README_PT.md">Português</a> ·
    <a href="README_TR.md">Türkçe</a> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.5-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>Благодарности</strong>: YunDesk основан на открытом проекте <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> (автор DI JUNKUN / kunkundi, лицензия GPL-3.0).

---

## ✨ Ключевые возможности и преимущества

- **📱 Управление Android с компьютера (Без Root · аппаратное 1080p HD)**: плавные жесты, ввод с физической клавиатуры и мгновенная вставка скриншотов ПК в буфер обмена и галерею телефона.
- **🔐 Шифрование домена собственного сервера (`YDS-` коды доступа)**: IP и домен шифруются на диске и скрыты в интерфейсе; делитесь `YDS-` кодом без раскрытия адреса сервера.
- **🔥 Одноразовый межсерверный код (`YD-XXXX-XXXX`, 10 минут)**: прямое шифрованное подключение между разными self-hosted серверами без раскрытия IP.
- **☁️ Единый аккаунт + собственный сервер и взаимный доступ в 1 клик**: синхронизация карточек «Мои устройства» (со значками Официальный / Свой сервер) и точный статус сна MacBook через IOKit.
- **🔄 Подключение к экрану входа после перезагрузки (macOS `LoginWindow` и Windows `SYSTEM`)**: строгая проверка реальной блокировки ОС исключает ввод пароля в открытые чаты.
- **🎯 Прямое перетаскивание файлов в окно чата, копирование целых папок `Cmd+C / Ctrl+C`, движок 8 MiB и чистый буфер обмена для скриншотов**.
- **🌍 12 встроенных языков интерфейса** на ПК, iOS и Android (включая русский и RTL-иврит).

---

## ⌨️ Переключение удалённой раскладки (IME) и мгновенная клавиатура на телефоне

1. **Автоблокировка локального ASCII в окне сеанса**: локальный IME не перехватывает нажатия, а при выходе из окна раскладка мгновенно восстанавливается.
2. **Проброс горячих клавиш 1:1 (220 мс антидребезг)**: `Ctrl+Space`, `CapsLock`, `Fn` и `Win+Space` переключают раскладку на **удалённом** компьютере с уведомлением за `<30 мс`.
3. **Мгновенное открытие клавиатуры на iOS/Android (`yundesk_text_focus`)**: касание любого поля ввода на удалённом экране сразу открывает экранную клавиатуру и сохраняет скриншоты в буфере обмена.

---

## 🤖 Развёртывание собственного сервера одной командой / через ИИ (за 1 минуту)

Выполните команду на любом Linux VPS (1 vCPU / 1 ГБ ОЗУ+) или поручите развёртывание по SSH агенту Claude Code / Cursor / Antigravity / Codex (открыв порты `TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000`):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

Укажите адрес и порт `9099` в YunDesk (**Аккаунт и сервер → Собственный сервер**) и скопируйте зашифрованный код **`YDS-`** для остальных устройств.

---

## 📦 Загрузка и сборка

- 🍎 **iOS / iPadOS (официальный App Store)**: **[Скачать YunDesk в App Store](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: скачайте установщики в **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** или см. [English README](README_EN.md).

---

## 💚 Благодарность авторам Issue и поддержка проекта

Искренне благодарим каждого, кто сообщает об ошибках и предлагает идеи в **[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)**! Поддержать развитие проекта можно звездой ⭐ Star или через WeChat Pay:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
