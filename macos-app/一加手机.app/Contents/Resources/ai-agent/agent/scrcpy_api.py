"""HTTP client for scrcpy --ai-api (see doc/ai/api.md)."""

from __future__ import annotations

import json
from dataclasses import dataclass
from typing import Any, Optional

import requests


@dataclass
class ScrcpyApi:
    base_url: str = "http://127.0.0.1:27184"
    token: str = ""
    timeout: float = 2.0

    def _headers(self) -> dict[str, str]:
        h = {"Content-Type": "application/json; charset=utf-8"}
        if self.token:
            h["Authorization"] = f"Bearer {self.token}"
        return h

    def _url(self, path: str) -> str:
        return self.base_url.rstrip("/") + path

    def _post_json(
        self, path: str, body: dict[str, Any], *, timeout: float | None = None
    ) -> dict[str, Any]:
        # ensure_ascii=False so Chinese is UTF-8, not \\uXXXX (AI API parser).
        data = json.dumps(body, ensure_ascii=False).encode("utf-8")
        r = requests.post(
            self._url(path),
            headers=self._headers(),
            data=data,
            timeout=self.timeout if timeout is None else timeout,
        )
        r.raise_for_status()
        return r.json()

    def status(self) -> dict[str, Any]:
        r = requests.get(
            self._url("/v1/status"), headers=self._headers(), timeout=self.timeout
        )
        r.raise_for_status()
        return r.json()

    def fetch_frame(
        self,
        wait_new: bool = False,
        since_seq: int = 0,
        timeout_ms: int = 5000,
    ) -> tuple[bytes, dict[str, Any]]:
        params = {
            "wait_new": "1" if wait_new else "0",
            "since_seq": str(since_seq),
            "timeout_ms": str(timeout_ms),
        }
        r = requests.get(
            self._url("/v1/frame.jpg"),
            headers=self._headers(),
            params=params,
            timeout=max(self.timeout, timeout_ms / 1000 + 1),
        )
        r.raise_for_status()
        meta = {
            "seq": int(r.headers.get("X-Frame-Seq") or 0),
            "width": int(r.headers.get("X-Frame-Width") or 0),
            "height": int(r.headers.get("X-Frame-Height") or 0),
            "ts": r.headers.get("X-Frame-Ts") or "",
        }
        return r.content, meta

    def frame_jpeg(
        self,
        wait_new: bool = False,
        since_seq: int = 0,
        timeout_ms: int = 5000,
    ) -> bytes:
        data, _meta = self.fetch_frame(
            wait_new=wait_new, since_seq=since_seq, timeout_ms=timeout_ms
        )
        return data

    def tap(self, x: int, y: int, duration_ms: int = 0) -> dict[str, Any]:
        return self._post_json(
            "/v1/input/tap", {"x": x, "y": y, "duration_ms": duration_ms}
        )

    def swipe(
        self,
        x1: int,
        y1: int,
        x2: int,
        y2: int,
        duration_ms: int = 300,
    ) -> dict[str, Any]:
        return self._post_json(
            "/v1/input/swipe",
            {
                "x1": x1,
                "y1": y1,
                "x2": x2,
                "y2": y2,
                "duration_ms": duration_ms,
            },
            timeout=max(self.timeout, duration_ms / 1000 + 2),
        )

    def touch(self, action: str, x: int, y: int) -> dict[str, Any]:
        return self._post_json(
            "/v1/input/touch", {"action": action, "x": x, "y": y}
        )

    def key(self, keycode: str | int) -> dict[str, Any]:
        return self._post_json("/v1/input/key", {"keycode": keycode})

    def text(self, text: str) -> dict[str, Any]:
        return self._post_json("/v1/input/text", {"text": text})

    def back(self) -> dict[str, Any]:
        return self._post_json("/v1/input/back", {})

    def home(self) -> dict[str, Any]:
        return self._post_json("/v1/input/home", {})

    def rotate(self) -> dict[str, Any]:
        return self._post_json("/v1/input/rotate", {})

    def notification(self, action: str = "expand") -> dict[str, Any]:
        return self._post_json("/v1/input/notification", {"action": action})

    def start_app(self, name: Optional[str] = None, package: Optional[str] = None) -> dict[str, Any]:
        body: dict[str, str] = {}
        if name:
            body["name"] = name
        if package:
            body["package"] = package
        return self._post_json("/v1/app/start", body)
