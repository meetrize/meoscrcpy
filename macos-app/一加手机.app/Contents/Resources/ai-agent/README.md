# scrcpy AI Agent（旁路）

自然语言驱动 Android 操控。执行走 scrcpy `--ai-api`；感知为 **控件树 → VLM → OCR**；Phase 4 含确认闸与 WebUI。

文档：[`../doc/ai/user-guide.md`](../doc/ai/user-guide.md)

## 快速开始

```bash
# scrcpy 控制面
./run x --ai-api=127.0.0.1:27184

cd ai-agent
python3 -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt
cp config.example.toml config.toml   # 填写 vlm.api_key

python -m agent doctor
python -m agent ui                   # http://127.0.0.1:8765
# 或
python -m agent run --task "打开设置"
```

## Phase 4

| 能力 | 说明 |
|------|------|
| 确认闸 | 支付/删除/权限/验证码等需人工确认 |
| 包名名单 | `safety.package_allowlist` / `blocklist` |
| 限速 | `safety.min_interval_ms` |
| WebUI | 任务、暂停/继续/停止、确认框、日志 |
| doctor | 断线 / 无 control / 无帧检查 |

## 目录摘要

```text
agent/
  safety/gate.py
  session.py
  webui.py
  health.py
  loop.py
  perceive/
```
