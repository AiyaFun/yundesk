/*
 * Clean-room Embedded Zero-Install HTML5/WebRTC Remote Desktop Viewer for YunDesk
 * Speaks standard WebRTC (DTLS-SRTP + HEVC/AV1/H.264 + Opus + crossdesk-control-v1).
 * Licensed under GPL-3.0-only.
 */

#ifndef _YUNDESK_LAN_WEB_VIEWER_ASSETS_H_
#define _YUNDESK_LAN_WEB_VIEWER_ASSETS_H_

#include <array>
#include <cstddef>
#include <string_view>

namespace crossdesk::lan {

namespace detail {

// Split into <6 KB chunks so MSVC cl.exe never hits C2026 (16,380-byte single literal limit).
inline constexpr std::string_view kWebViewerHtmlChunk1 = R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no" />
<title>YunDesk · Browser Direct</title>
<link rel="icon" type="image/png" href="/logo.png" />
<link rel="apple-touch-icon" href="/logo.png" />
<style>
  :root {
    --bg: #0b1120;
    --card: #ffffff;
    --surface: #f1f5f9;
    --primary: #2563eb;
    --primary-hover: #1d4ed8;
    --text: #0f172a;
    --muted: #64748b;
    --ok: #16a34a;
    --err: #dc2626;
  }
  * { box-sizing: border-box; -webkit-tap-highlight-color: transparent; }
  html, body {
    margin: 0; padding: 0; width: 100%; height: 100%;
    background: var(--bg); color: #f8fafc;
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    overflow: hidden; user-select: none;
  }
  #auth-overlay {
    position: fixed; inset: 0; z-index: 40;
    display: flex; align-items: center; justify-content: center;
    background: radial-gradient(circle at 50% 20%, #1e3a8a 0%, #0b1120 68%);
    padding: 16px;
  }
  .auth-card {
    width: 100%; max-width: 380px; background: var(--card); color: var(--text);
    border-radius: 16px; padding: 26px 24px;
    box-shadow: 0 24px 60px rgba(2, 6, 23, 0.55);
  }
  .brand-row { display: flex; align-items: center; gap: 11px; margin-bottom: 8px; }
  .brand-logo {
    width: 42px; height: 42px; border-radius: 11px; display: block; flex-shrink: 0;
    box-shadow: 0 6px 16px rgba(37, 99, 235, 0.16);
  }
  .hud-logo {
    width: 22px; height: 22px; border-radius: 6px; display: block; flex-shrink: 0; margin-left: 2px;
  }
  .brand-title { font-size: 20px; font-weight: 700; letter-spacing: -0.2px; }
  .brand-sub { font-size: 12px; color: var(--muted); margin-bottom: 18px; }
  .pwd-input {
    width: 100%; height: 44px; padding: 0 14px;
    border-radius: 10px; border: 1.5px solid #cbd5e1;
    background: var(--surface); color: var(--text);
    font-size: 17px; letter-spacing: 3px; font-weight: 600; outline: none;
  }
  .pwd-input:focus { border-color: var(--primary); background: #fff; }
  .btn-connect {
    margin-top: 14px; width: 100%; height: 42px;
    border: none; border-radius: 10px;
    background: var(--primary); color: #fff;
    font-size: 14px; font-weight: 600; cursor: pointer;
  }
  .btn-connect:hover { background: var(--primary-hover); }
  .btn-connect:disabled { opacity: 0.6; cursor: default; }
  .auth-err { margin-top: 10px; font-size: 12px; color: var(--err); min-height: 16px; }
  .sec-note {
    margin-top: 12px; padding-top: 12px; border-top: 1px solid #e2e8f0;
    font-size: 11px; color: var(--muted); display: flex; justify-content: space-between;
  }
  #stage {
    position: fixed; inset: 0; display: flex; align-items: center; justify-content: center;
    background: #020617;
  }
  #remote-video {
    max-width: 100%; max-height: 100%; width: 100%; height: 100%;
    object-fit: contain; outline: none; cursor: default; touch-action: none;
  }
  #hud {
    position: fixed; top: 10px; left: 50%; transform: translateX(-50%);
    z-index: 25; display: none; align-items: center; gap: 6px;
    padding: 6px 10px; border-radius: 999px;
    background: rgba(15, 23, 42, 0.84); backdrop-filter: blur(12px);
    border: 1px solid rgba(148, 163, 184, 0.25);
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.35);
    max-width: calc(100vw - 16px); overflow-x: auto;
  }
  .hud-btn {
    height: 28px; padding: 0 10px; border-radius: 999px;
    border: 1px solid rgba(148, 163, 184, 0.25);
    background: rgba(30, 41, 59, 0.8); color: #e2e8f0;
    font-size: 12px; font-weight: 600; cursor: pointer; white-space: nowrap;
  }
  .hud-btn:hover { background: rgba(37, 99, 235, 0.75); border-color: #60a5fa; color: #fff; }
  .hud-btn.active { background: #2563eb; border-color: #60a5fa; color: #fff; }
  .hud-btn.danger:hover { background: #dc2626; border-color: #f87171; }
  .hud-stat { font-size: 11px; color: #93c5fd; padding: 0 6px; white-space: nowrap; }
  #text-drawer {
    position: fixed; top: 50px; left: 50%; transform: translateX(-50%);
    z-index: 26; display: none; gap: 6px; padding: 8px;
    border-radius: 12px; background: rgba(15, 23, 42, 0.92);
    border: 1px solid rgba(148, 163, 184, 0.3);
  }
  #remote-text-box {
    width: 220px; height: 30px; border-radius: 8px; border: 1px solid #475569;
    background: #0f172a; color: #f8fafc; padding: 0 10px; font-size: 13px;
  }
  #touch-bar {
    position: fixed; bottom: 12px; left: 50%; transform: translateX(-50%);
    z-index: 25; display: none; gap: 6px; padding: 6px 10px;
    border-radius: 14px; background: rgba(15, 23, 42, 0.85);
    border: 1px solid rgba(148, 163, 184, 0.25);
  }
  @media (pointer: coarse) { #touch-bar.connected { display: flex; } }
  #toast {
    position: fixed; bottom: 64px; left: 50%; transform: translateX(-50%);
    z-index: 50; display: none; padding: 7px 14px; border-radius: 999px;
    background: rgba(15, 23, 42, 0.92); color: #6ee7b7;
    border: 1px solid rgba(52, 211, 153, 0.35); font-size: 12px; font-weight: 600;
  }
</style>
</head>
<body>
<div id="auth-overlay">
  <form class="auth-card" id="auth-form">
    <div class="brand-row">
      <img class="brand-logo" src="/logo.png" alt="YunDesk" />
      <div class="brand-title">YunDesk</div>
    </div>
    <div class="brand-sub" id="lbl-sub">局域网 / Tailscale 零安装浏览器 WebRTC 直连</div>
    <input id="pwd" class="pwd-input" type="password" maxlength="6" autocomplete="current-password" placeholder="6 位连接密码" required autofocus />
    <button id="btn-login" class="btn-connect" type="submit">立即直连</button>
    <div id="auth-err" class="auth-err"></div>
    <div class="sec-note">
      <span>P2P DTLS-SRTP</span>
      <span>HEVC / AV1 / H.264</span>
    </div>
  </form>
</div>

<div id="hud">
  <img class="hud-logo" src="/logo.png" alt="YunDesk" />
  <span class="hud-stat" id="hud-info">P2P · —</span>
  <div id="display-tabs" style="display:flex;gap:4px;"></div>
  <button class="hud-btn" id="btn-desk" type="button">桌面</button>
  <button class="hud-btn" id="btn-ime" type="button">输入法</button>
  <button class="hud-btn" id="btn-text" type="button">文字注入</button>
  <button class="hud-btn active" id="btn-mode" type="button">Maxxing</button>
  <button class="hud-btn" id="btn-copy-ai" type="button">Copy for AI</button>
  <button class="hud-btn" id="btn-fs" type="button">全屏</button>
  <button class="hud-btn danger" id="btn-disc" type="button">断开</button>
</div>

<form id="text-drawer">
  <input id="remote-text-box" type="text" placeholder="输入中文/整段文字回车发送" />
  <button class="hud-btn active" type="submit">发送</button>
</form>

<div id="touch-bar">
  <button class="hud-btn mod-btn" data-vk="91" type="button">⌘/Win</button>
  <button class="hud-btn mod-btn" data-vk="17" type="button">Ctrl</button>
  <button class="hud-btn mod-btn" data-vk="18" type="button">Alt</button>
  <button class="hud-btn mod-btn" data-vk="16" type="button">Shift</button>
  <button class="hud-btn key-tap" data-vk="27" type="button">Esc</button>
  <button class="hud-btn key-tap" data-vk="9" type="button">Tab</button>
</div>

<div id="stage">
  <video id="remote-video" tabindex="0" autoplay playsinline></video>
  <audio id="remote-audio" autoplay></audio>
</div>
<div id="toast"></div>

<script>
)HTML";

inline constexpr std::string_view kWebViewerHtmlChunk2 = R"HTML((() => {
  const isZh = (navigator.language || '').toLowerCase().startsWith('zh');
  if (!isZh) {
    document.getElementById('lbl-sub').textContent = 'Zero-install LAN / Tailscale WebRTC Direct Viewer';
    document.getElementById('pwd').placeholder = '6-char password';
    document.getElementById('btn-login').textContent = 'Connect';
    document.getElementById('btn-desk').textContent = 'Desktop';
    document.getElementById('btn-ime').textContent = 'IME';
    document.getElementById('btn-text').textContent = 'Type Text';
    document.getElementById('btn-fs').textContent = 'Fullscreen';
    document.getElementById('btn-disc').textContent = 'Disconnect';
    document.getElementById('remote-text-box').placeholder = 'Send Unicode text...';
  }

  let pc = null, ctrlDc = null, motionDc = null, qosDc = null;
  let sessionId = '', authToken = '', pollTimer = null, statsTimer = null;
  let inputEpoch = 1, inputSeq = 1, currentDisplay = 0, dataSaver = false;
  let lastStatsReport = { codec: 'unknown', rttMs: -1, fps: 0, rxBytes: 0, packetsLost: 0 };
  const heldMods = new Set();
  const pressedVks = new Set();

  const video = document.getElementById('remote-video');
  const audio = document.getElementById('remote-audio');
  const hud = document.getElementById('hud');
  const touchBar = document.getElementById('touch-bar');

  function showToast(msg) {
    const el = document.getElementById('toast');
    el.textContent = msg;
    el.style.display = 'block';
    clearTimeout(el._t);
    el._t = setTimeout(() => { el.style.display = 'none'; }, 2000);
  }

  function sendReliable(obj, bumpEpoch) {
    if (!ctrlDc || ctrlDc.readyState !== 'open') return false;
    if (bumpEpoch) {
      inputEpoch += 1;
      inputSeq += 1;
      obj._input_epoch = inputEpoch;
      obj._input_seq = inputSeq;
    }
    ctrlDc.send(JSON.stringify(obj));
    return true;
  }

  function sendMotion(normX, normY) {
    inputSeq += 1;
    const msg = JSON.stringify({
      type: 0,
      _input_epoch: inputEpoch,
      _input_seq: inputSeq,
      mouse: { x: normX, y: normY, s: currentDisplay, flag: 0, seq: inputSeq }
    });
    if (motionDc && motionDc.readyState === 'open') {
      motionDc.send(msg);
    } else if (ctrlDc && ctrlDc.readyState === 'open') {
      ctrlDc.send(msg);
    }
  }

  function videoNormalizedCoords(clientX, clientY) {
    const rect = video.getBoundingClientRect();
    if (!rect.width || !rect.height) return null;
    let vw = video.videoWidth || rect.width;
    let vh = video.videoHeight || rect.height;
    const scale = Math.min(rect.width / vw, rect.height / vh);
    const drawW = vw * scale, drawH = vh * scale;
    const offX = rect.left + (rect.width - drawW) * 0.5;
    const offY = rect.top + (rect.height - drawH) * 0.5;
    const x = Math.min(1, Math.max(0, (clientX - offX) / drawW));
    const y = Math.min(1, Math.max(0, (clientY - offY) / drawH));
    return { x, y };
  }

  function handleControlMessage(raw) {
    let msg;
    try { msg = JSON.parse(raw); } catch { return; }
    if (msg.type === 3 && msg.host_info && Array.isArray(msg.host_info.displays)) {
      const tabs = document.getElementById('display-tabs');
      tabs.innerHTML = '';
      if (msg.host_info.displays.length > 1) {
        msg.host_info.displays.forEach((_, idx) => {
          const b = document.createElement('button');
          b.type = 'button';
          b.className = 'hud-btn' + (idx === currentDisplay ? ' active' : '');
          b.textContent = 'D' + (idx + 1);
          b.onclick = () => {
            currentDisplay = idx;
            Array.from(tabs.children).forEach((c, i) => c.classList.toggle('active', i === idx));
            sendReliable({ type: 4, display_id: idx }, true);
          };
          tabs.appendChild(b);
        });
      }
    } else if (msg.type === 'yundesk_ime_status' && (msg.name || msg.ime)) {
      showToast((isZh ? '远端输入法：' : 'Remote IME: ') + (msg.name || msg.ime));
    }
  }

  function bindDataChannel(dc) {
    const label = dc.label;
    if (label === 'ping-pong' || label === 'control_data' || label === 'data-stream') {
      ctrlDc = dc;
      dc.onopen = () => {
        dc.send(JSON.stringify({ type: 'web_qos_hello', version: 1 }));
        sendReliable({ type: 2, audio_capture: true }, false);
      };
      dc.onmessage = (ev) => {
        if (typeof ev.data === 'string') handleControlMessage(ev.data);
      };
    } else if (label === 'crossdesk-input-v1') {
      motionDc = dc;
    } else if (label === 'crossdesk-qos-v1') {
      qosDc = dc;
    }
  }

  async function postSignal(payload) {
    const res = await fetch('/api/web/signal', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'Authorization': 'Bearer ' + authToken
      },
      body: JSON.stringify(Object.assign({ session_id: sessionId }, payload))
    });
    if (!res.ok) return;
    const data = await res.json();
    if (pc && Array.isArray(data.candidates)) {
      for (const c of data.candidates) {
        if (c && c.candidate) {
          try { await pc.addIceCandidate({ candidate: c.candidate, sdpMid: c.mid || '0' }); } catch {}
        }
      }
    }
  }

  async function connectSession(password) {
)HTML";

inline constexpr std::string_view kWebViewerHtmlChunk3 = R"HTML(    const res = await fetch('/api/web/offer', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ password })
    });
    const data = await res.json().catch(() => ({}));
    if (!res.ok || !data.sdp) {
      throw new Error(data.error || ('HTTP ' + res.status));
    }
    sessionId = data.session_id;
    authToken = data.token;

    pc = new RTCPeerConnection({ iceServers: [] });
    pc.ondatachannel = (ev) => bindDataChannel(ev.channel);
    pc.ontrack = (ev) => {
      if (ev.track.kind === 'video') {
        const ms = new MediaStream([ev.track]);
        video.srcObject = ms;
        video.play().catch(() => {});
      } else if (ev.track.kind === 'audio') {
        const ms = new MediaStream([ev.track]);
        audio.srcObject = ms;
        audio.play().catch(() => {});
      }
    };
    pc.onicecandidate = (ev) => {
      if (ev.candidate) {
        postSignal({
          type: 'new_candidate_mid',
          candidate: ev.candidate.candidate,
          mid: ev.candidate.sdpMid || '0'
        }).catch(() => {});
      } else {
        postSignal({ type: 'candidate', end_of_candidates: true }).catch(() => {});
      }
    };
    pc.onconnectionstatechange = () => {
      if (pc && (pc.connectionState === 'failed' || pc.connectionState === 'closed')) {
        teardown(isZh ? '连接已断开' : 'Disconnected');
      }
    };

    await pc.setRemoteDescription({ type: 'offer', sdp: data.sdp });
    if (Array.isArray(data.candidates)) {
      for (const c of data.candidates) {
        if (c && c.candidate) {
          try { await pc.addIceCandidate({ candidate: c.candidate, sdpMid: c.mid || '0' }); } catch {}
        }
      }
    }
    const answer = await pc.createAnswer();
    await pc.setLocalDescription(answer);
    await postSignal({ type: 'answer', sdp: answer.sdp });

    let polls = 0;
    pollTimer = setInterval(() => {
      polls += 1;
      if (!pc || polls > 12 || pc.connectionState === 'connected') {
        clearInterval(pollTimer);
        pollTimer = null;
        return;
      }
      postSignal({ type: 'poll' }).catch(() => {});
    }, 250);

    statsTimer = setInterval(updateTelemetry, 1000);
    document.getElementById('auth-overlay').style.display = 'none';
    hud.style.display = 'flex';
    touchBar.classList.add('connected');
    video.focus();
  }

  async function updateTelemetry() {
    if (!pc) return;
    try {
      const stats = await pc.getStats();
      let rtt = -1, fps = 0, codecMime = '', rxBytes = 0, lost = 0;
      const codecs = new Map();
      stats.forEach((r) => {
        if (r.type === 'codec' && r.mimeType) codecs.set(r.id, r.mimeType);
        if (r.type === 'candidate-pair' && r.state === 'succeeded' && typeof r.currentRoundTripTime === 'number') {
          rtt = Math.round(r.currentRoundTripTime * 1000);
        }
        if (r.type === 'inbound-rtp' && r.kind === 'video') {
          fps = Math.round(r.framesPerSecond || 0);
          rxBytes = r.bytesReceived || 0;
          lost = r.packetsLost || 0;
          if (r.codecId && codecs.has(r.codecId)) codecMime = codecs.get(r.codecId).replace('video/', '');
        }
      });
      lastStatsReport = { codec: codecMime || 'WebRTC', rttMs: rtt, fps, rxBytes, packetsLost: lost };
      const res = video.videoWidth ? (video.videoWidth + 'x' + video.videoHeight) : '…';
      document.getElementById('hud-info').textContent =
        `${lastStatsReport.codec} · ${res} · ${fps}fps · ${rtt >= 0 ? rtt + 'ms' : 'P2P'}`;
      if (qosDc && qosDc.readyState === 'open') {
        qosDc.send(JSON.stringify({
          type: 'web_qos',
          version: 1,
          rtt_ms: rtt > 0 ? rtt : 5,
          max_kbps: dataSaver ? 2500 : 25000,
          target_fps: dataSaver ? 30 : 60
        }));
      }
    } catch {}
  }

  function releaseAllKeys() {
    pressedVks.forEach((vk) => {
      sendReliable({ type: 1, keyboard: { key_value: vk, flag: 1 } }, true);
    });
    pressedVks.clear();
    heldMods.forEach((vk) => {
      sendReliable({ type: 1, keyboard: { key_value: vk, flag: 1 } }, true);
    });
    heldMods.clear();
    document.querySelectorAll('.mod-btn.active').forEach((b) => b.classList.remove('active'));
  }

  function teardown(reason) {
    releaseAllKeys();
    if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
    if (statsTimer) { clearInterval(statsTimer); statsTimer = null; }
    if (sessionId && authToken) {
      fetch('/api/web/close', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', 'Authorization': 'Bearer ' + authToken },
        body: JSON.stringify({ session_id: sessionId })
      }).catch(() => {});
    }
    sessionId = ''; authToken = '';
    if (pc) { try { pc.close(); } catch {} pc = null; }
    ctrlDc = motionDc = qosDc = null;
    video.srcObject = null; audio.srcObject = null;
    hud.style.display = 'none';
    touchBar.classList.remove('connected');
    document.getElementById('auth-overlay').style.display = 'flex';
    if (reason) document.getElementById('auth-err').textContent = reason;
  }

  // Pointer & Mouse events
)HTML";

inline constexpr std::string_view kWebViewerHtmlChunk4 = R"HTML(  video.addEventListener('contextmenu', (e) => e.preventDefault());
  video.addEventListener('pointermove', (e) => {
    const pt = videoNormalizedCoords(e.clientX, e.clientY);
    if (pt) sendMotion(pt.x, pt.y);
  });
  video.addEventListener('pointerdown', (e) => {
    video.focus();
    video.setPointerCapture(e.pointerId);
    const pt = videoNormalizedCoords(e.clientX, e.clientY);
    if (!pt) return;
    const flag = e.button === 2 ? 3 : (e.button === 1 ? 5 : 1);
    sendReliable({ type: 0, mouse: { x: pt.x, y: pt.y, s: currentDisplay, flag, seq: inputSeq + 1 } }, true);
  });
  video.addEventListener('pointerup', (e) => {
    const pt = videoNormalizedCoords(e.clientX, e.clientY);
    if (!pt) return;
    const flag = e.button === 2 ? 4 : (e.button === 1 ? 6 : 2);
    sendReliable({ type: 0, mouse: { x: pt.x, y: pt.y, s: currentDisplay, flag, seq: inputSeq + 1 } }, true);
  });
  video.addEventListener('wheel', (e) => {
    e.preventDefault();
    const pt = videoNormalizedCoords(e.clientX, e.clientY) || { x: 0.5, y: 0.5 };
    if (e.deltaY !== 0) {
      const delta = Math.max(-1200, Math.min(1200, Math.round(-e.deltaY)));
      sendReliable({ type: 0, mouse: { x: pt.x, y: pt.y, s: currentDisplay, flag: 7, wheel_delta: delta } }, true);
    }
    if (e.deltaX !== 0) {
      const deltaX = Math.max(-1200, Math.min(1200, Math.round(e.deltaX)));
      sendReliable({ type: 0, mouse: { x: pt.x, y: pt.y, s: currentDisplay, flag: 8, wheel_delta: deltaX } }, true);
    }
  }, { passive: false });

  // Keyboard mapping (Browser KeyboardEvent -> Windows Virtual-Key)
  const CODE_TO_VK = {
    Backspace:8, Tab:9, Enter:13, ShiftLeft:16, ShiftRight:16, ControlLeft:17, ControlRight:17,
    AltLeft:18, AltRight:18, Pause:19, CapsLock:20, Escape:27, Space:32, PageUp:33, PageDown:34,
    End:35, Home:36, ArrowLeft:37, ArrowUp:38, ArrowRight:39, ArrowDown:40, Insert:45, Delete:46,
    MetaLeft:91, MetaRight:92, Semicolon:186, Equal:187, Comma:188, Minus:189, Period:190,
    Slash:191, Backquote:192, BracketLeft:219, Backslash:220, BracketRight:221, Quote:222
  };
  function eventToVk(e) {
    if (CODE_TO_VK[e.code]) return CODE_TO_VK[e.code];
    if (e.code && e.code.startsWith('Key') && e.code.length === 4) return e.code.charCodeAt(3);
    if (e.code && e.code.startsWith('Digit') && e.code.length === 6) return e.code.charCodeAt(5);
    if (e.code && e.code.startsWith('F')) {
      const fn = parseInt(e.code.slice(1), 10);
      if (fn >= 1 && fn <= 12) return 111 + fn;
    }
    return e.keyCode || 0;
  }
  window.addEventListener('keydown', (e) => {
    if (!ctrlDc || ctrlDc.readyState !== 'open') return;
    if (document.activeElement === document.getElementById('remote-text-box') ||
        document.activeElement === document.getElementById('pwd')) return;
    const vk = eventToVk(e);
    if (!vk) return;
    e.preventDefault();
    pressedVks.add(vk);
    sendReliable({ type: 1, keyboard: { key_value: vk, flag: 0 } }, true);
  });
  window.addEventListener('keyup', (e) => {
    if (!ctrlDc || ctrlDc.readyState !== 'open') return;
    if (document.activeElement === document.getElementById('remote-text-box') ||
        document.activeElement === document.getElementById('pwd')) return;
    const vk = eventToVk(e);
    if (!vk) return;
    e.preventDefault();
    pressedVks.delete(vk);
    sendReliable({ type: 1, keyboard: { key_value: vk, flag: 1 } }, true);
  });
  window.addEventListener('blur', releaseAllKeys);
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) releaseAllKeys();
  });
  window.addEventListener('paste', (e) => {
    if (!ctrlDc || ctrlDc.readyState !== 'open') return;
    if (document.activeElement === document.getElementById('remote-text-box') ||
        document.activeElement === document.getElementById('pwd')) return;
    const txt = (e.clipboardData && e.clipboardData.getData('text/plain')) || '';
    if (txt) {
      e.preventDefault();
      sendReliable({ type: 13, text: txt }, true);
      showToast(isZh ? '已粘贴文本至远端' : 'Pasted text to remote');
    }
  });

  // Toolbar controls
  document.getElementById('auth-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const btn = document.getElementById('btn-login');
    const err = document.getElementById('auth-err');
    err.textContent = '';
    btn.disabled = true;
    try {
      await connectSession(document.getElementById('pwd').value.trim());
    } catch (ex) {
      const code = (ex && ex.message) || '';
      if (code === 'invalid_password') {
        err.textContent = isZh ? '密码错误：请输入被控端主页显示的 6 位本机密码' : 'Invalid password: enter the 6-char host password';
      } else if (code === 'too_many_attempts' || code === 'rate_limited') {
        err.textContent = isZh ? '尝试过于频繁，请稍后重试' : 'Too many attempts, please wait';
      } else {
        err.textContent = code || 'Connect failed';
      }
    } finally {
      btn.disabled = false;
    }
  });
  document.getElementById('btn-desk').onclick = () => {
    sendReliable({ type: 'yundesk_show_desktop' }, false);
  };
  document.getElementById('btn-ime').onclick = () => {
    sendReliable({ type: 'yundesk_switch_ime' }, false);
  };
  document.getElementById('btn-text').onclick = () => {
    const d = document.getElementById('text-drawer');
    const open = d.style.display !== 'flex';
    d.style.display = open ? 'flex' : 'none';
    if (open) document.getElementById('remote-text-box').focus();
  };
  document.getElementById('text-drawer').onsubmit = (e) => {
    e.preventDefault();
    const box = document.getElementById('remote-text-box');
    if (box.value) {
      sendReliable({ type: 13, text: box.value }, true);
      box.value = '';
    }
  };
  document.getElementById('btn-mode').onclick = (e) => {
    dataSaver = !dataSaver;
    e.currentTarget.textContent = dataSaver ? 'Data Saver' : 'Maxxing';
    e.currentTarget.classList.toggle('active', !dataSaver);
    updateTelemetry();
  };
  document.getElementById('btn-copy-ai').onclick = async () => {
    const res = video.videoWidth ? `${video.videoWidth}x${video.videoHeight}` : 'unknown';
    const report = [
      'YunDesk Diagnostics: v1 (browser-webrtc zero-pii)',
      `Transport: p2p-browser-webrtc (srtp=on, mode=${dataSaver ? 'data-saver' : 'maxxing'})`,
      `Video: ${res} | fps=${lastStatsReport.fps} | codec=${lastStatsReport.codec}`,
      `Latency: rtt=${lastStatsReport.rttMs >= 0 ? lastStatsReport.rttMs + 'ms' : 'n/a'}`,
      `RxStats: bytes=${lastStatsReport.rxBytes}, lost_pkts=${lastStatsReport.packetsLost}`
    ].join('\n');
    try {
      await navigator.clipboard.writeText(report);
      showToast(isZh ? '已复制脱敏 AI 诊断' : 'Copied redacted AI diagnostics');
    } catch {}
  };
  document.getElementById('btn-fs').onclick = () => {
    if (!document.fullscreenElement) document.documentElement.requestFullscreen().catch(() => {});
    else document.exitFullscreen().catch(() => {});
  };
  document.getElementById('btn-disc').onclick = () => teardown('');

  document.querySelectorAll('.mod-btn').forEach((b) => {
    b.onclick = () => {
      const vk = parseInt(b.dataset.vk, 10);
      const on = !heldMods.has(vk);
      if (on) heldMods.add(vk); else heldMods.delete(vk);
      b.classList.toggle('active', on);
      sendReliable({ type: 1, keyboard: { key_value: vk, flag: on ? 0 : 1 } }, true);
    };
  });
  document.querySelectorAll('.key-tap').forEach((b) => {
    b.onclick = () => {
      const vk = parseInt(b.dataset.vk, 10);
      sendReliable({ type: 1, keyboard: { key_value: vk, flag: 0 } }, true);
      setTimeout(() => sendReliable({ type: 1, keyboard: { key_value: vk, flag: 1 } }, true), 30);
    };
  });
})();
</script>
</body>
</html>
)HTML";

inline constexpr std::size_t kWebViewerHtmlSize =
    kWebViewerHtmlChunk1.size() + kWebViewerHtmlChunk2.size() +
    kWebViewerHtmlChunk3.size() + kWebViewerHtmlChunk4.size();

constexpr auto BuildWebViewerHtmlStorage() {
  std::array<char, kWebViewerHtmlSize> buf{};
  std::size_t pos = 0;
  for (std::string_view part : {kWebViewerHtmlChunk1, kWebViewerHtmlChunk2,
                                kWebViewerHtmlChunk3, kWebViewerHtmlChunk4}) {
    for (char ch : part) {
      buf[pos++] = ch;
    }
  }
  return buf;
}

inline constexpr auto kWebViewerHtmlStorage = BuildWebViewerHtmlStorage();

}  // namespace detail

inline constexpr std::string_view kYunDeskWebViewerHtml(
    detail::kWebViewerHtmlStorage.data(),
    detail::kWebViewerHtmlStorage.size());

}  // namespace crossdesk::lan

#endif
