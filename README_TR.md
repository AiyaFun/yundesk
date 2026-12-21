<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>Hafif, açık kaynaklı ve %100 kendi sunucunuzda barındırılabilir yüksek FPS çapraz platform uzak masaüstü (v3.8.2)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (Kontrolcü + Root gerektirmeyen 1080p Ana Bilgisayar) · Web · CLI · AI Agent (MCP) · <strong>12 yerleşik arayüz dili</strong></p>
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
    <a href="README_PT.md">Português</a> ·
    <strong>Türkçe</strong> ·
    <a href="README_HE.md">עברית</a>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.8.2-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

> 🙏 <strong>Teşekkürler</strong>: YunDesk, açık kaynaklı <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> projesi (DI JUNKUN / kunkundi, GPL-3.0) temel alınarak geliştirilmiştir.

---

## ✨ Öne Çıkan Özellikler

- **📱 Bilgisayardan Android Telefon Kontrolü (Root Yok · 1080p Donanım HD)**: akıcı kaydırma hareketleri, fiziksel klavye girişi ve PC ekran görüntülerinin telefon panosuna anında yapıştırılması.
- **🔐 Şifreli Kendi Sunucu Alan Adı Koruması (`YDS-` Erişim Kodları)**: sunucu IP/alan adı şifreli saklanır ve arayüzde gizlenir; `YDS-` koduyla güvenle paylaşılır.
- **🔥 10 Dakikalık Tek Kullanımlık Sunucular Arası Kod (`YD-XXXX-XXXX`)**: IP ifşa etmeden farklı sunucular arasında doğrudan şifreli bağlantı.
- **☁️ Birleşik Hesap + Kendi Sunucunuz & Tek Tıkla Karşılıklı Kontrol**: kendi sunucunuzu korurken «Cihazlarım» listesini (Resmi / Özel Sunucu rozetleriyle) eşzamanlayın.
- **🔄 Yeniden Başlatma Sonrası Oturum Açma Ekranı Bağlantısı (macOS `LoginWindow` & Windows `SYSTEM`)**: gerçek işletim sistemi kilit doğrulaması sayesinde açık sohbet kutularına parola yazılmasını tamamen önler.
- **🎯 Sohbet kutusuna doğrudan dosya sürükleme, klasör kopyalama (`Cmd+C / Ctrl+C`), 8 MiB aktarım motoru ve saf bitmap ekran görüntüsü panosu**.
- **🌍 Masaüstü, iOS ve Android'de Türkçe dahil 12 yerleşik dil desteği**.

---

## ⌨️ Çakışmasız Uzak Klavye/IME Geçişi ve Anında Mobil Klavye

1. **Otomatik yerel ASCII kilidi**: uzak penceredeyken yerel IME müdahalesini engeller, pencereden çıkınca anında eski klavyenize döner.
2. **Kısayolların doğrudan karşı bilgisayara iletilmesi (220 ms debounce)**: `Ctrl+Space`, `CapsLock`, `Fn` ve `Win+Space` uzak sistemin giriş yöntemini `<30 ms` geri bildirimle değiştirir.
3. **iOS/Android'de metin alanına dokununca anında klavye açılması (`yundesk_text_focus`)**.

---

## 🤖 Tek Komutla veya Yapay Zeka ile Kendi Sunucunu Kur (1 Dakika)

Herhangi bir Linux VPS üzerinde çalıştırın veya Claude Code / Cursor / Antigravity / Codex'e SSH ile kurdurun (`TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000` portları):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

Kurulumdan sonra **Hesap ve Sunucu → Özel Sunucu** bölümüne adresinizi ve `9099` portunu girip **`YDS-`** şifreli erişim kodunu diğer cihazlarınıza aktarın.

---

## 📦 İndirme ve Derleme

- 🍎 **iOS / iPadOS (Resmi App Store)**: **[YunDesk'i App Store'dan İndirin](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: kurulum paketlerini **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** sayfasından indirin veya [English README](README_EN.md)'ye göz atın.

---

## 💚 GitHub Issues Topluluğuna Teşekkürler & Destek

**[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)** üzerinden hata bildirimi ve öneri paylaşan herkese gönülden teşekkür ederiz! ⭐ Star vererek veya WeChat Pay ile projeyi destekleyebilirsiniz:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
