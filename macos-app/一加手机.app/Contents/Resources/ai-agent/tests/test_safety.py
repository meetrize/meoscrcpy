from agent.safety.gate import SafetyGate


def test_sensitive_payment_detected():
    gate = SafetyGate(enabled=True, auto_confirm=False, confirm_fn=None)
    dec = gate.review({"action": "tap", "text": "立即支付", "reason": ""})
    assert not dec.allow
    assert dec.code == "needs_confirm"


def test_allowlist_blocks_other_package():
    gate = SafetyGate(enabled=True, package_allowlist=["com.android.settings"])
    dec = gate.check_package("com.tencent.mm")
    assert not dec.allow
    assert dec.code == "blocked_package"


def test_auto_confirm_allows():
    gate = SafetyGate(enabled=True, auto_confirm=True)
    dec = gate.review({"action": "tap", "text": "删除"})
    assert dec.allow


def test_confirm_fn_deny():
    gate = SafetyGate(enabled=True, confirm_fn=lambda reason, action: False)
    dec = gate.review({"action": "tap", "reason": "验证码"})
    assert not dec.allow
    assert dec.code == "denied"


def test_tree_payment_word_not_false_positive():
    """Settings trees often contain「支付」; only the action should trigger."""
    gate = SafetyGate(enabled=True, auto_confirm=False, confirm_fn=None)
    dec = gate.review(
        {"action": "tap", "text": "我的设备", "reason": "open my device"},
        tree_summary="设置 WLAN 蓝牙 支付 钱包 关于手机",
    )
    assert dec.allow
    assert dec.code == "ok"
