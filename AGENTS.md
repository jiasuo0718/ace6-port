# AGENTS.md — hackios-oneplus-ace6-plq110 工作区约定

HackiOS（XNU 12377 + 未修改的 iOS 26.6.2 用户态）移植到 **一加 Ace 6（SM8750，型号 `PLQ110`，设备代号 `OP6113L1`）** 的顶层工作区。内核与用户态基线代码位于子模块（`hackios-xnu-kernel/`、`hackios-xnu-userland/`），主线基于 K90 `k90-port`，同时参考 `iidamie/hakios-oneplus-ace6` 的 Ace 6 专用实现。一加 Ace 6 专属板级代码位于 `devices/ace6/`，增量构建、打包与安全刷机脚本位于 `tools/ace6/`。背景速览见 [README.md](README.md)，文档入口见 [docs/README.md](docs/README.md)，待办清单见[待办与候选](docs/backlog/README.md)。

> **大目录访问约束**：严禁对 `out/`、`ace6-backup/` 等大型产物目录执行递归内容检索；检索代码仅限定在 `devices/`、`tools/`、`docs/` 或子模块 `src/` 目录内。

> **强制安全门（任何 AI Agent 必读）**：动手前必须先读[安全须知](docs/safety.md)与[体验说明](docs/user-guide.md)。仅处理一加 Ace 6 `PLQ110` 实验机；禁止跨固件版本或区域混刷、禁止降级已启用 ARB 的系统、禁止刷入他人提供的 `boot_b`、禁止 `fastboot flashing lock` 与未经确认的 `fastboot set_active b`。每次写分区或刷机前必须完成备份、`preflight` 与 RAM 验证并等待用户明确确认；机型、版本、ARB 或备份任何一项无法确认就立即停止，不得凭“同机型”猜测兼容。

## 1. 文档写作约定

1. **禁止按字符宽度硬换行**。一个段落占一行物理行，一个列表项占一行；代码块、表格行与标题行保持原样。存量文档可用 `python3 tools/unwrap_md.py [--check] <file.md>` 校验。
2. 二级标题按文档自上而下连续编号，格式为 `## 1. 标题`、`## 2. 标题`。增删或移动章节后同步核对页内锚点链接。
3. **禁止巨型段落与堆砌长句**。单段控制在 3～5 句以内、不超过 500 字符；包含多个独立事实点（哈希、寄存器偏移、验证判据、待办）时拆为列表或表格。
4. **文档按用途分类**。`docs/backlog/` 维护未完成事项与验收条件，`docs/plan/` 放架构设计与操作规范，`docs/analysis/` 放移植分析与实测数据，`docs/progress/` 放阶段性真机验证记录，`docs/backup/` 放分区备份与回滚手册。
5. **入口与可达性**。全项目专题入口统一维护在 [docs/README.md](docs/README.md)；提交前运行 `python3 tools/check-docs.py` 检查所有 Markdown 链接、锚点、二级标题编号、硬换行与长段落。

## 2. 代码行数约定

代码类文件（C / Objective-C / Python / Shell）单文件控制在 **1200 行以内**，按层与职责合理拆分，私有声明放入 `*_private.h` 或 `.inc` 片段。生成表或不可拆分的单入口状态机需在文件头注明原因。

该上限只约束**本项目从零编写的新文件**。上游文件或整文件 cherry-pick 的既有文件（如 `k90_mu_package.py`、`annibalemetal_diag.inc`、`lx_join.c`）不强制拆分——为凑行数硬拆会让后续同步与 cherry-pick 变得困难。要拆只在做本项目定制时顺带拆，并在提交说明里写清拆分原因。

## 3. 隐私与合规提交约束

本约束适用于顶层仓库及子模块中的全部代码、文档、配置与提交说明：

- **禁止提交设备与个人敏感信息**：包括本机绝对路径（如 `/Users/...`）、设备序列号、IMEI／IMSI／ICCID、出厂 Wi-Fi／蓝牙 MAC 地址、实际内网 IP、私有会话链接、分区备份与原始日志。
- **禁止提交第三方受版权保护的二进制**：Apple IPSW 系统镜像、提取的 iOS plist 原件、一加原厂固件（`gen80000_zap.mbn`、`tfa98xx.cnt`、`ktm*.bin`、`modem_a`、`bluetooth_a`、`vpu35_4v.mbn`）及运行时 `runtime.dtb` 必须保存在 `.gitignore` 忽略的 `out/` 或 `ace6-backup/` 目录下。
- 文档中的命令统一使用项目相对路径与 `$ANDROID_SERIAL`、`$BACKUP_DIR` 等环境变量占位符。

## 4. 提交规范

提交应对应可独立复核的阶段性成果（代码、验证结论与文档同步更新），避免零散文档小提交。提交信息采用英文（参照 Linux 内核与 K90 上游风格）：

1. 标题格式为 `<area>: <summary>`（祈使语气、首字母小写、句末不加句号，控制在 72 字符以内），`area` 取主要子系统如 `camera`、`audio`、`display`、`ufs`、`loader`、`tools`、`docs`。
2. 正文空一行后说明原因、关键实测数据与改动内容，末尾用 `Tested:` 标注**验证档位与构建标识**，格式为 `Tested: <host|ram|ufs> <构建 SHA 前 8 位> <设备/日期>`；未验证的写 `Not tested: <原因>`。三档含义见第 7 节第 2 条。用 `Refs:` 关联待办编号（如 `A1`、`A2`）。引入外部补丁时按第 9 节标注来源。

## 5. 真机安全操作与调试约束

一加 Ace 6 当前采用 **A 槽原厂 Android + B 槽驻留 iOS（Mu-Silicium UEFI + `xnuloader`）** 双系统方案，所有真机操作须遵守以下红线：

- **刷前必检与回滚保障**：每次刷入 `boot_b` 前必须确认当前系统版本/固件与镜像配方一致且不存在 ARB 降级风险，执行 `python3 tools/ace6/mac/local/k90_flash_slot_b.py preflight --image <boot.img>`，确认 96 MiB 镜像大小、Android boot v4 头、AVB hash footer 以及本地原厂回滚备份清单（`boot_a.img`、`boot_b.img`、`vbmeta_b.img`、LUN 0/4 GPT）完整无误；首次部署或更换内核/参数时还必须先做 RAM 临时启动验证。
- **禁止锁定 Bootloader 与无授权改分区**：不得执行 `fastboot flashing lock`，不得在未经明确确认的情况下修改 `userdata`、`super` 或非 `darwin_var`/`darwin_nvram` 分区。
- **UFS 写保护**：`devices/ace6/xnu26/plq110-ufs-write-guard.h` 与 loader 侧仅允许写入 `darwin_var` 与 `darwin_nvram`，严禁放开无关分区写权限。
- **`rsh.py` 与 Fastboot 命令长度**：通过 `tools/k90auto/rsh.py - <cmd>` 在活机 iOS 执行命令；单条 `fastboot oem sh` 命令正文不得超过 119 字节，推送临时诊断二进制必须严格按「先 `fastboot -s xnuloader oem push`，再 `fastboot -s xnuloader stage <file>`，最后 `rsh.py - pull <dst>`」顺序执行。
- **一轮一变量与离线推进**：真机调试按单变量收敛；设备离线时在 Mac 端完成代码修改、增量编译（`patch_md1_align.py` / `k90_board_kernel.py` / `k90_mu_package.py`）与宿主单元测试，待设备上线后集中刷入验收。

## 6. 根因定位与外部补丁取舍

- **优先引入有真机验证记录的外部补丁**：K90 与 Ace 6 上已通过真机验证的能力都可直接引入，不再限定只对齐 K90。当前可引入范围包括 K90 的原生相机预览、后主摄 IMX906 出图、WCD939x 麦克风录音，以及 Ace 6 侧 `iidamie/hackios-oneplus-ace6` 已验证的 Wi-Fi 160 MHz 与重连、Iris H.264/HEVC 硬解硬编、Safari 视频层与单遍合成。没有真机验证记录的实验性改动（例如自动亮度）仍需独立开关，补齐验收记录后才可默认开启。
- **坚持底层契约对齐**：遇到驱动或框架异常时，优先通过设备树（`runtime.dtb`）、传感器固件表、内核日志与活机符号探针定位苹果原生框架或高通硬件的真实契约，在内核驱动、板级配置或最小注入层解决根因，避免表象掩盖。
- **保持整机 `V54AP` 身份一致**：整机设备树保持 `V54AP`（iPhone 17 Pro Max / `1320×2868` `fb_rows=0`），相机资源复用 `23G90.V57OS` 的 `CMCaptureResources/V57` 并由 `libannibale-camv57.dylib` 做定向映射。

## 7. 每轮推进与证据规则

1. **轮次编号连续不复用**。每次真机推进或镜像产出记一轮（`g44`、`g45`…），轮次记录写在 `docs/progress/<编号>-<主题>.md`，正文只放结论与指针，过程细节与原始数据放 `docs/analysis/`。追溯「上一轮改到哪」只查这套编号，不靠对话记忆。
2. **验证分三档，记录必须标明是哪一档**：

   | 档位 | 含义 | 判据 |
   | --- | --- | --- |
   | `host` | 宿主单元测试、离线逻辑对照、`tools/tests/` | 脚本返回 0 且断言全过 |
   | `ram` | `fastboot boot` 临时启动，**不写任何分区** | 设备上的实际回显 |
   | `ufs` | 刷入 `boot_b` 后从 UFS 常驻启动 | 设备上的实际回显 |

   三档互不替代：`host` 通过不等于 `ram` 通过，`ram` 通过不等于 `ufs` 通过。只跑了 `host` 的结论，不得用于描述真机状态。
3. **回显即证据**。「已写入」「已修复」「已通过」这类结论性表述，必须由**命令原文 + 完整回显**支撑，并附构建 SHA 与时间戳；哈希类断言必须给出「期望值 / 实际读回值」两列。没有回显的，只能写 `未验证` 或 `待验证`。禁用措辞：`已完成`、`应该可以`、`理论上`、`基本没问题`——除后面紧跟回显来源。仅由计划或推断得出的结论，必须显式标注为推断并写明验证缺口。
4. **失败留痕不删除**。失败产物保留为 `.failed` 或归档目录；判断顺序永远是先看返回码 `$?`／`getvar result`，再看界面现象。
5. **收尾必答三问**（写入本轮记录末尾）：改了什么文件、验证到哪一档、哪条断言仍缺回显。

## 8. RAM 引导优先与不可逆操作

1. **内核参数、cmdline、驱动参数的改动一律先走 RAM 引导**：出 `ram-verify.img` → `fastboot boot` → 用 `oem log` 抓 live log → 判定 → 才决定是否 `flash-activate` 写 `boot_b`。**写盘是最后一步，不是第一步。**
2. **未经明确书面确认，禁止执行**：`fastboot set_active b` / `bootctl set-active-boot-slot 1`（loader 的 slot 判定对 hv4 失效，会陷入重启循环）、`fastboot flashing lock`、向 `darwin`/`darwin_var`/`darwin_nvram` 以外的分区写入、覆盖或还原 `ace6-backup/` 内的原厂镜像。
3. **退出前确认同步**。任何重启或断开 USB 前，确认 APFS Data 已完成回写；不在写盘过程中硬断电。

## 9. 外部补丁来源与归属

1. **提交正文固定标注来源**，格式为 `Source: <owner>/<repo>@<sha>`，紧跟一行 `Upstream-tested: <对方真机验证范围>`。例：`Source: iidamie/hackios-xnu-kernel@a86a01b7` / `Upstream-tested: PLQ110 23G90 RAM 启动，Wi-Fi 160 MHz 关联与九轮局域网双向传输`。
2. **能整文件同步的不混入本项目定制**。优先让文件内容与来源仓库保持一致，本项目改动放在独立提交里，便于后续跟上游更新。
3. **同步上游时先整文件覆盖，再逐条重放本地定制**。不要在混改后的文件上直接 merge。
4. 从外部引入的补丁，其真机验证范围不等于本项目验证结论；本项目仍需按第 7 节重新跑一遍对应档位。
