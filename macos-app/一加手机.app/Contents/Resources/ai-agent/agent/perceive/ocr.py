"""Optional OCR fallback (RapidOCR). Degrades gracefully if unavailable."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Optional


@dataclass
class OcrHit:
    text: str
    confidence: float
    # box corners in image/frame pixels: [[x1,y1],[x2,y2],[x3,y3],[x4,y4]]
    box: list[list[float]]

    @property
    def center(self) -> tuple[int, int]:
        xs = [p[0] for p in self.box]
        ys = [p[1] for p in self.box]
        return int(sum(xs) / len(xs)), int(sum(ys) / len(ys))


class OcrEngine:
    def __init__(self) -> None:
        self._engine = None
        self._available: bool | None = None

    @property
    def available(self) -> bool:
        if self._available is None:
            try:
                from rapidocr_onnxruntime import RapidOCR  # noqa: F401

                self._available = True
            except ImportError:
                try:
                    from rapidocr import RapidOCR  # noqa: F401

                    self._available = True
                except ImportError:
                    self._available = False
        return self._available

    def _ensure(self):
        if self._engine is not None:
            return self._engine
        if not self.available:
            raise RuntimeError("OCR not installed; pip install rapidocr-onnxruntime")
        try:
            from rapidocr_onnxruntime import RapidOCR
        except ImportError:
            from rapidocr import RapidOCR
        self._engine = RapidOCR()
        return self._engine

    def run(self, image_bytes: bytes) -> list[OcrHit]:
        import io

        engine = self._ensure()
        # RapidOCR accepts file path / ndarray; use PIL → ndarray if needed
        try:
            import numpy as np
            from PIL import Image
        except ImportError as e:
            raise RuntimeError("OCR requires pillow and numpy") from e

        img = Image.open(io.BytesIO(image_bytes)).convert("RGB")
        arr = np.array(img)
        result, _ = engine(arr)
        hits: list[OcrHit] = []
        if not result:
            return hits
        for item in result:
            # item: [box, text, score]
            if len(item) < 3:
                continue
            box, text, score = item[0], item[1], float(item[2])
            hits.append(OcrHit(text=str(text), confidence=score, box=box))
        return hits

    def find_text(
        self,
        image_bytes: bytes,
        query: str,
        *,
        contains: bool = True,
        min_confidence: float = 0.5,
    ) -> Optional[OcrHit]:
        q = query.strip().lower()
        if not q:
            return None
        best: OcrHit | None = None
        for hit in self.run(image_bytes):
            if hit.confidence < min_confidence:
                continue
            t = hit.text.lower()
            ok = (q in t) if contains else (q == t)
            if not ok:
                continue
            if best is None or hit.confidence > best.confidence:
                best = hit
        return best
