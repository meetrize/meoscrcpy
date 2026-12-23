"""Local WebUI: tasks, presets, multi-AI profiles, logs."""

from __future__ import annotations

import json
import mimetypes
import os
import threading
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Callable
from urllib.parse import urlparse

from .session import AgentSession


def _resolve_toolbar_icon_dir() -> Path:
    """Locate toolbar PNGs in repo or packaged .app layouts."""
    here = Path(__file__).resolve()
    env = (os.environ.get("SCRCPY_ICON_DIR") or "").strip()
    candidates: list[Path] = []
    if env:
        root = Path(env)
        candidates.append(root / "toolbar")
        candidates.append(root)
    # Dev checkout: <repo>/ai-agent/agent/webui.py → <repo>/app/data/toolbar
    candidates.append(here.parents[2] / "app" / "data" / "toolbar")
    # Packaged app: Contents/Resources/ai-agent/agent → Contents/Resources/toolbar
    candidates.append(here.parents[2] / "toolbar")
    # Optional self-contained copy next to the agent
    candidates.append(here.parents[1] / "static" / "toolbar")
    for c in candidates:
        if c.is_dir():
            return c
    return candidates[0]


_TOOLBAR_ICON_DIR = _resolve_toolbar_icon_dir()


def _resolve_map_html_path() -> Path:
    """Locate the virtual-GPS map page in repo or packaged .app layouts."""
    here = Path(__file__).resolve()
    candidates = [
        here.parents[1] / "map.html",  # dev checkout: <repo>/ai-agent/map.html
        here.parents[1] / "static" / "map.html",  # packaged fallback
    ]
    for c in candidates:
        if c.is_file():
            return c
    return candidates[0]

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
  --bg:#eef2f6; --panel:#fff; --text:#152033; --muted:#64748b; --line:#d8e0ea;
  --acc:#1f6feb; --acc-soft:#e8f0fe; --ok:#1a7f4b; --warn:#b78103; --err:#c62828;
  --rail:44px; --header:48px;
}
* { box-sizing:border-box; }
html, body { height:100%; margin:0; }
body {
  font:14px/1.45 "IBM Plex Sans", ui-sans-serif, system-ui, sans-serif;
  color:var(--text); background:var(--bg); overflow:hidden;
}
button, input, textarea { font:inherit; }
.app { height:100vh; display:flex; flex-direction:column; min-height:0; }
.appbar {
  height:var(--header); flex:0 0 auto;
  display:flex; align-items:center; gap:10px;
  padding:0 12px; background:rgba(255,255,255,.92);
  border-bottom:1px solid var(--line); backdrop-filter:blur(10px);
}
.brand { display:flex; align-items:center; gap:8px; min-width:0; }
.brand-mark {
  width:26px; height:26px; border-radius:8px;
  background:linear-gradient(145deg,#1f6feb,#3d9cf0);
  color:#fff; font-size:11px; font-weight:700;
  display:grid; place-items:center;
}
.brand h1 { margin:0; font-size:14px; font-weight:650; }
.spacer { flex:1; }
.model-tag {
  font-size:11px; padding:3px 8px; border-radius:999px;
  background:var(--acc-soft); color:#1849a9; border:1px solid #c9dbfb;
  max-width:220px; white-space:nowrap; overflow:hidden; text-overflow:ellipsis;
}
.icon-btn {
  width:30px; height:30px; border-radius:8px; border:1px solid var(--line);
  background:#fff; color:var(--text); display:grid; place-items:center; cursor:pointer;
}
.icon-btn:hover { background:var(--acc-soft); }
.icon-btn.active { background:var(--acc-soft); color:var(--acc); border-color:#c9dbfb; }
.icon-btn svg { width:15px; height:15px; }
.status-group { display:inline-flex; gap:6px; }
.status-badge {
  display:inline-flex; align-items:center; gap:6px;
  padding:3px 8px 3px 6px; border-radius:999px; border:1px solid var(--line);
  background:#fff; font-size:11px; font-weight:600; cursor:default; max-width:150px;
}
.status-badge .dot { width:8px; height:8px; border-radius:50%; flex:0 0 auto; }
.status-badge .ico { display:none; }
.status-badge .lbl { white-space:nowrap; overflow:hidden; text-overflow:ellipsis; }
.status-badge.ok { color:#145c38; background:#eaf7f0; border-color:#b7e0c8; }
.status-badge.ok .dot { background:#1a7f4b; box-shadow:0 0 0 3px rgba(26,127,75,.15); }
.status-badge.run { color:#1849a9; background:var(--acc-soft); border-color:#b7cdf5; }
.status-badge.run .dot { background:#1f6feb; animation:pulse 1.2s ease-in-out infinite; }
.status-badge.pause,.status-badge.warn { color:#8a6200; background:#fff6e5; border-color:#f0d39a; }
.status-badge.pause .dot,.status-badge.warn .dot { background:#b78103; }
.status-badge.err { color:#9b1c1c; background:#fff1f1; border-color:#f0bcbc; }
.status-badge.err .dot { background:#c62828; }
.status-badge.idle { color:#5b6b7c; background:#f3f6f9; }
.status-badge.idle .dot { background:#8b9bb4; }
@keyframes pulse { 0%,100%{transform:scale(1)} 50%{transform:scale(1.25);opacity:.7} }

.main {
  flex:1; min-height:0; width:100%;
  display:grid;
  grid-template-columns: var(--left-w, 320px) 6px minmax(0, 1fr) 6px var(--right-w, 300px);
}
.main.logs-hidden {
  grid-template-columns: var(--left-w, 320px) 6px minmax(0, 1fr);
}
.main.logs-hidden #rightSplitter,
.main.logs-hidden #sideCol { display:none; }
.panel {
  min-height:0; min-width:0; background:var(--panel);
  display:flex; flex-direction:column;
}
.side-col { border-left:1px solid var(--line); }

/* resizers between columns */
.splitter {
  width:6px; cursor:col-resize; background:var(--line);
  position:relative; z-index:5;
  transition: background .15s;
}
.splitter:hover, .splitter.dragging { background:#8eb6f7; }
.splitter::after {
  content:""; position:absolute; inset:0 -4px;
}

/* screen column — edge-to-edge phone frame, rail on the right */
.screen-col {
  background:#0b1220; padding:0; gap:0;
  flex-direction:row !important; align-items:stretch;
  overflow:hidden;
  user-select:none; -webkit-user-select:none;
  -webkit-user-drag:none; -webkit-touch-callout:none;
}
.phone-shell {
  flex:1; min-width:0; min-height:0;
  display:flex; flex-direction:column;
  background:#020617; padding:0;
  /* Match browser window corner; skip bottom-left (window corner). */
  border-radius:12px 12px 12px 0;
  overflow:hidden;
  user-select:none; -webkit-user-select:none;
}
.phone-screen-wrap {
  position:relative; flex:1; min-height:0; min-width:0;
  background:#020617;
  border-radius:12px 12px 12px 0;
  overflow:hidden;
  display:flex; align-items:center; justify-content:center;
  touch-action:none;
  user-select:none; -webkit-user-select:none;
  cursor:default;
}
.phone-screen-wrap.dragging { cursor:grabbing; }
#screenImg {
  /* Fill the rounded frame; left column width is auto-fit to the phone aspect. */
  width:100%; height:100%;
  object-fit:contain; object-position:center;
  display:block;
  cursor:default;
  user-select:none; -webkit-user-select:none;
  -webkit-user-drag:none; pointer-events:auto;
  -webkit-touch-callout:none;
}
.phone-screen-wrap.dragging #screenImg { cursor:grabbing; }
#screenImg.disabled { cursor:not-allowed; opacity:.75; }
#screenPlaceholder {
  position:absolute; inset:0; display:grid; place-items:center;
  color:#94a3b8; font-size:12px; padding:16px; text-align:center; pointer-events:none;
}
#screenRipple {
  position:absolute; width:18px; height:18px; margin:-9px 0 0 -9px;
  border-radius:50%; border:2px solid #60a5fa; background:rgba(96,165,250,.35);
  pointer-events:none; opacity:0;
}
#screenRipple.show { animation:rip .45s ease-out; }
@keyframes rip { 0%{opacity:1;transform:scale(.4)} 100%{opacity:0;transform:scale(2.2)} }
.screen-rail {
  width:var(--rail); flex:0 0 var(--rail);
  display:flex; flex-direction:column; gap:4px; align-items:center;
  padding:8px 0; background:#111827; border-left:1px solid #1e293b;
  overflow-y:auto; overflow-x:hidden;
}
.rail-btn {
  width:32px; height:32px; border-radius:9px; border:1px solid transparent;
  background:transparent; color:#e2e8f0; cursor:pointer; display:grid; place-items:center;
  font-size:13px; flex:0 0 auto; padding:0;
}
.rail-btn img { width:18px; height:18px; display:block; pointer-events:none; filter:brightness(0) invert(1); opacity:.92; }
.rail-btn:hover { background:#1e293b; }
.rail-btn.active { background:#1f6feb; border-color:#1f6feb; }
.rail-btn.active img { filter:none; opacity:1; }
.rail-sep { width:22px; height:1px; background:#334155; margin:4px 0; flex:0 0 auto; }
.rail-coords {
  writing-mode: vertical-rl; transform: rotate(180deg);
  color:#94a3b8; font:10px/1.2 "IBM Plex Mono", monospace;
  margin-top:auto; padding:8px 0; max-height:18%; overflow:hidden;
}

/* chat column */
.chat-col { display:flex; flex-direction:column; min-height:0; }
.chat-top {
  flex:0 0 auto; padding:8px 12px; border-bottom:1px solid var(--line);
  display:flex; align-items:center; gap:8px; background:#fbfcfe;
}
.chat-top .title { font-size:12px; font-weight:650; color:var(--muted); letter-spacing:.04em; text-transform:uppercase; }
.chat-messages {
  flex:1; min-height:0; overflow:auto; padding:16px 18px;
  display:flex; flex-direction:column; gap:12px;
  background:linear-gradient(180deg,#f7f9fc 0%, #fff 40%);
}
.msg { max-width:min(720px, 92%); display:flex; flex-direction:column; gap:4px; }
.msg.user { align-self:flex-end; }
.msg.assistant, .msg.system { align-self:flex-start; }
.msg .bubble {
  padding:10px 12px; border-radius:14px; border:1px solid var(--line);
  background:#fff; white-space:pre-wrap; word-break:break-word; font-size:13.5px;
  box-shadow:0 4px 14px rgba(21,32,51,.04);
}
.msg.user .bubble { background:var(--acc); border-color:var(--acc); color:#fff; border-bottom-right-radius:4px; }
.msg.assistant .bubble { border-bottom-left-radius:4px; }
.msg.system .bubble { background:#f8fafc; color:#475569; font-size:12px; }
.msg .meta { font-size:11px; color:var(--muted); padding:0 4px; }
.msg.user .meta { text-align:right; }
.msg.result-ok .bubble { border-color:#b7e0c8; background:#eaf7f0; }
.msg.result-fail .bubble { border-color:#f0bcbc; background:#fff1f1; }
.msg .steps {
  margin-top:6px; padding-top:6px; border-top:1px dashed #c9d5e3;
  font-family:"IBM Plex Mono", monospace; font-size:11px; color:#475569;
  max-height:160px; overflow:auto;
}
.composer {
  flex:0 0 auto; border-top:1px solid var(--line); background:#fff;
  padding:10px 12px 12px;
}
.presets { display:flex; gap:6px; flex-wrap:wrap; margin-bottom:8px; max-height:64px; overflow:auto; }
.chip {
  border:1px solid var(--line); background:#f7fafc; border-radius:999px;
  padding:4px 10px; font-size:12px; cursor:pointer; display:inline-flex; gap:6px; align-items:center;
}
.chip:hover { background:var(--acc-soft); border-color:#b7cdf5; }
.chip .x {
  width:16px; height:16px; border:0; border-radius:50%; background:#e7edf4; color:#64748b;
  cursor:pointer; display:grid; place-items:center; font-size:11px; line-height:1;
}
.composer-box {
  display:flex; gap:8px; align-items:flex-end;
  border:1px solid var(--line); border-radius:14px; padding:8px;
  background:#fbfcfd;
}
.composer-box:focus-within { border-color:#8eb6f7; box-shadow:0 0 0 3px rgba(31,111,235,.12); }
#task {
  flex:1; border:0; outline:none; background:transparent; resize:none;
  min-height:44px; max-height:120px; padding:6px 4px;
}
.composer-actions { display:flex; gap:6px; flex-wrap:wrap; }
button.btn {
  border:1px solid var(--line); border-radius:10px; padding:8px 12px;
  background:#fff; color:var(--text); cursor:pointer;
}
button.btn.primary { background:var(--acc); border-color:var(--acc); color:#fff; }
button.btn.danger { background:#fff1f1; border-color:#f0bcbc; color:var(--err); }
button.btn.warn { background:#fff6e5; border-color:#f0d39a; color:#8a6200; }
button.btn:disabled { opacity:.45; cursor:not-allowed; }
#confirm {
  display:none; margin-bottom:8px; padding:10px; border-radius:12px;
  border:1px solid #f0d39a; background:#fff8eb;
}
.checkline { display:flex; align-items:center; gap:6px; color:var(--muted); font-size:12px; cursor:pointer; margin-top:8px; user-select:none; }

/* right side */
.side-col { background:#f8fafc; padding:10px; gap:10px; }
.side-card {
  background:#fff; border:1px solid var(--line); border-radius:12px; padding:10px;
  display:flex; flex-direction:column; min-height:0; flex:1;
}
.side-card h2 { margin:0 0 8px; font-size:11px; color:var(--muted); text-transform:uppercase; letter-spacing:.04em; }
#logs {
  flex:1; min-height:0; overflow:auto;
  font:11px/1.4 "IBM Plex Mono", monospace;
  background:#f7fafc; border:1px solid var(--line); border-radius:8px; padding:8px;
}
.log-info{color:#334155} .log-warn{color:var(--warn)} .log-error{color:var(--err)}
.muted { color:var(--muted); font-size:12px; }
.row { display:flex; gap:6px; flex-wrap:wrap; align-items:center; }
.toast {
  position:fixed; right:14px; bottom:14px; z-index:60; display:none;
  background:#152033; color:#fff; padding:8px 12px; border-radius:10px; max-width:70vw; font-size:12px;
}
.modal-backdrop {
  position:fixed; inset:0; background:rgba(20,28,40,.38);
  display:none; align-items:center; justify-content:center; z-index:50; padding:16px;
}
.modal-backdrop.open { display:flex; }
.modal {
  width:min(760px,100%); max-height:min(88vh,900px); overflow:auto;
  background:#fff; border-radius:16px; border:1px solid var(--line);
  box-shadow:0 24px 60px rgba(20,28,40,.22);
}
.modal header {
  display:flex; align-items:center; gap:10px; padding:12px 14px;
  border-bottom:1px solid var(--line); position:sticky; top:0; background:#fff; z-index:1;
}
.modal header h3 { margin:0; font-size:15px; }
.modal .body { padding:14px; }
.profile-list { display:flex; flex-direction:column; gap:8px; margin-bottom:12px; }
.profile-item {
  display:flex; align-items:center; gap:8px; padding:10px;
  border:1px solid var(--line); border-radius:12px; background:#fbfcfd;
}
.profile-item.active { border-color:#8eb6f7; background:var(--acc-soft); }
.profile-item .meta { flex:1; min-width:0; }
.profile-item .name { font-weight:600; font-size:13px; }
.profile-item .desc { color:var(--muted); font-size:11px; white-space:nowrap; overflow:hidden; text-overflow:ellipsis; }
.grid2 { display:grid; grid-template-columns:1fr 1fr; gap:10px; }
@media (max-width:640px){ .grid2{grid-template-columns:1fr} }
.form-card { margin-top:8px; padding:12px; border:1px dashed #c7d4e3; border-radius:12px; background:#f9fbfd; }
label.field { display:block; color:var(--muted); font-size:12px; margin:0 0 5px; }
input, select, .form-card textarea {
  width:100%; background:#fbfcfd; color:var(--text);
  border:1px solid var(--line); border-radius:10px; padding:9px 10px; outline:none;
}
@media (max-width:1100px) {
  .main {
    grid-template-columns: var(--left-w, 280px) 6px minmax(0,1fr) 6px var(--right-w, 260px);
  }
  .main.logs-hidden {
    grid-template-columns: var(--left-w, 280px) 6px minmax(0,1fr);
  }
}
@media (max-width:760px) {
  .main { grid-template-columns:1fr; }
  .main.logs-hidden { grid-template-columns:1fr; }
  .splitter { display:none; }
  .screen-col { max-height:42vh; }
}
</style>
</head>
<body>
<div class="app">
<header class="appbar">
  <div class="brand"><div class="brand-mark">AI</div><h1>scrcpy AI</h1></div>
  <div class="spacer"></div>
  <span class="model-tag" id="activeModelTag" title="当前 AI 模型">模型未加载</span>
  <div class="status-group">
    <div class="status-badge idle" id="deviceBadge" title="检测设备…"><span class="dot"></span><span class="ico"></span><span class="lbl">检测中</span></div>
    <div class="status-badge idle" id="agentBadge" title="Agent 空闲"><span class="dot"></span><span class="ico"></span><span class="lbl">空闲</span></div>
  </div>
  <button class="icon-btn" id="btnSettings" title="设置" aria-label="设置">
    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8"><path d="M12 15.5a3.5 3.5 0 1 0 0-7 3.5 3.5 0 0 0 0 7Z"/><path d="M19.4 13a7.8 7.8 0 0 0 .1-2l2-1.5-2-3.5-2.4 1a7.6 7.6 0 0 0-1.7-1L15 3h-6l-.4 2.9a7.6 7.6 0 0 0-1.7 1L4.5 6 2.5 9.5 4.5 11a7.8 7.8 0 0 0 0 2l-2 1.5 2 3.5 2.4-1a7.6 7.6 0 0 0 1.7 1L9 21h6l.4-2.9a7.6 7.6 0 0 0 1.7-1l2.4 1 2-3.5-2-1.5Z"/></svg>
  </button>
</header>

<div class="main" id="mainLayout">
  <section class="panel screen-col" id="screenCol">
    <div class="phone-shell">
      <div class="phone-screen-wrap" id="screenWrap">
        <img id="screenImg" alt="device screen" class="disabled" draggable="false"/>
        <div id="screenPlaceholder">等待设备画面…</div>
        <div id="screenRipple"></div>
      </div>
    </div>
    <div class="screen-rail" id="screenRail">
      <button class="rail-btn active" id="chkScreenControlBtn" title="开启/关闭网页点击控制">🖱</button>
      <button class="rail-btn" id="btnScreenRefresh" title="刷新画面">↻</button>
      <button class="rail-btn" id="btnScreenFit" title="恢复最佳宽度">⟷</button>
      <div class="rail-sep"></div>
      <button class="rail-btn" data-tb="screenshot" title="截图"><img src="/icons/toolbar/screenshot.png" alt=""/></button>
      <button class="rail-btn" data-tb="rotate" title="旋转"><img src="/icons/toolbar/rotate.png" alt=""/></button>
      <button class="rail-btn" data-tb="notification" title="通知栏"><img src="/icons/toolbar/notification.png" alt=""/></button>
      <button class="rail-btn" data-tb="volume_up" title="音量 +"><img src="/icons/toolbar/volume_up.png" alt=""/></button>
      <button class="rail-btn" data-tb="volume_down" title="音量 −"><img src="/icons/toolbar/volume_down.png" alt=""/></button>
      <button class="rail-btn" data-tb="power" title="电源"><img src="/icons/toolbar/power.png" alt=""/></button>
      <button class="rail-btn" data-tb="back" title="返回"><img src="/icons/toolbar/back.png" alt=""/></button>
      <button class="rail-btn" data-tb="home" title="桌面"><img src="/icons/toolbar/home.png" alt=""/></button>
      <button class="rail-btn" data-tb="menu" title="最近任务"><img src="/icons/toolbar/menu.png" alt=""/></button>
      <div class="rail-coords" id="screenCoords">—</div>
    </div>
  </section>
  <div class="splitter" id="colSplitter" title="拖动调节左右宽度"></div>

  <section class="panel chat-col" id="chatCol">
    <div class="chat-top">
      <span class="title">对话</span>
      <div class="spacer"></div>
      <button class="btn" id="btnPause" disabled>暂停</button>
      <button class="btn" id="btnResume" disabled>继续</button>
      <button class="btn danger" id="btnStop" disabled>停止</button>
      <button class="icon-btn" id="btnToggleLogs" title="显示/隐藏日志" aria-label="显示/隐藏日志" aria-pressed="true">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8"><path d="M14 4h6v16h-6"/><path d="M4 4h8v16H4z"/><path d="M8 8h2M8 12h2M8 16h2"/></svg>
      </button>
    </div>
    <div class="chat-messages" id="chatMessages">
      <div class="msg system"><div class="bubble">你好。输入任务或点选预定义提示词，我会控制手机完成操作。结束后结果会出现在这里。</div></div>
    </div>
    <div class="composer">
      <div id="confirm">
        <div style="margin-bottom:6px"><b>需要确认</b>：<span id="confirmReason"></span></div>
        <div class="row">
          <button class="btn primary" id="btnApprove">允许</button>
          <button class="btn warn" id="btnApproveAlways">允许全部</button>
          <button class="btn danger" id="btnDeny">拒绝</button>
        </div>
      </div>
      <div class="presets" id="promptList"></div>
      <div class="composer-box">
        <textarea id="task" rows="2" placeholder="描述要在手机上完成的任务…"></textarea>
        <div class="composer-actions">
          <button class="btn" id="btnAddPrompt" title="保存为预定义">＋</button>
          <button class="btn primary" id="btnRun">发送</button>
        </div>
      </div>
      <label class="checkline"><input type="checkbox" id="chkSkipSensitive"/> 允许全部敏感提示</label>
    </div>
  </section>

  <div class="splitter" id="rightSplitter" title="拖动调节日志宽度"></div>
  <aside class="panel side-col" id="sideCol">
    <div class="side-card" style="flex:0 0 auto">
      <h2>App Skills</h2>
      <div id="skillsList" class="muted" style="font-size:12px">加载中…</div>
    </div>
    <div class="side-card" style="flex:1;min-height:0;display:flex;flex-direction:column">
      <div class="row" style="justify-content:space-between;margin-bottom:6px">
        <h2 style="margin:0">运行日志</h2>
        <button class="btn" id="btnClearLogs">清空</button>
      </div>
      <div id="logs"></div>
    </div>
  </aside>
</div>
</div>

<div class="modal-backdrop" id="settingsModal">
  <div class="modal" role="dialog" aria-modal="true">
    <header><h3>设置</h3><div class="spacer"></div><button class="icon-btn" id="btnCloseSettings">✕</button></header>
    <div class="body">
      <h2 style="margin:0 0 8px;font-size:13px">AI 配置</h2>
      <p class="muted" style="margin:0 0 10px">可保存多个模型；选中后立即切换。</p>
      <div class="profile-list" id="profileList"></div>
      <div class="row"><button class="btn" id="btnNewProfile">＋ 新建配置</button></div>
      <div class="form-card" id="profileForm">
        <input type="hidden" id="pfId"/>
        <div class="grid2">
          <div><label class="field" for="pfName">名称</label><input id="pfName" placeholder="DeepSeek / GPT"/></div>
          <div><label class="field" for="pfModel">Model</label><input id="pfModel" placeholder="deepseek-flash"/></div>
        </div>
        <div style="margin-top:10px"><label class="field" for="pfBase">API Base</label><input id="pfBase" placeholder="https://api.deepseek.com"/></div>
        <div class="grid2" style="margin-top:10px">
          <div><label class="field" for="pfKey">API Key（留空保持）</label><input id="pfKey" type="password" autocomplete="off"/></div>
          <div><label class="field" for="pfTimeout">超时（秒）</label><input id="pfTimeout" type="number" min="10" max="300" value="60"/></div>
        </div>
        <div id="pfKeyHint" class="muted" style="margin-top:6px"></div>
        <div class="row" style="margin-top:10px">
          <button class="btn primary" id="btnSaveProfile">保存</button>
          <button class="btn" id="btnTestProfile">测试</button>
          <button class="btn danger" id="btnDeleteProfile">删除</button>
        </div>
        <div id="pfTestResult" class="muted" style="margin-top:8px"></div>
      </div>
    </div>
  </div>
</div>

<div class="modal-backdrop" id="promptModal">
  <div class="modal" style="width:min(560px,100%)">
    <header><h3 id="promptModalTitle">添加提示词</h3><div class="spacer"></div><button class="icon-btn" id="btnClosePrompt">✕</button></header>
    <div class="body">
      <input type="hidden" id="prId"/>
      <label class="field" for="prTitle">标题</label>
      <input id="prTitle" placeholder="简短名称"/>
      <div style="height:10px"></div>
      <label class="field" for="prText">内容</label>
      <textarea id="prText" style="min-height:120px;width:100%;border:1px solid var(--line);border-radius:10px;padding:10px"></textarea>
      <div class="row" style="margin-top:10px"><button class="btn primary" id="btnSavePrompt">保存</button></div>
    </div>
  </div>
</div>
<div class="toast" id="toast"></div>

<script>
let lastLogTs = 0, confirmId = null, profiles = [], prompts = [], editingProfileId = '';
let wasRunning = false, currentTask = '', runSteps = [];
let screenControlOn = true, screenBusy = false, drag = null;
let screenDirectBase = '', screenDirectToken = '', screenPreferDirect = true;
// Sticky per-tab scrcpy AI API — never follow the last global /api/target switch.
let pageApiBase = '';
let frameSeq = 0, frameStreamOn = false, frameStreamGen = 0;

function currentApiBase() {
  return (pageApiBase || screenDirectBase || '').replace(/\/$/, '');
}

async function api(path, opts) {
  const r = await fetch(path, opts);
  const t = await r.text();
  try { return JSON.parse(t); } catch { return { ok:false, raw:t }; }
}
function toast(msg) {
  const el = document.getElementById('toast');
  el.textContent = msg; el.style.display = 'block';
  clearTimeout(toast._t); toast._t = setTimeout(() => el.style.display='none', 2000);
}
function escapeHtml(s) {
  return String(s).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}
function nowLabel() { return new Date().toLocaleTimeString(); }
function appendChat(role, html, cls) {
  const box = document.getElementById('chatMessages');
  const msg = document.createElement('div');
  msg.className = 'msg ' + role + (cls ? ' ' + cls : '');
  msg.innerHTML = '<div class="meta">' + nowLabel() + '</div><div class="bubble">' + html + '</div>';
  box.appendChild(msg);
  box.scrollTop = box.scrollHeight;
  return msg;
}
function appendLog(e) {
  const el = document.getElementById('logs');
  const line = document.createElement('div');
  line.className = 'log-' + (e.level || 'info');
  const d = new Date((e.ts||0)*1000);
  const text = d.toLocaleTimeString() + ' [' + e.level + '] ' + e.message;
  line.textContent = text;
  el.appendChild(line); el.scrollTop = el.scrollHeight;
  lastLogTs = Math.max(lastLogTs, e.ts || 0);
  if (wasRunning || document.getElementById('btnRun').disabled) {
    const m = e.message || '';
    if (/^\[step |task done|final goal|finished|VLM|heuristic|action=|did /.test(m)) {
      runSteps.push(m);
    }
  }
}
function setBadge(el, cls, label, tip) {
  el.className = 'status-badge ' + cls;
  el.querySelector('.lbl').textContent = label;
  el.title = tip;
}
function updateStatusBadges(st) {
  const device = document.getElementById('deviceBadge');
  const agent = document.getElementById('agentBadge');
  if (!st || (st.ok === false && !st.session)) {
    setBadge(device, 'err', '离线', '无法连接 WebUI 后端');
    setBadge(agent, 'idle', '未知', 'WebUI 未连接');
    return;
  }
  const s = st.session || {}, h = st.health || {};
  const code = h.code || 'UNKNOWN', msg = h.message || '';
  if (h.ok || code === 'ok') setBadge(device, 'ok', '已连接', '设备正常\n' + code + (msg?('\n'+msg):''));
  else if (code === 'STARTING' || code === 'TIMEOUT') setBadge(device, 'warn', '探测中', '探测 AI API\n' + code);
  else setBadge(device, 'err', '未连接', '设备未就绪\n' + code + (msg?('\n'+msg):''));

  if (s.running) {
    const tip = (s.paused?'已暂停':'运行中') + (s.task?('\n任务：'+s.task):'') +
      (s.skip_sensitive_confirm?'\n敏感确认：关闭':'\n敏感确认：开启');
    setBadge(agent, s.paused?'pause':'run', s.paused?'已暂停':'运行中', tip);
  } else {
    setBadge(agent, 'idle', '空闲', '可开始新任务' + (s.skip_sensitive_confirm?'\n敏感确认：关闭':'\n敏感确认：开启'));
  }
}
async function refresh() {
  try {
    const st = await api('/api/status');
    updateStatusBadges(st);
    if (!st || (st.ok === false && !st.session)) return;
    const s = st.session || {};
    const running = !!s.running;
    document.getElementById('btnRun').disabled = running;
    document.getElementById('btnPause').disabled = !running || s.paused;
    document.getElementById('btnResume').disabled = !running || !s.paused;
    document.getElementById('btnStop').disabled = !running;
    const chk = document.getElementById('chkSkipSensitive');
    if (chk && document.activeElement !== chk) chk.checked = !!s.skip_sensitive_confirm;
    const box = document.getElementById('confirm');
    if (s.confirm) {
      box.style.display = 'block'; confirmId = s.confirm.id;
      document.getElementById('confirmReason').textContent = s.confirm.reason;
    } else { box.style.display = 'none'; confirmId = null; }

    if (running && !wasRunning) {
      wasRunning = true; runSteps = [];
    }
    if (!running && wasRunning) {
      wasRunning = false;
      const ok = s.result === true;
      const stepsHtml = runSteps.slice(-12).map(x => escapeHtml(x)).join('\n');
      appendChat('assistant',
        '<b>' + (ok ? '任务完成' : '任务结束（未完全成功）') + '</b>\n' +
        escapeHtml(currentTask || s.task || '') +
        (stepsHtml ? ('<div class="steps">' + stepsHtml + '</div>') : ''),
        ok ? 'result-ok' : 'result-fail'
      );
      runSteps = [];
    }
    const logs = await api('/api/logs?after=' + lastLogTs);
    (logs.events || []).forEach(appendLog);
  } catch (e) { updateStatusBadges(null); }
}
async function runTask(task) {
  task = (task || '').trim();
  if (!task) return alert('请输入任务');
  currentTask = task;
  document.getElementById('task').value = '';
  appendChat('user', escapeHtml(task));
  const target = currentApiBase();
  appendChat('system', '正在执行…' + (target ? ('\n目标：' + target) : ''));
  const r = await api('/api/run', {
    method:'POST',
    headers:{'Content-Type':'application/json'},
    body: JSON.stringify({task, base_url: target || undefined}),
  });
  if (!r.ok) {
    appendChat('assistant', '无法启动：' + escapeHtml(r.error || '未知错误'), 'result-fail');
  }
  refresh();
}

function renderPrompts() {
  const box = document.getElementById('promptList');
  box.innerHTML = '';
  if (!prompts.length) {
    box.innerHTML = '<span class="muted">可添加预定义提示词</span>';
    return;
  }
  prompts.forEach(p => {
    const chip = document.createElement('div'); chip.className='chip'; chip.title=p.text;
    const label = document.createElement('span'); label.textContent = p.title || '未命名';
    label.onclick = () => runTask(p.text);
    const del = document.createElement('button'); del.className='x'; del.textContent='×';
    del.onclick = async (e) => {
      e.stopPropagation();
      if (!confirm('删除该提示词？')) return;
      const r = await api('/api/prompts/delete', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:p.id})});
      if (r.ok) { prompts = r.prompts||[]; renderPrompts(); }
    };
    chip.appendChild(label); chip.appendChild(del); box.appendChild(chip);
  });
}
async function loadPrompts() {
  const r = await api('/api/prompts');
  if (r && r.ok) { prompts = r.prompts||[]; renderPrompts(); }
}
function fillProfileForm(p) {
  editingProfileId = p ? (p.id||'') : '';
  document.getElementById('pfId').value = editingProfileId;
  document.getElementById('pfName').value = p?(p.name||''):'';
  document.getElementById('pfBase').value = p?(p.api_base||''):'';
  document.getElementById('pfModel').value = p?(p.model||''):'';
  document.getElementById('pfTimeout').value = p?(p.timeout_sec||60):60;
  document.getElementById('pfKey').value = '';
  document.getElementById('pfKeyHint').textContent = p&&p.api_key_set ? ('当前密钥：'+(p.api_key_masked||'****')) : '尚未配置 API Key';
  document.getElementById('pfTestResult').textContent = '';
  document.getElementById('btnDeleteProfile').style.display = p ? '' : 'none';
}
function renderProfiles() {
  const box = document.getElementById('profileList'); box.innerHTML='';
  const active = profiles.find(p=>p.active) || profiles[0];
  document.getElementById('activeModelTag').textContent = active ? ((active.name||active.model||'AI')+(active.model?' · '+active.model:'')) : '未配置模型';
  if (!profiles.length) { box.innerHTML='<div class="muted">暂无配置</div>'; fillProfileForm(null); return; }
  profiles.forEach(p => {
    const row = document.createElement('div');
    row.className = 'profile-item'+(p.active?' active':'');
    row.innerHTML = '<div class="meta"><div class="name">'+escapeHtml(p.name||'未命名')+'</div><div class="desc">'+escapeHtml(p.model||'')+' · '+escapeHtml(p.api_base||'')+'</div></div>';
    const useBtn = document.createElement('button'); useBtn.className='btn'+(p.active?' primary':'');
    useBtn.textContent = p.active?'使用中':'选用'; useBtn.disabled=!!p.active;
    useBtn.onclick = async () => {
      const r = await api('/api/profiles/select', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({id:p.id})});
      if (r.ok) { profiles=r.profiles||[]; renderProfiles(); toast('已切换'); }
    };
    const editBtn = document.createElement('button'); editBtn.className='btn'; editBtn.textContent='编辑';
    editBtn.onclick = () => fillProfileForm(p);
    row.appendChild(useBtn); row.appendChild(editBtn); box.appendChild(row);
  });
  if (!editingProfileId) fillProfileForm(active);
  else { const cur = profiles.find(p=>p.id===editingProfileId); if (cur) fillProfileForm(cur); }
}
async function loadProfiles() {
  const r = await api('/api/profiles');
  if (r && r.ok) { profiles=r.profiles||[]; renderProfiles(); }
}

document.getElementById('btnSettings').onclick = async () => { await loadProfiles(); document.getElementById('settingsModal').classList.add('open'); };
document.getElementById('btnCloseSettings').onclick = () => document.getElementById('settingsModal').classList.remove('open');
document.getElementById('settingsModal').onclick = (e) => { if (e.target.id==='settingsModal') e.currentTarget.classList.remove('open'); };
document.getElementById('btnClosePrompt').onclick = () => document.getElementById('promptModal').classList.remove('open');
document.getElementById('promptModal').onclick = (e) => { if (e.target.id==='promptModal') e.currentTarget.classList.remove('open'); };
document.getElementById('btnAddPrompt').onclick = () => {
  document.getElementById('promptModalTitle').textContent='添加提示词';
  document.getElementById('prId').value='';
  document.getElementById('prTitle').value='';
  document.getElementById('prText').value=document.getElementById('task').value.trim();
  document.getElementById('promptModal').classList.add('open');
};
document.getElementById('btnSavePrompt').onclick = async () => {
  const body = { id:document.getElementById('prId').value, title:document.getElementById('prTitle').value.trim(), text:document.getElementById('prText').value.trim() };
  const r = await api('/api/prompts', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)});
  if (!r.ok) return toast(r.error||'保存失败');
  prompts=r.prompts||[]; renderPrompts(); document.getElementById('promptModal').classList.remove('open'); toast('已保存');
};
document.getElementById('btnNewProfile').onclick = () => fillProfileForm(null);
document.getElementById('btnSaveProfile').onclick = async () => {
  const body = { id:document.getElementById('pfId').value, name:document.getElementById('pfName').value.trim(), api_base:document.getElementById('pfBase').value.trim(), model:document.getElementById('pfModel').value.trim(), timeout_sec:Number(document.getElementById('pfTimeout').value||60) };
  const key=document.getElementById('pfKey').value.trim(); if (key) body.api_key=key;
  const r = await api('/api/profiles', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)});
  if (!r.ok) return toast(r.error||'保存失败');
  profiles=r.profiles||[]; editingProfileId=r.saved_id||editingProfileId; renderProfiles(); toast('已保存');
};
document.getElementById('btnDeleteProfile').onclick = async () => {
  const id=document.getElementById('pfId').value; if (!id) return;
  if (!confirm('删除该配置？')) return;
  const r=await api('/api/profiles/delete', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({id})});
  if (!r.ok) return toast(r.error||'删除失败');
  profiles=r.profiles||[]; editingProfileId=''; renderProfiles(); toast('已删除');
};
document.getElementById('btnTestProfile').onclick = async () => {
  document.getElementById('pfTestResult').textContent='测试中…';
  const body={ api_base:document.getElementById('pfBase').value.trim(), model:document.getElementById('pfModel').value.trim(), timeout_sec:Number(document.getElementById('pfTimeout').value||60) };
  const key=document.getElementById('pfKey').value.trim(); if (key) body.api_key=key; else if (editingProfileId) body.profile_id=editingProfileId;
  const r=await api('/api/vlm/test', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)});
  document.getElementById('pfTestResult').textContent = (r.ok&&r.vision_ok) ? ('可用 · 多模态 · '+(r.vision_sample||'')) : (r.text_ok?('文本可用，多模态失败：'+(r.error||'')):('失败：'+(r.error||'')));
};

document.getElementById('btnRun').onclick = () => runTask(document.getElementById('task').value);
document.getElementById('task').addEventListener('keydown', (e) => {
  if (e.key==='Enter' && !e.shiftKey) { e.preventDefault(); runTask(document.getElementById('task').value); }
});
document.getElementById('btnPause').onclick = () => api('/api/pause', {method:'POST'});
document.getElementById('btnResume').onclick = () => api('/api/resume', {method:'POST'});
document.getElementById('btnStop').onclick = () => api('/api/stop', {method:'POST'});
document.getElementById('btnApprove').onclick = () => api('/api/confirm', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({id:confirmId, approved:true})});
document.getElementById('btnApproveAlways').onclick = () => api('/api/confirm', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({id:confirmId, approved:true, always:true})});
document.getElementById('btnDeny').onclick = () => api('/api/confirm', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({id:confirmId, approved:false})});
document.getElementById('chkSkipSensitive').onchange = async (e) => {
  await api('/api/prefs', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({skip_sensitive_confirm:!!e.target.checked})});
  refresh();
};
document.getElementById('btnClearLogs').onclick = () => { document.getElementById('logs').innerHTML=''; lastLogTs=0; };

const screenImg=document.getElementById('screenImg');
const screenPlaceholder=document.getElementById('screenPlaceholder');
const screenCoords=document.getElementById('screenCoords');
const screenRipple=document.getElementById('screenRipple');
const chkBtn=document.getElementById('chkScreenControlBtn');
function mapPointerToFrame(ev, clamp=false) {
  const rect=screenImg.getBoundingClientRect();
  const nw=screenImg.naturalWidth||0, nh=screenImg.naturalHeight||0;
  if (!nw||!nh||rect.width<=0||rect.height<=0) return null;
  const scale=Math.min(rect.width/nw, rect.height/nh);
  const dispW=nw*scale, dispH=nh*scale;
  const offX=(rect.width-dispW)/2, offY=(rect.height-dispH)/2;
  let x=(ev.clientX-rect.left-offX)/scale, y=(ev.clientY-rect.top-offY)/scale;
  if (clamp) {
    x=Math.max(0, Math.min(nw-1, x));
    y=Math.max(0, Math.min(nh-1, y));
  } else if (x<0||y<0||x>nw||y>nh) {
    return null;
  }
  return {x:Math.round(x), y:Math.round(y), nw, nh};
}
function showRipple(ev) {
  const wrap=document.getElementById('screenWrap').getBoundingClientRect();
  screenRipple.style.left=(ev.clientX-wrap.left)+'px';
  screenRipple.style.top=(ev.clientY-wrap.top)+'px';
  screenRipple.classList.remove('show'); void screenRipple.offsetWidth; screenRipple.classList.add('show');
}
function applyScreenBlob(blob) {
  const url=URL.createObjectURL(blob); const old=screenImg.dataset.url;
  screenImg.onload=()=>{ if(old) URL.revokeObjectURL(old); screenPlaceholder.style.display='none'; screenImg.classList.toggle('disabled', !screenControlOn); if(!leftUserSized) fitLeftToPhoneHeight(); };
  screenImg.dataset.url=url; screenImg.src=url;
}
async function fetchScreenFrame({waitNew=false, timeoutMs=800}={}) {
  const headers = {};
  let url;
  if (screenPreferDirect && screenDirectBase) {
    url = `${screenDirectBase}/v1/frame.jpg?wait_new=${waitNew?1:0}&since_seq=${frameSeq}&timeout_ms=${timeoutMs}`;
    if (screenDirectToken) headers['Authorization'] = 'Bearer '+screenDirectToken;
  } else {
    url = `/api/screen.jpg?wait_new=${waitNew?1:0}&since_seq=${frameSeq}&timeout_ms=${timeoutMs}&t=${Date.now()}`;
  }
  const r = await fetch(url, {cache:'no-store', headers});
  if (!r.ok) throw new Error('frame '+r.status);
  const seq = Number(r.headers.get('X-Frame-Seq') || 0);
  if (seq > 0) frameSeq = seq;
  return r.blob();
}
async function refreshScreen() {
  if (screenBusy) return; screenBusy=true;
  try {
    const blob = await fetchScreenFrame({waitNew:false, timeoutMs:800});
    applyScreenBlob(blob);
  } catch(e) {
    if (screenPreferDirect && screenDirectBase) {
      try {
        screenPreferDirect = false;
        const blob = await fetchScreenFrame({waitNew:false, timeoutMs:800});
        applyScreenBlob(blob);
        return;
      } catch (_) {}
    }
    screenPlaceholder.style.display='grid'; screenPlaceholder.textContent='画面获取失败';
  } finally { screenBusy=false; }
}
async function frameStreamLoop(gen) {
  while (frameStreamOn && gen === frameStreamGen) {
    try {
      const blob = await fetchScreenFrame({waitNew:true, timeoutMs:2500});
      if (!frameStreamOn || gen !== frameStreamGen) break;
      applyScreenBlob(blob);
    } catch (e) {
      if (!frameStreamOn || gen !== frameStreamGen) break;
      // Brief backoff then retry; fall back to proxy if direct fails repeatedly.
      await new Promise(r => setTimeout(r, 80));
    }
  }
}
function startFrameStream() {
  frameStreamOn = true;
  frameStreamGen += 1;
  frameStreamLoop(frameStreamGen);
}
function stopFrameStream() {
  frameStreamOn = false;
  frameStreamGen += 1;
}
async function loadScreenConfig() {
  try {
    const q = pageApiBase ? ('?api=' + encodeURIComponent(pageApiBase)) : '';
    const r = await api('/api/screen/config' + q);
    if (r && r.ok) {
      // Never let a global retarget steal this tab's device.
      if (!pageApiBase && r.direct_base) {
        pageApiBase = String(r.direct_base).replace(/\/$/, '');
      }
      screenDirectBase = pageApiBase || String(r.direct_base || '').replace(/\/$/, '');
      screenDirectToken = r.token || '';
      screenPreferDirect = !!r.prefer_direct && !!screenDirectBase;
      const brand = document.querySelector('.brand h1');
      if (brand) {
        const label = r.device_name || r.serial || '';
        brand.textContent = label ? ('scrcpy AI · ' + label) : 'scrcpy AI';
        if (screenDirectBase) brand.title = screenDirectBase;
      }
    }
  } catch (_) {}
}
async function applyTargetFromQuery() {
  const params = new URLSearchParams(location.search);
  const target = (params.get('api') || '').trim().replace(/\/$/, '');
  if (target) {
    pageApiBase = target;
    try { sessionStorage.setItem('scrcpy_ai_api', target); } catch (_) {}
  } else {
    try {
      pageApiBase = (sessionStorage.getItem('scrcpy_ai_api') || '').replace(/\/$/, '');
    } catch (_) {
      pageApiBase = '';
    }
  }
  if (!pageApiBase) return;
  screenDirectBase = pageApiBase;
  screenPreferDirect = true;
  // Best-effort global retarget for proxy fallbacks; this tab still pins pageApiBase.
  try {
    await api('/api/target', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({base_url: pageApiBase}),
    });
  } catch (_) {}
}
chkBtn.onclick = () => {
  screenControlOn = !screenControlOn;
  chkBtn.classList.toggle('active', screenControlOn);
  screenImg.classList.toggle('disabled', !screenControlOn);
};
const screenWrap = document.getElementById('screenWrap');
function clearDomSelection() {
  const sel = window.getSelection && window.getSelection();
  if (sel && sel.removeAllRanges) sel.removeAllRanges();
}
function blockBrowserSelect(ev) {
  ev.preventDefault();
  clearDomSelection();
}
['selectstart', 'dragstart'].forEach((type) => {
  screenWrap.addEventListener(type, blockBrowserSelect);
  screenImg.addEventListener(type, blockBrowserSelect);
});
document.getElementById('screenCol').addEventListener('selectstart', blockBrowserSelect);

async function sendTouch(action, x, y) {
  const base = currentApiBase();
  const payload = {action, x, y, base_url: base || undefined};
  const body = JSON.stringify(payload);
  try {
    if (screenPreferDirect && base) {
      const headers = {'Content-Type':'application/json; charset=utf-8'};
      if (screenDirectToken) headers['Authorization'] = 'Bearer '+screenDirectToken;
      const r = await fetch(`${base}/v1/input/touch`, {
        method:'POST',
        headers,
        body: JSON.stringify({action, x, y}),
      });
      if (!r.ok) throw new Error('touch '+r.status);
      return await r.json();
    }
    return await api('/api/screen/touch', {
      method:'POST',
      headers:{'Content-Type':'application/json'},
      body,
    });
  } catch (e) {
    if (screenPreferDirect && base) {
      screenPreferDirect = false;
      try {
        return await api('/api/screen/touch', {
          method:'POST', headers:{'Content-Type':'application/json'}, body,
        });
      } catch (e2) {
        return {ok:false, error:String(e2)};
      }
    }
    return {ok:false, error:String(e)};
  }
}
// Coalesce move events: only keep latest pending point (like skipping frames).
let touchMoveInFlight = false, touchPendingMove = null, touchDownChain = Promise.resolve();
async function flushTouchMoves(state) {
  while (state && state.down && touchPendingMove) {
    const m = touchPendingMove; touchPendingMove = null;
    touchMoveInFlight = true;
    try { await sendTouch('move', m.x, m.y); }
    finally { touchMoveInFlight = false; }
  }
}
screenImg.addEventListener('mousemove', (ev) => {
  const p=mapPointerToFrame(ev, !!drag);
  screenCoords.textContent = p ? (p.x+','+p.y) : '—';
});
screenImg.addEventListener('pointerdown', (ev) => {
  if (!screenControlOn) return;
  // Ignore right/middle click — right-click is handled as Back.
  if (ev.button !== 0) { ev.preventDefault(); return; }
  ev.preventDefault();
  clearDomSelection();
  const p=mapPointerToFrame(ev); if (!p) return;
  screenImg.setPointerCapture(ev.pointerId);
  screenWrap.classList.add('dragging');
  drag={x:p.x,y:p.y,lastX:p.x,lastY:p.y,pointerId:ev.pointerId, t0: performance.now(), moved:false, down:true};
  touchPendingMove = null;
  touchDownChain = sendTouch('down', p.x, p.y).then((r) => {
    if (!r.ok) toast('触控失败：'+(r.error||''));
  }).catch(() => {});
});
screenImg.addEventListener('pointermove', (ev) => {
  if (!drag || ev.pointerId !== drag.pointerId) return;
  ev.preventDefault();
  clearDomSelection();
  const p=mapPointerToFrame(ev, true);
  if (!p) return;
  if (Math.hypot(p.x-drag.x, p.y-drag.y) >= 8) drag.moved = true;
  drag.lastX = p.x; drag.lastY = p.y;
  if (!drag.moved) return;
  touchPendingMove = {x:p.x, y:p.y};
  const state = drag;
  if (!touchMoveInFlight) {
    touchDownChain.then(() => flushTouchMoves(state));
  }
});
screenImg.addEventListener('pointerup', (ev) => {
  screenWrap.classList.remove('dragging');
  if (!screenControlOn || !drag) return;
  if (ev.button !== 0) { drag=null; return; }
  ev.preventDefault();
  clearDomSelection();
  const start=drag; drag=null;
  const p=mapPointerToFrame(ev, true) || {x:start.lastX, y:start.lastY};
  showRipple(ev);
  const finish = async () => {
    await touchDownChain;
    if (touchPendingMove) {
      const m = touchPendingMove; touchPendingMove = null;
      await sendTouch('move', m.x, m.y);
    }
    const r = await sendTouch('up', p.x, p.y);
    if (!r.ok) toast('触控失败：'+(r.error||''));
    else if (!start.moved) toast('点击 '+p.x+','+p.y);
  };
  finish().catch(() => {});
});
screenImg.addEventListener('pointercancel', () => {
  const cur = drag;
  drag = null;
  screenWrap.classList.remove('dragging');
  touchPendingMove = null;
  if (cur && cur.down) {
    touchDownChain.then(() => sendTouch('cancel', cur.lastX, cur.lastY)).catch(() => {});
  }
});
async function screenBack() {
  const body = JSON.stringify({base_url: currentApiBase() || undefined});
  const r = await api('/api/screen/back',{method:'POST',headers:{'Content-Type':'application/json'},body});
  toast(r.ok ? '已返回' : ('返回失败：'+(r.error||'')));
  setTimeout(refreshScreen,120);
}
async function screenAction(path, body={}) {
  const payload = Object.assign({}, body, {base_url: currentApiBase() || undefined});
  const r = await api('/api/screen/'+path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(payload)});
  if (!r.ok) toast('失败：'+(r.error||path));
  setTimeout(refreshScreen, 120);
  return r;
}
async function downloadScreenshot() {
  try {
    const r = await fetch('/api/screen.jpg?t='+Date.now(), {cache:'no-store'});
    if (!r.ok) { toast('截图失败'); return; }
    const blob = await r.blob();
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'scrcpy-'+new Date().toISOString().replace(/[:.]/g,'-')+'.jpg';
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 2000);
    toast('已保存截图');
  } catch (e) { toast('截图失败'); }
}
let notificationOpen = false;
document.getElementById('screenRail').addEventListener('click', async (ev) => {
  const btn = ev.target.closest('[data-tb]');
  if (!btn) return;
  const act = btn.getAttribute('data-tb');
  if (act === 'screenshot') return downloadScreenshot();
  if (act === 'rotate') return screenAction('rotate');
  if (act === 'notification') {
    notificationOpen = !notificationOpen;
    btn.classList.toggle('active', notificationOpen);
    return screenAction('notification', {action: notificationOpen ? 'expand' : 'collapse'});
  }
  if (act === 'volume_up') return screenAction('key', {keycode:'VOLUME_UP'});
  if (act === 'volume_down') return screenAction('key', {keycode:'VOLUME_DOWN'});
  if (act === 'power') return screenAction('key', {keycode:'POWER'});
  if (act === 'back' || act === 'home' || act === 'menu') {
    notificationOpen = false;
    document.querySelector('[data-tb="notification"]')?.classList.remove('active');
  }
  if (act === 'back') return screenBack();
  if (act === 'home') return screenAction('home');
  if (act === 'menu') return screenAction('key', {keycode:'APP_SWITCH'});
});
// Right-click on phone screen = Back (no browser menu, no tap)
async function onScreenContextMenu(ev) {
  ev.preventDefault();
  ev.stopPropagation();
  const cur = drag;
  drag = null;
  screenWrap.classList.remove('dragging');
  touchPendingMove = null;
  clearDomSelection();
  if (cur && cur.down) await sendTouch('cancel', cur.lastX, cur.lastY);
  if (!screenControlOn) return;
  showRipple(ev);
  screenBack();
}
screenWrap.addEventListener('contextmenu', onScreenContextMenu);
screenImg.addEventListener('contextmenu', onScreenContextMenu);
screenImg.addEventListener('auxclick', (ev) => {
  if (ev.button === 2) { ev.preventDefault(); ev.stopPropagation(); }
});
document.getElementById('btnScreenRefresh').onclick = () => refreshScreen();
document.getElementById('btnScreenFit').onclick = () => {
  leftUserSized = false;
  fitLeftToPhoneHeight();
  toast('已恢复最佳宽度');
};

/* left/chat resizer + auto-fit phone column width to full-height screen */
const mainLayout = document.getElementById('mainLayout');
const splitter = document.getElementById('colSplitter');
let leftUserSized = false;

function fitLeftToPhoneHeight() {
  if (leftUserSized || window.innerWidth <= 760) return;
  const h = mainLayout.clientHeight;
  if (h <= 0) return;
  const rail = (document.getElementById('screenRail')?.offsetWidth) || 44;
  const nw = screenImg.naturalWidth || 0;
  const nh = screenImg.naturalHeight || 0;
  const aspect = (nw && nh) ? (nw / nh) : (9 / 19.5);
  const maxLeft = Math.floor(window.innerWidth * 0.58);
  const minLeft = 200;
  // Match shell aspect to the frame so object-fit:contain fills edge-to-edge
  // (full CSS corner radii, no letterbox). floor avoids 1px overflow clip.
  let left = Math.floor(h * aspect) + rail;
  left = Math.max(minLeft, Math.min(maxLeft, left));
  mainLayout.style.setProperty('--left-w', left + 'px');

  // Correct residual subpixel letterboxing after layout.
  requestAnimationFrame(() => {
    if (leftUserSized) return;
    const wrap = document.getElementById('screenWrap');
    if (!wrap || !screenImg.naturalWidth) return;
    const wr = wrap.getBoundingClientRect();
    const ir = screenImg.getBoundingClientRect();
    if (wr.width < 2 || wr.height < 2 || ir.width < 2) return;
    const sideGap = wr.width - ir.width;
    const vertGap = wr.height - ir.height;
    let adjust = 0;
    if (sideGap > 0.75) adjust = -Math.round(sideGap);
    else if (vertGap > 0.75) adjust = Math.ceil(vertGap * aspect);
    if (!adjust) return;
    const cur = parseFloat(getComputedStyle(mainLayout).getPropertyValue('--left-w')) || left;
    const next = Math.max(minLeft, Math.min(maxLeft, Math.round(cur + adjust)));
    if (next !== Math.round(cur)) mainLayout.style.setProperty('--left-w', next + 'px');
  });
}

splitter.addEventListener('pointerdown', (ev) => {
  if (window.innerWidth <= 760) return;
  leftUserSized = true;
  splitter.classList.add('dragging');
  splitter.setPointerCapture(ev.pointerId);
  const startX = ev.clientX;
  const startW = document.getElementById('screenCol').getBoundingClientRect().width;
  const onMove = (e) => {
    const dx = e.clientX - startX;
    let w = Math.round(startW + dx);
    const minLeft = 200;
    const maxLeft = Math.floor(window.innerWidth * 0.55);
    w = Math.max(minLeft, Math.min(maxLeft, w));
    mainLayout.style.setProperty('--left-w', w + 'px');
  };
  const onUp = () => {
    splitter.classList.remove('dragging');
    splitter.releasePointerCapture(ev.pointerId);
    window.removeEventListener('pointermove', onMove);
    window.removeEventListener('pointerup', onUp);
  };
  window.addEventListener('pointermove', onMove);
  window.addEventListener('pointerup', onUp);
});

const rightSplitter = document.getElementById('rightSplitter');
const btnToggleLogs = document.getElementById('btnToggleLogs');
function setLogsVisible(on) {
  mainLayout.classList.toggle('logs-hidden', !on);
  btnToggleLogs.classList.toggle('active', on);
  btnToggleLogs.setAttribute('aria-pressed', on ? 'true' : 'false');
  btnToggleLogs.title = on ? '隐藏日志' : '显示日志';
}
btnToggleLogs.onclick = () => setLogsVisible(mainLayout.classList.contains('logs-hidden'));
rightSplitter.addEventListener('pointerdown', (ev) => {
  if (window.innerWidth <= 760 || mainLayout.classList.contains('logs-hidden')) return;
  rightSplitter.classList.add('dragging');
  rightSplitter.setPointerCapture(ev.pointerId);
  const startX = ev.clientX;
  const startW = document.getElementById('sideCol').getBoundingClientRect().width;
  const onMove = (e) => {
    const dx = startX - e.clientX; // drag left → wider logs
    let w = Math.round(startW + dx);
    const minRight = 180;
    const maxRight = Math.floor(window.innerWidth * 0.42);
    w = Math.max(minRight, Math.min(maxRight, w));
    mainLayout.style.setProperty('--right-w', w + 'px');
  };
  const onUp = () => {
    rightSplitter.classList.remove('dragging');
    rightSplitter.releasePointerCapture(ev.pointerId);
    window.removeEventListener('pointermove', onMove);
    window.removeEventListener('pointerup', onUp);
  };
  window.addEventListener('pointermove', onMove);
  window.addEventListener('pointerup', onUp);
});
setLogsVisible(true);

const _oldScreenOnload = null;
screenImg.addEventListener('load', () => {
  if (!leftUserSized) fitLeftToPhoneHeight();
});
window.addEventListener('resize', () => {
  if (!leftUserSized) fitLeftToPhoneHeight();
});

async function loadSkills() {
  const box = document.getElementById('skillsList');
  if (!box) return;
  const r = await api('/api/skills');
  if (!r || !r.ok) { box.textContent = '暂无 skills'; return; }
  const items = r.skills || [];
  if (!items.length) { box.textContent = 'skills/ 目录为空'; return; }
  box.innerHTML = items.map(s => {
    const pkgs = (s.packages||[]).slice(0,2).join(', ');
    return `<div style="margin:0 0 8px;padding:8px;border:1px solid var(--line);border-radius:10px;background:#fff">
      <div style="font-weight:600;color:var(--text)">${s.name} <span class="muted" style="font-weight:400">(${s.id})</span></div>
      <div class="muted" style="margin-top:2px">${pkgs || 'task-match'}</div>
      <div class="muted" style="margin-top:2px">${(s.flow||[]).slice(0,2).join(' → ') || ''}</div>
    </div>`;
  }).join('');
}
loadPrompts(); loadProfiles(); loadSkills();
setInterval(refresh, 800); refresh();
fitLeftToPhoneHeight();
applyTargetFromQuery()
  .then(() => loadScreenConfig())
  .then(() => { refreshScreen(); startFrameStream(); });
</script>
</body>
</html>
"""


def make_handler(
    session: AgentSession,
    start_task: Callable[[dict[str, Any]], dict[str, Any]],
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
    list_skills: Callable[[], dict[str, Any]] | None = None,
    get_screen_jpeg: Callable[..., Any] | None = None,
    get_screen_config: Callable[..., dict[str, Any]] | None = None,
    screen_action: Callable[[str, dict[str, Any]], dict[str, Any]] | None = None,
    set_target: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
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
            if path == "/map":
                try:
                    data = _resolve_map_html_path().read_bytes()
                except OSError:
                    self._json(404, {"ok": False, "error": "map page missing"})
                    return
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
                return
            if path.startswith("/icons/toolbar/"):
                name = path.rsplit("/", 1)[-1]
                if (
                    not name
                    or "/" in name
                    or "\\" in name
                    or ".." in name
                    or not name.endswith(".png")
                ):
                    self._json(404, {"ok": False, "error": "not found"})
                    return
                icon = _TOOLBAR_ICON_DIR / name
                if not icon.is_file():
                    self._json(404, {"ok": False, "error": "icon missing"})
                    return
                data = icon.read_bytes()
                ctype = mimetypes.guess_type(name)[0] or "image/png"
                self._bytes(200, data, ctype)
                return
            if path == "/api/screen/config":
                if get_screen_config is None:
                    self._json(200, {"ok": True, "direct_base": "", "prefer_direct": False})
                    return
                qs = urlparse(self.path).query
                params: dict[str, str] = {}
                for part in qs.split("&"):
                    if "=" in part:
                        k, v = part.split("=", 1)
                        params[k] = v
                from urllib.parse import unquote

                api_url = unquote(params.get("api") or "").strip() or None
                try:
                    self._json(200, get_screen_config(api_url))
                except TypeError:
                    self._json(200, get_screen_config())
                return
            if path == "/api/target":
                # GET current target (also available via /api/screen/config)
                if get_screen_config is None:
                    self._json(200, {"ok": True, "direct_base": ""})
                    return
                try:
                    self._json(200, get_screen_config(None))
                except TypeError:
                    self._json(200, get_screen_config())
                return
            if path == "/api/screen.jpg":
                if get_screen_jpeg is None:
                    self._json(501, {"ok": False, "error": "screen unavailable"})
                    return
                qs = urlparse(self.path).query
                params: dict[str, str] = {}
                for part in qs.split("&"):
                    if "=" in part:
                        k, v = part.split("=", 1)
                        params[k] = v
                wait_new = params.get("wait_new", "0") in ("1", "true", "yes")
                try:
                    since_seq = int(params.get("since_seq") or 0)
                except ValueError:
                    since_seq = 0
                try:
                    timeout_ms = int(params.get("timeout_ms") or (2000 if wait_new else 800))
                except ValueError:
                    timeout_ms = 2000 if wait_new else 800
                try:
                    result = get_screen_jpeg(
                        wait_new=wait_new, since_seq=since_seq, timeout_ms=timeout_ms
                    )
                except TypeError:
                    try:
                        result = get_screen_jpeg()
                    except Exception as e:
                        self._json(502, {"ok": False, "error": str(e)})
                        return
                except Exception as e:
                    self._json(502, {"ok": False, "error": str(e)})
                    return
                meta: dict[str, Any] = {}
                jpeg = result
                if isinstance(result, tuple):
                    jpeg, meta = result[0], (result[1] or {})
                if not jpeg:
                    self._json(503, {"ok": False, "error": "no frame"})
                    return
                self.send_response(200)
                self.send_header("Content-Type", "image/jpeg")
                self.send_header("Content-Length", str(len(jpeg)))
                self.send_header("Cache-Control", "no-store")
                if meta.get("seq"):
                    self.send_header("X-Frame-Seq", str(meta.get("seq")))
                if meta.get("width"):
                    self.send_header("X-Frame-Width", str(meta.get("width")))
                if meta.get("height"):
                    self.send_header("X-Frame-Height", str(meta.get("height")))
                self.end_headers()
                self.wfile.write(jpeg)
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
            if path == "/api/skills":
                if list_skills is None:
                    self._json(501, {"ok": False, "error": "skills unavailable"})
                    return
                self._json(200, list_skills())
                return
            self._json(404, {"ok": False, "error": "not found"})

        def do_POST(self) -> None:  # noqa: N802
            path = urlparse(self.path).path
            body = self._read_json()
            if path == "/api/run":
                self._json(200, start_task(body if isinstance(body, dict) else {}))
                return
            if path == "/api/target":
                if set_target is None:
                    self._json(501, {"ok": False, "error": "target switch unavailable"})
                    return
                self._json(200, set_target(body))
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
                "/api/screen/touch",
                "/api/screen/back",
                "/api/screen/home",
                "/api/screen/key",
                "/api/screen/rotate",
                "/api/screen/notification",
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
    start_task: Callable[[dict[str, Any]], dict[str, Any]],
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
    list_skills: Callable[[], dict[str, Any]] | None = None,
    get_screen_jpeg: Callable[..., Any] | None = None,
    get_screen_config: Callable[..., dict[str, Any]] | None = None,
    screen_action: Callable[[str, dict[str, Any]], dict[str, Any]] | None = None,
    set_target: Callable[[dict[str, Any]], dict[str, Any]] | None = None,
    port_tries: int = 20,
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
        list_skills=list_skills,
        get_screen_jpeg=get_screen_jpeg,
        get_screen_config=get_screen_config,
        screen_action=screen_action,
        set_target=set_target,
    )

    class ReusableServer(ThreadingHTTPServer):
        allow_reuse_address = True

    tries = max(1, int(port_tries))
    last_err: OSError | None = None
    for offset in range(tries):
        candidate = port + offset
        try:
            httpd = ReusableServer((host, candidate), handler)
        except OSError as e:
            last_err = e
            if offset + 1 < tries:
                print(
                    f"WebUI port {candidate} unavailable ({e}); trying {candidate + 1}",
                    flush=True,
                )
            continue
        if candidate != port:
            print(
                f"WebUI preferred port {port} busy; bound {host}:{candidate}",
                flush=True,
            )
        thread = threading.Thread(
            target=httpd.serve_forever, name="ai-webui", daemon=True
        )
        thread.start()
        return httpd

    assert last_err is not None
    raise last_err
