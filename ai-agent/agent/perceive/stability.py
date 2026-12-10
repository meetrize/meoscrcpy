"""Wait until UI appears stable (frame hash and/or tree signature)."""

from __future__ import annotations

import hashlib
import time
from typing import Callable, Optional


def frame_hash(image_bytes: bytes) -> str:
    return hashlib.md5(image_bytes).hexdigest()[:12]


def wait_ui_stable(
    *,
    get_frame: Callable[[], bytes],
    get_tree_sig: Optional[Callable[[], str]] = None,
    stable_reads: int = 2,
    interval_ms: int = 200,
    timeout_ms: int = 3000,
    min_wait_ms: int = 100,
) -> dict:
    """
    Poll until consecutive observations match.

    Returns dict with ok, reason, waited_ms, frame_hash, tree_sig.
    """
    time.sleep(min_wait_ms / 1000.0)
    deadline = time.time() + timeout_ms / 1000.0
    last_fh: str | None = None
    last_ts: str | None = None
    streak = 0
    waited = min_wait_ms

    while time.time() < deadline:
        fh = frame_hash(get_frame())
        ts = get_tree_sig() if get_tree_sig else None

        same = fh == last_fh and (ts is None or ts == last_ts)
        if same:
            streak += 1
        else:
            streak = 1
            last_fh = fh
            last_ts = ts

        if streak >= stable_reads:
            return {
                "ok": True,
                "reason": "stable",
                "waited_ms": waited,
                "frame_hash": fh,
                "tree_sig": ts,
            }

        time.sleep(interval_ms / 1000.0)
        waited += interval_ms

    return {
        "ok": False,
        "reason": "timeout",
        "waited_ms": waited,
        "frame_hash": last_fh,
        "tree_sig": last_ts,
    }
