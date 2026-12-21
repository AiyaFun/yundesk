<div align="center">
  <img src="docs/images/yundesk-logo.png" width="88" height="88" alt="YunDesk Logo" />
  <h1>YunDesk</h1>
  <p><strong>가볍고 빠른 오픈소스 · 100% 자체 호스팅 가능한 크로스 플랫폼 원격 데스크톱 (v3.8.2)</strong></p>
  <p>macOS · Windows · Linux · iOS / iPadOS · Android (제어 + 루팅 불필요 1080p 호스트) · Web · CLI · AI Agent (MCP) · <strong>전 플랫폼 12개 언어 네이티브 지원</strong></p>
  <p>
    🌐 <a href="README.md">简体中文</a> ·
    <a href="README_ZH_TW.md">繁體中文</a> ·
    <a href="README_EN.md">English</a> ·
    <a href="README_JA.md">日本語</a> ·
    <strong>한국어</strong> ·
    <a href="README_ES.md">Español</a> ·
    <a href="README_RU.md">Русский</a> ·
    <a href="README_DE.md">Deutsch</a> ·
    <a href="README_FR.md">Français</a> ·
    <a href="README_PT.md">Português</a> ·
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

> 🙏 <strong>감사의 말</strong>: YunDesk는 오픈소스 원격 데스크톱 프로젝트 <a href="https://github.com/kunkundi/crossdesk">CrossDesk</a>(원작자 DI JUNKUN / kunkundi, GPL-3.0)를 기반으로 개발되었습니다.

---

## ✨ 핵심 기능 및 차별점

- **📱 PC에서 Android 스마트폰 원격 제어 (루팅 불필요 · 1080p 하드웨어 HD)**: 부드러운 연속 터치 스와이프, 물리 키보드 입력, PC 스크린샷 스마트폰 클립보드/갤러리 즉시 붙여넣기 지원.
- **🔐 자체 서버 도메인 암호화 보호 (`YDS-` 접속 코드)**: 서버 주소와 포트를 암호화 저장하고 UI에서 완전히 마스킹하며, `YDS-` 암호화 토큰으로 IP 노출 없이 기기 등록.
- **🔥 10분 일회용 크로스 서버 코드 (`YD-XXXX-XXXX`)**: 서로 다른 자체 호스팅 서버 간에도 IP 노출 없이 안전하게 단발성 직결.
- **☁️ 통합 계정 + 자체 서버 동시 사용 및 원탭 상호 제어**: 자체 서버를 유지한 채 시각적 '내 기기'(공식/자체 호스팅 배지 표시) 동기화 및 맥북 덮개 닫힘 실시간 오프라인 감지.
- **🔄 Mac / Win 재부팅 로그인 화면 직결 및 잠금 상태 검증**: macOS `LoginWindow` 데몬과 이중 OS 잠금 검증으로 이미 잠금 해제된 채팅창에 비밀번호가 입력되는 사고를 완벽 차단.
- **🎯 채팅창 직접 드래그 붙여넣기 · 폴더 전체 `Cmd+C / Ctrl+C` 복사 · 8 MiB 고속 전송 엔진 · 순수 비트맵 스크린샷 클립보드**.
- **🌍 12개 국어 네이티브 UI**: 한국어, 영어, 중국어(간체/번체), 일본어, 스페인어, 러시아어, 독일어, 프랑스어, 포르투갈어, 터키어, 히브리어(RTL) 기본 내장.

---

## ⌨️ 원격 입력기(IME) 단축키 동기화 및 모바일 키보드 세부 기능

1. **로컬 ASCII 자동 고정 및 포커스 이탈 시 즉시 복원**: 원격 창 내부에서는 로컬 입력기 후보창 간섭을 막고 창을 벗어나면 원래 입력기로 즉시 복구합니다.
2. **단축키 1:1 원격 전달 (220ms 디바운스)**: `Ctrl+Space`, `Ctrl+Option+Space`, Mac `CapsLock 한/영·중/영`, `Fn`, Windows `Win+Space` 입력 시 원격 PC의 입력기를 직접 전환하고 30ms 이내에 현재 입력기 이름을 표시합니다.
3. **모바일 입력창 탭 즉시 키보드 팝업 & 클립보드 스냅샷 보호**: Accessibility 포커스 감지(`yundesk_text_focus`)로 원격 입력창을 탭하면 소프트 키보드가 즉시 열리며, 텍스트 입력 시 기존 복사된 스크린샷을 160ms 후 자동 복원합니다.

---

## 🤖 AI 원클릭 자체 서버 구축 (1분 완성)

Linux 서버(1 vCPU / 1 GB RAM+)에서 아래 한 줄 명령을 실행하거나 Claude Code / Cursor / Antigravity / Codex에게 SSH 배포를 맡기세요 (`TCP 9099`, `TCP/UDP 3478`, `UDP 50000-60000` 포트 개방):

```bash
curl -fsSL https://raw.githubusercontent.com/AiyaFun/yundesk/main/server/deploy.sh | sudo bash
```

설치 후 YunDesk '계정 및 서버 → 자체 서버'에 주소와 포트 `9099`를 입력하고 **`YDS-` 암호화 접속 코드**를 복사해 모든 기기에 안전하게 공유하세요.

---

## 📦 다운로드 및 빌드

- 🍎 **iOS / iPadOS (App Store 공식 출시)**: **[App Store에서 YunDesk 다운로드](https://apps.apple.com/app/yundesk/id6848494889)**
- 💻 **macOS / Windows / Linux / Android**: **[GitHub Releases](https://github.com/AiyaFun/yundesk/releases)** 에서 설치 파일을 다운로드하거나 [English README](README_EN.md) / [简体中文主页](README.md)를 참고하세요.

---

## 💚 커뮤니티 Issue 감사 및 후원

**[GitHub Issues](https://github.com/AiyaFun/yundesk/issues)** 에 버그 제보와 아이디어를 남겨주시는 모든 분께 깊이 감사드립니다! 도움이 되셨다면 ⭐ Star 또는 아래 WeChat Pay로 오픈소스 유지를 응원해 주세요:

<div align="center">
  <img src="docs/images/donate-wechat.png" width="220" alt="WeChat Pay" />
</div>
