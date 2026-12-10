"""Runnable agent session with pause/stop, logging, and confirm prompts."""

from __future__ import annotations

import json
import threading
import time
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Deque, Optional

DEFAULT_PREFS_PATH = Path(__file__).resolve().parent.parent / "runs" / "safety_prefs.json"


@dataclass
class LogEvent:
    ts: float
    level: str
    message: str


@dataclass
class ConfirmRequest:
    id: int
    reason: str
    action: dict[str, Any]
    event: threading.Event = field(default_factory=threading.Event)
    approved: bool = False


def load_skip_sensitive_confirm(path: Path | None = None) -> bool:
    p = path or DEFAULT_PREFS_PATH
    try:
        if p.is_file():
            data = json.loads(p.read_text(encoding="utf-8"))
            return bool(data.get("skip_sensitive_confirm", False))
    except Exception:
        pass
    return False


def save_skip_sensitive_confirm(enabled: bool, path: Path | None = None) -> None:
    p = path or DEFAULT_PREFS_PATH
    try:
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(
            json.dumps({"skip_sensitive_confirm": bool(enabled)}, ensure_ascii=False, indent=2)
            + "\n",
            encoding="utf-8",
        )
    except Exception:
        pass


class AgentSession:
    def __init__(self, *, skip_sensitive_confirm: bool | None = None) -> None:
        self._lock = threading.Lock()
        self._pause = threading.Event()
        self._pause.set()  # not paused
        self._stop = threading.Event()
        self._running = False
        self._task = ""
        self._logs: Deque[LogEvent] = deque(maxlen=500)
        self._confirm: Optional[ConfirmRequest] = None
        self._confirm_id = 0
        self._result: Optional[bool] = None
        self._thread: Optional[threading.Thread] = None
        self.on_log: Optional[Callable[[LogEvent], None]] = None
        if skip_sensitive_confirm is None:
            skip_sensitive_confirm = load_skip_sensitive_confirm()
        self._skip_sensitive_confirm = bool(skip_sensitive_confirm)

    # --- control ---
    def pause(self) -> None:
        self._pause.clear()
        self.log("info", "paused")

    def resume(self) -> None:
        self._pause.set()
        self.log("info", "resumed")

    def stop(self) -> None:
        self._stop.set()
        self._pause.set()
        # Auto-deny pending confirm
        with self._lock:
            if self._confirm and not self._confirm.event.is_set():
                self._confirm.approved = False
                self._confirm.event.set()
        self.log("warn", "stop requested")

    def wait_if_paused(self) -> bool:
        """Block while paused. Return False if stop requested."""
        while not self._pause.is_set():
            if self._stop.is_set():
                return False
            time.sleep(0.05)
        return not self._stop.is_set()

    def should_stop(self) -> bool:
        return self._stop.is_set()

    # --- logging / confirm ---
    def log(self, level: str, message: str) -> None:
        ev = LogEvent(ts=time.time(), level=level, message=message)
        with self._lock:
            self._logs.append(ev)
        if self.on_log:
            try:
                self.on_log(ev)
            except Exception:
                pass

    def logs_since(self, after_ts: float = 0.0) -> list[dict[str, Any]]:
        with self._lock:
            return [
                {"ts": e.ts, "level": e.level, "message": e.message}
                for e in self._logs
                if e.ts > after_ts
            ]

    def request_confirm(self, reason: str, action: dict[str, Any], timeout_sec: float = 120.0) -> bool:
        with self._lock:
            self._confirm_id += 1
            req = ConfirmRequest(id=self._confirm_id, reason=reason, action=dict(action))
            self._confirm = req
        self.log("warn", f"confirm required: {reason}")
        ok = req.event.wait(timeout=timeout_sec)
        with self._lock:
            if self._confirm is req:
                self._confirm = None
        if not ok:
            self.log("warn", "confirm timed out → denied")
            return False
        return req.approved

    def answer_confirm(
        self, request_id: int, approved: bool, *, always: bool = False
    ) -> bool:
        if always and approved:
            self.set_skip_sensitive_confirm(True)
        with self._lock:
            req = self._confirm
            if not req or req.id != request_id:
                return False
            req.approved = approved
            req.event.set()
            return True

    @property
    def skip_sensitive_confirm(self) -> bool:
        with self._lock:
            return self._skip_sensitive_confirm

    def set_skip_sensitive_confirm(self, enabled: bool, *, persist: bool = True) -> None:
        with self._lock:
            self._skip_sensitive_confirm = bool(enabled)
        if persist:
            save_skip_sensitive_confirm(bool(enabled))
        self.log(
            "info",
            "敏感确认已关闭（允许全部）" if enabled else "敏感确认已重新开启",
        )

    def pending_confirm(self) -> Optional[dict[str, Any]]:
        with self._lock:
            req = self._confirm
            if not req or req.event.is_set():
                return None
            return {"id": req.id, "reason": req.reason, "action": req.action}

    # --- status ---
    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            req = self._confirm
            confirm = None
            if req and not req.event.is_set():
                confirm = {"id": req.id, "reason": req.reason, "action": req.action}
            return {
                "running": self._running,
                "paused": not self._pause.is_set(),
                "stop_requested": self._stop.is_set(),
                "task": self._task,
                "result": self._result,
                "confirm": confirm,
                "skip_sensitive_confirm": self._skip_sensitive_confirm,
            }

    def start_thread(self, target: Callable[[], None], task: str) -> bool:
        with self._lock:
            if self._running:
                return False
            self._running = True
            self._task = task
            self._result = None
            self._stop.clear()
            self._pause.set()
            self._logs.clear()
            self._confirm = None

        def wrapper() -> None:
            try:
                target()
            finally:
                with self._lock:
                    self._running = False

        self._thread = threading.Thread(target=wrapper, name="ai-agent-session", daemon=True)
        self._thread.start()
        return True

    def set_result(self, ok: bool) -> None:
        with self._lock:
            self._result = ok
