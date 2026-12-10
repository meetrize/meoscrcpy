# 调研报告：AI 控安卓与 scrcpy 机制

## 1. scrcpy 如何连接与操控手机

### 1.1 连接机制（启动阶段）

1. 用 **ADB** 选设备，`adb push` 推送 `scrcpy-server.jar`
2. `adb reverse` / `adb forward` 建立隧道
3. 在设备上以 **shell** 身份执行：

```bash
adb shell CLASSPATH=/data/local/tmp/scrcpy-server.jar \
  app_process / com.genymobile.scrcpy.Server <version> key=value...
```

4. 打开最多 3 条 socket：**video / audio / control**

**结论：ADB 只负责引导与隧道；运行期投屏与控制是自定义二进制协议。**

参考：`doc/develop.md`、`doc/connection.md`、`app/src/server.c`、`app/src/adb/adb_tunnel.c`。

### 1.2 操控机制（运行阶段）

| 方案 | scrcpy 是否使用 |
|------|-----------------|
| 每次 `adb shell input tap` | 否 |
| UIAutomator / Accessibility 选控件 | 否 |
| Auto.js 无障碍脚本 | 否 |
| OCR 找字再点 | 否 |
| `InputManager.injectInputEvent()` 注入 `MotionEvent` / `KeyEvent` | **是（默认 SDK 模式）** |
| 虚拟 HID（`/dev/uhid`）或 USB AOA HID | 可选 |

默认输入链路：

```text
桌面输入 → sc_control_msg → control socket
  → Controller.injectTouch / injectKeycode
  → Device.injectEvent
  → InputManager.injectInputEvent()
```

屏幕侧是 **MediaCodec 编码的真视频流**，不是截图 + OCR。

关键路径：

- 客户端：`app/src/input_manager.c`、`mouse_sdk.c`、`keyboard_sdk.c`、`controller.c`、`control_msg.c`
- 服务端：`server/.../control/Controller.java`、`wrappers/InputManager.java`、`device/Device.java`

### 1.3 对 AI 集成的含义

- scrcpy 提供 **极快、极准的坐标级执行通道**
- **不提供** 语义 UI（resourceId / 文案选择器）
- AI 必须自行解决「看见什么、点哪里」；scrcpy 负责「点下去」
- 可编程注入入口：`sc_controller_push_msg()`（无需 SDL）
- 帧获取：宜新增 `sc_frame_sink`（参考 `v4l2_sink` / `screen`）；避免依赖 `SDL_RenderReadPixels` / 裸 `adb screencap` 作为主路径

`SC_FRAME_SOURCE_MAX_SINKS` 已提高到 **4**（支持 screen + v4l2 + ai）。`SC_PACKET_SOURCE_MAX_SINKS` 仍为 2（AI 不消费 encoded packet）。

---

## 2. 主流操控范式对比

| 范式 | 原理 | 精度 | 速度 | 跨 App / 游戏 | 与 scrcpy |
|------|------|------|------|---------------|-----------|
| ADB 控制台 | `input tap/swipe/text` | 中 | 慢 | 坐标可用，文本常翻车 | 可降级，不作主通道 |
| 控件树 RPA（UIAutomator2） | XML / 节点树 | 原生 UI 很高 | 快 | WebView / Flutter / 游戏弱 | 互补：感知用它 |
| Auto.js / AutoJs6 | 无障碍 + 图色 / OCR | 中高 | 中 | 较广 | 与桌面投屏协同差；AutoJs6 已停更 |
| 纯 OCR / 模板匹配 | 截图找字找图 | 中 | 慢 | 最广 | 可用 scrcpy 帧 |
| VLM 视觉 Agent | 截图 → 多模态模型 → 动作 | 中高且提升快 | 受模型延迟约束 | 最广 | 与 scrcpy 最契合 |
| scrcpy 协议注入 | 二进制触摸 / 按键 | 坐标极高 | 最快 | 无语义 | 本仓库原生能力 |

工业界可靠栈通常是 **分层**：控件树优先 → 视觉 / OCR 兜底 → 执行走注入而非 shell。

---

## 3. 开源 AI 控安卓项目

### 3.1 完整 GUI Agent

| 项目 | 定位 | 感知 | 执行 | 对本方案价值 |
|------|------|------|------|--------------|
| [X-PLUG/MobileAgent](https://github.com/X-PLUG/MobileAgent) | 系列成熟（v3 + GUI-Owl） | 视觉 VLM | ADB 类动作 | SOTA 参考、长程任务 |
| [minitap-ai/mobile-use](https://github.com/minitap-ai/mobile-use) | 工程向，AndroidWorld 表现强 | UIAutomator2 + LLM | ADB / u2 | **编排与 SDK 参考** |
| [MadeAgents/mobile-use](https://github.com/MadeAgents/mobile-use) | 分层反思 | 截图 VLM | ADB | 规划 / 反思思路 |
| [zai-org/Open-AutoGLM](https://github.com/zai-org/Open-AutoGLM) | Phone Agent + 9B 模型 | 视觉 | ADB | 中文 App / 本地模型 |
| [MagicAgent-GUI/MagicGUI](https://github.com/MagicAgent-GUI/MagicGUI) | 荣耀端侧 7B | 视觉 grounding | 统一动作空间 | 端侧低延迟路线 |
| [TencentQQGYLab/AppAgent](https://github.com/TencentQQGYLab/AppAgent) | 探索 + 知识库 | 视觉 | ADB | 先探索再建知识 |
| [MobileLLM/AutoDroid](https://github.com/MobileLLM/AutoDroid) / DroidBot-GPT | 学术较早 | 控件状态文本化 | DroidBot / ADB | UI 状态 → LLM |

### 3.2 自动化底座

| 项目 | 作用 |
|------|------|
| [openatx/uiautomator2](https://github.com/openatx/uiautomator2) | Python 控原生控件，感知层标配 |
| [Midscene Android](https://midscenejs.com/platforms/android) | 视觉驱动自动化（JS/SDK） |
| [firerpa/lamda (FIRERPA)](https://github.com/rev1si0n/lamda) | 选择器 + OCR + 虚拟屏 + MCP |
| [pockebot/openpocket](https://github.com/pockebot/openpocket) | 本地优先 ADB Agent 框架 |

### 3.3 与 scrcpy 直接相关

| 项目 | 价值 |
|------|------|
| [JuanCF/scrcpy-mcp](https://github.com/JuanCF/scrcpy-mcp) | MCP：截图 / 点击走 scrcpy 协议，失败再 ADB |
| [Tommyapi/android-hid-agent](https://github.com/Tommyapi/android-hid-agent) | scrcpy UHID + UIAutomator XML 定位 |

社区已验证方向：**感知用树 / 视觉，执行用 scrcpy。**

---

## 4. 方案选型结论

| 选项 | 结论 |
|------|------|
| 主方案 | **混合 Agent**：scrcpy 作执行总线 + 双感知（树优先 + VLM/OCR） |
| 集成形态 | scrcpy 内 **frame_sink + 本地 HTTP/WS API**；Agent 旁路进程 |
| 不推荐作主路径 | 纯 Auto.js、纯 OCR、纯 `adb shell input` |

详见 [design.md](design.md)。
