# 端到端试用清单（M4）

- [ ] `adb devices` 显示目标机为 `device`
- [ ] `./run x --ai-api=127.0.0.1:27184` 出投屏窗口
- [ ] `curl http://127.0.0.1:27184/v1/status` 返回 `control:true` 且有 frame
- [ ] `python -m agent doctor` 输出 `ok`
- [ ] `config.toml` 已填 VLM key
- [ ] WebUI `python -m agent ui` 可打开
- [ ] 任务「打开设置」能完成或可清晰复盘失败步骤
- [ ] 人为构造敏感文案（如「确认支付」）时出现确认框，拒绝后不再继续危险点击
- [ ] 暂停后动作停止；继续后恢复
- [ ] 拔掉 USB / 关掉 scrcpy 后日志出现断线类错误并停止（不无限空转）
- [ ] 不传 `--ai-api` 时普通 scrcpy 仍可正常投屏操控
