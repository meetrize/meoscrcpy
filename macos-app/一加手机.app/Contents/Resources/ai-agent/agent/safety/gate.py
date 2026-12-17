"""Sensitive-action gate, package allowlist, and action rate limiting."""

from __future__ import annotations

import re
import time
from dataclasses import dataclass, field
from typing import Any, Callable, Optional


# Labels / reasons that typically require human confirmation
SENSITIVE_PATTERNS = [
    r"支付|付款|转账|付款码|confirm.?pay|purchase|buy now|立即购买|立即支付",
    r"删除|卸载|清空|wipe|factory.?reset|erase|移除账号|注销",
    r"权限|允许|授权|accessibility|安装未知|usb.?调试",
    r"验证码|captcha|滑动验证|人机验证|短信码",
    r"同意.*协议|隐私政策|用户协议",
]

SENSITIVE_RE = re.compile("|".join(f"(?:{p})" for p in SENSITIVE_PATTERNS), re.I)


@dataclass
class SafetyDecision:
    allow: bool
    reason: str = ""
    require_confirm: bool = False
    code: str = "ok"  # ok | blocked_package | rate_limited | needs_confirm | denied


@dataclass
class RateLimiter:
    min_interval_ms: int = 150
    _last: float = field(default=0.0, init=False)

    def wait(self) -> float:
        """Sleep if needed; return waited seconds."""
        now = time.time()
        gap = self.min_interval_ms / 1000.0
        waited = 0.0
        if self._last > 0 and now - self._last < gap:
            waited = gap - (now - self._last)
            time.sleep(waited)
        self._last = time.time()
        return waited


class SafetyGate:
    def __init__(
        self,
        *,
        enabled: bool = True,
        package_allowlist: list[str] | None = None,
        package_blocklist: list[str] | None = None,
        min_interval_ms: int = 150,
        auto_confirm: bool = False,
        confirm_fn: Optional[Callable[[str, dict[str, Any]], bool]] = None,
    ) -> None:
        self.enabled = enabled
        self.package_allowlist = [p.strip() for p in (package_allowlist or []) if p.strip()]
        self.package_blocklist = [p.strip() for p in (package_blocklist or []) if p.strip()]
        self.rate = RateLimiter(min_interval_ms=min_interval_ms)
        self.auto_confirm = auto_confirm
        self.confirm_fn = confirm_fn

    def check_package(self, package: str) -> SafetyDecision:
        if not self.enabled or not package:
            return SafetyDecision(True)
        pkg = package.strip()
        for b in self.package_blocklist:
            if b and (b == pkg or b in pkg):
                return SafetyDecision(
                    False, reason=f"package blocked: {pkg}", code="blocked_package"
                )
        if self.package_allowlist:
            ok = any(a == pkg or a in pkg for a in self.package_allowlist)
            if not ok:
                return SafetyDecision(
                    False,
                    reason=f"package not in allowlist: {pkg}",
                    code="blocked_package",
                )
        return SafetyDecision(True)

    def is_sensitive_action(self, action: dict[str, Any], tree_summary: str = "") -> tuple[bool, str]:
        # Only inspect the planned action — full UI trees (e.g. Settings) often
        # contain unrelated words like「支付」and cause false confirms.
        blobs = [
            str(action.get("action") or ""),
            str(action.get("text") or ""),
            str(action.get("reason") or ""),
            str(action.get("app") or ""),
        ]
        sel = action.get("selector") or {}
        if isinstance(sel, dict):
            blobs.extend(str(sel.get(k) or "") for k in ("text", "textContains", "description"))
        joined = " ".join(blobs)
        m = SENSITIVE_RE.search(joined)
        if m:
            return True, f"sensitive match: {m.group(0)}"
        # tree_summary kept for API compat; unused for keyword matching
        _ = tree_summary
        if (action.get("action") or "").lower() == "ask_user":
            return True, str(action.get("reason") or "ask_user")
        return False, ""

    def review(
        self,
        action: dict[str, Any],
        *,
        package: str = "",
        tree_summary: str = "",
    ) -> SafetyDecision:
        if not self.enabled:
            return SafetyDecision(True)

        pkg_dec = self.check_package(package)
        if not pkg_dec.allow:
            return pkg_dec

        sensitive, why = self.is_sensitive_action(action, tree_summary)
        if not sensitive:
            self.rate.wait()
            return SafetyDecision(True)

        if self.auto_confirm:
            self.rate.wait()
            return SafetyDecision(True, reason=f"auto-confirmed: {why}", code="ok")

        if self.confirm_fn is None:
            return SafetyDecision(
                False,
                reason=why,
                require_confirm=True,
                code="needs_confirm",
            )

        approved = bool(self.confirm_fn(why, action))
        if not approved:
            return SafetyDecision(False, reason=f"denied: {why}", code="denied")
        self.rate.wait()
        return SafetyDecision(True, reason=f"confirmed: {why}", code="ok")
