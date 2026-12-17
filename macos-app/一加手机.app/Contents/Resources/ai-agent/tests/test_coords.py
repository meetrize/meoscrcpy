from agent.perceive.coords import CoordMapper


def test_device_to_frame_scaling():
    m = CoordMapper(device_width=1080, device_height=2400, frame_width=540, frame_height=1200)
    assert m.device_to_frame(1080 // 2, 2400 // 2) == (270, 600)


def test_clamp_and_in_frame():
    m = CoordMapper(100, 200, 100, 200)
    assert m.in_frame(0, 0)
    assert not m.in_frame(100, 0)
    assert m.clamp_frame(150, -5) == (99, 0)


def test_bounds_center_frame():
    m = CoordMapper(1000, 2000, 500, 1000)
    x, y = m.bounds_center_frame({"left": 100, "top": 100, "right": 300, "bottom": 500})
    # device center (200, 300) → frame (100, 150)
    assert (x, y) == (100, 150)
