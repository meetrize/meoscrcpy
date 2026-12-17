"""Scrcpy AI API / device health checks."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Optional


@dataclass
class HealthReport:
    ok: bool
    code: str
    message: str
    status: dict[str, Any] | None = None


def check_backend(backend: Any, *, require_control: bool = True, require_frame: bool = True) -> HealthReport:
    try:
        status = backend.status()
    except Exception as e:
        return HealthReport(
            False,
            "DISCONNECTED",
            f"cannot reach device/API: {e}",
        )

    if not isinstance(status, dict) or not status.get("ok", True):
        return HealthReport(False, "BAD_STATUS", "status response not ok", status)

    if require_control and not status.get("control", False):
        return HealthReport(
            False,
            "NO_CONTROL",
            "control is disabled (start scrcpy without --no-control)",
            status,
        )

    frame = status.get("frame")
    if require_frame:
        if not frame or not frame.get("width") or not frame.get("height"):
            # Try one frame fetch
            try:
                data = backend.frame_jpeg()
                if not data:
                    return HealthReport(False, "NO_FRAME", "no video frame yet", status)
            except Exception as e:
                return HealthReport(False, "NO_FRAME", f"frame fetch failed: {e}", status)

    return HealthReport(True, "ok", "healthy", status)


def format_health(report: HealthReport) -> str:
    return f"[{report.code}] {report.message}"
