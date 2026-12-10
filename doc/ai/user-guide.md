# scrcpy AI 用户指南（对内试用）

仅在**你拥有或已获授权**的设备上使用。Agent 可能误点支付/删除等操作，请保持旁观并善用暂停与确认闸。

## 10 分钟跑通清单

1. **连接手机**  
   开启 USB 调试；执行 `adb devices`，状态为 `device`。

2. **启动 scrcpy（带 AI 控制面）**

   ```bash
   cd /path/to/scrcpy
   ./run x --ai-api=127.0.0.1:27184
   ```

   看到投屏窗口，且日志中有 `AI control API listening`。

3. **检查 API**

   ```bash
   python -m agent doctor
   # 或
   curl -s http://127.0.0.1:27184/v1/status
   ```

4. **配置 Agent**

   ```bash
   cd ai-agent
   python3 -m venv .venv && source .venv/bin/activate
   pip install -r requirements.txt
   cp config.example.toml config.toml
   ```

   编辑 `config.toml`：填写 `[vlm] api_key`（以及可选 `api_base` / `model`）。

5. **打开 WebUI（推荐）**

   - **方式 A（工具栏）：** 在 scrcpy **右侧工具栏** 点 **AI** 图标（设置齿轮下方）。  
     会自动启动 WebUI 并打开浏览器。
   - **方式 B（命令行）：**

     ```bash
     cd ai-agent && python -m agent ui
     # 或
     ./open_ui.sh
     ```

   浏览器打开 `http://127.0.0.1:8765`，输入任务如「打开设置」，点开始。  
   出现黄色确认框时，人工点「允许」或「拒绝」。可用暂停/停止。

6. **或用命令行**

   ```bash
   python -m agent run --task "打开设置"
   ```

## 常用命令

| 命令 | 作用 |
|------|------|
| `python -m agent doctor` | 检查断线 / 无 control / 无帧 |
| `python -m agent tree` | 看控件树 |
| `python -m agent locate --text-contains 设置` | 解析点击目标 |
| `python -m agent ui` | Web 面板 |
| `python -m agent run --task "..."` | CLI 跑任务 |

## 安全说明

- **确认闸**：支付、删除、权限、验证码、协议同意等敏感文案会拦截，需人工确认（WebUI 弹框或 CLI 输入 `y`）。
- **包名白名单 / 黑名单**：在 `config.toml` `[safety]` 配置 `package_allowlist` / `package_blocklist`。
- **限速**：`min_interval_ms` 限制动作最小间隔。
- **Pause**：WebUI「暂停」后 Agent 不再发新动作（&lt;1s）。
- 调试可用 `--auto-confirm` / `safety.auto_confirm=true`，**不要在真实账号上使用**。

## 故障排查

| 现象 | 处理 |
|------|------|
| `DISCONNECTED` | scrcpy 是否在跑？`--ai-api` 端口是否正确？ |
| `NO_CONTROL` | 不要加 `--no-control` |
| `NO_FRAME` | 等几秒再试；确认未 `--no-video` |
| 控件树为空 | 首次 uiautomator2 需在手机上点允许；游戏/Flutter 可能无树，依赖视觉 |
| VLM 报错 | 检查 `api_key` / 网络 / 模型是否支持识图 |

## 审计

每次 `run` / WebUI 任务会在 `ai-agent/runs/<时间戳>/` 留下截图、动作 JSON、树摘要，便于复盘。
