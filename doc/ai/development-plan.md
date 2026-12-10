# 开发计划

配套文档：[design.md](design.md)、[api.md](api.md)、[research.md](research.md)。

总体节奏：**约 8–10 周到可对内试用的 V1**（1–2 人）。按 Phase 串行；Phase 0 与 Phase 1 前期可部分并行。

---

## 总览

| Phase | 名称 | 周期 | 里程碑 |
|-------|------|------|--------|
| 0 | 旁路验证 | 3–5 天 | 证明 Agent 回路 |
| 1 | scrcpy 控制面 | 1.5–2 周 | **M1** 可编程 scrcpy |
| 2 | Agent MVP | ~2 周 | **M2** 窗口旁 AI Demo |
| 3 | 混合感知 | ~2 周 | **M3** V1 精度 |
| 4 | 产品化与安全 | 1.5–2 周 | **M4** 对内试用 |
| 5 | 增强 | 按需 2–4 周 | MCP / 本地模型等 |

---

## Phase 0 — 旁路验证（3–5 天）

**目的：** 不改 scrcpy，验证任务与模型是否可行。

### 任务

| # | 任务 | 产出 |
|---|------|------|
| 0.1 | 脚本：`adb screencap` + VLM + `adb shell input` | `ai-agent` 原型仓库 / 目录 |
| 0.2 | 对比 ADB tap 与手动点 scrcpy 窗口的延迟与失败模式 | 简短笔记（可写在本目录 `notes/`） |
| 0.3 | 选定默认云端 VLM 与 prompt 模板 | `ai-agent/prompts/v0.md` |
| 0.4 | 固定 3 条冒烟任务（如：打开设置 → 搜索） | 任务列表 |

### 验收

- 能跑通至少 1 条 ≥3 步的自然语言任务（成功率不要求高）
- 明确 Phase 2 要用的动作 JSON schema（与 [design.md](design.md) 一致）

### 退出标准

进入 Phase 1；并行可开始 `api.md` 实现拆分。

---

## Phase 1 — scrcpy 控制面（1.5–2 周）【关键路径】

**目的：** 在客户端提供帧 + 注入 API。契约见 [api.md](api.md)。

### 任务

| # | 任务 | 说明 |
|---|------|------|
| 1.1 | meson option `-Dai_api=` | 默认关闭 |
| 1.2 | 提高 `SC_FRAME_SOURCE_MAX_SINKS`（≥3） | 支持 screen + AI |
| 1.3 | 实现 `ai_frame_sink` | 软件帧 → JPEG 环形缓冲；`--ai-max-fps`、`--ai-jpeg-quality` |
| 1.4 | 实现 `ai_control_api` | `/v1/status`、`/v1/frame.jpg`、`/v1/input/*` |
| 1.5 | CLI：`--ai-api`、`--ai-token` | 仅 localhost |
| 1.6 | 接线 `scrcpy.c` | control 开启时才允许写输入 |
| 1.7 | 手工 / 自动化烟测 | curl 点坐标；窗口可见反馈 |
| 1.8 | 回归：不启 AI 时行为不变 | |

### 验收（M1）

- [ ] 投屏窗口开启时，`curl` tap 与鼠标点击同样生效
- [ ] `/frame.jpg` 与窗口内容一致；`--ai-max-fps` 生效
- [ ] 未传 `--ai-api` 时无监听端口、无额外明显开销
- [ ] token 错误返回 `UNAUTHORIZED`
- [ ] 坐标越界返回 `BAD_COORD`

### 交付物

- `app/src/ai_frame_sink.c/.h`
- `app/src/ai_control_api.c/.h`（或拆分为多文件）
- `doc/ai/api.md` 与实现一致（若有 diff 回写文档）

---

## Phase 2 — Agent MVP（~2 周）

**目的：** 自然语言 → 看帧 → 动作 → scrcpy API。

### 任务

| # | 任务 | 说明 |
|---|------|------|
| 2.1 | `exec/scrcpy_api.py` | 封装全部 HTTP API |
| 2.2 | 单步 / 循环 Agent | observe(frame) → VLM → act |
| 2.3 | CLI：`ai-run "任务"` | 最大步数、Pause（Ctrl+C / 文件旗标） |
| 2.4 | 审计目录 `runs/<id>/` | 每步截图 + JSON |
| 2.5 | 配置 `config.toml` | API 地址、模型、key |
| 2.6 | 冒烟任务集（5 条） | 记录成功率 |

### 验收（M2）

- [ ] 人工旁观下 5 条任务 ≥3/5 完成
- [ ] 任意时刻可停止 Agent
- [ ] 失败可从 `runs/` 复盘

### 交付物

- 可用的 `ai-agent` CLI
- `prompts/v1.md`

---

## Phase 3 — 混合感知（~2 周）

**目的：** 精度跃迁——控件树优先，视觉兜底。

### 任务

| # | 任务 | 说明 |
|---|------|------|
| 3.1 | 接入 uiautomator2 | 与 scrcpy **同一 device serial** |
| 3.2 | Locator 级联 | tree → VLM → OCR |
| 3.3 | 树 bounds → 帧坐标换算 | 启动时校准 / 按分辨率比缩放 |
| 3.4 | 文本输入策略 | `INJECT_TEXT` → 剪贴板 → ADB Keyboard 降级 |
| 3.5 | UI 稳定等待 | 帧 hash / 树签名 |
| 3.6 | 对比评测 | 同任务集：纯视觉 vs 混合 |

### 验收（M3）

- [ ] 原生系统 App 成功率明显高于 Phase 2 纯视觉
- [ ] Flutter / 无障碍树缺失场景仍能靠 VLM 尝试
- [ ] 越界坐标被拒绝，不注入

---

## Phase 4 — 产品化与安全（1.5–2 周）

**目的：** 对内可试用。

### 任务

| # | 任务 | 说明 |
|---|------|------|
| 4.1 | 敏感操作确认 | 支付 / 删除 / 权限 / 验证码 → `ask_user` |
| 4.2 | 简易 WebUI 或面板 | 输入任务、Pause、看日志（可外置） |
| 4.3 | 可选：scrcpy 菜单入口 | 「AI 助手」打开面板（可延后，先外置） |
| 4.4 | 包名白名单 / 限速 | 配置项 |
| 4.5 | 断线与错误提示 | server 挂了、无帧、无 control |
| 4.6 | 用户文档 | `doc/ai/user-guide.md`（本阶段新增） |
| 4.7 | 端到端试用清单 | 非开发同学 10 分钟跑通 |

### 验收（M4）

- [ ] 按文档可跑通一条完整任务
- [ ] 高危操作可被确认闸拦住
- [ ] 关闭 AI 相关选项后 scrcpy 回归通过

---

## Phase 5 — 增强（按需）

| 项 | 内容 | 依赖 |
|----|------|------|
| 5.1 | 规划 / 反思 / 记忆 | 参考 MobileAgent / minitap |
| 5.2 | MCP server | 把工具暴露给 Cursor |
| 5.3 | 本地模型 | Open-AutoGLM / 量化 VLM |
| 5.4 | UHID 输入路径 | 特殊 ROM / 输入场景 |
| 5.5 | WS 帧流 | 降低轮询延迟 |
| 5.6 | 虚拟显示后台任务 | 后期，非必须 |

无固定截止日期；按试用反馈排期。

---

## 人员分工建议

| 角色 | 聚焦 |
|------|------|
| A（C / 原生） | Phase 1；Phase 4 与窗口集成 |
| B（Python / AI） | Phase 0 / 2 / 3；安全闸与 WebUI |
| 重叠 | Phase 4 联调、评测任务集 |

单人串行：Phase 0 → 1 → 2 → 3 → 4。

---

## 立即下一步（已拍板按本方案执行）

1. ~~拍板架构~~ → 已采用「C 控制面 + Python Agent」
2. **开始 Phase 0**：创建 `ai-agent` 旁路原型（可与本仓同级）
3. **并行准备 Phase 1**：按 [api.md](api.md) 拆 C 文件与 meson option

---

## 进度跟踪（勾选）

### Phase 0

- [x] 0.1 旁路骨架 `ai-agent/`（ADB backend + CLI）
- [x] 0.3 prompt 模板 `ai-agent/prompts/v0.md` + `agent/prompts.py`
- [ ] 0.2 / 0.4 真机延迟对比与冒烟任务集（需连设备验收）

### Phase 1

- [x] meson `-Dai_api` + `ai_frame_sink` + `ai_control_api`
- [x] CLI：`--ai-api` / `--ai-token` / `--ai-jpeg-quality` / `--ai-max-fps`
- [x] `SC_FRAME_SOURCE_MAX_SINKS` → 4；AI 启用时强制软件解码
- [x] 客户端编译通过（`ninja -C x app/scrcpy`）
- [ ] M1 真机 curl 验收（需连设备）

### Phase 2

- [x] `scrcpy_api.py` + `loop.py` VLM 循环骨架
- [ ] M2 真机任务集验收

### Phase 3

- [x] 3.1 uiautomator2 控件树（`perceive/tree.py`）
- [x] 3.2 Locator 级联 tree → OCR → coords（`perceive/locator.py`）
- [x] 3.3 坐标换算（`perceive/coords.py` + 启动校准）
- [x] 3.4 文本输入策略（`text_input.py`）
- [x] 3.5 UI 稳定等待（`perceive/stability.py`）
- [x] CLI：`tree` / `locate` / `run --mode`
- [x] 单测：coords / tree find
- [ ] 3.6 真机对比评测 hybrid vs vision
- [ ] M3 真机验收

### Phase 4

- [x] 4.1 敏感操作确认闸（`safety/gate.py` + session 确认）
- [x] 4.2 WebUI（`python -m agent ui`）
- [x] 4.4 包名白名单/黑名单 + 限速
- [x] 4.5 `doctor` / 运行中断线与无帧处理
- [x] 4.6 `doc/ai/user-guide.md`
- [x] 4.7 `doc/ai/trial-checklist.md`
- [x] 4.3 scrcpy 右侧工具栏 AI 入口（`toolbar/ai.png` → `open_ui.sh`）
- [ ] M4 真机按清单勾验

### Phase 3

- [ ] M3 验收项全部勾选

### Phase 4

- [ ] M4 验收项全部勾选
- [ ] 补充 `user-guide.md`

### Phase 5

- [ ] 按需立项
