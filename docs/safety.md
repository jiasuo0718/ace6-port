# 安全须知与刷机红线

本文是所有体验用户和 AI Agent 在操作一加 Ace 6（`PLQ110`）之前的必读文档。项目仍处于实验阶段，目前仅在一台 PLQ110 真机上验证过；写分区、刷 `boot_b`、改动分区表都可能导致数据丢失、无法开机或硬件变砖。

> **高危提示**：不要把这套系统装到你的唯一手机或主力机上，也不要把本项目当作“日常可用 iOS”。同机型不等于固件通用；不同 ColorOS/固件版本、不同批次或不同区域的镜像不得混刷。

## 1. 适用范围与已知限制

- 仅支持一加 Ace 6 `PLQ110`，且必须已解锁 Bootloader 并通过 Magisk / KernelSU 获取 root；其他机型不要尝试。
- 必须使用当前手机系统版本对应的原厂材料，并在本机用 `tools/release/assemble.py` 合成专属镜像；不要使用别人生成的 `boot-ios.img`、`boot_b` 或固件包。
- 同一机型的不同固件版本也可能存在分区布局、设备树、`vbmeta`、`dtbo`、`vendor_boot` 或 ARB 差异；版本不一致时脚本必须停止，不能绕过。
- 这不是完整可日常使用的 iOS：没有完整的 App Store 登录/下载链路，很多解密 `.ipa` 会因签名、Keychain 或 App Attest 无法登录；WCD939x 内置麦克风录音等音频工作仍未完成。
- 仓库不包含 Apple iOS 系统文件、一加原厂固件、个人设备备份或原始诊断日志；这些材料必须由使用者从自己的 IPSW 与手机中提取，且不得提交到仓库或公开分享。

## 2. ARB 与固件版本红线

- 按社区和 ROM 站截至 2026-12 的整理记录，国行 PLQ110 从 `ColorOS PLQ110_16.0.5.700(CN01) A.39` 及之后版本启用 Anti-Rollback（ARB，防回滚熔断）。执行前必须以自己手机“设置 → 关于本机 → 版本信息”和最新资料再次确认，不能假设旧版本一定没有 ARB。
- 禁止把已启用 ARB 的手机降级到更早版本。ARB 属于硬件级防回滚，强行降级可能导致设备彻底无法启动，且普通线刷无法恢复。
- 禁止因为“都是 Ace 6”就混用不同版本或不同区域固件的 `boot`、`init_boot`、`vbmeta`、`dtbo`、`vendor_boot`、`modem` 等镜像；也不要在系统升级后继续沿用旧版本生成的 `boot-ios.img`。
- 合成阶段若 `assemble.py` 报固件版本不匹配，或 `preflight` 报镜像/备份异常，必须停止并重新准备与当前系统匹配的材料，不得绕过检查。

## 3. 强制操作顺序

1. 先阅读本文、[体验说明](user-guide.md)和[分区备份与恢复](backup/README.md)，确认这是一台允许折腾的实验机。
2. 备份原厂 `boot_a`、`boot_b`、`vbmeta_b` 与 LUN 0/4 GPT 到 `ace6-backup/`，核对校验和并确认回滚路径。
3. 记录当前系统版本、Android 槽位、Bootloader/root 状态，复核 ARB 风险和固件版本；不匹配就停止。
4. 使用本机 IPSW 与本机提取的固件，通过 `tools/release/assemble.py` 在本机合成 `boot-ios.img`，绝不下载或复用他人镜像。
5. 先运行 `flash preflight`；首次部署、更换内核或参数时，还必须运行 `flash ram-verify` 做内存临时启动验证。任何一步失败都停止。
6. 每次写分区、写系统盘、刷 `boot_b` 或切换槽位前，列出设备序列号、目标分区、镜像 SHA-256、风险与回滚方法，并等待用户明确确认。
7. 禁止执行 `fastboot flashing lock`、未经确认的 `fastboot set_active b` 和任何非目标分区写入；重启或断开 USB 前确认 APFS 已同步。

## 4. 必须立即停止的情况

- 机型不是 `PLQ110`，Bootloader 未解锁，没有 root，或设备不在预期槽位。
- 当前系统版本、区域、固件材料与配方不一致，或 ARB 状态无法确认。
- `ace6-backup/` 缺失，`preflight` 失败，镜像大小/SHA-256/AVB footer 不符，或 `ram-verify` 未能实际启动到预期界面。
- 要求刷入他人提供的 `boot_b`、来源不明镜像、跨版本固件，或要求跳过备份、预检与 RAM 验证。
- 要求执行 `fastboot flashing lock`、`fastboot set_active b`，或未经确认修改 `userdata`、`super` 等分区。
- 有人把本项目当作日常主力系统，或要求保证 App Store 登录/下载、所有 IPA 可登录及“已修复”等未验证结论。

## 5. 给 AI Agent 的强制指令（可复制）

```text
你在协助部署 hackios-oneplus-ace6-plq110。开始前必须完整阅读仓库的 docs/safety.md、docs/user-guide.md、docs/backup/README.md 和 AGENTS.md，并严格遵守以下红线：
1. 只处理一加 Ace 6 PLQ110。先只读核对机型、当前 ColorOS/固件版本、Bootloader 解锁状态、root、当前 Android 槽位、UFS LUN 0/4 分区表和 ARB 风险；任何一项不匹配或无法确认就停止并报告，不要猜。
2. 禁止降级已启用 ARB 的系统；禁止混用不同固件版本或区域的 boot、init_boot、vbmeta、dtbo、vendor_boot、modem 镜像；禁止刷入来源不明或他人提供的 boot_b。
3. 必须先完成原厂分区备份（boot_a、boot_b、vbmeta_b、LUN 0/4 GPT）和校验，缺失备份不得继续。必须使用本机 IPSW 与从本机提取的固件，通过 tools/release/assemble.py 在本机合成镜像。
4. 刷 boot_b 前必须先运行 flash preflight；首次部署、更换内核或参数时，还必须运行 flash ram-verify 做内存临时启动验证。任何一项失败都停止，不得跳过。
5. 每次写分区、写系统盘、刷 boot_b 或切换槽位前，先列出设备序列号、目标分区、镜像路径与 SHA-256、风险与回滚方法，等待我明确确认后再执行。禁止执行 fastboot flashing lock、未经确认的 fastboot set_active b，以及修改未经确认的分区。
6. 这是仅在一台真机上验证的实验项目：没有完整 App Store 登录/下载支持，解密 IPA 可能登录失败，不是日常主力系统。不要承诺稳定、不要承诺修复未验证问题，也不要把静态参数对齐或“能开机”当成修复。
7. 每次操作后给出实际命令与完整回显作为证据；未验证的内容明确标注“未验证”。如果设备离线、报错或版本不明，停止并报告下一步需要我提供什么。
```

## 6. 与其他文档的关系

- [体验说明](user-guide.md)：完整准备、固件提取、镜像合成、分区部署与刷入步骤，以及可交给 AI Agent 的分步提示词。
- [分区备份与恢复](backup/README.md)：刷写前的原厂分区备份、校验与回滚方法。
- [AGENTS.md](../AGENTS.md)：工作区约定、提交规范、真机安全约束与 RAM 引导优先规则。
