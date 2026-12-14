"""UIAutomator2 accessibility tree helpers."""

from __future__ import annotations

import hashlib
import json
import re
from dataclasses import dataclass, field
from typing import Any, Optional


@dataclass
class UiNode:
    text: str = ""
    content_desc: str = ""
    resource_id: str = ""
    class_name: str = ""
    package: str = ""
    clickable: bool = False
    enabled: bool = True
    bounds: dict[str, int] = field(default_factory=dict)

    @property
    def label(self) -> str:
        return self.text or self.content_desc or self.resource_id or self.class_name


class UiTree:
    """Snapshot of the current window hierarchy."""

    def __init__(
        self,
        nodes: list[UiNode],
        device_width: int = 0,
        device_height: int = 0,
        package: str = "",
        raw: Any = None,
    ) -> None:
        self.nodes = nodes
        self.device_width = device_width
        self.device_height = device_height
        self.package = package
        self.raw = raw

    def signature(self) -> str:
        parts = []
        for n in self.nodes:
            b = n.bounds
            parts.append(
                f"{n.resource_id}|{n.text}|{n.content_desc}|"
                f"{b.get('left')},{b.get('top')},{b.get('right')},{b.get('bottom')}"
            )
        blob = "\n".join(parts)
        return hashlib.sha1(blob.encode("utf-8", errors="ignore")).hexdigest()[:16]

    def summary(self, limit: int = 40) -> str:
        lines = []
        for n in self.nodes:
            if not (n.text or n.content_desc or n.resource_id):
                continue
            if not n.clickable and not n.text and not n.content_desc:
                continue
            b = n.bounds
            cx = (b.get("left", 0) + b.get("right", 0)) // 2
            cy = (b.get("top", 0) + b.get("bottom", 0)) // 2
            bits = []
            if n.text:
                bits.append(f'text="{n.text[:40]}"')
            if n.content_desc:
                bits.append(f'desc="{n.content_desc[:40]}"')
            if n.resource_id:
                rid = n.resource_id.split("/")[-1]
                bits.append(f"id={rid}")
            if n.clickable:
                bits.append("clickable")
            lines.append(f"- ({cx},{cy}) " + " ".join(bits))
            if len(lines) >= limit:
                break
        return "\n".join(lines) if lines else "(empty tree)"

    def find(
        self,
        *,
        text: str = "",
        text_contains: str = "",
        resource_id: str = "",
        description: str = "",
        class_name: str = "",
        clickable_only: bool = False,
    ) -> Optional[UiNode]:
        text_l = text.lower().strip()
        contains_l = text_contains.lower().strip()
        desc_l = description.lower().strip()
        rid = resource_id.strip()
        cls = class_name.strip()

        candidates: list[UiNode] = []
        for n in self.nodes:
            if clickable_only and not n.clickable:
                continue
            if rid and rid not in n.resource_id:
                continue
            if cls and cls not in n.class_name:
                continue
            if text_l and n.text.lower() != text_l and n.content_desc.lower() != text_l:
                continue
            if contains_l and contains_l not in n.text.lower() and contains_l not in n.content_desc.lower():
                continue
            if desc_l and desc_l not in n.content_desc.lower() and desc_l not in n.text.lower():
                continue
            # Must match at least one criterion
            if not (text_l or contains_l or rid or desc_l or cls):
                continue
            candidates.append(n)

        if not candidates:
            return None

        # Prefer clickable, then smaller bounds (more precise)
        def score(n: UiNode) -> tuple:
            b = n.bounds
            area = max(1, (b.get("right", 0) - b.get("left", 0)) * (b.get("bottom", 0) - b.get("top", 0)))
            return (0 if n.clickable else 1, area)

        candidates.sort(key=score)
        return candidates[0]


_BOUNDS_RE = re.compile(r"\[(\d+),(\d+)\]\[(\d+),(\d+)\]")


def _parse_bounds(raw: Any) -> dict[str, int]:
    if isinstance(raw, dict):
        return {
            "left": int(raw.get("left", 0)),
            "top": int(raw.get("top", 0)),
            "right": int(raw.get("right", 0)),
            "bottom": int(raw.get("bottom", 0)),
        }
    if isinstance(raw, (list, tuple)) and len(raw) == 4:
        return {"left": int(raw[0]), "top": int(raw[1]), "right": int(raw[2]), "bottom": int(raw[3])}
    if isinstance(raw, str):
        m = _BOUNDS_RE.search(raw)
        if m:
            return {
                "left": int(m.group(1)),
                "top": int(m.group(2)),
                "right": int(m.group(3)),
                "bottom": int(m.group(4)),
            }
    return {"left": 0, "top": 0, "right": 0, "bottom": 0}


class TreeClient:
    def __init__(self, serial: str | None = None, timeout: float = 0.8) -> None:
        self.serial = serial
        self.timeout = timeout
        self._device = None
        self._available: bool | None = None

    @property
    def available(self) -> bool:
        if self._available is None:
            try:
                import uiautomator2  # noqa: F401

                self._available = True
            except ImportError:
                self._available = False
        return self._available

    def connect(self) -> None:
        if not self.available:
            raise RuntimeError("uiautomator2 not installed; pip install uiautomator2")
        import uiautomator2 as u2

        self._device = u2.connect(self.serial) if self.serial else u2.connect()
        # Keep dumps snappy for agent loops
        try:
            self._device.implicitly_wait(self.timeout)
        except Exception:
            pass

    def _ensure(self):
        if self._device is None:
            self.connect()
        return self._device

    def device_size(self) -> tuple[int, int]:
        d = self._ensure()
        info = d.info
        w = int(info.get("displayWidth") or 0)
        h = int(info.get("displayHeight") or 0)
        if not w or not h:
            w, h = d.window_size()
        return int(w), int(h)

    def dump(self) -> UiTree:
        d = self._ensure()
        # u2 dump hierarchy as dict list via xpath / json
        try:
            xml = d.dump_hierarchy(compressed=True)
        except Exception as e:
            raise RuntimeError(f"uiautomator dump failed: {e}") from e

        nodes = _nodes_from_xml(xml)
        w, h = self.device_size()
        pkg = ""
        try:
            pkg = d.app_current().get("package") or ""
        except Exception:
            pass
        return UiTree(nodes=nodes, device_width=w, device_height=h, package=pkg, raw=xml)

    def set_text_on_focused(self, text: str, clear: bool = True) -> bool:
        """Best-effort focused EditText fill via u2 fast input IME."""
        d = self._ensure()
        try:
            d.set_fastinput_ime(True)
            if clear:
                d.clear_text()
            d.send_keys(text)
            return True
        except Exception:
            return False


def _nodes_from_xml(xml: str) -> list[UiNode]:
    # Avoid requiring lxml; use ElementTree
    import xml.etree.ElementTree as ET

    nodes: list[UiNode] = []
    try:
        root = ET.fromstring(xml)
    except ET.ParseError:
        return nodes

    for el in root.iter():
        attrib = el.attrib
        text = attrib.get("text") or ""
        desc = attrib.get("content-desc") or ""
        rid = attrib.get("resource-id") or ""
        if not (text or desc or rid or attrib.get("clickable") == "true"):
            continue
        nodes.append(
            UiNode(
                text=text,
                content_desc=desc,
                resource_id=rid,
                class_name=attrib.get("class") or "",
                package=attrib.get("package") or "",
                clickable=attrib.get("clickable") == "true",
                enabled=attrib.get("enabled", "true") == "true",
                bounds=_parse_bounds(attrib.get("bounds")),
            )
        )
    return nodes


def tree_to_jsonable(tree: UiTree, limit: int = 80) -> list[dict]:
    out = []
    for n in tree.nodes[:limit]:
        out.append(
            {
                "text": n.text,
                "desc": n.content_desc,
                "id": n.resource_id,
                "class": n.class_name,
                "clickable": n.clickable,
                "bounds": n.bounds,
            }
        )
    return out
