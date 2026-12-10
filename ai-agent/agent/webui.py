"""Local WebUI: tasks, presets, multi-AI profiles, logs."""

from __future__ import annotations

import json
import threading
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, Callable
from urllib.parse import urlparse

from .session import AgentSession

_HEALTH_POOL = ThreadPoolExecutor(max_workers=2, thread_name_prefix="ai-health")
_health_lock = threading.Lock()
_health_cache: dict[str, Any] = {
    "ok": False,
    "code": "STARTING",
    "message": "probing scrcpy AI API…",
}
_health_inflight = False


def _refresh_health(health_fn: Callable[[], dict[str, Any]]) -> None:
    global _health_inflight
    try:
        value = health_fn()
    except Exception as e:
        value = {"ok": False, "code": "ERROR", "message": str(e)}
    with _health_lock:
        _health_cache.clear()
        _health_cache.update(value)
        _health_inflight = False


def _health_snapshot(health_fn: Callable[[], dict[str, Any]]) -> dict[str, Any]:
    global _health_inflight
    with _health_lock:
        snap = dict(_health_cache)
        start = not _health_inflight
        if start:
            _health_inflight = True
    if start:
        _HEALTH_POOL.submit(_refresh_health, health_fn)
    return snap


HTML = r"""<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width, initial-scale=1"/>
<title>scrcpy AI 助手</title>
<link rel="preconnect" href="https://fonts.googleapis.com"/>
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin/>
<link href="https://fonts.googleapis.com/css2?family=IBM+Plex+Sans:wght@400;500;600;700&family=IBM+Plex+Mono:wght@400;500&display=swap" rel="stylesheet"/>
<style>
:root {
  --bg: #f4f6f8;
  --bg2: #e8eef4;
  --panel: #ffffff;
  --text: #1a2332;
  --muted: #5b6b7c;
  --line: #d7e0ea;
  --acc: #1f6feb;
  --acc-soft: #e8f0fe;
  --ok: #1a7f4b;
  --warn: #b78103;
  --err: #c62828;
  --shadow: 0 10px 30px rgba(26, 35, 50, 0.06);
  --radius: 16px;
}
* { box-sizing: border-box; }
body {
  margin: 0;
  min-height: 100vh;
  font: 14px/1.5 "IBM Plex Sans", ui-sans-serif, system-ui, -apple-system, sans-serif;
  color: var(--text);
  background:
    radial-gradient(1200px 500px at 10% -10%, #dfeaf7 0%, transparent 55%),
    radial-gradient(900px 420px at 100% 0%, #e7f3ee 0%, transparent 45%),
    linear-gradient(180deg, var(--bg) 0%, var(--bg2) 100%);
}
button, input, textarea, select { font: inherit; }
header.appbar {
  position: sticky; top: 0; z-index: 20;
  display: flex; align-items: center; gap: 12px;
  padding: 14px 22px;
  backdrop-filter: blur(12px);
  background: rgba(244,246,248,0.86);
  border-bottom: 1px solid rgba(215,224,234,0.9);
}
.brand { display:flex; align-items:center; gap:10px; min-width:0; }
.brand-mark {
  width: 34px; height: 34px; border-radius: 10px;
  background: linear-gradient(145deg, #1f6feb, #3d9cf0);
  box-shadow: 0 8px 18px rgba(31,111,235,0.28);
  display:grid; place-items:center; color:#fff; font-weight:700; font-size:13px;
}
.brand h1 { margin:0; font-size:17px; font-weight:650; letter-spacing:-0.02em; }
.brand .sub { color:var(--muted); font-size:12px; }
.spacer { flex:1; }
.pill {
  font-size:12px; color:var(--muted);
  padding: 5px 10px; border-radius:999px;
  background: #fff; border:1px solid var(--line);
}
.icon-btn {
  width: 38px; height: 38px; border-radius: 12px;
  border: 1px solid var(--line); background: #fff; color: var(--text);
  display:grid; place-items:center; cursor:pointer;
  transition: background .15s, border-color .15s, transform .15s;
}
.icon-btn:hover { background: var(--acc-soft); border-color: #b7cdf5; }
.icon-btn svg { width:18px; height:18px; }
.wrap {
  max-width: 1280px; margin: 0 auto;
  padding: 20px 20px 40px;
  display: grid;
  grid-template-columns: 300px minmax(0, 1.1fr) minmax(0, 0.9fr);
  gap: 16px;
  align-items: start;
}
@media (max-width: 1100px) {
  .wrap { grid-template-columns: 260px 1fr; }
  .card-logs { grid-column: 1 / -1; }
}
@media (max-width: 760px) {
  .wrap { grid-template-columns: 1fr; }
  .card-logs { grid-column: auto; }
}
.phone-shell {
  margin: 0 auto;
  width: 100%;
  max-width: 260px;
  background: #111827;
  border-radius: 28px;
  padding: 12px 10px 16px;
  box-shadow: 0 18px 40px rgba(17,24,39,0.22);
}
.phone-notch {
  width: 88px; height: 8px; border-radius: 999px;
  background: #374151; margin: 0 auto 10px;
}
.phone-screen-wrap {
  position: relative;
  background: #0b1220;
  border-radius: 16px;
  overflow: hidden;
  aspect-ratio: 9 / 19.5;
  display:grid; place-items:center;
}
#screenImg {
  width: 100%; height: 100%;
  object-fit: contain;
  background: #0b1220;
  cursor: crosshair;
  user-select: none;
  -webkit-user-drag: none;
}
#screenImg.disabled { cursor: not-allowed; opacity: 0.72; }
#screenPlaceholder {
  position:absolute; inset:0; display:grid; place-items:center;
  color:#9ca3af; font-size:12px; padding:16px; text-align:center;
  pointer-events:none;
}
#screenRipple {
  position:absolute; width:18px; height:18px; margin:-9px 0 0 -9px;
  border-radius:50%; border:2px solid #60a5fa; background:rgba(96,165,250,0.35);
  pointer-events:none; opacity:0; transform:scale(0.4);
}
#screenRipple.show { animation: rip .45s ease-out; }
@keyframes rip {
  0% { opacity:1; transform:scale(0.4); }
  100% { opacity:0; transform:scale(2.2); }
}
.screen-meta {
  margin-top:10px; display:flex; flex-wrap:wrap; gap:8px; align-items:center;
  justify-content:space-between;
}
.screen-meta .coords { font-family:"IBM Plex Mono", monospace; font-size:11px; color:var(--muted); }
.card {
  background: var(--panel);
  border: 1px solid var(--line);
  border-radius: var(--radius);
  box-shadow: var(--shadow);
  padding: 16px 16px 14px;
}
.card h2 {
  margin: 0 0 10px;
  font-size: 13px; font-weight: 650;
  color: var(--muted); letter-spacing: 0.02em; text-transform: uppercase;
}
.section-head {
  display:flex; align-items:center; justify-content:space-between; gap:8px; margin-bottom:10px;
}
.section-head h2 { margin:0; }
.prompts {
  display:flex; flex-wrap:wrap; gap:8px; min-height: 36px;
}
.chip {
  border:1px solid var(--line); background:#f7fafc; color:var(--text);
  border-radius:999px; padding:7px 12px; cursor:pointer;
  display:inline-flex; align-items:center; gap:8px;
  transition: background .15s, border-color .15s, transform .12s;
}
.chip:hover { background: var(--acc-soft); border-color:#b7cdf5; transform: translateY(-1px); }
.chip .x {
  width:18px; height:18px; border-radius:50%; border:0; background:#e7edf4; color:#5b6b7c;
  display:grid; place-items:center; font-size:12px; line-height:1; cursor:pointer;
}
.chip .x:hover { background:#fde8e8; color:var(--err); }
.muted { color:var(--muted); font-size:12px; }
label.field { display:block; color:var(--muted); font-size:12px; margin: 0 0 6px; }
textarea, input, select {
  width:100%; background:#fbfcfd; color:var(--text);
  border:1px solid var(--line); border-radius:12px; padding:11px 12px;
  outline:none; transition: border-color .15s, box-shadow .15s;
}
textarea:focus, input:focus, select:focus {
  border-color:#8eb6f7; box-shadow: 0 0 0 3px rgba(31,111,235,0.12);
}
textarea { min-height: 110px; resize:vertical; }
.row { display:flex; gap:8px; flex-wrap:wrap; margin-top:10px; align-items:center; }
button.btn {
  border:1px solid var(--line); border-radius:12px; padding:9px 14px;
  background:#fff; color:var(--text); cursor:pointer;
}
button.btn:hover { background:#f3f7fb; }
button.btn.primary { background:var(--acc); border-color:var(--acc); color:#fff; }
button.btn.primary:hover { filter: brightness(1.05); }
button.btn.warn { background:#fff6e5; border-color:#f0d39a; color:#8a6200; }
button.btn.danger { background:#fff1f1; border-color:#f0bcbc; color:var(--err); }
button.btn:disabled { opacity:.45; cursor:not-allowed; }
#confirm {
  display:none; margin-top:12px; padding:12px;
  border:1px solid #f0d39a; border-radius:12px; background:#fff8eb;
}
.checkline {
  margin-top:12px; display:flex; align-items:center; gap:8px;
  color:var(--muted); font-size:13px; cursor:pointer; user-select:none;
}
#logs {
  height: min(62vh, 560px); overflow:auto;
  font-family: "IBM Plex Mono", ui-monospace, Menlo, monospace;
  font-size:12px; background:#f7fafc; border-radius:12px;
  padding:12px; border:1px solid var(--line);
}
.log-info { color:#334155; }
.log-warn { color:var(--warn); }
.log-error { color:var(--err); }
.model-tag {
  display:inline-flex; align-items:center; gap:6px;
  padding:5px 10px; border-radius:999px; background:var(--acc-soft);
  color:#1849a9; border:1px solid #c9dbfb; font-size:12px;
}
.status-group { display:inline-flex; align-items:center; gap:8px; }
.status-badge {
  display:inline-flex; align-items:center; gap:7px;
  padding:6px 11px 6px 8px; border-radius:999px;
  border:1px solid var(--line); background:#fff;
  font-size:12px; font-weight:600; cursor:default;
  user-select:none; max-width: 220px;
}
.status-badge .dot {
  width:10px; height:10px; border-radius:50%;
  box-shadow: 0 0 0 3px rgba(26,127,75,0.15);
  flex:0 0 auto;
}
.status-badge .ico {
  width:16px; height:16px; display:grid; place-items:center; flex:0 0 auto;
}
.status-badge .ico svg { width:16px; height:16px; }
.status-badge .lbl { white-space:nowrap; overflow:hidden; text-overflow:ellipsis; }
.status-badge.ok { color:#145c38; background:#eaf7f0; border-color:#b7e0c8; }
.status-badge.ok .dot { background:#1a7f4b; box-shadow:0 0 0 3px rgba(26,127,75,0.16); }
.status-badge.run { color:#1849a9; background:var(--acc-soft); border-color:#b7cdf5; }
.status-badge.run .dot {
  background:#1f6feb; box-shadow:0 0 0 3px rgba(31,111,235,0.18);
  animation: pulse 1.2s ease-in-out infinite;
}
.status-badge.pause { color:#8a6200; background:#fff6e5; border-color:#f0d39a; }
.status-badge.pause .dot { background:#b78103; box-shadow:0 0 0 3px rgba(183,129,3,0.18); }
.status-badge.warn { color:#8a6200; background:#fff6e5; border-color:#f0d39a; }
.status-badge.warn .dot { background:#b78103; box-shadow:0 0 0 3px rgba(183,129,3,0.18); }
.status-badge.err { color:#9b1c1c; background:#fff1f1; border-color:#f0bcbc; }
.status-badge.err .dot { background:#c62828; box-shadow:0 0 0 3px rgba(198,40,40,0.16); }
.status-badge.idle { color:#5b6b7c; background:#f3f6f9; border-color:var(--line); }
.status-badge.idle .dot { background:#8b9bb4; box-shadow:0 0 0 3px rgba(139,155,180,0.16); }
@keyframes pulse {
  0%, 100% { transform: scale(1); opacity: 1; }
  50% { transform: scale(1.25); opacity: 0.7; }
}
.modal-backdrop {
  position:fixed; inset:0; background:rgba(20,28,40,0.38);
  display:none; align-items:center; justify-content:center; z-index:50; padding:18px;
}
.modal-backdrop.open { display:flex; }
.modal {
  width:min(760px, 100%); max-height: min(88vh, 900px); overflow:auto;
  background:#fff; border-radius:18px; border:1px solid var(--line);
  box-shadow: 0 24px 60px rgba(20,28,40,0.22);
}
.modal header {
  display:flex; align-items:center; gap:10px;
  padding:16px 18px; border-bottom:1px solid var(--line);
  position:sticky; top:0; background:#fff; z-index:1;
}
.modal header h3 { margin:0; font-size:16px; }
.modal .body { padding:16px 18px 20px; }
.profile-list { display:flex; flex-direction:column; gap:8px; margin-bottom:14px; }
.profile-item {
  display:flex; align-items:center; gap:10px;
  padding:12px; border:1px solid var(--line); border-radius:12px; background:#fbfcfd;
}
.profile-item.active { border-color:#8eb6f7; background:var(--acc-soft); }
.profile-item .meta { flex:1; min-width:0; }
.profile-item .name { font-weight:600; }
.profile-item .desc { color:var(--muted); font-size:12px; white-space:nowrap; overflow:hidden; text-overflow:ellipsis; }
.grid2 { display:grid; grid-template-columns:1fr 1fr; gap:10px; }
@media (max-width:640px){ .grid2 { grid-template-columns:1fr; } }
.form-card {
  margin-top:8px; padding:14px; border:1px dashed #c7d4e3; border-radius:14px; background:#f9fbfd;
}
.toast {
  position:fixed; right:18px; bottom:18px; z-index:60;
  background:#1a2332; color:#fff; padding:10px 14px; border-radius:12px;
  box-shadow: var(--shadow); display:none; max-width: 70vw;
}
</style>
</head>
<body>
<header class="appbar">
  <div class="brand">
    <div class="brand-mark">AI</div>
    <div>
      <h1>scrcpy AI 助手</h1>
      <div class="sub">手机控制 · 任务编排</div>
    </div>
  </div>
  <div class="spacer"></div>
  <span class="model-tag" id="activeModelTag" title="当前选用的 AI 模型">模型未加载</span>
  <div class="status-group" id="statusGroup">
    <div class="status-badge idle" id="deviceBadge" title="正在检测设备连接…">
      <span class="dot" aria-hidden="true"></span>
      <span class="ico" aria-hidden="true">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8"><rect x="7" y="2" width="10" height="20" rx="2"/><path d="M11 18h2"/></svg>
      </span>
      <span class="lbl">检测中</span>
    </div>
    <div class="status-badge idle" id="agentBadge" title="Agent 空闲">
      <span class="dot" aria-hidden="true"></span>
      <span class="ico" aria-hidden="true">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8"><path d="M12 3l2.2 4.5L19 9l-3.5 3.4.8 4.8L12 15.2 7.7 17.2l.8-4.8L5 9l4.8-1.5L12 3z"/></svg>
      </span>
      <span class="lbl">空闲</span>
    </div>
  </div>
  <button class="icon-btn" id="btnSettings" title="设置" aria-label="设置">
    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
      <path d="M12 15.5a3.5 3.5 0 1 0 0-7 3.5 3.5 0 0 0 0 7Z"/>
      <path d="M19.4 13a7.8 7.8 0 0 0 .1-2l2-1.5-2-3.5-2.4 1a7.6 7.6 0 0 0-1.7-1L15 3h-6l-.4 2.9a7.6 7.6 0 0 0-1.7 1L4.5 6 2.5 9.5 4.5 11a7.8 7.8 0 0 0 0 2l-2 1.5 2 3.5 2.4-1a7.6 7.6 0 0 0 1.7 1L9 21h6l.4-2.9a7.6 7.6 0 0 0 1.7-1l2.4 1 2-3.5-2-1.5Z"/>
    </svg>
  </button>
</header>

<main class="wrap">
  <section class="card card-screen">
    <div class="section-head">
      <h2>屏幕预览</h2>
      <label class="checkline" style="margin:0" title="开启后可在预览图上点击/拖动操作手机">
        <input type="checkbox" id="chkScreenControl" checked/> 可点击
      </label>
    </div>
    <div class="phone-shell">
      <div class="phone-notch"></div>
      <div class="phone-screen-wrap" id="screenWrap">
        <img id="screenImg" alt="device screen" class="disabled"/>
        <div id="screenPlaceholder">等待设备画面…</div>
        <div id="screenRipple"></div>
      </div>
    </div>
    <div class="screen-meta">
      <span class="coords" id="screenCoords">—</span>
      <div class="row" style="margin:0">
        <button class="btn" id="btnScreenBack" title="返回">←</button>
        <button class="btn" id="btnScreenHome" title="桌面">⌂</button>
        <button class="btn" id="btnScreenRefresh" title="刷新画面">↻</button>
      </div>
    </div>
    <p class="muted" style="margin:10px 0 0">点击预览图 = 点击手机；按住拖动 = 滑动。坐标为画面像素。</p>
  </section>

  <section class="card">
    <div class="section-head">
      <h2>预定义提示词</h2>
      <button class="btn" id="btnAddPrompt">＋ 添加</button>
    </div>
    <div class="prompts" id="promptList"><span class="muted">加载中…</span></div>

    <div style="height:14px"></div>
    <h2>任务</h2>
    <textarea id="task" placeholder="例如：打开设置并进入关于手机"></textarea>
    <div class="row">
      <button class="btn primary" id="btnRun">开始</button>
      <button class="btn" id="btnPause">暂停</button>
      <button class="btn" id="btnResume">继续</button>
      <button class="btn danger" id="btnStop">停止</button>
    </div>
    <div id="confirm">
      <div style="margin-bottom:8px"><b>需要确认</b>：<span id="confirmReason"></span></div>
      <div class="row">
        <button class="btn primary" id="btnApprove">允许</button>
        <button class="btn warn" id="btnApproveAlways">允许全部（不再提示）</button>
        <button class="btn danger" id="btnDeny">拒绝</button>
      </div>
    </div>
    <label class="checkline"><input type="checkbox" id="chkSkipSensitive"/> 允许全部敏感提示（下次不再确认）</label>
  </section>

  <section class="card card-logs">
    <div class="section-head">
      <h2>运行日志</h2>
      <button class="btn" id="btnClearLogs">清空</button>
    </div>
    <div id="logs"></div>
  </section>
</main>

<div class="modal-backdrop" id="settingsModal">
  <div class="modal" role="dialog" aria-modal="true">
    <header>
      <h3>设置</h3>
      <div class="spacer"></div>
      <button class="icon-btn" id="btnCloseSettings" title="关闭">✕</button>
    </header>
    <div class="body">
      <h2 style="margin-top:0">AI 配置</h2>
      <p class="muted" style="margin:0 0 10px">可保存多个模型；选中后立即切换并用于后续任务。</p>
      <div class="profile-list" id="profileList"></div>
      <div class="row">
        <button class="btn" id="btnNewProfile">＋ 新建配置</button>
      </div>

      <div class="form-card" id="profileForm">
        <input type="hidden" id="pfId"/>
        <div class="grid2">
          <div>
            <label class="field" for="pfName">名称</label>
            <input id="pfName" placeholder="例如 DeepSeek / GPT"/>
          </div>
          <div>
            <label class="field" for="pfModel">Model</label>
            <input id="pfModel" placeholder="deepseek-flash"/>
          </div>
        </div>
        <div style="margin-top:10px">
          <label class="field" for="pfBase">API Base</label>
          <input id="pfBase" placeholder="https://api.deepseek.com"/>
        </div>
        <div class="grid2" style="margin-top:10px">
          <div>
            <label class="field" for="pfKey">API Key（留空保持原值）</label>
            <input id="pfKey" type="password" autocomplete="off" placeholder="sk-…"/>
          </div>
          <div>
            <label class="field" for="pfTimeout">超时（秒）</label>
            <input id="pfTimeout" type="number" min="10" max="300" value="60"/>
          </div>
        </div>
        <div id="pfKeyHint" class="muted" style="margin-top:6px"></div>
        <div class="row">
          <button class="btn primary" id="btnSaveProfile">保存配置</button>
          <button class="btn" id="btnTestProfile">测试连通 / 多模态</button>
          <button class="btn danger" id="btnDeleteProfile">删除</button>
        </div>
        <div id="pfTestResult" class="muted" style="margin-top:8px"></div>
      </div>
    </div>
  </div>
</div>

<div class="modal-backdrop" id="promptModal">
  <div class="modal" style="width:min(560px,100%)">
    <header>
      <h3 id="promptModalTitle">添加提示词</h3>
      <div class="spacer"></div>
      <button class="icon-btn" id="btnClosePrompt">✕</button>
    </header>
    <div class="body">
      <input type="hidden" id="prId"/>
      <label class="field" for="prTitle">标题</label>
      <input id="prTitle" placeholder="简短名称"/>
      <div style="height:10px"></div>
      <label class="field" for="prText">提示词内容</label>
      <textarea id="prText" style="min-height:140px" placeholder="点击后将直接执行的完整任务描述"></textarea>
      <div class="row">
        <button class="btn primary" id="btnSavePrompt">保存</button>
      </div>
    </div>
  </div>
</div>

<div class="toast" id="toast"></div>

<script>
let lastLogTs = 0;
let confirmId = null;
let profiles = [];
let prompts = [];
let editingProfileId = '';

async function api(path, opts) {
  const r = await fetch(path, opts);
  const t = await r.text();
  try { return JSON.parse(t); } catch { return { ok:false, raw:t }; }
}
function toast(msg) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.style.display = 'block';
  clearTimeout(toast._t);
  toast._t = setTimeout(() => { el.style.display = 'none'; }, 2200);
}
function appendLog(e) {
  const el = document.getElementById('logs');
  const line = document.createElement('div');
  line.className = 'log-' + (e.level || 'info');
  const d = new Date((e.ts||0)*1000);
  line.textContent = d.toLocaleTimeString() + ' [' + e.level + '] ' + e.message;
  el.appendChild(line);
  el.scrollTop = el.scrollHeight;
  lastLogTs = Math.max(lastLogTs, e.ts || 0);
}
async function runTask(task) {
  task = (task || '').trim();
  if (!task) return alert('请输入任务');
  document.getElementById('task').value = task;
  document.getElementById('logs').innerHTML = '';
  lastLogTs = 0;
  const r = await api('/api/run', { method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({task}) });
  if (!r.ok) toast(r.error || '无法启动任务');
  refresh();
}
function setBadge(el, cls, label, tip) {
  el.className = 'status-badge ' + cls;
  el.querySelector('.lbl').textContent = label;
  el.title = tip;
}
function updateStatusBadges(st) {
  const device = document.getElementById('deviceBadge');
  const agent = document.getElementById('agentBadge');
  if (!st || st.ok === false && !st.session) {
    setBadge(device, 'err', '离线', '无法连接 WebUI 后端服务');
    setBadge(agent, 'idle', '未知', 'WebUI 未连接，无法获取 Agent 状态');
    return;
  }
  const s = st.session || {};
  const h = st.health || {};
  const hOk = !!h.ok;
  const code = h.code || 'UNKNOWN';
  const msg = h.message || '';
  if (hOk || code === 'ok') {
    setBadge(device, 'ok', '已连接',
      '设备 / scrcpy AI API 正常\n状态：' + code + (msg ? '\n' + msg : ''));
  } else if (code === 'STARTING' || code === 'TIMEOUT') {
    setBadge(device, 'warn', '探测中',
      '正在探测 scrcpy AI API\n状态：' + code + (msg ? '\n' + msg : '') +
      '\n请确认已用 --ai-api 启动 scrcpy');
  } else {
    setBadge(device, 'err', '未连接',
      '设备未就绪\n状态：' + code + (msg ? '\n' + msg : '') +
      '\n请确认 scrcpy 正在运行且开启了 AI API');
  }
  let tip = '';
  if (s.running) {
    tip = (s.paused ? '任务已暂停' : '任务运行中') +
      (s.task ? '\n任务：' + s.task : '') +
      (s.skip_sensitive_confirm ? '\n敏感确认：已关闭（允许全部）' : '\n敏感确认：开启');
    if (s.confirm) tip += '\n等待确认：' + (s.confirm.reason || '');
    setBadge(agent, s.paused ? 'pause' : 'run', s.paused ? '已暂停' : '运行中', tip);
  } else {
    tip = 'Agent 空闲，可开始新任务' +
      (s.skip_sensitive_confirm ? '\n敏感确认：已关闭（允许全部）' : '\n敏感确认：开启') +
      (s.result === true ? '\n上次：成功' : (s.result === false ? '\n上次：失败' : ''));
    setBadge(agent, 'idle', '空闲', tip);
  }
}
async function refresh() {
  try {
    const st = await api('/api/status');
    updateStatusBadges(st);
    if (!st || st.ok === false && !st.session) return;
    const s = st.session || {};
    document.getElementById('btnRun').disabled = !!s.running;
    document.getElementById('btnPause').disabled = !s.running || s.paused;
    document.getElementById('btnResume').disabled = !s.running || !s.paused;
    document.getElementById('btnStop').disabled = !s.running;
    const chk = document.getElementById('chkSkipSensitive');
    if (chk && document.activeElement !== chk) chk.checked = !!s.skip_sensitive_confirm;
    const box = document.getElementById('confirm');
    if (s.confirm) {
      box.style.display = 'block';
      confirmId = s.confirm.id;
      document.getElementById('confirmReason').textContent = s.confirm.reason;
    } else {
      box.style.display = 'none';
      confirmId = null;
    }
    const logs = await api('/api/logs?after=' + lastLogTs);
    (logs.events || []).forEach(appendLog);
  } catch (e) {
    updateStatusBadges(null);
  }
}

function renderPrompts() {
  const box = document.getElementById('promptList');
  if (!prompts.length) {
    box.innerHTML = '<span class="muted">还没有预定义提示词，点击右上角添加</span>';
    return;
  }
  box.innerHTML = '';
  prompts.forEach(p => {
    const chip = document.createElement('div');
    chip.className = 'chip';
    chip.title = p.text;
    const label = document.createElement('span');
    label.textContent = p.title || '未命名';
    label.onclick = () => runTask(p.text);
    const edit = document.createElement('button');
    edit.className = 'x';
    edit.title = '编辑';
    edit.textContent = '✎';
    edit.onclick = (e) => { e.stopPropagation(); openPromptEditor(p); };
    const del = document.createElement('button');
    del.className = 'x';
    del.title = '删除';
    del.textContent = '×';
    del.onclick = async (e) => {
      e.stopPropagation();
      if (!confirm('删除该提示词？')) return;
      const r = await api('/api/prompts/delete', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:p.id})});
      if (r.ok) { prompts = r.prompts || []; renderPrompts(); toast('已删除'); }
    };
    chip.appendChild(label); chip.appendChild(edit); chip.appendChild(del);
    box.appendChild(chip);
  });
}

function openPromptEditor(p) {
  document.getElementById('promptModalTitle').textContent = p ? '编辑提示词' : '添加提示词';
  document.getElementById('prId').value = p ? p.id : '';
  document.getElementById('prTitle').value = p ? (p.title || '') : '';
  document.getElementById('prText').value = p ? (p.text || '') : '';
  document.getElementById('promptModal').classList.add('open');
}

async function loadPrompts() {
  const r = await api('/api/prompts');
  if (r && r.ok) { prompts = r.prompts || []; renderPrompts(); }
}

function fillProfileForm(p) {
  editingProfileId = p ? (p.id || '') : '';
  document.getElementById('pfId').value = editingProfileId;
  document.getElementById('pfName').value = p ? (p.name || '') : '';
  document.getElementById('pfBase').value = p ? (p.api_base || '') : '';
  document.getElementById('pfModel').value = p ? (p.model || '') : '';
  document.getElementById('pfTimeout').value = p ? (p.timeout_sec || 60) : 60;
  document.getElementById('pfKey').value = '';
  document.getElementById('pfKeyHint').textContent = p && p.api_key_set
    ? ('当前密钥：' + (p.api_key_masked || '****'))
    : '尚未配置 API Key';
  document.getElementById('pfTestResult').textContent = '';
  document.getElementById('btnDeleteProfile').style.display = p ? '' : 'none';
}

function renderProfiles() {
  const box = document.getElementById('profileList');
  box.innerHTML = '';
  const active = profiles.find(p => p.active) || profiles[0];
  document.getElementById('activeModelTag').textContent = active
    ? ((active.name || active.model || 'AI') + (active.model ? ' · ' + active.model : ''))
    : '未配置模型';
  if (!profiles.length) {
    box.innerHTML = '<div class="muted">暂无配置，请新建</div>';
    fillProfileForm(null);
    return;
  }
  profiles.forEach(p => {
    const row = document.createElement('div');
    row.className = 'profile-item' + (p.active ? ' active' : '');
    row.innerHTML = `<div class="meta"><div class="name">${escapeHtml(p.name || '未命名')}</div>
      <div class="desc">${escapeHtml(p.model || '')} · ${escapeHtml(p.api_base || '')}</div></div>`;
    const useBtn = document.createElement('button');
    useBtn.className = 'btn' + (p.active ? ' primary' : '');
    useBtn.textContent = p.active ? '使用中' : '选用';
    useBtn.disabled = !!p.active;
    useBtn.onclick = async () => {
      const r = await api('/api/profiles/select', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:p.id})});
      if (r.ok) { profiles = r.profiles || []; renderProfiles(); toast('已切换到 ' + (p.name || p.model)); }
      else toast(r.error || '切换失败');
    };
    const editBtn = document.createElement('button');
    editBtn.className = 'btn';
    editBtn.textContent = '编辑';
    editBtn.onclick = () => fillProfileForm(p);
    row.appendChild(useBtn); row.appendChild(editBtn);
    box.appendChild(row);
  });
  if (!editingProfileId) fillProfileForm(active);
  else {
    const cur = profiles.find(p => p.id === editingProfileId);
    if (cur) fillProfileForm(cur);
  }
}
function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}
async function loadProfiles() {
  const r = await api('/api/profiles');
  if (r && r.ok) { profiles = r.profiles || []; renderProfiles(); }
}

document.getElementById('btnSettings').onclick = async () => {
  await loadProfiles();
  document.getElementById('settingsModal').classList.add('open');
};
document.getElementById('btnCloseSettings').onclick = () => document.getElementById('settingsModal').classList.remove('open');
document.getElementById('settingsModal').onclick = (e) => { if (e.target.id === 'settingsModal') e.currentTarget.classList.remove('open'); };
document.getElementById('btnClosePrompt').onclick = () => document.getElementById('promptModal').classList.remove('open');
document.getElementById('promptModal').onclick = (e) => { if (e.target.id === 'promptModal') e.currentTarget.classList.remove('open'); };
document.getElementById('btnAddPrompt').onclick = () => openPromptEditor(null);
document.getElementById('btnSavePrompt').onclick = async () => {
  const body = {
    id: document.getElementById('prId').value,
    title: document.getElementById('prTitle').value.trim(),
    text: document.getElementById('prText').value.trim(),
  };
  const r = await api('/api/prompts', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify(body)});
  if (!r.ok) return toast(r.error || '保存失败');
  prompts = r.prompts || [];
  renderPrompts();
  document.getElementById('promptModal').classList.remove('open');
  toast('提示词已保存');
};
document.getElementById('btnNewProfile').onclick = () => fillProfileForm(null);
document.getElementById('btnSaveProfile').onclick = async () => {
  const body = {
    id: document.getElementById('pfId').value,
    name: document.getElementById('pfName').value.trim(),
    api_base: document.getElementById('pfBase').value.trim(),
    model: document.getElementById('pfModel').value.trim(),
    timeout_sec: Number(document.getElementById('pfTimeout').value || 60),
  };
  const key = document.getElementById('pfKey').value.trim();
  if (key) body.api_key = key;
  const r = await api('/api/profiles', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify(body)});
  if (!r.ok) return toast(r.error || '保存失败');
  profiles = r.profiles || [];
  editingProfileId = r.saved_id || editingProfileId;
  renderProfiles();
  toast('配置已保存');
};
document.getElementById('btnDeleteProfile').onclick = async () => {
  const id = document.getElementById('pfId').value;
  if (!id) return;
  if (!confirm('删除该 AI 配置？')) return;
  const r = await api('/api/profiles/delete', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id})});
  if (!r.ok) return toast(r.error || '删除失败');
  profiles = r.profiles || [];
  editingProfileId = '';
  renderProfiles();
  toast('已删除');
};
document.getElementById('btnTestProfile').onclick = async () => {
  document.getElementById('pfTestResult').textContent = '测试中…';
  const body = {
    api_base: document.getElementById('pfBase').value.trim(),
    model: document.getElementById('pfModel').value.trim(),
    timeout_sec: Number(document.getElementById('pfTimeout').value || 60),
  };
  const key = document.getElementById('pfKey').value.trim();
  if (key) body.api_key = key;
  if (!key && editingProfileId) body.profile_id = editingProfileId;
  const r = await api('/api/vlm/test', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify(body)});
  if (r.ok && r.vision_ok) {
    document.getElementById('pfTestResult').textContent = '可用 · 多模态通过 · ' + (r.vision_sample || '');
  } else if (r.text_ok) {
    document.getElementById('pfTestResult').textContent = '文本可用，多模态失败：' + (r.error || '');
  } else {
    document.getElementById('pfTestResult').textContent = '失败：' + (r.error || JSON.stringify(r));
  }
};

document.getElementById('btnRun').onclick = () => runTask(document.getElementById('task').value);
document.getElementById('btnPause').onclick = () => api('/api/pause', {method:'POST'});
document.getElementById('btnResume').onclick = () => api('/api/resume', {method:'POST'});
document.getElementById('btnStop').onclick = () => api('/api/stop', {method:'POST'});
document.getElementById('btnApprove').onclick = () => api('/api/confirm', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:confirmId, approved:true})});
document.getElementById('btnApproveAlways').onclick = () => api('/api/confirm', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:confirmId, approved:true, always:true})});
document.getElementById('btnDeny').onclick = () => api('/api/confirm', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:confirmId, approved:false})});
document.getElementById('chkSkipSensitive').onchange = async (e) => {
  await api('/api/prefs', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({skip_sensitive_confirm: !!e.target.checked})});
  refresh();
};
document.getElementById('btnClearLogs').onclick = () => { document.getElementById('logs').innerHTML=''; lastLogTs = 0; };

/* ---- live screen preview + click/swipe ---- */
let screenBusy = false;
let screenTimer = null;
let drag = null;
const screenImg = document.getElementById('screenImg');
const screenPlaceholder = document.getElementById('screenPlaceholder');
const screenCoords = document.getElementById('screenCoords');
const screenRipple = document.getElementById('screenRipple');
const chkScreenControl = document.getElementById('chkScreenControl');

function screenControlOn() { return !!chkScreenControl.checked; }
function mapPointerToFrame(ev) {
  const rect = screenImg.getBoundingClientRect();
  const nw = screenImg.naturalWidth || 0;
  const nh = screenImg.naturalHeight || 0;
  if (!nw || !nh || rect.width <= 0 || rect.height <= 0) return null;
  // object-fit: contain letterboxing
  const scale = Math.min(rect.width / nw, rect.height / nh);
  const dispW = nw * scale, dispH = nh * scale;
  const offX = (rect.width - dispW) / 2;
  const offY = (rect.height - dispH) / 2;
  const x = (ev.clientX - rect.left - offX) / scale;
  const y = (ev.clientY - rect.top - offY) / scale;
  if (x < 0 || y < 0 || x > nw || y > nh) return null;
  return { x: Math.round(x), y: Math.round(y), nw, nh };
}
function showRipple(ev) {
  const wrap = document.getElementById('screenWrap').getBoundingClientRect();
  screenRipple.style.left = (ev.clientX - wrap.left) + 'px';
  screenRipple.style.top = (ev.clientY - wrap.top) + 'px';
  screenRipple.classList.remove('show');
  void screenRipple.offsetWidth;
  screenRipple.classList.add('show');
}
async function refreshScreen() {
  if (screenBusy) return;
  screenBusy = true;
  try {
    const r = await fetch('/api/screen.jpg?t=' + Date.now(), { cache: 'no-store' });
    if (!r.ok) {
      screenPlaceholder.style.display = 'grid';
      screenPlaceholder.textContent = '暂无画面（请确认 scrcpy --ai-api 已启动）';
      screenImg.classList.add('disabled');
      return;
    }
    const blob = await r.blob();
    const url = URL.createObjectURL(blob);
    const old = screenImg.dataset.url;
    screenImg.onload = () => {
      if (old) URL.revokeObjectURL(old);
      screenPlaceholder.style.display = 'none';
      screenImg.classList.toggle('disabled', !screenControlOn());
    };
    screenImg.dataset.url = url;
    screenImg.src = url;
  } catch (e) {
    screenPlaceholder.style.display = 'grid';
    screenPlaceholder.textContent = '画面获取失败';
  } finally {
    screenBusy = false;
  }
}
chkScreenControl.onchange = () => {
  screenImg.classList.toggle('disabled', !screenControlOn());
};
screenImg.addEventListener('mousemove', (ev) => {
  const p = mapPointerToFrame(ev);
  screenCoords.textContent = p ? (p.x + ', ' + p.y + ' / ' + p.nw + '×' + p.nh) : '—';
});
screenImg.addEventListener('mouseleave', () => { screenCoords.textContent = '—'; });
screenImg.addEventListener('pointerdown', (ev) => {
  if (!screenControlOn()) return;
  const p = mapPointerToFrame(ev);
  if (!p) return;
  screenImg.setPointerCapture(ev.pointerId);
  drag = { x: p.x, y: p.y, cx: ev.clientX, cy: ev.clientY };
});
screenImg.addEventListener('pointerup', async (ev) => {
  if (!screenControlOn() || !drag) return;
  const p = mapPointerToFrame(ev);
  const start = drag;
  drag = null;
  if (!p) return;
  const dist = Math.hypot(p.x - start.x, p.y - start.y);
  showRipple(ev);
  if (dist < 12) {
    const r = await api('/api/screen/tap', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({x:p.x, y:p.y})});
    toast(r.ok ? ('点击 ' + p.x + ',' + p.y) : ('点击失败：' + (r.error || '')));
  } else {
    const r = await api('/api/screen/swipe', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({x1:start.x, y1:start.y, x2:p.x, y2:p.y, duration_ms:280})});
    toast(r.ok ? '已滑动' : ('滑动失败：' + (r.error || '')));
  }
  setTimeout(refreshScreen, 120);
});
document.getElementById('btnScreenBack').onclick = async () => {
  const r = await api('/api/screen/back', {method:'POST', headers:{'Content-Type':'application/json'}, body:'{}'});
  toast(r.ok ? '已返回' : (r.error || '失败'));
  setTimeout(refreshScreen, 120);
};
document.getElementById('btnScreenHome').onclick = async () => {
  const r = await api('/api/screen/home', {method:'POST', headers:{'Content-Type':'application/json'}, body:'{}'});
  toast(r.ok ? '已回桌面' : (r.error || '失败'));
  setTimeout(refreshScreen, 120);
};
document.getElementById('btnScreenRefresh').onclick = () => refreshScreen();

loadPrompts();
loadProfiles();
setInterval(refresh, 800);
refresh();
refreshScreen();
screenTimer = setInterval(refreshScreen, 700);
</script>
</body>
</html>
"""


def make_handler(
    session: AgentSession,
    start_task: Callable[[str], dict[str, Any]],
    health_fn: Callable[[], dict[str, Any]],
    get_vlm: Callable[[], dict[str, Any]] | None = None,
    set_vlm: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    test_vlm: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    list_profiles: Callable[[], dict[str, Any]] | None = None,
    save_profile: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    delete_profile: Callable[[str], dict[str, Any]] | None = None,
    select_profile: Callable[[str], dict[str, Any]] | None = None,
    list_prompts: Callable[[], dict[str, Any]] | None = None,
    save_prompt: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    delete_prompt: Callable[[str], dict[str, Any]] | None = None,
    get_screen_jpeg: Callable[[], bytes | None] | None = None,
    screen_action: Callable[[str, dict[str, Any]], dict[str, Any]] | None = None,
):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: Any) -> None:
            return

        def _json(self, code: int, obj: dict[str, Any]) -> None:
            data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def _bytes(self, code: int, data: bytes, content_type: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def _read_json(self) -> dict[str, Any]:
            length = int(self.headers.get("Content-Length") or 0)
            raw = self.rfile.read(length) if length else b"{}"
            try:
                return json.loads(raw.decode("utf-8") or "{}")
            except json.JSONDecodeError:
                return {}

        def do_GET(self) -> None:  # noqa: N802
            path = urlparse(self.path).path
            if path in ("/", "/index.html"):
                data = HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
                return
            if path == "/api/ping":
                self._json(200, {"ok": True})
                return
            if path == "/api/screen.jpg":
                if get_screen_jpeg is None:
                    self._json(501, {"ok": False, "error": "screen unavailable"})
                    return
                try:
                    jpeg = get_screen_jpeg()
                except Exception as e:
                    self._json(502, {"ok": False, "error": str(e)})
                    return
                if not jpeg:
                    self._json(503, {"ok": False, "error": "no frame"})
                    return
                self._bytes(200, jpeg, "image/jpeg")
                return
            if path == "/api/status":
                self._json(
                    200,
                    {
                        "ok": True,
                        "session": session.snapshot(),
                        "health": _health_snapshot(health_fn),
                    },
                )
                return
            if path == "/api/logs":
                qs = urlparse(self.path).query
                after = 0.0
                for part in qs.split("&"):
                    if part.startswith("after="):
                        try:
                            after = float(part.split("=", 1)[1])
                        except ValueError:
                            after = 0.0
                self._json(200, {"ok": True, "events": session.logs_since(after)})
                return
            if path == "/api/vlm":
                if get_vlm is None:
                    self._json(501, {"ok": False, "error": "vlm config unavailable"})
                    return
                self._json(200, {"ok": True, **get_vlm()})
                return
            if path == "/api/profiles":
                if list_profiles is None:
                    self._json(501, {"ok": False, "error": "profiles unavailable"})
                    return
                self._json(200, list_profiles())
                return
            if path == "/api/prompts":
                if list_prompts is None:
                    self._json(501, {"ok": False, "error": "prompts unavailable"})
                    return
                self._json(200, list_prompts())
                return
            self._json(404, {"ok": False, "error": "not found"})

        def do_POST(self) -> None:  # noqa: N802
            path = urlparse(self.path).path
            body = self._read_json()
            if path == "/api/run":
                task = str(body.get("task") or "").strip()
                self._json(200, start_task(task))
                return
            if path == "/api/pause":
                session.pause()
                self._json(200, {"ok": True})
                return
            if path == "/api/resume":
                session.resume()
                self._json(200, {"ok": True})
                return
            if path == "/api/stop":
                session.stop()
                self._json(200, {"ok": True})
                return
            if path == "/api/confirm":
                rid = int(body.get("id") or 0)
                approved = bool(body.get("approved"))
                always = bool(body.get("always"))
                ok = session.answer_confirm(rid, approved, always=always)
                self._json(200, {"ok": ok})
                return
            if path == "/api/prefs":
                if "skip_sensitive_confirm" in body:
                    session.set_skip_sensitive_confirm(
                        bool(body.get("skip_sensitive_confirm"))
                    )
                self._json(
                    200,
                    {
                        "ok": True,
                        "skip_sensitive_confirm": session.skip_sensitive_confirm,
                    },
                )
                return
            if path == "/api/vlm":
                if set_vlm is None:
                    self._json(501, {"ok": False, "error": "vlm config unavailable"})
                    return
                self._json(200, set_vlm(body))
                return
            if path == "/api/vlm/test":
                if test_vlm is None:
                    self._json(501, {"ok": False, "error": "vlm test unavailable"})
                    return
                self._json(200, test_vlm(body))
                return
            if path == "/api/profiles":
                if save_profile is None:
                    self._json(501, {"ok": False, "error": "profiles unavailable"})
                    return
                self._json(200, save_profile(body))
                return
            if path == "/api/profiles/delete":
                if delete_profile is None:
                    self._json(501, {"ok": False, "error": "profiles unavailable"})
                    return
                self._json(200, delete_profile(str(body.get("id") or "")))
                return
            if path == "/api/profiles/select":
                if select_profile is None:
                    self._json(501, {"ok": False, "error": "profiles unavailable"})
                    return
                self._json(200, select_profile(str(body.get("id") or "")))
                return
            if path == "/api/prompts":
                if save_prompt is None:
                    self._json(501, {"ok": False, "error": "prompts unavailable"})
                    return
                self._json(200, save_prompt(body))
                return
            if path == "/api/prompts/delete":
                if delete_prompt is None:
                    self._json(501, {"ok": False, "error": "prompts unavailable"})
                    return
                self._json(200, delete_prompt(str(body.get("id") or "")))
                return
            if path in (
                "/api/screen/tap",
                "/api/screen/swipe",
                "/api/screen/back",
                "/api/screen/home",
            ):
                if screen_action is None:
                    self._json(501, {"ok": False, "error": "screen control unavailable"})
                    return
                action = path.rsplit("/", 1)[-1]
                try:
                    self._json(200, screen_action(action, body))
                except Exception as e:
                    self._json(502, {"ok": False, "error": str(e)})
                return
            self._json(404, {"ok": False, "error": "not found"})

    return Handler


def serve_webui(
    *,
    host: str,
    port: int,
    session: AgentSession,
    start_task: Callable[[str], dict[str, Any]],
    health_fn: Callable[[], dict[str, Any]],
    get_vlm: Callable[[], dict[str, Any]] | None = None,
    set_vlm: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    test_vlm: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    list_profiles: Callable[[], dict[str, Any]] | None = None,
    save_profile: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    delete_profile: Callable[[str], dict[str, Any]] | None = None,
    select_profile: Callable[[str], dict[str, Any]] | None = None,
    list_prompts: Callable[[], dict[str, Any]] | None = None,
    save_prompt: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    delete_prompt: Callable[[str], dict[str, Any]] | None = None,
    get_screen_jpeg: Callable[[], bytes | None] | None = None,
    screen_action: Callable[[str, dict[str, Any]], dict[str, Any]] | None = None,
) -> ThreadingHTTPServer:
    handler = make_handler(
        session,
        start_task,
        health_fn,
        get_vlm=get_vlm,
        set_vlm=set_vlm,
        test_vlm=test_vlm,
        list_profiles=list_profiles,
        save_profile=save_profile,
        delete_profile=delete_profile,
        select_profile=select_profile,
        list_prompts=list_prompts,
        save_prompt=save_prompt,
        delete_prompt=delete_prompt,
        get_screen_jpeg=get_screen_jpeg,
        screen_action=screen_action,
    )

    class ReusableServer(ThreadingHTTPServer):
        allow_reuse_address = True

    httpd = ReusableServer((host, port), handler)
    thread = threading.Thread(target=httpd.serve_forever, name="ai-webui", daemon=True)
    thread.start()
    return httpd
