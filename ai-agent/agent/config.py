from __future__ import annotations

import sys
from pathlib import Path
from typing import Any

if sys.version_info >= (3, 11):
    import tomllib
else:
    import tomli as tomllib


CONFIG_PATH = Path(__file__).resolve().parent.parent / "config.toml"

DEFAULTS: dict[str, Any] = {
    "scrcpy": {
        "base_url": "http://127.0.0.1:27184",
        "token": "",
    },
    "agent": {
        "max_steps": 20,
        "action_delay_ms": 400,
        "backend": "scrcpy",
        "runs_dir": "runs",
        "serial": "",
    },
    "perceive": {
        "mode": "hybrid",
        "enable_tree": True,
        "enable_ocr": True,
        "wait_stable": True,
        "stable_timeout_ms": 3000,
    },
    "safety": {
        "enabled": True,
        "auto_confirm": False,
        "min_interval_ms": 150,
        "package_allowlist": [],
        "package_blocklist": [],
    },
    "webui": {
        "host": "127.0.0.1",
        "port": 8765,
        "port_tries": 20,
    },
    "vlm": {
        "api_base": "https://api.openai.com/v1",
        "api_key": "",
        "model": "gpt-4o-mini",
        "timeout_sec": 60,
    },
}


def _blank_config() -> dict[str, Any]:
    cfg = {k: dict(v) if not isinstance(v, list) else list(v) for k, v in DEFAULTS.items()}
    # deep-ish copy for nested lists
    cfg["safety"] = dict(DEFAULTS["safety"])
    cfg["safety"]["package_allowlist"] = list(DEFAULTS["safety"]["package_allowlist"])
    cfg["safety"]["package_blocklist"] = list(DEFAULTS["safety"]["package_blocklist"])
    return cfg


def resolve_config_path(path: Path | None = None) -> Path:
    if path:
        return path
    cwd = Path("config.toml")
    if cwd.is_file():
        return cwd.resolve()
    return CONFIG_PATH


def load_config(path: Path | None = None) -> dict[str, Any]:
    cfg = _blank_config()
    candidates = []
    if path:
        candidates.append(path)
    candidates.append(Path("config.toml"))
    candidates.append(CONFIG_PATH)

    for p in candidates:
        if p.is_file():
            data = tomllib.loads(p.read_text(encoding="utf-8"))
            for section, values in data.items():
                if section in cfg and isinstance(values, dict):
                    cfg[section].update(values)
                elif section not in cfg and isinstance(values, dict):
                    cfg[section] = dict(values)
            cfg["_path"] = str(p.resolve())
            break
    else:
        cfg["_path"] = str(CONFIG_PATH)
    return cfg


def _toml_escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def _toml_value(value: Any) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int) and not isinstance(value, bool):
        return str(value)
    if isinstance(value, float):
        return str(value)
    if isinstance(value, list):
        inner = ", ".join(_toml_value(v) for v in value)
        return f"[{inner}]"
    return f'"{_toml_escape(str(value))}"'


def save_config(cfg: dict[str, Any], path: Path | None = None) -> Path:
    """Persist known sections to config.toml (keeps api_key local; file is gitignored)."""
    out = path or Path(cfg.get("_path") or CONFIG_PATH)
    sections = ("scrcpy", "agent", "perceive", "safety", "webui", "vlm")
    lines: list[str] = []
    for section in sections:
        values = cfg.get(section) or {}
        if not isinstance(values, dict):
            continue
        lines.append(f"[{section}]")
        for key, value in values.items():
            lines.append(f"{key} = {_toml_value(value)}")
        lines.append("")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(lines).rstrip() + "\n", encoding="utf-8")
    cfg["_path"] = str(out.resolve())
    return out.resolve()


def mask_secret(value: str) -> str:
    s = (value or "").strip()
    if not s:
        return ""
    if len(s) <= 8:
        return "*" * len(s)
    return s[:4] + "…" + s[-4:]


def public_vlm(cfg: dict[str, Any]) -> dict[str, Any]:
    vlm = dict(cfg.get("vlm") or {})
    key = str(vlm.get("api_key") or "")
    return {
        "api_base": vlm.get("api_base") or "",
        "api_key_set": bool(key.strip()),
        "api_key_masked": mask_secret(key),
        "model": vlm.get("model") or "",
        "timeout_sec": int(vlm.get("timeout_sec") or 60),
    }
