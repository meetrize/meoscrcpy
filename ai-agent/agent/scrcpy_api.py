"""HTTP client for scrcpy --ai-api (see doc/ai/api.md)."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Optional

import requests


@dataclass
class ScrcpyApi:
    base_url: str = "http://127.0.0.1:27184"
    token: str = ""
    timeout: float = 2.0

    def _headers(self) -> dict[str, str]:
        h = {"Content-Type": "application/json"}
        if self.token:
            h["Authorization"] = f"Bearer {self.token}"
        return h

    def _url(self, path: str) -> str:
        return self.base_url.rstrip("/") + path

    def status(self) -> dict[str, Any]:
        r = requests.get(
            self._url("/v1/status"), headers=self._headers(), timeout=self.timeout
        )
        r.raise_for_status()
        return r.json()

    def frame_jpeg(
        self,
        wait_new: bool = False,
        since_seq: int = 0,
        timeout_ms: int = 5000,
    ) -> bytes:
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
        return r.content

    def tap(self, x: int, y: int, duration_ms: int = 0) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/tap"),
            headers=self._headers(),
            json={"x": x, "y": y, "duration_ms": duration_ms},
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()

    def swipe(
        self,
        x1: int,
        y1: int,
        x2: int,
        y2: int,
        duration_ms: int = 300,
    ) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/swipe"),
            headers=self._headers(),
            json={
                "x1": x1,
                "y1": y1,
                "x2": x2,
                "y2": y2,
                "duration_ms": duration_ms,
            },
            timeout=max(self.timeout, duration_ms / 1000 + 2),
        )
        r.raise_for_status()
        return r.json()

    def touch(self, action: str, x: int, y: int) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/touch"),
            headers=self._headers(),
            json={"action": action, "x": x, "y": y},
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()

    def key(self, keycode: str | int) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/key"),
            headers=self._headers(),
            json={"keycode": keycode},
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()

    def text(self, text: str) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/text"),
            headers=self._headers(),
            json={"text": text},
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()

    def back(self) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/back"), headers=self._headers(), json={}, timeout=self.timeout
        )
        r.raise_for_status()
        return r.json()

    def home(self) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/home"), headers=self._headers(), json={}, timeout=self.timeout
        )
        r.raise_for_status()
        return r.json()

    def rotate(self) -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/rotate"),
            headers=self._headers(),
            json={},
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()

    def notification(self, action: str = "expand") -> dict[str, Any]:
        r = requests.post(
            self._url("/v1/input/notification"),
            headers=self._headers(),
            json={"action": action},
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()

    def start_app(self, name: Optional[str] = None, package: Optional[str] = None) -> dict[str, Any]:
        body: dict[str, str] = {}
        if name:
            body["name"] = name
        if package:
            body["package"] = package
        r = requests.post(
            self._url("/v1/app/start"),
            headers=self._headers(),
            json=body,
            timeout=self.timeout,
        )
        r.raise_for_status()
        return r.json()
