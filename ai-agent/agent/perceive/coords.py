"""Map Android device display coordinates ↔ scrcpy video frame coordinates."""

from __future__ import annotations

from dataclasses import dataclass


@dataclass
class CoordMapper:
    device_width: int
    device_height: int
    frame_width: int
    frame_height: int

    @classmethod
    def identity(cls, width: int, height: int) -> "CoordMapper":
        return cls(width, height, width, height)

    @property
    def valid(self) -> bool:
        return (
            self.device_width > 0
            and self.device_height > 0
            and self.frame_width > 0
            and self.frame_height > 0
        )

    def device_to_frame(self, x: int, y: int) -> tuple[int, int]:
        if not self.valid:
            return x, y
        fx = int(round(x * self.frame_width / self.device_width))
        fy = int(round(y * self.frame_height / self.device_height))
        return self.clamp_frame(fx, fy)

    def frame_to_device(self, x: int, y: int) -> tuple[int, int]:
        if not self.valid:
            return x, y
        dx = int(round(x * self.device_width / self.frame_width))
        dy = int(round(y * self.device_height / self.frame_height))
        return (
            max(0, min(self.device_width - 1, dx)),
            max(0, min(self.device_height - 1, dy)),
        )

    def clamp_frame(self, x: int, y: int) -> tuple[int, int]:
        return (
            max(0, min(self.frame_width - 1, x)),
            max(0, min(self.frame_height - 1, y)),
        )

    def in_frame(self, x: int, y: int) -> bool:
        return 0 <= x < self.frame_width and 0 <= y < self.frame_height

    def bounds_center_device(self, bounds: dict) -> tuple[int, int]:
        # bounds: {left, top, right, bottom} or [l,t,r,b]
        if isinstance(bounds, (list, tuple)) and len(bounds) == 4:
            l, t, r, b = bounds
        else:
            l = int(bounds.get("left", 0))
            t = int(bounds.get("top", 0))
            r = int(bounds.get("right", 0))
            b = int(bounds.get("bottom", 0))
        return (l + r) // 2, (t + b) // 2

    def bounds_center_frame(self, bounds: dict | list | tuple) -> tuple[int, int]:
        dx, dy = self.bounds_center_device(bounds)
        return self.device_to_frame(dx, dy)
