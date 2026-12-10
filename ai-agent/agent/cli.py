#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

from .adb_backend import AdbBackend, smoke_tap_center
from .config import load_config, public_vlm, save_config
from .health import check_backend, format_health
from .loop import run_task
from .perceive.locator import Locator
from .perceive.tree import TreeClient
from .scrcpy_api import ScrcpyApi
from .session import AgentSession
from .text_input import type_text
from .vlm_probe import probe_vlm
from .webui import serve_webui


def _backend(cfg: dict, backend_name: str | None):
    name = (backend_name or cfg["agent"]["backend"]).lower()
    serial = (cfg["agent"].get("serial") or "").strip() or None
    if name == "adb":
        return AdbBackend(serial=serial), "image/png"
    api = ScrcpyApi(
        base_url=cfg["scrcpy"]["base_url"],
        token=cfg["scrcpy"].get("token") or "",
    )
    return api, "image/jpeg"


def _serial(cfg: dict, backend) -> str | None:
    serial = (cfg["agent"].get("serial") or "").strip() or None
    if serial:
        return serial
    try:
        return (backend.status().get("serial") or "").strip() or None
    except Exception:
        return None


def _run_kwargs(cfg: dict, backend, mime: str, serial: str | None, mode: str | None, session=None):
    perceive = dict(cfg.get("perceive") or {})
    if mode:
        perceive["mode"] = mode
    return dict(
        vlm=cfg["vlm"],
        max_steps=int(cfg["agent"]["max_steps"]),
        action_delay_ms=int(cfg["agent"]["action_delay_ms"]),
        runs_dir=cfg["agent"]["runs_dir"],
        image_mime=mime,
        serial=serial,
        perceive=perceive,
        safety=dict(cfg.get("safety") or {}),
        session=session,
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="ai-agent", description="scrcpy AI agent")
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument(
        "--backend", choices=["scrcpy", "adb"], default=None, help="override config"
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    sub.add_parser("status", help="GET /v1/status or adb serial")
    sub.add_parser("doctor", help="health check for API/control/frame")

    p_frame = sub.add_parser("frame", help="save a screenshot")
    p_frame.add_argument("-o", "--output", type=Path, required=True)

    p_tap = sub.add_parser("tap", help="tap at frame coordinates")
    p_tap.add_argument("--x", type=int, required=True)
    p_tap.add_argument("--y", type=int, required=True)
    p_tap.add_argument("--duration-ms", type=int, default=0)

    p_swipe = sub.add_parser("swipe")
    p_swipe.add_argument("--x1", type=int, required=True)
    p_swipe.add_argument("--y1", type=int, required=True)
    p_swipe.add_argument("--x2", type=int, required=True)
    p_swipe.add_argument("--y2", type=int, required=True)
    p_swipe.add_argument("--duration-ms", type=int, default=300)

    p_text = sub.add_parser("text")
    p_text.add_argument("value")

    p_key = sub.add_parser("key")
    p_key.add_argument("keycode")

    sub.add_parser("back")
    sub.add_parser("home")

    p_tree = sub.add_parser("tree", help="dump accessibility tree summary")
    p_tree.add_argument("-o", "--output", type=Path, default=None)

    p_locate = sub.add_parser("locate", help="resolve selector via tree→OCR")
    p_locate.add_argument("--text", default="")
    p_locate.add_argument("--text-contains", default="")
    p_locate.add_argument("--resource-id", default="")
    p_locate.add_argument("--description", default="")

    p_run = sub.add_parser("run", help="hybrid agent loop")
    p_run.add_argument("--task", required=True)
    p_run.add_argument(
        "--mode",
        choices=["hybrid", "vision", "tree"],
        default=None,
        help="perceive mode (default from config)",
    )
    p_run.add_argument(
        "--auto-confirm",
        action="store_true",
        help="skip interactive safety confirms (dangerous)",
    )

    p_ui = sub.add_parser("ui", help="open local WebUI (task / pause / logs)")
    p_ui.add_argument("--host", default=None)
    p_ui.add_argument("--port", type=int, default=None)

    p_smoke = sub.add_parser("smoke", help="Phase 0 ADB smoke")
    p_smoke.add_argument("--task", default="")
    p_smoke.add_argument("--serial", default=None)

    args = parser.parse_args(argv)
    cfg = load_config(args.config)

    if args.cmd == "smoke":
        smoke_tap_center(args.serial or cfg["agent"].get("serial"))
        return 0

    backend, mime = _backend(cfg, args.backend)
    # Defer device status lookup for "ui" so the HTTP server binds immediately.
    serial = None if args.cmd == "ui" else _serial(cfg, backend)

    if args.cmd == "status":
        print(json.dumps(backend.status(), ensure_ascii=False, indent=2))
        return 0

    if args.cmd == "doctor":
        report = check_backend(backend)
        print(format_health(report))
        if report.status:
            print(json.dumps(report.status, ensure_ascii=False, indent=2))
        return 0 if report.ok else 1

    if args.cmd == "frame":
        data = backend.frame_jpeg()
        args.output.write_bytes(data)
        print(f"wrote {args.output} ({len(data)} bytes)")
        return 0

    if args.cmd == "tap":
        print(backend.tap(args.x, args.y, args.duration_ms))
        return 0

    if args.cmd == "swipe":
        print(backend.swipe(args.x1, args.y1, args.x2, args.y2, args.duration_ms))
        return 0

    if args.cmd == "text":
        tree = TreeClient(serial=serial)
        print(type_text(backend, args.value, serial=serial, tree_client=tree))
        return 0

    if args.cmd == "key":
        print(backend.key(args.keycode))
        return 0

    if args.cmd == "back":
        print(backend.back())
        return 0

    if args.cmd == "home":
        print(backend.home())
        return 0

    if args.cmd == "tree":
        client = TreeClient(serial=serial)
        tree = client.dump()
        summary = tree.summary()
        print(summary)
        if args.output:
            args.output.write_text(summary, encoding="utf-8")
        print(
            f"\n# nodes={len(tree.nodes)} package={tree.package} "
            f"size={tree.device_width}x{tree.device_height} sig={tree.signature()}"
        )
        return 0

    if args.cmd == "locate":
        status = {}
        try:
            status = backend.status()
        except Exception:
            pass
        frame = None
        try:
            frame = backend.frame_jpeg()
        except Exception:
            pass
        fw = int((status.get("frame") or {}).get("width") or 0)
        fh = int((status.get("frame") or {}).get("height") or 0)
        locator = Locator(tree_client=TreeClient(serial=serial))
        if fw and fh:
            locator.calibrate_from_status(fw, fh, serial=serial)
        locator.dump_tree()
        found = locator.locate_selector(
            {
                "text": args.text,
                "textContains": args.text_contains,
                "resourceId": args.resource_id,
                "description": args.description,
            },
            frame_bytes=frame,
        )
        if not found:
            print("not found")
            return 1
        print(json.dumps(found.__dict__, ensure_ascii=False, indent=2))
        return 0

    if args.cmd == "run":
        safety = dict(cfg.get("safety") or {})
        if args.auto_confirm:
            safety["auto_confirm"] = True
        perceive = dict(cfg.get("perceive") or {})
        if args.mode:
            perceive["mode"] = args.mode
        ok = run_task(
            backend,
            args.task,
            vlm=cfg["vlm"],
            max_steps=int(cfg["agent"]["max_steps"]),
            action_delay_ms=int(cfg["agent"]["action_delay_ms"]),
            runs_dir=cfg["agent"]["runs_dir"],
            image_mime=mime,
            serial=serial,
            perceive=perceive,
            safety=safety,
            session=None,
        )
        return 0 if ok else 1

    if args.cmd == "ui":
        host = args.host or cfg.get("webui", {}).get("host") or "127.0.0.1"
        port = int(args.port or cfg.get("webui", {}).get("port") or 8765)
        session = AgentSession()
        # Never block UI bind on a slow /v1/status probe.
        serial = (cfg["agent"].get("serial") or "").strip() or None

        def health_fn():
            old = getattr(backend, "timeout", None)
            if old is not None:
                backend.timeout = 1.5
            try:
                r = check_backend(
                    backend, require_control=False, require_frame=False
                )
                return {"ok": r.ok, "code": r.code, "message": r.message}
            except Exception as e:
                return {"ok": False, "code": "ERROR", "message": str(e)}
            finally:
                if old is not None:
                    backend.timeout = old

        def start_task(task: str):
            task = (task or "").strip()
            if not task:
                return {"ok": False, "error": "empty task"}
            task_serial = serial or _serial(cfg, backend)

            def target():
                ok = run_task(
                    backend,
                    task,
                    **_run_kwargs(cfg, backend, mime, task_serial, None, session),
                )
                session.set_result(ok)
                session.log("info", "finished ok" if ok else "finished with failure")

            started = session.start_thread(target, task)
            if not started:
                return {"ok": False, "error": "already running"}
            return {"ok": True}

        def get_vlm():
            return public_vlm(cfg)

        def set_vlm(body: dict):
            vlm = cfg.setdefault("vlm", {})
            if "api_base" in body and str(body.get("api_base") or "").strip():
                vlm["api_base"] = str(body["api_base"]).strip().rstrip("/")
            if "model" in body and str(body.get("model") or "").strip():
                vlm["model"] = str(body["model"]).strip()
            if "timeout_sec" in body:
                try:
                    vlm["timeout_sec"] = max(10, int(body.get("timeout_sec") or 60))
                except (TypeError, ValueError):
                    return {"ok": False, "error": "invalid timeout_sec"}
            key = body.get("api_key")
            if key is not None and str(key).strip():
                vlm["api_key"] = str(key).strip()
            try:
                path = save_config(cfg)
            except Exception as e:
                return {"ok": False, "error": str(e)}
            session.log("info", f"vlm config saved → {path}")
            return {"ok": True, **public_vlm(cfg)}

        def test_vlm_fn(body: dict):
            vlm = dict(cfg.get("vlm") or {})
            api_base = str(body.get("api_base") or vlm.get("api_base") or "").strip()
            model = str(body.get("model") or vlm.get("model") or "").strip()
            key = str(body.get("api_key") or "").strip() or str(vlm.get("api_key") or "")
            try:
                timeout = float(body.get("timeout_sec") or vlm.get("timeout_sec") or 60)
            except (TypeError, ValueError):
                timeout = 60.0
            return probe_vlm(
                api_base=api_base,
                api_key=key,
                model=model,
                timeout_sec=timeout,
            )

        serve_webui(
            host=host,
            port=port,
            session=session,
            start_task=start_task,
            health_fn=health_fn,
            get_vlm=get_vlm,
            set_vlm=set_vlm,
            test_vlm=test_vlm_fn,
        )
        # Flush immediately so open_ui.sh can detect readiness.
        print(f"WebUI: http://{host}:{port}", flush=True)
        print("Ctrl+C to quit", flush=True)
        try:
            while True:
                time.sleep(1)
        except KeyboardInterrupt:
            session.stop()
            print("bye")
        return 0

    parser.error(f"unknown command {args.cmd}")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
