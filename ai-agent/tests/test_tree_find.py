from agent.perceive.tree import UiNode, UiTree


def test_find_by_text_prefers_clickable():
    tree = UiTree(
        [
            UiNode(text="OK", clickable=False, bounds={"left": 0, "top": 0, "right": 200, "bottom": 200}),
            UiNode(text="OK", clickable=True, bounds={"left": 10, "top": 10, "right": 50, "bottom": 40}),
        ],
        device_width=100,
        device_height=100,
    )
    n = tree.find(text="OK")
    assert n is not None
    assert n.clickable
    assert n.bounds["right"] == 50


def test_find_resource_id():
    tree = UiTree(
        [
            UiNode(resource_id="com.example:id/search", text="q", bounds={"left": 1, "top": 2, "right": 3, "bottom": 4}),
        ]
    )
    n = tree.find(resource_id="search")
    assert n is not None
    assert n.text == "q"
