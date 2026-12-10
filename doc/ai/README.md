# scrcpy AI 操控

在已连接的 scrcpy 会话上，用自然语言让 AI 操控 Android 手机。

## 结论摘要

- **执行层**：优先走 scrcpy 控制协议（`InputManager.injectInputEvent` / 可选 UHID），不走逐条 `adb shell input`。
- **感知层**：控件树（UIAutomator2）优先，视觉 VLM / OCR 兜底。
- **架构**：scrcpy C 客户端提供薄控制面（帧 + 注入 API）；Python Agent 旁路做决策。
- **不做**：Auto.js 内嵌、把 LLM 塞进 C 主线程、改 Android 注入原理。

## 文档索引

| 文档 | 内容 |
|------|------|
| [research.md](research.md) | 开源项目调研、范式对比、与 scrcpy 机制分析 |
| [design.md](design.md) | 完整设计方案（架构、模块、安全、选型） |
| [api.md](api.md) | 本地控制 API 契约（HTTP / WebSocket） |
| [development-plan.md](development-plan.md) | 分期开发计划、里程碑、验收标准 |
| [user-guide.md](user-guide.md) | 对内试用用户指南 |
| [trial-checklist.md](trial-checklist.md) | M4 端到端试用清单 |

## 推荐阅读顺序

1. [research.md](research.md) — 为什么这样选  
2. [design.md](design.md) — 怎么做  
3. [api.md](api.md) — 客户端与 Agent 的接口  
4. [development-plan.md](development-plan.md) — 什么时候做完  

## 仓库布局（规划）

```text
scrcpy/                          # 本仓库
  app/src/ai_frame_sink.*        # Phase 1：帧旁路（待实现）
  app/src/ai_control_api.*       # Phase 1：本地 HTTP/WS（待实现）
  doc/ai/                        # 本目录：方案文档
ai-agent/                        # 旁路 Agent（同级或 submodule，Phase 0+）
```

AI 相关 C 代码以 meson option `-Dai_api` 控制（默认 **true**）；运行时仍须显式传 `--ai-api` 才会监听端口。

## 当前实现（可试用）

```bash
# 编译（已含 AI API）
meson setup x --reconfigure -Dai_api=true   # 或首次 wipe
ninja -C x app/scrcpy

# 启动投屏并打开控制面
./x/app/scrcpy --ai-api=127.0.0.1:27184

# 另开终端验证
curl -s http://127.0.0.1:27184/v1/status
curl -s http://127.0.0.1:27184/v1/frame.jpg -o /tmp/frame.jpg
curl -s http://127.0.0.1:27184/v1/input/tap \
  -H 'Content-Type: application/json' \
  -d '{"x":540,"y":1200}'

# Agent 旁路（Phase 3 混合感知）
cd ai-agent && python3 -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt
cp config.example.toml config.toml   # 填写 vlm.api_key
python -m agent status
python -m agent tree
python -m agent locate --text-contains 设置
python -m agent run --task "打开设置"
python -m agent doctor
python -m agent ui   # http://127.0.0.1:8765
```

用户指南：[user-guide.md](user-guide.md)
