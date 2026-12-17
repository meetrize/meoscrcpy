# App Skills

YAML playbooks that bias the agent when a foreground package or task text matches.

## Schema

```yaml
id: wechat
name: 微信
priority: 10          # lower = preferred
packages:             # match tree.package
  - com.tencent.mm
task_match:           # regex / substring on task text (launcher stage)
  - 微信
system_addendum: |    # appended to VLM system prompt
  ...
user_hints: |         # injected into user prompt
  ...
selectors:            # preferred tree selectors for heuristics
  发送: { text: "发送" }
flow:
  - step hint
```

## How it helps

1. **VLM**: package + playbook + selectors reduce random probing.
2. **Heuristics**: skill selectors tried before generic `textContains`.
3. **Goals**: still driven by task parsing; skills guide *how*, not invent new tasks.

Add a new file under this directory and restart the WebUI.
