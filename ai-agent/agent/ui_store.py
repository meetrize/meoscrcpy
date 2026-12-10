"""Persist WebUI AI profiles and preset prompts (gitignored under runs/)."""

from __future__ import annotations

import json
import threading
import time
import uuid
from pathlib import Path
from typing import Any

from .config import mask_secret

STORE_PATH = Path(__file__).resolve().parent.parent / "runs" / "ui_store.json"
_lock = threading.Lock()


def _blank() -> dict[str, Any]:
    return {"active_profile_id": "", "profiles": [], "prompts": []}


def _new_id(prefix: str) -> str:
    return f"{prefix}_{uuid.uuid4().hex[:10]}"


def load_store(path: Path | None = None) -> dict[str, Any]:
    p = path or STORE_PATH
    with _lock:
        if not p.is_file():
            return _blank()
        try:
            data = json.loads(p.read_text(encoding="utf-8"))
        except Exception:
            return _blank()
        if not isinstance(data, dict):
            return _blank()
        data.setdefault("active_profile_id", "")
        data.setdefault("profiles", [])
        data.setdefault("prompts", [])
        if not isinstance(data["profiles"], list):
            data["profiles"] = []
        if not isinstance(data["prompts"], list):
            data["prompts"] = []
        return data


def save_store(data: dict[str, Any], path: Path | None = None) -> Path:
    p = path or STORE_PATH
    with _lock:
        p.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "active_profile_id": data.get("active_profile_id") or "",
            "profiles": data.get("profiles") or [],
            "prompts": data.get("prompts") or [],
        }
        p.write_text(
            json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
        return p.resolve()


def ensure_seeded_from_vlm(cfg: dict[str, Any]) -> dict[str, Any]:
    """If no profiles yet, seed one from cfg[vlm] (e.g. current DeepSeek)."""
    store = load_store()
    if store["profiles"]:
        return store
    vlm = dict(cfg.get("vlm") or {})
    pid = _new_id("p")
    name = str(vlm.get("model") or "默认模型")
    if "deepseek" in name.lower() or "deepseek" in str(vlm.get("api_base") or "").lower():
        name = "DeepSeek"
    store["profiles"] = [
        {
            "id": pid,
            "name": name,
            "api_base": str(vlm.get("api_base") or "").rstrip("/"),
            "api_key": str(vlm.get("api_key") or ""),
            "model": str(vlm.get("model") or ""),
            "timeout_sec": int(vlm.get("timeout_sec") or 60),
        }
    ]
    store["active_profile_id"] = pid
    if not store["prompts"]:
        store["prompts"] = [
            {
                "id": _new_id("t"),
                "title": "打开设置",
                "text": "打开设置，进入「我的设备」",
                "created_at": time.time(),
            },
            {
                "id": _new_id("t"),
                "title": "悠然采集",
                "text": "打开悠然众包采集，点击“采集-润和创智中心”",
                "created_at": time.time(),
            },
        ]
    save_store(store)
    return store


def apply_active_profile(cfg: dict[str, Any], store: dict[str, Any] | None = None) -> dict[str, Any]:
    store = store or load_store()
    active = store.get("active_profile_id") or ""
    profiles = store.get("profiles") or []
    profile = next((p for p in profiles if p.get("id") == active), None)
    if profile is None and profiles:
        profile = profiles[0]
        store["active_profile_id"] = profile.get("id") or ""
        save_store(store)
    if not profile:
        return cfg
    cfg.setdefault("vlm", {})
    cfg["vlm"]["api_base"] = str(profile.get("api_base") or "").rstrip("/")
    cfg["vlm"]["api_key"] = str(profile.get("api_key") or "")
    cfg["vlm"]["model"] = str(profile.get("model") or "")
    cfg["vlm"]["timeout_sec"] = int(profile.get("timeout_sec") or 60)
    return cfg


def public_profiles(store: dict[str, Any] | None = None) -> dict[str, Any]:
    store = store or load_store()
    items = []
    for p in store.get("profiles") or []:
        key = str(p.get("api_key") or "")
        items.append(
            {
                "id": p.get("id") or "",
                "name": p.get("name") or "",
                "api_base": p.get("api_base") or "",
                "model": p.get("model") or "",
                "timeout_sec": int(p.get("timeout_sec") or 60),
                "api_key_set": bool(key.strip()),
                "api_key_masked": mask_secret(key),
                "active": (p.get("id") or "") == (store.get("active_profile_id") or ""),
            }
        )
    return {
        "ok": True,
        "active_profile_id": store.get("active_profile_id") or "",
        "profiles": items,
    }


def public_prompts(store: dict[str, Any] | None = None) -> dict[str, Any]:
    store = store or load_store()
    prompts = []
    for t in store.get("prompts") or []:
        prompts.append(
            {
                "id": t.get("id") or "",
                "title": t.get("title") or "",
                "text": t.get("text") or "",
                "created_at": float(t.get("created_at") or 0),
            }
        )
    prompts.sort(key=lambda x: (-x["created_at"], x["title"]))
    return {"ok": True, "prompts": prompts}


def upsert_profile(body: dict[str, Any]) -> dict[str, Any]:
    store = load_store()
    profiles: list[dict[str, Any]] = list(store.get("profiles") or [])
    pid = str(body.get("id") or "").strip()
    name = str(body.get("name") or "").strip() or "未命名"
    api_base = str(body.get("api_base") or "").strip().rstrip("/")
    model = str(body.get("model") or "").strip()
    try:
        timeout_sec = max(10, int(body.get("timeout_sec") or 60))
    except (TypeError, ValueError):
        return {"ok": False, "error": "invalid timeout_sec"}

    existing = next((p for p in profiles if p.get("id") == pid), None) if pid else None
    if existing is None:
        pid = _new_id("p")
        profile = {
            "id": pid,
            "name": name,
            "api_base": api_base,
            "api_key": str(body.get("api_key") or "").strip(),
            "model": model,
            "timeout_sec": timeout_sec,
        }
        profiles.append(profile)
        if not store.get("active_profile_id"):
            store["active_profile_id"] = pid
    else:
        existing["name"] = name
        existing["api_base"] = api_base
        existing["model"] = model
        existing["timeout_sec"] = timeout_sec
        key = body.get("api_key")
        if key is not None and str(key).strip():
            existing["api_key"] = str(key).strip()
        profile = existing

    store["profiles"] = profiles
    save_store(store)
    return {"ok": True, **public_profiles(store), "saved_id": pid}


def delete_profile(profile_id: str) -> dict[str, Any]:
    store = load_store()
    pid = (profile_id or "").strip()
    profiles = [p for p in (store.get("profiles") or []) if p.get("id") != pid]
    if not profiles and store.get("profiles"):
        return {"ok": False, "error": "至少保留一个 AI 配置"}
    store["profiles"] = profiles
    if store.get("active_profile_id") == pid:
        store["active_profile_id"] = (profiles[0].get("id") if profiles else "") or ""
    save_store(store)
    return {"ok": True, **public_profiles(store)}


def select_profile(profile_id: str) -> dict[str, Any]:
    store = load_store()
    pid = (profile_id or "").strip()
    if not any(p.get("id") == pid for p in (store.get("profiles") or [])):
        return {"ok": False, "error": "profile not found"}
    store["active_profile_id"] = pid
    save_store(store)
    return {"ok": True, **public_profiles(store)}


def upsert_prompt(body: dict[str, Any]) -> dict[str, Any]:
    store = load_store()
    prompts: list[dict[str, Any]] = list(store.get("prompts") or [])
    tid = str(body.get("id") or "").strip()
    title = str(body.get("title") or "").strip() or "未命名"
    text = str(body.get("text") or "").strip()
    if not text:
        return {"ok": False, "error": "提示词内容不能为空"}
    existing = next((t for t in prompts if t.get("id") == tid), None) if tid else None
    if existing is None:
        prompts.append(
            {
                "id": _new_id("t"),
                "title": title,
                "text": text,
                "created_at": time.time(),
            }
        )
    else:
        existing["title"] = title
        existing["text"] = text
    store["prompts"] = prompts
    save_store(store)
    return {"ok": True, **public_prompts(store)}


def delete_prompt(prompt_id: str) -> dict[str, Any]:
    store = load_store()
    tid = (prompt_id or "").strip()
    store["prompts"] = [t for t in (store.get("prompts") or []) if t.get("id") != tid]
    save_store(store)
    return {"ok": True, **public_prompts(store)}
