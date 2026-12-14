from agent.loop import _action_fingerprint, _extract_task_labels, _selector_label


def test_extract_open_and_quoted_goals():
    labels = _extract_task_labels('打开悠然众包采集，点击“采集-润和创智中心”')
    assert "悠然众包采集" in labels
    assert "采集-润和创智中心" in labels
    assert labels[-1] == "采集-润和创智中心"


def test_action_fingerprint_uses_selector():
    a = {
        "action": "tap",
        "x": 1,
        "y": 2,
        "selector": {"textContains": "采集-润和创智中心"},
    }
    assert _selector_label(a) == "采集-润和创智中心"
    assert _action_fingerprint(a) == "tap:采集-润和创智中心"
