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

    # 1) scrcpy / backend inject text
    try:
        backend.text(text)
        return {"ok": True, "method": "scrcpy_text"}
    except Exception as e:
        scrcpy_err = str(e)

    # 2) uiautomator2 fast input IME
    if tree_client is not None:
        try:
            if getattr(tree_client, "available", False) and tree_client.set_text_on_focused(
                text, clear=True
            ):
                return {"ok": True, "method": "u2_ime"}
        except Exception:
            pass

    # 3) ASCII via adb shell input text
    if _is_mostly_ascii(text):
        escaped = text.replace(" ", "%s").replace("'", "\\'")
        r = _adb(serial, "shell", "input", "text", escaped)
        if r.returncode == 0:
            return {"ok": True, "method": "adb_input_text"}

    # 4) Clipboard + paste keyevent (KEYCODE_PASTE=279, or Ctrl-V via chord — use paste)
    # Set clipboard through service (best-effort, OEM dependent)
    # Fallback: use cmd clipboard on newer Android
    r = _adb(serial, "shell", "cmd", "clipboard", "set-text", text)
    if r.returncode != 0:
        # older: service call is unreliable; try am broadcast for ADB Keyboard style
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

    return {
        "ok": False,
        "method": "failed",
        "error": scrcpy_err if "scrcpy_err" in locals() else "all strategies failed",
    }
