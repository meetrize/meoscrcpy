# AI Control API 契约（草案）

scrcpy 客户端在启用 `--ai-api=HOST:PORT` 时，于本机提供 HTTP（及可选 WebSocket）接口，供旁路 Agent 取帧与注入输入。

**状态：设计草案（Phase 1 实现）。** 实现前允许微调路径，但语义应保持稳定。

---

## 1. 通用约定

| 项 | 约定 |
|----|------|
| 默认绑定 | `127.0.0.1`（禁止默认 `0.0.0.0`） |
| 协议版本 | URL 前缀 `/v1` |
| 坐标 | **视频帧像素坐标系**，原点左上，与 scrcpy touch 消息一致 |
| 鉴权 | 若启动时指定 `--ai-token=TOKEN`，请求头 `Authorization: Bearer TOKEN` |
| 内容类型 | 请求 JSON：`application/json`；帧：`image/jpeg` |
| 时间 | Unix 毫秒时间戳 `ts` |

### 1.1 统一写操作响应

```json
{
  "ok": true,
  "seq": 42,
  "ts": 1733817600000
}
```

### 1.2 错误响应

```json
{
  "ok": false,
  "error": "BAD_COORD",
  "message": "x out of frame bounds",
  "ts": 1733817600000
}
```

| error 码 | 含义 |
|----------|------|
| `UNAUTHORIZED` | token 无效或缺失 |
| `NO_CONTROL` | 当前会话未启用 control |
| `NO_FRAME` | 尚无可用视频帧 |
| `BAD_COORD` | 坐标越界或缺失 |
| `BAD_REQUEST` | JSON / 参数非法 |
| `BUSY` | 队列过载或关闭中 |
| `UNSUPPORTED` | 当前构建未启用 AI API |

---

## 2. 状态

### `GET /v1/status`

返回会话与帧元数据。

**响应示例：**

```json
{
  "ok": true,
  "device_name": "Pixel 8",
  "serial": "ABC123",
  "control": true,
  "video": true,
  "frame": {
    "width": 1080,
    "height": 2400,
    "seq": 1203,
    "ts": 1733817600000
  },
  "api_version": 1
}
```

---

## 3. 帧

### `GET /v1/frame.jpg`

返回最新一帧 JPEG。

| Query | 类型 | 说明 |
|-------|------|------|
| `wait_new` | `0`/`1` | 为 `1` 时阻塞直到比客户端已知更新的帧（见 `since_seq`） |
| `since_seq` | int | 与 `wait_new=1` 合用：等待 `seq > since_seq` |
| `timeout_ms` | int | 等待超时，默认 5000；超时 `NO_FRAME` 或返回旧帧（实现选定，文档写死一种） |

**响应头建议：**

- `Content-Type: image/jpeg`
- `X-Frame-Seq: 1203`
- `X-Frame-Width: 1080`
- `X-Frame-Height: 2400`
- `X-Frame-Ts: 1733817600000`

### `WS /v1/stream`（可选，Phase 1.5+）

服务端推送降采样 JPEG 二进制帧或 JSON 元数据 + 二进制。第一期可不实现，Agent 轮询 `frame.jpg` 即可。

---

## 4. 输入

所有输入要求 `control == true`，否则 `NO_CONTROL`。

### `POST /v1/input/tap`

```json
{
  "x": 540,
  "y": 1200,
  "duration_ms": 0
}
```

| 字段 | 说明 |
|------|------|
| `x`, `y` | 帧坐标，必填 |
| `duration_ms` | `0` 或省略 = 单击；`>0` = 长按 |

映射：`INJECT_TOUCH_EVENT`（down → up；长按则中间保持）。

### `POST /v1/input/swipe`

```json
{
  "x1": 540,
  "y1": 1800,
  "x2": 540,
  "y2": 600,
  "duration_ms": 300
}
```

映射：一系列 `INJECT_TOUCH_EVENT` move，或等价滚动策略（实现选定，需保证轨迹平滑）。

### `POST /v1/input/touch`

实时触控（按下 / 移动 / 抬起），用于 WebUI 等跟手拖拽：

```json
{
  "action": "down",
  "x": 540,
  "y": 1200
}
```

| 字段 | 说明 |
|------|------|
| `action` | `down` / `move` / `up` / `cancel` |
| `x`, `y` | 帧坐标；越界时钳制到边缘 |

映射：单次 `INJECT_TOUCH_EVENT`。客户端应在 pointerdown→move→up 链路中连续调用。

### `POST /v1/input/key`

```json
{
  "keycode": 4,
  "action": "click"
}
```

| 字段 | 说明 |
|------|------|
| `keycode` | Android `KeyEvent` 键码（int） |
| `action` | `down` / `up` / `click`（down+up） |

亦允许字符串别名（实现可支持）：`BACK`、`HOME`、`ENTER`、`VOLUME_UP` 等。

### `POST /v1/input/text`

```json
{
  "text": "hello"
}
```

映射：`INJECT_TEXT`。超长文本可分段；失败由 Agent 侧降级剪贴板。

### `POST /v1/input/back`

无 body 或 `{}`。等价 BACK / `BACK_OR_SCREEN_ON` 策略（与 scrcpy 快捷键行为对齐）。

### `POST /v1/input/home`

注入 `KEYCODE_HOME`。

### `POST /v1/input/rotate`

无 body 或 `{}`。发送 `ROTATE_DEVICE`。

### `POST /v1/input/notification`

```json
{ "action": "expand" }
```

| `action` | 说明 |
|----------|------|
| `expand` / `open` / `toggle` | 展开通知栏 |
| `collapse` / `close` | 收起面板 |

### `POST /v1/app/start`

```json
{
  "name": "Settings"
}
```

或：

```json
{
  "package": "com.android.settings"
}
```

映射：已有 `START_APP`（具体字段以现有 control 消息为准）。

---

## 5. CLI 开关（规划）

| 选项 | 说明 |
|------|------|
| `--ai-api=IP:PORT` | 启用 API，例如 `127.0.0.1:27184` |
| `--ai-token=TOKEN` | 可选 Bearer token |
| `--ai-jpeg-quality=N` | 1–100，默认如 80 |
| `--ai-max-fps=N` | 帧缓冲更新上限，降低 CPU（如 5） |

未指定 `--ai-api` 时，不创建 sink / 不监听端口。

---

## 6. Agent 调用示例

```bash
# 状态
curl -s http://127.0.0.1:27184/v1/status

# 截帧
curl -s http://127.0.0.1:27184/v1/frame.jpg -o frame.jpg

# 点击
curl -s http://127.0.0.1:27184/v1/input/tap \
  -H 'Content-Type: application/json' \
  -d '{"x":540,"y":1200}'
```

带 token：

```bash
curl -s http://127.0.0.1:27184/v1/status \
  -H 'Authorization: Bearer SECRET'
```

---

## 7. 实现映射表

| API | scrcpy 内部 |
|-----|-------------|
| tap / swipe / long-press | `SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT` |
| key / home | `SC_CONTROL_MSG_TYPE_INJECT_KEYCODE` |
| text | `SC_CONTROL_MSG_TYPE_INJECT_TEXT` |
| back | `BACK_OR_SCREEN_ON` 或 `KEYCODE_BACK` |
| app/start | `SC_CONTROL_MSG_TYPE_START_APP` |
| frame.jpg | `ai_frame_sink` 环形缓冲最新 JPEG |

注入统一经 `sc_controller_push_msg()`，与 SDL 输入共享队列。

---

## 8. 非目标（本 API 不做）

- 不返回 UIAutomator 控件树（由 Agent 经 ADB / u2 自行获取）
- 不内置 LLM 推理
- 不替代 scrcpy 主 UI 快捷键体系
- 第一期不做远程（非 localhost）部署支持
