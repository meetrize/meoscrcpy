# 虚拟 GPS 定位（强隐藏）功能方案

> 目标：在 scrcpy 右侧工具栏新增「定位」按钮，点击弹出高德地图选点，选点后让目标手机（root 机 `4eed0b60`）上**任意 App** 的定位都返回该坐标，并做到「强隐藏」——绕过所有 App 的定位检测。

---

## 1. 现状评估（已实际勘察）

### 1.1 设备侧

| 项目 | 结果 |
|---|---|
| 序列号 | `4eed0b60`（OPPO PJA110），另一台 `64e9b4e6`（小米 ishtar，未 root） |
| Android | 16（SDK 36） |
| Root | ✅ `su -c id` → `uid=0(root)`，context `magisk` |
| Magisk | 30.7（版本码 30700），SELinux **Enforcing** |
| LSPosed / Xposed | ❌ 未安装 |
| 已装模块 | `frame_hook`（「Camera2 Magic」，native 注入 cameraserver 的 hook 框架）、`trustusercerts` |
| `/data/local/tmp` | ✅ shell 可写（可作控制文件落点） |

关键结论：
- 设备 root + Magisk 30.7 具备 Zygisk 能力，具备做「强隐藏」的底层条件。
- 由于是 **Android 16**，官方 LSPosed 已停更且基本无法在该版本工作，因此强隐藏必须走 **Zygisk + 自制 hook 模块** 路线（详见 §3）。
- 项目里已经有一套 `frame_hook` native 注入框架（注入 `cameraserver` 改摄像头数据），其 `service.sh`/`auto_inject.conf`/`sepolicy.rule` 的注入模式可直接参考。

### 1.2 代码侧（本仓库是深度定制过的 scrcpy fork）

| 组件 | 位置 | 说明 |
|---|---|---|
| C 客户端（SDL3） | `app/src/` | 工具栏在 `toolbar.c`（20 个固定按钮 + 自定义按钮） |
| 控制协议（客户端） | `app/src/control_msg.{c,h}` | 消息类型 0..23，序列化/反序列化在此 |
| 控制协议（服务端） | `server/.../control/ControlMessage.java`、`ControlMessageReader.java` | 与服务端消息一一对应 |
| 控制分发（服务端） | `server/.../control/Controller.java` | `handleEvent()` 的 switch 分发 |
| AI 控制 API | `app/src/ai_control_api.c` | 客户端内的 HTTP 服务，每窗口独立端口，已代理控制消息，含 `/v1/input/*`、`/v1/app/start` 等 |
| WebUI | `ai-agent/`（Python，端口 8765） | `open_ui.sh` 负责启动并绑定到指定窗口的 API URL |

关键结论：
- 已经存在一条完整链路：**工具栏按钮 → `action_ai_assistant()` → `open_ui.sh` → WebUI → HTTP → `ai_control_api.c` → `sc_controller_push_msg()` → 控制消息 → Java 服务端**。
- 新增「定位」功能应**完全复用这条链路**，无需重新发明 UI/通信框架。

---

## 2. 核心技术难点：「强隐藏」到底难在哪

App 检测「定位是否伪造」的常见维度：

1. `Location.isFromMockProvider()` —— mock（test provider）定位返回 `true`，一眼识别。
2. `Settings.Secure.ALLOW_MOCK_LOCATION` / `MOCK_LOCATION_APP` —— 开发者选项是否开启了「模拟位置」。
3. GMS 融合定位 `FusedLocationProviderClient` —— 绝大多数 App 走 Google Play Services 的融合定位，并不直接走 `LocationManager`。
4. 网络层交叉验证 —— IP / 基站 / Wi-Fi 定位。

因此「强隐藏」的本质是：**在系统定位 API 之下伪造数据**，让 App 拿到的 `Location` 看起来来自真实 provider（`gps` / `network`），`isFromMockProvider() == false`，且不依赖「模拟位置」开发者选项。

最可靠的做法是 **hook 系统定位服务或定位 API**：

- 客户端 `android.location.LocationManager`（所有走原生定位 API 的 App）
- 服务端 `com.android.server.location.LocationManagerService`（`system_server` 内的单一咽喉点，连 GMS 融合定位最终也会落到这里）
- GMS 侧 `com.google.android.gms.location.FusedLocationProviderClient`（覆盖走融合定位的 App）

### 2.1 技术选型对比

| 方案 | 隐藏性 | 工作量 | Android 16 兼容 | 结论 |
|---|---|---|---|---|
| mock location（`addTestProvider`） | 弱（`isFromMockProvider()==true`） | 低 | ✅ | 仅阶段 1 打通链路用 |
| LSPosed Java hook | 强 | 中 | ❌ 官方停更，16 基本不可用 | 不推荐 |
| **Zygisk + `lsplant` 自制模块** | **强** | 高 | ✅ `lsplant` 持续维护，支持新 ART | **推荐（最终方案）** |
| 复用 `frame_hook` 注入 `system_server` | 强 | 高 | 需按版本适配 | 备选，参考其注入模式 |

> `lsplant` 是 LSPosed 的 ART 方法 hook 内核，独立成库、仍在维护，是「不用 LSPosed 也能 hook Java 方法」的现代方案。Zygisk 模块可以内嵌 `lsplant`，在 `system_server` 或所有 App 进程中 hook 任意 Java 方法。

---

## 3. 总体架构

```mermaid
flowchart TD
    A[工具栏「定位」按钮] --> B[打开高德地图页 map.html]
    B --> C[用户在地图上点选坐标]
    C --> D["POST /v1/location (lat,lng,accuracy,enabled)"]
    D --> E[客户端 AI 控制 API ai_control_api.c]
    E --> F[控制消息 SET_FAKE_LOCATION type=24]
    F --> G[设备端 Controller.java 分发]
    G --> H[写 /data/local/tmp/fake_loc.json]
    H --> I[Zygisk 模块读取坐标]
    I --> J["hook LocationManager / LocationManagerService"]
    J --> K[任意 App 拿到伪造 Location]
```

数据流要点：
- 每台手机对应一个 scrcpy 窗口，每个窗口有自己的 AI 控制 API 端口；「定位」按钮只作用于**本窗口绑定的那台手机**（多设备天然隔离）。
- 控制通道用**文件**（`/data/local/tmp/fake_loc.json`）而非 socket/广播：shell 可写、root 模块可读，实现最简单、无权限弹窗。

---

## 4. 分阶段实施

### 阶段 0：UI + 通信管道（纯客户端/服务端，先打通到「可写入坐标」）

**4.0.1 控制协议新增 `SET_FAKE_LOCATION`（type = 24）**

payload 设计（固定长度，简单可靠）：

```
type: 1 byte  (24)
enabled: 1 byte
lat: 8 bytes (double, BE)
lng: 8 bytes (double, BE)
accuracy: 4 bytes (float, BE)
```

改动点：

- `app/src/control_msg.h`：枚举加 `SC_CONTROL_MSG_TYPE_SET_FAKE_LOCATION`；union 加结构体 `{ bool enabled; double lat; double lng; float accuracy; } set_fake_location;`
- `app/src/control_msg.c`：`sc_control_msg_serialize()` 加 case（写 1 + 8 + 8 + 4 = 22 字节）；`sc_control_msg_log()` 加日志；`destroy()` 无需释放。
- `server/.../control/ControlMessage.java`：`TYPE_SET_FAKE_LOCATION = 24`，加 `createSetFakeLocation(...)` 工厂 + getter。
- `server/.../control/ControlMessageReader.java`：`read()` switch 加 case，`parseSetFakeLocation()` 读 `enabled/lat/lng/accuracy`。

**4.0.2 服务端处理**

- `server/.../control/Controller.java` 的 `handleEvent()` 加：
  ```java
  case ControlMessage.TYPE_SET_FAKE_LOCATION:
      Device.setFakeLocation(msg.getFakeEnabled(), msg.getFakeLat(),
                             msg.getFakeLng(), msg.getFakeAccuracy());
      return true;
  ```
- `server/.../device/Device.java` 新增 `setFakeLocation(...)`：阶段 0 先写入 `/data/local/tmp/fake_loc.json`（JSON 或纯文本 `lat lng accuracy enabled`），阶段 1 同时调用 mock provider，阶段 2 只负责写文件（由模块读）。

**4.0.3 客户端 HTTP 端点**

- `app/src/ai_control_api.c`：`handle_client()` 增加路由 `POST /v1/location` → `handle_location()`，解析 JSON `{lat, lng, accuracy, enabled}` 并 `sc_controller_push_msg()` 推送上述控制消息。

**4.0.4 工具栏按钮**

- `app/src/toolbar.c`：
  - `enum sc_toolbar_action` 在 `SC_TB_AI` 与 `SC_TB_ADD` 之间插 `SC_TB_LOCATION`（注意 `SC_TOOLBAR_BTN_COUNT` 已预留余量，但 `ICON_FILES[]` 需同步）。
  - `ICON_FILES[]` 增加 `"toolbar/location.png"`（需准备图标资源）。
  - `activate_button()` 加 `case SC_TB_LOCATION: action_location(tb); break;`
  - 新增 `action_location()`：参考 `action_ai_assistant()`，spawn 一个 `open_map.sh`，把本窗口的 `ai_api_port` / token 作为参数传给地图页。
- 新增脚本 `ai-agent/open_map.sh`（或复用 `open_ui.sh` 的端口发现逻辑），打开 `map.html?api=...&token=...`。

**4.0.5 地图页（高德 JS API）**

- 新增 `ai-agent/static/map.html`（或独立 HTML），要点：
  ```html
  <script>
    window._AMapSecurityConfig = { securityJsCode: '18e56f8c87fcb1e505535b7b7c28eba0' };
  </script>
  <script src="https://webapi.amap.com/maps?v=2.0&key=c151d4d73a95b3fcd4d2afb918bb35e8"></script>
  ```
- 地图点击事件取 `lnglat.getLng()/getLat()`，`fetch(api + '/v1/location', {method:'POST', body: JSON.stringify({lat,lng,accuracy:10,enabled:true})})`。
- 需注意高德 JS API key 有**域名白名单**，`localhost/127.0.0.1` 需要在高德控制台放行；`securityJsCode` 与 `key` 是敏感凭据，应做成可配置，勿硬编码进公开仓库。

### 阶段 1：mock location 打通（可被检测，用于验证整条链路）

- `Device.setFakeLocation()` 在阶段 0 基础上，额外用 `LocationManager.addTestProvider()` + `setTestProviderLocation()` 注入 mock 坐标。
- 前置条件：开发者选项开启「选择模拟位置信息应用」，且授予 shell 相应 `appops`/权限（可 `su` 下操作）。
- 验证目标：打开高德/Google Maps，看定位是否跳到选点。
- **局限**：`isFromMockProvider()==true`，非强隐藏，仅作为「链路打通」的里程碑。

### 阶段 2：强隐藏 Zygisk + lsplant 模块（最终目标）

**4.2.1 新建 Zygisk 模块工程（C++）**

- 依赖 Magisk Zygisk API（`zygisk.hpp`）与 `lsplant` 头文件/so。
- 模块入口通过 `ZygiskModule` 的 `onModuleLoaded`/`preAppSpecialize`/`postAppSpecialize` 注入到目标进程。

**4.2.2 hook 目标（按优先级）**

1. 客户端 `android.location.LocationManager`（覆盖原生定位 API 的 App）：
   - `getLastKnownLocation(String provider)` → 返回伪造 `Location`
   - `getLastLocation()` → 返回伪造 `Location`
   - `getCurrentLocation(String provider, ...)` → 返回伪造 `Location`
   - `requestLocationUpdates(...)` → 周期性回调伪造 `Location`
   - `isProviderEnabled(String)` / `getBestProvider(...)` → 保证 `gps`/`network` 可用
2. GMS 融合定位（覆盖走 `FusedLocationProviderClient` 的 App）：
   - `com.google.android.gms.location.FusedLocationProviderClient.getLastLocation()` 等
3. 服务端 `com.android.server.location.LocationManagerService`（`system_server` 内，**单一咽喉点**，连 GMS 最终也落这里；做对即可覆盖一切）：
   - `getLastLocation()` / `getCurrentLocation()` / 内部 `LocationProviderManager`

**4.2.3 构造「以假乱真」的 Location**

- `provider = "gps"`（或 `network`），`isFromMockProvider()` 默认 `false`，`accuracy` 可配置（默认 10m）。
- 坐标来源：读 `/data/local/tmp/fake_loc.json`，带缓存 + mtime/轮询（1s）实现热更新；`enabled=false` 时透传不 hook。

**4.2.4 安装与生效**

- `magisk --install-module <zip>`，重启或触发 zygote 重启；SELinux Enforcing 下需正确 `sepolicy.rule`（参考 `frame_hook`）。

**4.2.5 里程碑建议**

- 先做（1）客户端 `LocationManager` hook —— 快速见效、覆盖大部分原生定位 App。
- 再做（3）服务端 `LocationManagerService` hook —— 达成「覆盖一切（含 GMS）」的终极目标。
- （2）GMS hook 作为（3）未完成前的过渡，但因 GMS 版本更新频繁、易失效，非长期首选。

---

## 5. 具体文件改动清单

| 文件 | 改动 |
|---|---|
| `app/src/control_msg.h` | 新增枚举 `SET_FAKE_LOCATION`、union 字段 |
| `app/src/control_msg.c` | serialize / log / destroy 增加对应分支 |
| `server/.../control/ControlMessage.java` | 常量 + 工厂 + getter |
| `server/.../control/ControlMessageReader.java` | `read()` 分支 + `parseSetFakeLocation()` |
| `server/.../control/Controller.java` | `handleEvent()` 新增 case |
| `server/.../device/Device.java` | 新增 `setFakeLocation(...)` |
| `app/src/ai_control_api.c` | 新增 `/v1/location` 路由 + `handle_location()` |
| `app/src/toolbar.c` | 新增 `SC_TB_LOCATION` 按钮、图标、`action_location()` |
| `assets/`（图标资源目录） | 新增 `toolbar/location.png` |
| `ai-agent/open_map.sh` | 新增（打开地图页并绑定本窗口 API） |
| `ai-agent/static/map.html` | 新增（高德地图选点页） |
| `zygisk-fakeloc/`（新模块工程） | 阶段 2 的 Zygisk + lsplant 模块 |

---

## 6. 验证与测试方案

**链路测试（阶段 0）**
- 点「定位」按钮 → 地图弹出 → 选点 → `adb -s 4eed0b60 shell "cat /data/local/tmp/fake_loc.json"` 确认坐标写入。
- 抓取客户端日志确认 `SET_FAKE_LOCATION` 已发送、服务端已处理。

**弱隐藏测试（阶段 1）**
- 打开高德 / Google Maps 观察定位是否跳转到选点。

**强隐藏测试（阶段 2）**
- 自测 `Location.isFromMockProvider()` 返回 `false`（写个测试 App 或 `adb shell am` 调用验证）。
- 用实际 App 验证：微信/美团/抖音/导航类 App。
- `logcat` 确认 hook 命中（模块打印 `fakeloc` tag）。
- 交叉验证 `Settings.Secure.ALLOW_MOCK_LOCATION` 与 `MOCK_LOCATION_APP` 均未启用，证明非 mock 通道。

---

## 7. 风险与注意事项

1. **合规与责任**：伪造定位可能被用于刷单、游戏作弊、绕过风控/合规，违反平台条款甚至法律。仅建议用于自有设备的隐私保护、安全研究与测试，责任自负。
2. **凭据安全**：高德 `key` 与 `securityJsCode` 是敏感凭据，且有域名白名单限制；应做成可配置项，切勿提交到公开仓库。
3. **Android 16 ART 差异**：`lsplant` 对方法签名的解析需按 SDK 版本适配，hook `LocationManagerService` 内部方法尤为版本敏感，需多机型回归。
4. **GMS 频繁更新**：hook GMS 易失效，优先做服务端 `LocationManagerService` 单点覆盖。
5. **SELinux Enforcing**：模块的 SE 策略必须正确，否则注入/hook 会被拒（参考 `frame_hook/sepolicy.rule`）。
6. **网络层局限**：本地 hook 无法伪造 IP/基站/Wi-Fi 级定位；若 App 用 IP 反查定位，需额外 VPN/代理方案（可选扩展，不在本方案第一阶段）。
7. **多设备隔离**：务必保证按钮只作用于本窗口对应手机，避免误写另一台未 root 手机。

---

## 8. 建议的下一步

1. **先做阶段 0 + 1**（UI → 通信 → mock 定位），用最小成本打通整条链路并验证多设备隔离。
2. 链路稳定后，**再做阶段 2** 的 Zygisk + lsplant 模块，先 hook `LocationManager`，再攻 `LocationManagerService`。
3. 如果你希望我直接开始动手，建议从「阶段 0 的控制协议 + 服务端 + HTTP 端点」这一层开始（不依赖 root、不依赖地图、最易回归测试）。
