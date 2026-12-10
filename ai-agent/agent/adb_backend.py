"""Phase 0 fallback: screencap + adb shell input (slower than scrcpy API)."""

from __future__ import annotations

import subprocess
import tempfile
from pathlib import Path


class AdbBackend:
    def __init__(self, serial: str | None = None) -> None:
        self.serial = serial

    def _adb(self, *args: str) -> subprocess.CompletedProcess[bytes]:
        cmd = ["adb"]
        if self.serial:
            cmd += ["-s", self.serial]
        cmd += list(args)
        return subprocess.run(cmd, capture_output=True, check=False)

    def status(self) -> dict:
        r = self._adb("get-serialno")
        serial = r.stdout.decode().strip() if r.returncode == 0 else ""
        return {
            "ok": r.returncode == 0,
            "serial": serial,
            "control": True,
            "video": True,
            "backend": "adb",
            "api_version": 0,
        }

    def frame_jpeg(self) -> bytes:
        # PNG from device; callers expecting JPEG can still open via PIL later.
        # For Phase 0 we return PNG bytes and name it carefully in CLI.
        r = self._adb("exec-out", "screencap", "-p")
        if r.returncode != 0 or not r.stdout:
            raise RuntimeError(r.stderr.decode() or "screencap failed")
        return r.stdout

    def tap(self, x: int, y: int, duration_ms: int = 0) -> dict:
        if duration_ms > 0:
            # adb swipe in place approximates long-press
            self._adb(
                "shell",
                "input",
                "swipe",
                str(x),
                str(y),
                str(x),
                str(y),
                str(duration_ms),
            )
        else:
            self._adb("shell", "input", "tap", str(x), str(y))
        return {"ok": True}

    def swipe(
        self, x1: int, y1: int, x2: int, y2: int, duration_ms: int = 300
    ) -> dict:
        self._adb(
            "shell",
            "input",
            "swipe",
            str(x1),
            str(y1),
            str(x2),
            str(y2),
            str(duration_ms),
        )
        return {"ok": True}

    def text(self, text: str) -> dict:
        # Spaces must be escaped for adb input text
        escaped = text.replace(" ", "%s")
        self._adb("shell", "input", "text", escaped)
        return {"ok": True}

    def key(self, keycode: str | int) -> dict:
        self._adb("shell", "input", "keyevent", str(keycode))
        return {"ok": True}

    def back(self) -> dict:
        return self.key("KEYCODE_BACK")

    def home(self) -> dict:
        return self.key("KEYCODE_HOME")

    def save_frame(self, path: Path) -> Path:
        data = self.frame_jpeg()
        path.write_bytes(data)
        return path


def smoke_tap_center(serial: str | None = None) -> None:
    """Grab screen via tempfile path then tap approximate center using wm size."""
    b = AdbBackend(serial)
    r = b._adb("shell", "wm", "size")
    # Physical size: 1080x2400
    out = r.stdout.decode()
    w, h = 1080, 2400
    for line in out.splitlines():
        if "Physical size" in line or "Override size" in line:
            part = line.split(":")[-1].strip()
            if "x" in part:
                w, h = map(int, part.split("x"))
    print(f"device size {w}x{h}, tapping center")
    b.tap(w // 2, h // 2)
    with tempfile.NamedTemporaryFile(suffix=".png", delete=False) as f:
        path = Path(f.name)
    b.save_frame(path)
    print(f"saved frame to {path}")
