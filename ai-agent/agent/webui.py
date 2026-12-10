"""Minimal local WebUI for task / pause / confirm / logs."""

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
    """Return last known health; kick a background refresh if idle."""
    global _health_inflight
    with _health_lock:
        snap = dict(_health_cache)
        start = not _health_inflight
        if start:
            _health_inflight = True
    if start:
        _HEALTH_POOL.submit(_refresh_health, health_fn)
    return snap

HTML = """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width, initial-scale=1"/>
<title>scrcpy AI 助手</title>
<style>
  :root { --bg:#0f1419; --panel:#1a2332; --text:#e7ecf3; --muted:#8b9bb4; --acc:#3d8bfd; --ok:#3dd68c; --warn:#f5a524; --err:#f07178; }
  * { box-sizing: border-box; }
  body { margin:0; font:14px/1.45 ui-sans-serif, system-ui, -apple-system, sans-serif; background:var(--bg); color:var(--text); }
  header { padding:16px 20px; border-bottom:1px solid #243044; display:flex; gap:12px; align-items:center; }
  header h1 { font-size:16px; margin:0; font-weight:600; }
  header .pill { font-size:12px; color:var(--muted); padding:2px 8px; border:1px solid #2b3b55; border-radius:999px; }
  main { display:grid; grid-template-columns: 1.1fr 1fr; gap:16px; padding:16px; max-width:1100px; margin:0 auto; }
  @media (max-width: 900px) { main { grid-template-columns:1fr; } }
  .card { background:var(--panel); border:1px solid #243044; border-radius:12px; padding:14px; }
  label { display:block; color:var(--muted); font-size:12px; margin-bottom:6px; }
  textarea, input { width:100%; background:#0d121a; color:var(--text); border:1px solid #2b3b55; border-radius:8px; padding:10px; }
  textarea { min-height:90px; resize:vertical; }
  .row { display:flex; gap:8px; flex-wrap:wrap; margin-top:10px; }
  button { border:0; border-radius:8px; padding:8px 12px; cursor:pointer; background:#2a3a55; color:var(--text); }
  button.primary { background:var(--acc); color:#fff; }
  button.warn { background:var(--warn); color:#1a1200; }
  button.danger { background:var(--err); color:#1a0000; }
  button:disabled { opacity:.45; cursor:not-allowed; }
  #logs { height:420px; overflow:auto; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size:12px; background:#0d121a; border-radius:8px; padding:10px; border:1px solid #2b3b55; }
  .log-info { color:#c5d0e0; } .log-warn { color:var(--warn); } .log-error { color:var(--err); }
  #confirm { display:none; margin-top:12px; padding:12px; border:1px solid var(--warn); border-radius:8px; background:#2a2110; }
  #statusLine { color:var(--muted); font-size:12px; }
</style>
</head>
<body>
<header>
  <h1>scrcpy AI 助手</h1>
  <span class="pill" id="statusLine">connecting…</span>
</header>
<main>
  <section class="card">
    <label for="task">任务</label>
    <textarea id="task" placeholder="例如：打开设置并进入关于手机"></textarea>
    <div class="row">
      <button class="primary" id="btnRun">开始</button>
      <button id="btnPause">暂停</button>
      <button id="btnResume">继续</button>
      <button class="danger" id="btnStop">停止</button>
    </div>
    <div id="confirm">
      <div style="margin-bottom:8px"><b>需要确认</b>：<span id="confirmReason"></span></div>
      <div class="row">
        <button class="primary" id="btnApprove">允许</button>
        <button class="warn" id="btnApproveAlways" title="批准本次并关闭后续敏感确认">允许全部（不再提示）</button>
        <button class="danger" id="btnDeny">拒绝</button>
      </div>
    </div>
    <label style="margin-top:12px;display:flex;align-items:center;gap:8px;cursor:pointer">
      <input type="checkbox" id="chkSkipSensitive"/> 允许全部敏感提示（下次不再确认）
    </label>
  </section>
  <section class="card">
    <label>日志</label>
    <div id="logs"></div>
  </section>
  <section class="card" style="grid-column:1 / -1">
    <label>AI 模型配置（OpenAI 兼容）</label>
    <div class="row" style="align-items:flex-end">
      <div style="flex:1;min-width:180px">
        <label for="vlmBase">API Base</label>
        <input id="vlmBase" placeholder="https://api.openai.com/v1"/>
      </div>
      <div style="flex:1;min-width:180px">
        <label for="vlmModel">Model</label>
        <input id="vlmModel" placeholder="gpt-6-astra"/>
      </div>
      <div style="width:110px">
        <label for="vlmTimeout">超时(秒)</label>
        <input id="vlmTimeout" type="number" min="10" max="300" value="90"/>
      </div>
    </div>
    <div style="margin-top:10px">
      <label for="vlmKey">API Key（留空则保持原值）</label>
      <input id="vlmKey" type="password" autocomplete="off" placeholder="sk-…"/>
      <div id="vlmKeyHint" style="color:var(--muted);font-size:12px;margin-top:4px"></div>
    </div>
    <div class="row">
      <button class="primary" id="btnSaveVlm">保存</button>
      <button id="btnTestVlm">测试连通 / 多模态</button>
      <span id="vlmTestResult" style="color:var(--muted);font-size:12px;align-self:center"></span>
    </div>
  </section>
</main>
<script>
let lastLogTs = 0;
let confirmId = null;
let vlmLoaded = false;
async function api(path, opts) {
  const r = await fetch(path, opts);
  const t = await r.text();
  try { return JSON.parse(t); } catch { return { ok:false, raw:t }; }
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
async function refresh() {
  try {
    const st = await api('/api/status');
    if (!st || st.ok === false && !st.session) {
      document.getElementById('statusLine').textContent = '无法连接 WebUI 后端';
      return;
    }
    const s = st.session || {};
    document.getElementById('statusLine').textContent =
      (s.running ? (s.paused ? '已暂停' : '运行中') : '空闲') +
      (s.task ? ' · ' + s.task : '') +
      (s.skip_sensitive_confirm ? ' · 敏感确认关闭' : '') +
      (st.health && st.health.code ? ' · ' + st.health.code : '');
    document.getElementById('btnRun').disabled = !!s.running;
    document.getElementById('btnPause').disabled = !s.running || s.paused;
    document.getElementById('btnResume').disabled = !s.running || !s.paused;
    document.getElementById('btnStop').disabled = !s.running;
    const chk = document.getElementById('chkSkipSensitive');
    if (chk && document.activeElement !== chk) {
      chk.checked = !!s.skip_sensitive_confirm;
    }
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
    document.getElementById('statusLine').textContent =
      '无法连接 WebUI（请点工具栏 AI 或运行 ai-agent/open_ui.sh）';
  }
}
document.getElementById('btnRun').onclick = async () => {
  const task = document.getElementById('task').value.trim();
  if (!task) return alert('请输入任务');
  document.getElementById('logs').innerHTML = '';
  lastLogTs = 0;
  await api('/api/run', { method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify({task}) });
  refresh();
};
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
async function loadVlm() {
  const v = await api('/api/vlm');
  if (!v || !v.ok) return;
  document.getElementById('vlmBase').value = v.api_base || '';
  document.getElementById('vlmModel').value = v.model || '';
  document.getElementById('vlmTimeout').value = v.timeout_sec || 60;
  document.getElementById('vlmKey').value = '';
  document.getElementById('vlmKey').placeholder = v.api_key_set ? ('已设置 ' + (v.api_key_masked || '')) : '未设置';
  document.getElementById('vlmKeyHint').textContent = v.api_key_set
    ? ('当前密钥：' + (v.api_key_masked || '****') + '（输入新值可覆盖）')
    : '尚未配置 API Key';
  vlmLoaded = true;
}
document.getElementById('btnSaveVlm').onclick = async () => {
  const body = {
    api_base: document.getElementById('vlmBase').value.trim(),
    model: document.getElementById('vlmModel').value.trim(),
    timeout_sec: Number(document.getElementById('vlmTimeout').value || 60),
  };
  const key = document.getElementById('vlmKey').value.trim();
  if (key) body.api_key = key;
  const r = await api('/api/vlm', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify(body)});
  document.getElementById('vlmTestResult').textContent = r.ok ? '已保存到 config.toml' : ('保存失败：' + (r.error || ''));
  document.getElementById('vlmKey').value = '';
  await loadVlm();
};
document.getElementById('btnTestVlm').onclick = async () => {
  document.getElementById('vlmTestResult').textContent = '测试中…';
  const body = {
    api_base: document.getElementById('vlmBase').value.trim(),
    model: document.getElementById('vlmModel').value.trim(),
    timeout_sec: Number(document.getElementById('vlmTimeout').value || 60),
  };
  const key = document.getElementById('vlmKey').value.trim();
  if (key) body.api_key = key;
  const r = await api('/api/vlm/test', {method:'POST', headers:{'Content-Type':'application/json'}, body: JSON.stringify(body)});
  if (r.ok && r.vision_ok) {
    document.getElementById('vlmTestResult').textContent =
      '可用 · 多模态通过 · ' + (r.vision_sample || r.text_sample || '');
  } else if (r.text_ok) {
    document.getElementById('vlmTestResult').textContent =
      '文本可用，但多模态失败：' + (r.error || '');
  } else {
    document.getElementById('vlmTestResult').textContent = '失败：' + (r.error || JSON.stringify(r));
  }
};
loadVlm();
setInterval(refresh, 800);
refresh();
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
):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: Any) -> None:
            return  # quiet

        def _json(self, code: int, obj: dict[str, Any]) -> None:
            data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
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
            if path == "/api/status":
                # Non-blocking: session always returns; health is cached/async.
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
) -> ThreadingHTTPServer:
    handler = make_handler(
        session,
        start_task,
        health_fn,
        get_vlm=get_vlm,
        set_vlm=set_vlm,
        test_vlm=test_vlm,
    )

    class ReusableServer(ThreadingHTTPServer):
        allow_reuse_address = True

    httpd = ReusableServer((host, port), handler)
    thread = threading.Thread(target=httpd.serve_forever, name="ai-webui", daemon=True)
    thread.start()
    return httpd
