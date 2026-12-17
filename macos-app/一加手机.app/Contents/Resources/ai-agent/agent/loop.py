"""Hybrid observe → (tree/OCR/VLM) → act loop."""

from __future__ import annotations

import base64
import json
import re
import time
from datetime import datetime
from pathlib import Path
from typing import Any, Optional, Protocol

import requests

from . import prompts
from .health import check_backend, format_health
from .perceive.coords import CoordMapper
from .perceive.locator import Locator
from .perceive.ocr import OcrEngine
from .perceive.stability import wait_ui_stable
from .perceive.tree import TreeClient
from .safety.gate import SafetyGate
from .session import AgentSession
from .skills import (
    load_all_skills,
    match_skills,
    skill_selector_for_label,
    skill_system_addendum,
    skill_user_block,
)
from .text_input import type_text


class DeviceBackend(Protocol):
    def frame_jpeg(self, *args: Any, **kwargs: Any) -> bytes: ...
    def tap(self, x: int, y: int, duration_ms: int = 0) -> dict: ...
    def swipe(
        self, x1: int, y1: int, x2: int, y2: int, duration_ms: int = 300
    ) -> dict: ...
    def text(self, text: str) -> dict: ...
    def key(self, keycode: str | int) -> dict: ...
    def back(self) -> dict: ...
    def home(self) -> dict: ...
    def status(self) -> dict: ...


def _extract_json(text: str) -> dict[str, Any]:
    text = text.strip()
    if text.startswith("```"):
        text = re.sub(r"^```(?:json)?\s*", "", text)
        text = re.sub(r"\s*```$", "", text)
    return json.loads(text)


def call_vlm(
    *,
    api_base: str,
    api_key: str,
    model: str,
    task: str,
    step: int,
    history: list[str],
    image_bytes: bytes,
    timeout_sec: int = 60,
    mime: str = "image/jpeg",
    tree_summary: str = "",
    frame_size: tuple[int, int] | None = None,
    skill_system: str = "",
    skill_block: str = "",
) -> dict[str, Any]:
    if not api_key:
        raise RuntimeError("vlm.api_key is empty; set it in config.toml")

    b64 = base64.b64encode(image_bytes).decode("ascii")
    url = api_base.rstrip("/") + "/chat/completions"
    system = prompts.SYSTEM_PROMPT
    if skill_system.strip():
        system = system + "\n\n" + skill_system.strip()
    payload = {
        "model": model,
        "temperature": 0.1,
        "messages": [
            {"role": "system", "content": system},
            {
                "role": "user",
                "content": [
                    {
                        "type": "text",
                        "text": prompts.user_prompt(
                            task,
                            step,
                            history,
                            tree_summary=tree_summary,
                            frame_size=frame_size,
                            skill_block=skill_block,
                        ),
                    },
                    {
                        "type": "image_url",
                        "image_url": {"url": f"data:{mime};base64,{b64}"},
                    },
                ],
            },
        ],
    }
    headers = {
        "Authorization": f"Bearer {api_key}",
        "Content-Type": "application/json",
    }
    r = requests.post(url, headers=headers, json=payload, timeout=timeout_sec)
    r.raise_for_status()
    content = r.json()["choices"][0]["message"]["content"]
    return _extract_json(content)


def _frame_size_from_status(status: dict[str, Any]) -> tuple[int, int]:
    frame = status.get("frame") or {}
    return int(frame.get("width") or 0), int(frame.get("height") or 0)


def execute_action(
    backend: DeviceBackend,
    action: dict[str, Any],
    *,
    locator: Locator,
    frame_bytes: bytes | None = None,
    serial: str | None = None,
    tree_client: TreeClient | None = None,
) -> str:
    name = (action.get("action") or "").lower()

    if name == "tap":
        found = locator.resolve_tap_xy(action, frame_bytes=frame_bytes)
        if found is None:
            raise ValueError("tap target unresolved or out of bounds")
        backend.tap(found.x, found.y, int(action.get("duration_ms") or 0))
        return f"tap({found.x},{found.y}) via {found.source}:{found.detail}"

    if name == "swipe":
        # Allow selectors for endpoints later; for now require coords in frame space
        x1, y1 = int(action["x"]), int(action["y"])
        x2, y2 = int(action["x2"]), int(action["y2"])
        mapper = locator.mapper
        if mapper and (not mapper.in_frame(x1, y1) or not mapper.in_frame(x2, y2)):
            raise ValueError("swipe coordinates out of frame bounds")
        backend.swipe(
            x1, y1, x2, y2, int(action.get("duration_ms") or 300)
        )
        return f"swipe({x1},{y1}->{x2},{y2})"

    if name == "type":
        text = str(action.get("text") or "")
        result = type_text(
            backend, text, serial=serial, tree_client=tree_client
        )
        if not result.get("ok"):
            raise RuntimeError(f"type failed: {result}")
        return f"type({text!r}) via {result.get('method')}"

    if name == "key":
        backend.key(action.get("keycode") or "")
        return f"key({action.get('keycode')})"

    if name == "back":
        backend.back()
        return "back"

    if name == "home":
        backend.home()
        return "home"

    if name == "wait":
        time.sleep(float(action.get("duration_ms") or 1000) / 1000.0)
        return "wait"

    if name == "launch":
        start = getattr(backend, "start_app", None)
        app = str(action.get("app") or "")
        if callable(start):
            start(name=app)
        return f"launch({app})"

    if name in ("done", "ask_user"):
        return name

    raise ValueError(f"unknown action: {name}")


def _emit(session: AgentSession | None, level: str, message: str) -> None:
    print(message)
    if session:
        session.log(level, message)


def run_task(
    backend: DeviceBackend,
    task: str,
    *,
    vlm: dict[str, Any],
    max_steps: int = 20,
    action_delay_ms: int = 400,
    runs_dir: str | Path = "runs",
    image_mime: str = "image/jpeg",
    serial: str | None = None,
    perceive: dict[str, Any] | None = None,
    safety: dict[str, Any] | None = None,
    session: AgentSession | None = None,
) -> bool:
    perceive = perceive or {}
    safety_cfg = safety or {}
    enable_tree = bool(perceive.get("enable_tree", True))
    enable_ocr = bool(perceive.get("enable_ocr", True))
    wait_stable = bool(perceive.get("wait_stable", True))
    stable_timeout_ms = int(perceive.get("stable_timeout_ms", 3000))
    mode = str(perceive.get("mode", "hybrid")).lower()  # hybrid | vision | tree

    def confirm_fn(reason: str, action: dict[str, Any]) -> bool:
        if session is not None:
            if session.skip_sensitive_confirm:
                session.log("info", f"auto-allowed sensitive: {reason}")
                return True
            return session.request_confirm(reason, action)
        # CLI fallback
        print(f"\n⚠️  敏感操作需要确认: {reason}")
        print(f"   action={action}")
        ans = input("输入 y 继续，其它键跳过: ").strip().lower()
        return ans in ("y", "yes")

    gate = SafetyGate(
        enabled=bool(safety_cfg.get("enabled", True)),
        package_allowlist=list(safety_cfg.get("package_allowlist") or []),
        package_blocklist=list(safety_cfg.get("package_blocklist") or []),
        min_interval_ms=int(safety_cfg.get("min_interval_ms", max(150, action_delay_ms))),
        auto_confirm=bool(safety_cfg.get("auto_confirm", False))
        or bool(session and session.skip_sensitive_confirm),
        confirm_fn=confirm_fn,
    )

    health = check_backend(backend, require_control=True, require_frame=True)
    if not health.ok:
        _emit(session, "error", f"health check failed: {format_health(health)}")
        return False
    _emit(session, "info", f"health ok: {format_health(health)}")

    tree_client = TreeClient(serial=serial) if enable_tree else None
    ocr = OcrEngine() if enable_ocr else OcrEngine()
    locator = Locator(
        tree_client=tree_client,
        ocr=ocr,
        enable_tree=enable_tree and mode != "vision",
        enable_ocr=enable_ocr and mode != "tree",
    )

    # Calibrate coords from scrcpy status + device size
    status = health.status or {}
    try:
        status = backend.status()
    except Exception:
        pass
    fw, fh = _frame_size_from_status(status)
    if not serial:
        serial = status.get("serial") or None
    if tree_client and fw and fh:
        try:
            locator.calibrate_from_status(fw, fh, serial=serial)
            _emit(
                session,
                "info",
                f"[perceive] mapper device="
                f"{locator.mapper.device_width}x{locator.mapper.device_height} "
                f"frame={fw}x{fh}",
            )
        except Exception as e:
            _emit(session, "warn", f"[perceive] calibrate failed: {e}")
            locator.mapper = CoordMapper.identity(fw or 1, fh or 1)
    elif fw and fh:
        locator.mapper = CoordMapper.identity(fw, fh)

    run_id = datetime.now().strftime("%Y%m%d-%H%M%S")
    out = Path(runs_dir) / run_id
    out.mkdir(parents=True, exist_ok=True)
    (out / "task.txt").write_text(task, encoding="utf-8")
    (out / "meta.json").write_text(
        json.dumps(
            {
                "mode": mode,
                "serial": serial,
                "frame": {"width": fw, "height": fh},
                "safety": {
                    "enabled": gate.enabled,
                    "allowlist": gate.package_allowlist,
                    "blocklist": gate.package_blocklist,
                },
                "mapper": {
                    "device_width": getattr(locator.mapper, "device_width", None),
                    "device_height": getattr(locator.mapper, "device_height", None),
                    "frame_width": getattr(locator.mapper, "frame_width", None),
                    "frame_height": getattr(locator.mapper, "frame_height", None),
                },
            },
            ensure_ascii=False,
            indent=2,
        ),
        encoding="utf-8",
    )

    history: list[str] = []
    goal_labels = _extract_task_labels(task)
    completed_labels: set[str] = set()
    last_action_key = ""
    repeat_count = 0
    consecutive_errors = 0
    skill_catalog = load_all_skills()
    active_skills = match_skills("", task, skills=skill_catalog)
    _emit(
        session,
        "info",
        f"task goals: {goal_labels}" if goal_labels else "task goals: (none parsed)",
    )
    if active_skills:
        _emit(
            session,
            "info",
            "skills (task): " + ", ".join(f"{s.name}({s.id})" for s in active_skills),
        )
    elif skill_catalog:
        _emit(session, "info", f"skills loaded: {len(skill_catalog)} (none matched yet)")

    for step in range(1, max_steps + 1):
        if session and session.should_stop():
            _emit(session, "warn", "stopped by user")
            return False
        if session and not session.wait_if_paused():
            _emit(session, "warn", "stopped while paused")
            return False

        # All parsed goals finished → stop (do not stop after only opening an app)
        if goal_labels and all(g in completed_labels for g in goal_labels):
            _emit(session, "info", "all task goals completed → done")
            return True

        _emit(session, "info", f"[step {step}] capturing frame + tree…")
        try:
            mid = check_backend(backend, require_control=True, require_frame=True)
            if not mid.ok:
                consecutive_errors += 1
                _emit(session, "error", f"device unhealthy: {format_health(mid)}")
                if consecutive_errors >= 3:
                    _emit(session, "error", "too many disconnects, aborting")
                    return False
                time.sleep(1.0)
                continue
            frame = backend.frame_jpeg()
            consecutive_errors = 0
        except Exception as e:
            consecutive_errors += 1
            _emit(session, "error", f"frame error: {e}")
            if consecutive_errors >= 3:
                return False
            time.sleep(1.0)
            continue

        # Refresh frame size if first frames arrive late
        if (not fw or not fh) and hasattr(backend, "status"):
            try:
                st = backend.status()
                fw, fh = _frame_size_from_status(st)
                if locator.mapper and fw and fh:
                    locator.mapper.frame_width = fw
                    locator.mapper.frame_height = fh
            except Exception:
                pass

        ext = "jpg" if image_mime.endswith("jpeg") else "png"
        frame_path = out / f"step-{step:02d}.{ext}"
        frame_path.write_bytes(frame)

        tree_summary = ""
        tree = None
        package = ""
        if locator.enable_tree:
            tree = locator.dump_tree()
            if tree:
                tree_summary = tree.summary()
                package = tree.package or ""
                (out / f"step-{step:02d}-tree.txt").write_text(
                    tree_summary, encoding="utf-8"
                )

        pkg_dec = gate.check_package(package)
        if package and not pkg_dec.allow:
            _emit(session, "error", f"safety block: {pkg_dec.reason}")
            return False

        # Refresh skills with foreground package (prefer package match)
        prev_skill_ids = tuple(s.id for s in active_skills)
        active_skills = match_skills(package, task, skills=skill_catalog)
        skill_ids = tuple(s.id for s in active_skills)
        if skill_ids and skill_ids != prev_skill_ids:
            _emit(
                session,
                "info",
                f"skills@{package or 'task'}: "
                + ", ".join(f"{s.name}({s.id})" for s in active_skills),
            )

        # Heuristic: skill selectors first, then goal-label taps
        action: Optional[dict[str, Any]] = None
        if mode in ("hybrid", "tree") and tree is not None:
            action = _try_skill_heuristic(
                locator,
                frame,
                skills=active_skills,
                completed_labels=completed_labels,
                goal_labels=goal_labels,
            )
            if action is None:
                action = _try_heuristic_tap(
                    task,
                    locator,
                    frame,
                    completed_labels=completed_labels,
                    goal_labels=goal_labels,
                    skills=active_skills,
                )

        if action is None and mode == "tree":
            _emit(session, "warn", "tree-only mode and no heuristic match; stopping")
            return False

        if action is None:
            _emit(session, "info", f"[step {step}] asking VLM…")
            try:
                action = call_vlm(
                    api_base=vlm["api_base"],
                    api_key=vlm["api_key"],
                    model=vlm["model"],
                    task=task,
                    step=step,
                    history=history,
                    image_bytes=frame,
                    timeout_sec=int(vlm.get("timeout_sec") or 60),
                    mime=image_mime,
                    tree_summary=tree_summary,
                    frame_size=(fw, fh) if fw and fh else None,
                    skill_system=skill_system_addendum(active_skills),
                    skill_block=skill_user_block(active_skills, package),
                )
            except Exception as e:
                _emit(session, "error", f"VLM error: {e}")
                consecutive_errors += 1
                if consecutive_errors >= 3:
                    return False
                time.sleep(1.0)
                continue

        action_key = _action_fingerprint(action)
        if action_key and action_key == last_action_key:
            repeat_count += 1
        else:
            repeat_count = 1
            last_action_key = action_key
        if repeat_count >= 2:
            # Same tap looping (e.g. still matching "微信" after open): mark done and continue
            if str(action.get("reason") or "").startswith("heuristic:"):
                label = _selector_label(action) or str(action.get("goal_label") or "")
                if label:
                    completed_labels.add(label)
                _emit(
                    session,
                    "info",
                    f"heuristic stuck on {label or action_key!r} → mark done, continue",
                )
                repeat_count = 0
                last_action_key = ""
                if goal_labels and all(g in completed_labels for g in goal_labels):
                    _emit(session, "info", "all task goals completed → done")
                    return True
                continue
            _emit(session, "warn", f"repeated action {repeat_count}x; forcing done")
            return True

        (out / f"step-{step:02d}.json").write_text(
            json.dumps(action, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        _emit(session, "info", f"[step {step}] action={action}")

        name = (action.get("action") or "").lower()
        if name == "done":
            _emit(session, "info", "task done")
            return True
        if name == "ask_user":
            reason = str(action.get("reason") or "ask_user")
            if session is not None:
                approved = session.request_confirm(reason, action)
                if not approved:
                    _emit(session, "warn", f"user denied: {reason}")
                    return False
                history.append(f"user_confirmed:{reason}")
                continue
            _emit(session, "warn", f"need user: {reason}")
            return False

        decision = gate.review(action, package=package, tree_summary=tree_summary)
        if not decision.allow:
            _emit(
                session,
                "warn",
                f"safety blocked ({decision.code}): {decision.reason}",
            )
            if decision.code == "needs_confirm":
                # No confirm_fn path already handled; treat as stop
                return False
            history.append(f"BLOCKED:{decision.reason}")
            continue

        if session and not session.wait_if_paused():
            return False

        try:
            summary = execute_action(
                backend,
                action,
                locator=locator,
                frame_bytes=frame,
                serial=serial,
                tree_client=tree_client,
            )
        except Exception as e:
            _emit(session, "error", f"[step {step}] execute failed: {e}")
            history.append(f"FAIL:{e}")
            time.sleep(action_delay_ms / 1000.0)
            continue

        history.append(summary)
        _emit(session, "info", f"[step {step}] did {summary}")

        label = _selector_label(action)
        if label:
            for g in goal_labels:
                if g == label or g in label or label in g:
                    completed_labels.add(g)
            # Also mark exact selector text as completed for anti-loop
            completed_labels.add(label)
        # Typing can complete a "发送xxx" goal without a tap label
        if name == "type":
            typed = str(action.get("text") or "").strip()
            if typed:
                for g in goal_labels:
                    if g == typed or g in typed or typed in g:
                        completed_labels.add(g)

        if goal_labels and all(g in completed_labels for g in goal_labels):
            _emit(session, "info", "all task goals completed → done")
            return True

        if wait_stable:
            def _sig() -> str:
                t = locator.dump_tree()
                return t.signature() if t else ""

            try:
                stable = wait_ui_stable(
                    get_frame=lambda: backend.frame_jpeg(),
                    get_tree_sig=_sig if locator.enable_tree else None,
                    timeout_ms=stable_timeout_ms,
                )
                _emit(session, "info", f"[step {step}] stable={stable}")
            except Exception as e:
                _emit(session, "warn", f"stable wait failed: {e}")
        else:
            time.sleep(action_delay_ms / 1000.0)

        time.sleep(action_delay_ms / 1000.0)

    _emit(session, "warn", "max steps reached")
    return False


def _extract_task_labels(task: str) -> list[str]:
    """Ordered goals from the task: open app → find contact → send text, etc."""
    labels: list[str] = []

    def _add(c: str) -> None:
        c = (c or "").strip()
        c = re.sub(r"(二字|三个字|几个字)$", "", c).strip()
        if c and c not in labels and len(c) <= 40:
            labels.append(c)

    for c in re.findall(r"[「\"'“](.+?)[」\"'”]", task):
        _add(c)
    # 打开/点击/进入/选择/搜索 X
    for m in re.finditer(
        r"(?:打开|点击|进入|选择|搜索)\s*[「\"'“]?([A-Za-z0-9_\-\u4e00-\u9fff]{1,40})",
        task,
    ):
        _add(m.group(1))
    # 找到联系人 X / 找到 X / 找一下 X / 联系人 X
    for m in re.finditer(
        r"(?:找到(?:\s*联系人)?|找一下|联系人)\s*[「\"'“]?([A-Za-z0-9_\-\u4e00-\u9fff]{1,40})",
        task,
    ):
        if m.group(1) not in ("联系人", "微信", "消息", "聊天"):
            _add(m.group(1))
    # 发送/发给/发 X（可带「」或「二字」）；避免匹配「发给」里的「发」
    for m in re.finditer(
        r"(?:发送|发给|(?<![发向])发)\s*[「\"'“]?([A-Za-z0-9_\-\u4e00-\u9fff]{1,40})",
        task,
    ):
        _add(m.group(1))

    # Prefer natural order: 打开X first, then 找到/联系人, then 发送, then quoted.
    compact = task.replace(" ", "")
    opens = [x for x in labels if f"打开{x}" in compact]
    finds = [
        x
        for x in labels
        if any(
            p in compact
            for p in (f"找到{x}", f"找到联系人{x}", f"找一下{x}", f"联系人{x}")
        )
    ]
    sends = [
        x
        for x in labels
        if any(p in compact for p in (f"发送{x}", f"发给{x}", f"发{x}"))
    ]
    quoted = [x for x in re.findall(r"[「\"'“](.+?)[」\"'”]", task)]
    ordered: list[str] = []
    for x in opens + finds + sends + quoted + labels:
        x = re.sub(r"(二字|三个字|几个字)$", "", (x or "").strip()).strip()
        if x and x not in ordered:
            ordered.append(x)
    # Typing the message is not enough — still need to tap Send.
    if re.search(r"发送|发给", task) and "发送" not in ordered:
        ordered.append("发送")
    return ordered


def _selector_label(action: dict[str, Any]) -> str:
    sel = action.get("selector") or {}
    if isinstance(sel, dict):
        for k in ("text", "textContains", "description"):
            v = str(sel.get(k) or "").strip()
            if v:
                return v
    return str(action.get("text") or "").strip()


def _action_fingerprint(action: dict[str, Any]) -> str:
    name = (action.get("action") or "").lower()
    label = _selector_label(action)
    if label:
        return f"{name}:{label}"
    return (
        f"{name}:{action.get('x')},{action.get('y')}:"
        f"{action.get('x2')},{action.get('y2')}:{action.get('text')}"
    )


def _try_skill_heuristic(
    locator: Locator,
    frame_bytes: bytes,
    *,
    skills: list | None = None,
    completed_labels: set[str] | None = None,
    goal_labels: list[str] | None = None,
) -> Optional[dict[str, Any]]:
    """Tap using skill-preferred selectors for the next unfinished goal."""
    if not skills:
        return None
    completed = completed_labels or set()
    for c in list(goal_labels or []):
        c = (c or "").strip()
        if not c or c in completed or any(c in d or d in c for d in completed):
            continue
        sel = skill_selector_for_label(skills, c)
        if not sel:
            continue
        found = locator.locate_selector(sel, frame_bytes=frame_bytes)
        if found:
            print(f"[skill] matched {c!r} via {found.source} sel={sel}")
            return {
                "action": "tap",
                "x": found.x,
                "y": found.y,
                "selector": sel,
                "reason": f"skill:{found.source}",
                "goal_label": c,
            }
    return None


def _try_heuristic_tap(
    task: str,
    locator: Locator,
    frame_bytes: bytes,
    *,
    completed_labels: set[str] | None = None,
    goal_labels: list[str] | None = None,
    skills: list | None = None,
) -> Optional[dict[str, Any]]:
    """Tap the next unfinished goal label via tree/OCR (never re-tap completed ones)."""
    completed = completed_labels or set()
    candidates = list(goal_labels or []) or _extract_task_labels(task)
    compact = task.replace(" ", "")

    for c in candidates:
        c = c.strip()
        if len(c) < 1:
            continue
        if c in completed or any(c in done or done in c for done in completed):
            continue
        # "发送测试" is a type goal — do not heuristic-tap random on-screen "测试"
        is_send_only = any(
            p in compact for p in (f"发送{c}", f"发给{c}", f"发{c}")
        ) and not any(
            p in compact
            for p in (f"打开{c}", f"找到{c}", f"点击{c}", f"搜索{c}", f"联系人{c}")
        )
        if is_send_only:
            continue
        # Prefer skill selector when available
        sel = skill_selector_for_label(skills or [], c) or {"textContains": c}
        found = locator.locate_selector(sel, frame_bytes=frame_bytes)
        if found:
            print(f"[heuristic] matched {c!r} via {found.source}")
            return {
                "action": "tap",
                "x": found.x,
                "y": found.y,
                "selector": sel,
                "reason": f"heuristic:{found.source}",
                "goal_label": c,
            }
    return None
