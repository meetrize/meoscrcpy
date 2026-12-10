"""App skills: package/task-matched playbooks that bias heuristics + VLM."""

from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional

try:
    import yaml  # type: ignore
except Exception:  # pragma: no cover
    yaml = None  # type: ignore


_SKILLS_DIR = Path(__file__).resolve().parents[1] / "skills"


@dataclass
class Skill:
    id: str
    name: str
    packages: list[str] = field(default_factory=list)
    task_match: list[str] = field(default_factory=list)
    system_addendum: str = ""
    user_hints: str = ""
    selectors: dict[str, dict[str, str]] = field(default_factory=dict)
    flow: list[str] = field(default_factory=list)
    priority: int = 100
    path: str = ""

    def matches_package(self, package: str) -> bool:
        pkg = (package or "").strip().lower()
        if not pkg:
            return False
        for p in self.packages:
            p = (p or "").strip().lower()
            if not p:
                continue
            if pkg == p or p in pkg or pkg in p:
                return True
        return False

    def matches_task(self, task: str) -> bool:
        text = task or ""
        for pat in self.task_match:
            if not pat:
                continue
            try:
                if re.search(pat, text, flags=re.IGNORECASE):
                    return True
            except re.error:
                if pat.lower() in text.lower():
                    return True
        return False


def skills_dir() -> Path:
    return _SKILLS_DIR


def _as_str_dict(raw: Any) -> dict[str, str]:
    if not isinstance(raw, dict):
        return {}
    out: dict[str, str] = {}
    for k, v in raw.items():
        if v is None:
            continue
        out[str(k)] = str(v)
    return out


def load_skill_file(path: Path) -> Optional[Skill]:
    if yaml is None:
        return None
    try:
        data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    except Exception:
        return None
    if not isinstance(data, dict):
        return None
    sid = str(data.get("id") or path.stem).strip()
    name = str(data.get("name") or sid).strip()
    packages = [str(x) for x in (data.get("packages") or []) if x]
    task_match = [str(x) for x in (data.get("task_match") or []) if x]
    selectors_raw = data.get("selectors") or {}
    selectors: dict[str, dict[str, str]] = {}
    if isinstance(selectors_raw, dict):
        for key, sel in selectors_raw.items():
            selectors[str(key)] = _as_str_dict(sel)
    flow = [str(x) for x in (data.get("flow") or []) if x]
    return Skill(
        id=sid,
        name=name,
        packages=packages,
        task_match=task_match,
        system_addendum=str(data.get("system_addendum") or "").strip(),
        user_hints=str(data.get("user_hints") or "").strip(),
        selectors=selectors,
        flow=flow,
        priority=int(data.get("priority") or 100),
        path=str(path),
    )


def load_all_skills(directory: Path | None = None) -> list[Skill]:
    root = directory or _SKILLS_DIR
    if not root.is_dir() or yaml is None:
        return []
    skills: list[Skill] = []
    for path in sorted(root.glob("*.yaml")) + sorted(root.glob("*.yml")):
        skill = load_skill_file(path)
        if skill:
            skills.append(skill)
    skills.sort(key=lambda s: (s.priority, s.id))
    return skills


def match_skills(
    package: str,
    task: str,
    *,
    skills: list[Skill] | None = None,
) -> list[Skill]:
    """Prefer package matches; also include strong task matches (e.g. on launcher)."""
    catalog = skills if skills is not None else load_all_skills()
    by_pkg = [s for s in catalog if s.matches_package(package)]
    if by_pkg:
        return by_pkg
    return [s for s in catalog if s.matches_task(task)]


def skill_system_addendum(skills: list[Skill]) -> str:
    parts = [s.system_addendum for s in skills if s.system_addendum]
    return "\n\n".join(parts).strip()


def skill_user_block(skills: list[Skill], package: str = "") -> str:
    if not skills and not package:
        return ""
    lines: list[str] = []
    if package:
        lines.append(f"Foreground package: {package}")
    for s in skills:
        lines.append(f"Active skill: {s.name} ({s.id})")
        if s.flow:
            lines.append("Suggested flow:")
            for i, step in enumerate(s.flow, 1):
                lines.append(f"  {i}. {step}")
        if s.user_hints:
            lines.append(s.user_hints)
        if s.selectors:
            lines.append("Preferred selectors:")
            for key, sel in s.selectors.items():
                bits = ", ".join(f"{k}={v}" for k, v in sel.items())
                lines.append(f"  - {key}: {bits}")
    return "\n".join(lines).strip()


def skill_selector_for_label(skills: list[Skill], label: str) -> Optional[dict[str, str]]:
    lab = (label or "").strip()
    if not lab:
        return None
    for s in skills:
        if lab in s.selectors:
            return dict(s.selectors[lab])
        # fuzzy: key contained in label or vice versa
        for key, sel in s.selectors.items():
            if key == lab or key in lab or lab in key:
                return dict(sel)
    return None


def public_skills_list(skills: list[Skill] | None = None) -> dict[str, Any]:
    catalog = skills if skills is not None else load_all_skills()
    return {
        "ok": True,
        "dir": str(_SKILLS_DIR),
        "count": len(catalog),
        "skills": [
            {
                "id": s.id,
                "name": s.name,
                "packages": s.packages,
                "task_match": s.task_match,
                "flow": s.flow,
                "selectors": list(s.selectors.keys()),
                "priority": s.priority,
            }
            for s in catalog
        ],
    }
