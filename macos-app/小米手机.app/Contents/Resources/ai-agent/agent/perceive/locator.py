"""Cascade locator: UI tree → (optional coords) → OCR."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Optional

from .coords import CoordMapper
from .ocr import OcrEngine
from .tree import TreeClient, UiTree


@dataclass
class LocateResult:
    x: int
    y: int
    source: str  # tree | ocr | coords
    detail: str = ""
    node_summary: str = ""


class Locator:
    def __init__(
        self,
        tree_client: TreeClient | None = None,
        ocr: OcrEngine | None = None,
        mapper: CoordMapper | None = None,
        enable_tree: bool = True,
        enable_ocr: bool = True,
    ) -> None:
        self.tree_client = tree_client
        self.ocr = ocr or OcrEngine()
        self.mapper = mapper
        self.enable_tree = enable_tree
        self.enable_ocr = enable_ocr
        self._last_tree: UiTree | None = None

    def calibrate_from_status(
        self, frame_width: int, frame_height: int, serial: str | None = None
    ) -> CoordMapper:
        if self.tree_client is None:
            self.tree_client = TreeClient(serial=serial)
        if not self.tree_client.available:
            self.mapper = CoordMapper.identity(frame_width, frame_height)
            return self.mapper
        try:
            dw, dh = self.tree_client.device_size()
        except Exception:
            self.mapper = CoordMapper.identity(frame_width, frame_height)
            return self.mapper
        self.mapper = CoordMapper(dw, dh, frame_width, frame_height)
        return self.mapper

    def dump_tree(self) -> UiTree | None:
        if not self.enable_tree or self.tree_client is None:
            return None
        if not self.tree_client.available:
            return None
        try:
            tree = self.tree_client.dump()
            self._last_tree = tree
            if self.mapper and tree.device_width and tree.device_height:
                self.mapper.device_width = tree.device_width
                self.mapper.device_height = tree.device_height
            return tree
        except Exception as e:
            print(f"[locator] tree dump failed: {e}")
            return None

    def locate_selector(
        self,
        selector: dict[str, Any],
        *,
        frame_bytes: bytes | None = None,
    ) -> Optional[LocateResult]:
        """Resolve selector via tree then OCR."""
        text = str(selector.get("text") or "")
        text_contains = str(selector.get("textContains") or selector.get("text_contains") or "")
        resource_id = str(selector.get("resourceId") or selector.get("resource_id") or "")
        description = str(selector.get("description") or selector.get("desc") or "")
        class_name = str(selector.get("className") or selector.get("class_name") or "")

        tree = self._last_tree
        if self.enable_tree and tree is None:
            tree = self.dump_tree()

        if tree is not None:
            node = tree.find(
                text=text,
                text_contains=text_contains,
                resource_id=resource_id,
                description=description,
                class_name=class_name,
            )
            # Retry without clickable bias by allowing non-clickable when text matches
            if node is None and (text or text_contains or description):
                node = tree.find(
                    text=text,
                    text_contains=text_contains or text,
                    resource_id=resource_id,
                    description=description,
                    class_name=class_name,
                    clickable_only=False,
                )
            if node is not None:
                mapper = self.mapper or CoordMapper.identity(
                    tree.device_width or 1, tree.device_height or 1
                )
                fx, fy = mapper.bounds_center_frame(node.bounds)
                return LocateResult(
                    x=fx,
                    y=fy,
                    source="tree",
                    detail=node.label,
                    node_summary=f"{node.class_name} {node.resource_id}",
                )

        # OCR fallback using text / textContains / description
        query = text or text_contains or description
        if self.enable_ocr and query and frame_bytes and self.ocr.available:
            hit = self.ocr.find_text(frame_bytes, query, contains=True)
            if hit is not None:
                x, y = hit.center
                mapper = self.mapper
                if mapper and not mapper.in_frame(x, y):
                    x, y = mapper.clamp_frame(x, y)
                return LocateResult(
                    x=x,
                    y=y,
                    source="ocr",
                    detail=hit.text,
                    node_summary=f"conf={hit.confidence:.2f}",
                )
        return None

    def resolve_tap_xy(
        self,
        action: dict[str, Any],
        *,
        frame_bytes: bytes | None = None,
    ) -> Optional[LocateResult]:
        """
        Resolve a tap target:
        1) selector → tree → OCR
        2) explicit x/y (validated against frame)
        """
        selector = action.get("selector")
        if isinstance(selector, dict) and selector:
            found = self.locate_selector(selector, frame_bytes=frame_bytes)
            if found:
                return found

        # Also honor flat selector fields on the action
        flat_keys = ("text", "textContains", "resourceId", "description", "className")
        if any(action.get(k) for k in flat_keys):
            found = self.locate_selector(action, frame_bytes=frame_bytes)
            if found:
                return found

        if "x" in action and "y" in action and action["x"] is not None:
            x, y = int(action["x"]), int(action["y"])
            mapper = self.mapper
            if mapper and not mapper.in_frame(x, y):
                print(f"[locator] BAD_COORD rejected: ({x},{y}) not in frame")
                return None
            return LocateResult(x=x, y=y, source="coords", detail="explicit")

        # Last resort: OCR on action.text if tap without coords
        query = str(action.get("text") or "")
        if self.enable_ocr and query and frame_bytes and self.ocr.available:
            hit = self.ocr.find_text(frame_bytes, query, contains=True)
            if hit:
                x, y = hit.center
                return LocateResult(x=x, y=y, source="ocr", detail=hit.text)
        return None
