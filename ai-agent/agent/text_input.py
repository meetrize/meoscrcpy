"""Text input cascade: scrcpy INJECT_TEXT → u2 IME → adb input / clipboard paste."""

from __future__ import annotations

import subprocess
from typing import Any, Optional, Protocol


class TextCapable(Protocol):
    def text(self, text: str) -> dict: ...


def _adb(serial: str | None, *args: str) -> subprocess.CompletedProcess[str]:
    cmd = ["adb"]
    if serial:
        cmd += ["-s", serial]
    cmd += list(args)
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def _is_mostly_ascii(s: str) -> bool:
    return all(ord(c) < 128 for c in s)


def type_text(
    backend: TextCapable,
    text: str,
    *,
    serial: str | None = None,
    tree_client: Any = None,
) -> dict[str, Any]:
    """
    Try multiple strategies; return {ok, method, error?}.
    """
    if not text:
        return {"ok": True, "method": "empty"}

    scrcpy_err = ""
    # Non-ASCII (e.g. Chinese): prefer u2 IME / clipboard; scrcpy text as fallback.
    prefer_ime = not _is_mostly_ascii(text)

    def _try_u2() -> dict[str, Any] | None:
        if tree_client is None:
            return None
        try:
            if getattr(tree_client, "available", False) and tree_client.set_text_on_focused(
                text, clear=True
            ):
                return {"ok": True, "method": "u2_ime"}
        except Exception:
            return None
        return None

    def _try_scrcpy() -> dict[str, Any] | None:
        nonlocal scrcpy_err
        try:
            backend.text(text)
            return {"ok": True, "method": "scrcpy_text"}
        except Exception as e:
            scrcpy_err = str(e)
            return None

    def _try_clipboard() -> dict[str, Any] | None:
        r = _adb(serial, "shell", "cmd", "clipboard", "set-text", text)
        if r.returncode != 0:
            r = _adb(
                serial,
                "shell",
                "am",
                "broadcast",
                "-a",
                "ADB_INPUT_TEXT",
                "--es",
                "msg",
                text,
            )
        paste = _adb(serial, "shell", "input", "keyevent", "279")
        if paste.returncode == 0:
            return {"ok": True, "method": "clipboard_paste"}
        return None

    order = (
        (_try_u2, _try_clipboard, _try_scrcpy)
        if prefer_ime
        else (_try_scrcpy, _try_u2)
    )
    for fn in order:
        result = fn()
        if result:
            return result

    # ASCII via adb shell input text
    if _is_mostly_ascii(text):
        escaped = text.replace(" ", "%s").replace("'", "\\'")
        r = _adb(serial, "shell", "input", "text", escaped)
        if r.returncode == 0:
            return {"ok": True, "method": "adb_input_text"}

    if not prefer_ime:
        result = _try_clipboard()
        if result:
            return result

    return {
        "ok": False,
        "method": "failed",
        "error": scrcpy_err or "all strategies failed",
    }
