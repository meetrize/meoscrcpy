"""Quick connectivity / multimodal probe for OpenAI-compatible VLM endpoints."""

from __future__ import annotations

import base64
import io
from typing import Any

import requests


def _probe_png() -> bytes:
    """64x64 dark canvas with a solid red circle — easier for VLMs than 1x1."""
    try:
        from PIL import Image, ImageDraw

        img = Image.new("RGB", (64, 64), (20, 20, 40))
        ImageDraw.Draw(img).ellipse((16, 16, 48, 48), fill=(220, 40, 40))
        buf = io.BytesIO()
        img.save(buf, format="PNG")
        return buf.getvalue()
    except Exception:
        # Fallback 1x1 red PNG
        return base64.b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="
        )


def probe_vlm(
    *,
    api_base: str,
    api_key: str,
    model: str,
    timeout_sec: float = 60.0,
) -> dict[str, Any]:
    if not (api_base or "").strip():
        return {"ok": False, "error": "api_base is empty"}
    if not (api_key or "").strip():
        return {"ok": False, "error": "api_key is empty"}
    if not (model or "").strip():
        return {"ok": False, "error": "model is empty"}

    url = api_base.rstrip("/") + "/chat/completions"
    headers = {
        "Authorization": f"Bearer {api_key}",
        "Content-Type": "application/json",
    }
    out: dict[str, Any] = {
        "ok": False,
        "text_ok": False,
        "vision_ok": False,
        "model": model,
        "api_base": api_base.rstrip("/"),
    }

    try:
        r = requests.post(
            url,
            headers=headers,
            json={
                "model": model,
                "temperature": 0,
                "messages": [{"role": "user", "content": "Reply with exactly: OK"}],
            },
            timeout=timeout_sec,
        )
        out["text_status"] = r.status_code
        if not r.ok:
            out["error"] = f"text probe HTTP {r.status_code}: {r.text[:300]}"
            return out
        text = ((r.json().get("choices") or [{}])[0].get("message") or {}).get("content") or ""
        out["text_ok"] = True
        out["text_sample"] = str(text)[:120]
    except Exception as e:
        out["error"] = f"text probe failed: {e}"
        return out

    try:
        b64 = base64.b64encode(_probe_png()).decode("ascii")
        r2 = requests.post(
            url,
            headers=headers,
            json={
                "model": model,
                "temperature": 0,
                "messages": [
                    {
                        "role": "user",
                        "content": [
                            {
                                "type": "text",
                                "text": "What is the main shape and color? Answer in 5 words or fewer.",
                            },
                            {
                                "type": "image_url",
                                "image_url": {"url": f"data:image/png;base64,{b64}"},
                            },
                        ],
                    }
                ],
            },
            timeout=timeout_sec,
        )
        out["vision_status"] = r2.status_code
        if not r2.ok:
            out["error"] = f"vision probe HTTP {r2.status_code}: {r2.text[:300]}"
            out["ok"] = False
            return out
        vision = str(
            ((r2.json().get("choices") or [{}])[0].get("message") or {}).get("content")
            or ""
        )
        out["vision_sample"] = vision[:120]
        low = vision.lower()
        rejected = any(
            s in low
            for s in (
                "attach the image",
                "no image",
                "cannot see",
                "can't see",
                "没有图",
                "看不到",
                "未提供图片",
            )
        )
        if rejected or not vision.strip():
            out["vision_ok"] = False
            out["multimodal"] = False
            out["ok"] = False
            out["error"] = f"model did not consume image: {vision[:160]}"
            return out
        out["vision_ok"] = True
        out["ok"] = True
        out["multimodal"] = True
        return out
    except Exception as e:
        out["error"] = f"vision probe failed: {e}"
        out["ok"] = False
        return out
