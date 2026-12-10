# 设计方案：scrcpy AI 操控

## 1. 目标与非目标

### 1.1 目标

| 层级 | 能力 |
|------|------|
| MVP | 自然语言 → 看屏 → 点击 / 滑动 / 输入 / 返回 / Home；可在现有投屏窗口旁观察 |
| V1 | 控件树优先；失败再 VLM；敏感操作确认；任务审计日志 |
| V2 | 规划 / 反思 / 记忆；多 App 长程任务；可选本地模型；MCP 对接 Cursor |

### 1.2 非目标

- 不改变 Android 侧注入原理（继续 `InputManager` / 可选 UHID）
- 不把 Auto.js 嵌进 scrcpy
- 不把完整 LLM 推理放进 C 客户端主线程
- 第一期不做 iOS、不做无 root 的游戏专用驱动

---

## 2. 总体架构

采用 **「薄控制面在 scrcpy 内，厚 Agent 在旁路进程」**：

```text
┌───────────────────────────── Desktop ─────────────────────────────┐
│  scrcpy 客户端 (C)                                                 │
│  ┌─────────────┐  frame_sink   ┌──────────────────┐               │
│  │ decoder     │──────────────►│ ai_frame_sink     │               │
│  └─────────────┘               │ (JPEG/RGB 环形缓冲)│               │
│  ┌─────────────┐               └────────┬─────────┘               │
│  │ controller  │◄── sc_control_msg ──────┤                         │
│  └──────▲──────┘                        │                         │
│         │                    ┌──────────▼──────────┐               │
│  SDL 人机输入                 │ ai_control_api      │◄── localhost  │
│                              │ HTTP + WebSocket    │               │
│                              └──────────▲──────────┘               │
└─────────────────────────────────────────┼─────────────────────────┘
                                          │
┌─────────────────────────────────────────┼─────────────────────────┐
│  ai-agent（Python，独立目录 / 同级仓库）                              │
│  ┌──────────┐  ┌────────────┐  ┌─────────────┐  ┌──────────────┐  │
│  │ Planner  │─►│ Perceivers │─►│ ActionExec  │─►│ SafetyGate   │  │
│  └──────────┘  │ tree+VLM   │  │ → API       │  │ confirm/log  │  │
│                │ +OCR       │  └─────────────┘  └──────────────┘  │
│                └─────┬──────┘                                      │
│                      │ ADB                                         │
│               uiautomator2 / dump                                   │
└────────────────────────────────────────────────────────────────────┘
                              │
                              ▼
                     Android (现有 scrcpy-server)
```

### 2.1 原则

1. **执行**：只经 `sc_controller_push_msg` → control socket（与鼠标同一条路）
2. **感知**：帧来自 decoder 旁路；控件树来自 ADB 旁路（不污染 control 协议）
3. **决策**：全部在旁路 Agent，便于换模型、热更新、接 MCP

### 2.2 集成选项排序（已选中等侵入）

| 优先级 | 方案 | 说明 |
|--------|------|------|
| 备选原型 | 纯旁路 + ADB | 零改客户端，延迟差 |
| **采用** | **frame_sink + HTTP/WS API** | 边界清晰，复用 controller |
| 后期可选 | 进程内嵌 Agent 循环 | 耦合高，不优先 |
| 不优先 | 重写协议客户端 / 改 server 协议 | 版本锁定成本高 |

---

## 3. scrcpy 客户端扩展（C）

### 3.1 模块

| 模块 | 职责 | 挂载点 |
|------|------|--------|
| `ai_frame_sink` | 实现 `sc_frame_sink`；最新软件帧 → JPEG/PNG 环形缓冲（drop-oldest） | `scrcpy.c` 与 screen / v4l2 并列 `add_sink` |
| `ai_control_api` | 本地 HTTP/WS：截帧、注入、状态 | 独立线程；仅 `127.0.0.1` |
| CLI | `--ai-api=`、`--ai-token=`、`--ai-jpeg-quality=`、`--ai-max-fps=` | `cli.c` / `options.h` |

### 3.2 构建

- 语言与现有一致：C11 客户端 + Java server（server **不改协议**）
- Meson 增加 option，例如 `-Dai_api=enabled`，**默认关闭**
- 依赖：现有 SDL / FFmpeg；HTTP 可用轻量嵌入式库或自研极简解析（实现阶段再定）

### 3.3 必改约束

- 将 `SC_FRAME_SOURCE_MAX_SINKS` 提到 ≥ 3（或经 regulator 扇出），以支持「窗口 + AI」
- AI 帧路径需要 **软件帧**（或 GPU→CPU 拷贝）；硬解直出纹理无法直接喂 VLM
- 坐标一律使用 **视频帧坐标系**，与现有 `INJECT_TOUCH_EVENT` 一致；由 server `PositionMapper` 映射设备坐标

### 3.4 可复用现有能力

| Flag / 能力 | 用途 |
|-------------|------|
| `--no-window` | 无窗仍可开 control（无 SDL 输入时由 API 驱动） |
| `--no-video-playback` | 只要帧给 AI、不要镜像时 |
| `sc_controller_push_msg` | 注入入口 |
| `START_APP` / clipboard 等 | 丰富动作 |

API 细节见 [api.md](api.md)。

---

## 4. Agent 旁路（Python）

### 4.1 目录规划（已落地核心）

```text
ai-agent/                 # 本仓旁路 Agent
  agent/
    loop.py               # hybrid 任务循环
    scrcpy_api.py         # HTTP 客户端
    adb_backend.py        # ADB 降级
    text_input.py         # 文本输入级联
    perceive/
      tree.py             # uiautomator2
      coords.py           # 设备↔帧坐标
      ocr.py              # RapidOCR
      locator.py          # tree → OCR → coords
      stability.py        # 帧/树稳定等待
  prompts/v1.md
  config.example.toml
  tests/
```

### 4.2 感知流水线（每步）

1. 拉帧（scrcpy API）+ 拉控件树（u2，短超时，如 300–800ms）
2. 若 `text` / `resourceId` / `description` 可命中 → bounds 中心 → scrcpy tap
3. 否则 → VLM（任务 + 历史 + 截图 + 可选树摘要）→ 结构化动作 JSON
4. 仍失败 → OCR / 滚动再试
5. 执行后等待 UI 稳定（帧差分或树签名变化），再进入下一步

### 4.3 统一动作空间

```json
{
  "action": "tap|swipe|type|key|back|home|launch|wait|done|ask_user",
  "x": 0,
  "y": 0,
  "x2": 0,
  "y2": 0,
  "text": "",
  "keycode": "",
  "app": "",
  "reason": ""
}
```

与常见 Phone Agent（如 Open-AutoGLM / Midscene）对齐，便于换模型。

### 4.4 与人机输入共存

- 用户鼠标 / 键盘与 AI **共用** `controller` 队列
- **Pause AI**：Agent 停发动作，用户接管
- 敏感步：`ask_user` → 桌面确认后再执行

---

## 5. 技术选型

| 层 | 选型 | 理由 |
|----|------|------|
| 执行总线 | scrcpy control API（新建） | 与窗口同源、延迟最低 |
| 控件感知 | uiautomator2 | 原生 UI 最稳 |
| 视觉（先） | 云端 VLM API | 最快验证 |
| 视觉（后） | Open-AutoGLM / Qwen-VL 本地 | 中文、隐私、成本 |
| Agent 运行时 | Python 3.11+ | 易接 u2 / OCR / 各家 SDK |
| 编排（先） | 自研轻量循环 | 可控 |
| 编排（后） | 可迁 LangGraph / 参考 minitap | 长程任务 |
| 参考实现 | minitap mobile-use、scrcpy-mcp、android-hid-agent | 少走弯路 |

---

## 6. 安全与合规

1. **确认闸**：支付、删除、权限弹窗、验证码 → `ask_user`
2. **审计**：每步截图缩略图 + 动作 JSON + 模型理由 → `runs/<id>/`
3. **限速**：默认动作间隔（如 ≥150ms）
4. **作用域**：可选包名白名单；禁止高危系统操作可配置
5. **API**：仅 localhost；可选 `--ai-token=`；文档标明仅授权自有设备

---

## 7. 仓库与上游策略

- **C 扩展**：留在本仓库 `app/src/`，meson 可选
- **Python Agent**：同级 `ai-agent/` 或 submodule，避免污染上游主逻辑
- 控制协议 **不扩展新 message type**（第一期）；语义能力全在 Agent
- 贡献上游时：AI 功能默认关闭，文档放在 `doc/ai/`

---

## 8. 成功指标（V1）

| 指标 | 目标 |
|------|------|
| 注入延迟（API→屏上响应） | 明显快于 `adb input` |
| 短任务（≤8 步，系统/常用 App） | 成功率 ≥70%（含确认闸场景） |
| Pause | &lt; 1s 生效 |
| 回归 | 关闭 AI 时 scrcpy 原行为不变 |

---

## 9. 风险与缓解

| 风险 | 缓解 |
|------|------|
| 帧 sink 上限 / 硬解无 CPU 像素 | 提 sink 上限；AI 路径软件解码或拷贝 |
| 控件树与视频分辨率不一致 | 统一换算到视频帧坐标；启动校准 |
| OEM 禁止注入 | 文档要求「USB 调试（安全设置）」；可选 UHID |
| 模型乱点 | 步数上限、Pause、确认闸、白名单 |
| 协议随版本变 | API 只依赖现有 `sc_control_msg`，版本锁定 |
| 与上游合并难 | meson option / 条件编译隔离 |
