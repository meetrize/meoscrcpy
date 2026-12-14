"""Hybrid perception: UI tree → VLM → OCR."""

from .coords import CoordMapper
from .locator import Locator, LocateResult
from .stability import wait_ui_stable

__all__ = [
    "CoordMapper",
    "Locator",
    "LocateResult",
    "wait_ui_stable",
]
