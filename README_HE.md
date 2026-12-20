<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>שולחן עבודה מרוחק חוצה-פלטפורמות, קל, בקוד פתוח וניתן לאירוח עצמי מלא (100%) בקצב פריימים גבוה (v3.7.5)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (שליטה + אירוח 1080p ללא Root) · Web · CLI · AI Agent (MCP) · <strong>תמיכה מובנית ב-12 שפות כולל עברית (RTL)</strong></p>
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
    <a href="README_TR.md">Türkçe</a> ·
    <strong>עברית</strong>
  </p>

  [![Release](https://img.shields.io/github/v/release/AiyaFun/yundesk?style=flat-square&color=2563eb)](https://github.com/AiyaFun/yundesk/releases)
  [![Version](https://img.shields.io/badge/version-v3.7.5-1d4ed8?style=flat-square)](apps/desktop/resources/release-notes.json)
  [![App Store](https://img.shields.io/badge/App%20Store-iOS%20%2F%20iPadOS-0D96F6?style=flat-square&logo=apple&logoColor=white)](https://apps.apple.com/app/yundesk/id6848494889)
  [![Languages](https://img.shields.io/badge/i18n-12%20Languages-0ea5e9?style=flat-square)](README_EN.md)
  [![License: GPL v3](https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square)](LICENSE)
</div>

---

<div dir="rtl">

> 🙏 <strong>תודות</strong>: YunDesk מבוסס ומותאם מפרויקט הקוד הפתוח <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a> (מאת DI JUNKUN / kunkundi, ברישיון GPL-3.0).

---

## ✨ יכולות מרכזיות וייחודיות

- **📱 שליטה באנדרואיד מהמחשב (ללא Root · קידוד חומרה 1080p HD)**: החלקה רציפה וחלקה, הקלדה ממקלדת פיזית והדבקת צילומי מסך ישירות ללוח ולגלריה בטלפון.
- **🔐 הגנה מוצפנת על דומיין השרת הפרטי (קודי גישה `YDS-`)**: כתובת השרת מוצפנת בדיסק ומוסתרת בממשק; שיתוף בטוח באמצעות קוד `YDS-` ללא חשיפת IP.
- **🔥 קוד חד-פעמי בין שרתים (`YD-XXXX-XXXX`, ל-10 דקות)**: חיבור ישיר ומוצפן בין שרתים עצמאיים ללא חשיפת כתובות IP.
- **☁️ חשבון אחיד + שרת פרטי במקביל**: סנכרון חזותי של «המכשירים שלי» (עם תגיות רשמי / אירוח עצמי) וזיהוי שינה מדויק ב-macOS.
- **🔄 פתיחת נעילה במסך הכניסה לאחר הפעלה מחדש (macOS `LoginWindow` ו-Windows `SYSTEM`)**: אימות כפול של נעילת מערכת ההפעלה כדי שלעולם לא תוקלד סיסמה לתוך חלון צ'אט פתוח.
- **🎯 גרירת קבצים ישירות לתיבת הצ'אט, העתקת תיקיות שלמות `Cmd+C / Ctrl+C`, מנוע 8 MiB וצילומי מסך בפורמט Bitmap נקי**.
- **🌍 ממשק מובנה ב-12 שפות** במחשב, ב-iOS ובאנדרואיד — כולל תמיכה מלאה בעברית ופריסת RTL.

---

## ⌨️ החלפת שפת קלט (IME) מרוחקת ומקלדת ניידת מיידית

1. **נעילת ASCII מקומית אוטומטית** בעת כניסה לחלון השליטה ושחזור מיידי של שפת המקלדת ביציאה.
2. **העברת קיצורי מקלדת 1:1 למחשב המרוחק**: `Ctrl+Space`, `CapsLock`, `Fn` ו-`Win+Space` מחליפים את שפת הקלט במחשב המרוחק עם חיווי חי תוך פחות מ-30 מ"ש.
3. **פתיחה מיידית של המקלדת ב-iOS/Android (`yundesk_text_focus`)** בלחיצה על כל שדה טקסט מרוחק.

---

## 🤖 פריסת שרת פרטי בפקודה אחת או באמצעות סוכן AI (בדקה אחת)

הריצו על כל שרת Linux VPS (1 vCPU / 1 GB RAM+) או תנו ל-Claude Code / Cursor / Antigravity / Codex לפרוס דרך SSH (פתיחת פורטים `TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000`):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

לאחר ההתקנה הזינו את הכתובת והפורט `9099` ב-**חשבון ושרת ← שרת באירוח עצמי** והעתיקו קוד מוצפן **`YDS-`** לשאר המכשירים שלכם.

---

## 📦 הורדות ובנייה מקוד מקור

- 🍎 **iOS / iPadOS (חנות App Store הרשמית)**: **[להורדת YunDesk ב-App Store](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: הורידו מ-**[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** או עיינו ב-[English README](README_EN.md).

---

## 💚 תודה לקהילת GitHub Issues ותמיכה בפרויקט

תודה ענקית לכל מי שמדווח על באגים ומציע רעיונות ב-**[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)**! נשמח ל-⭐ Star או לתמיכה דרך WeChat Pay:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>

</div>
