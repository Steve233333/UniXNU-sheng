# Sheng 上游同步与 2026-12-22 晚间测试镜像

分支 `codex/sheng-upstream-sync` 在已实机确认的非充电修复（麦克风、Wi‑Fi 事件 15、旧电源键/背光）之上合并了 `UniXNU/UniXNU-sheng` 主线的 `2b4662bc`；本地核心使用 `UniXNU/UniXNU` 主线的 `484b8a6`。

## 本轮合入的上游改动

- ALS / 自动亮度：`abfc6515`、`52d4f428`、`1c44a3de`、`b8f7588a`、`3ee36709`，包括 FastRPC 低内存 DMA/SMMU、原生 macOS IOHIDEventService ALS、APSS 客户端类型、QSH 遥测、QRTR `RESUME_TX`/`NEW_LOOKUP` 和 ADSP GLINK 32 项发送队列。
- NativeMetal：从 `24d1597` 更新到 `7b8620c`，包含 PR #95 的 RW buffer 缓存一致性、WindowServer/GPU 旋转修补，以及 PR #96 的并行 shader 编译。
- AppleKeyStore：AppleKeyStoreState 从 `22556aee` 更新到 `f08daaac`，设备端加入 `693cd76a`、`70e201ea`、`db7a3896`、`f22fea09`，启动参数启用 `aks-keybag=1`。这是纯软件 keybag，不等同于 SEP。
- 显示：`ca975fc8`，启动参数启用 `dpu-vblank=1`。
- 充电热控：`401699a2`，加入 ShengAdc5Gen3、ShengChargeThermal、FCC/thermal level 控制和 smart_chg bypass v2。与分支原有 HVDCP 诊断、充电流统计及 ICL 升流逻辑合并；`BmThermalLevelMax` 与原有 HVDCP 字段同时保留。
- 运行环境：上游核心 `f56bff4` 默认关闭 Spotlight 索引；`484b8a6` 删除旧的 `org.unixnu.session-restorer` LaunchAgent；`11f8d60` 补上 smbfs 预链接。

## 保留的本分支修复

- `3054ec50`：macOS 麦克风启用时默认 2 ms 周期。此镜像之前的真机测试已确认录音和回放正常。
- `98b96487`：Wi‑Fi 扫描缓存更新后发布 Apple80211 事件 15。此镜像之前的真机测试已确认地图/天气定位恢复。
- `e12ed248`：已验证的旧电源键/平台休眠/背光时序；锁屏密码阶段按电源键不灭屏按系统行为保留。
- `board.toml` 的 `locationd,a99070,80e26b39,20008052` 签名文本补丁保留。
- Data 种子保持 `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`，即 `Steve233` / `0000` / 自动登录。

## runtime 与内核构建

- 新内核 SHA-256：`36def3d1295ef0b9c0e36f7514e278a56d37868a2a993da562e960ff99c1b8f9`
- runtime 重新构建，新的 NativeAdrenoMetal bundle：
  - CDHash：`2c8123b4da664585d2c4dd7bd579afb0892d311a`
  - 预编译 AIR 缓存：332 项
- 新 GPU addon（含所有 runtime 子 addon）：`54e50b27f410a112c674852e96b5ae1113029d29352065de6b350632b9b35648`
- 新 owner trust：`5c87710b187a1131491cd3d4931ebcacefb53100f44c5bacdd5cab472cf8d6ee`
- payload 内核（探测后）：`1ebb4d75f0952dc8e3b33f81f856ec1f7c3cedf4d4f5aabe318dc53db65a053e`
- payload 未压缩 SHA-256：`3d3f52e090180efb55e9d9d8d180ef525bbb71f34c019d488223c6cca4dbf37d`
- packed payload：`b30e5c1b55ef370d955ffad70e90ca48aa740dec0d4ecd296b47c7aaed32751b`
- 启动镜像大小：71,098,368 字节
- 启动镜像 SHA-256：`2de686c7114d28dc7827aa88be0abbe28a3e33e6e91db0bc72c79a2e706bf0ff`

镜像仍保留旧 UEFI/BootShim 前缀和原追加 DTB，只替换 UNXNFAT1 payload 并更新 ARM64 `image_size`。启动菜单默认超时 1 秒，默认第一项 `Boot`；第二项初始化 Data 仍需确认 `data-reset=1`。

## 已验证

- 主机：`check-battery-host.py`（20325 项）、`check-charge-thermal-host.py`（227 项）、`check-charger-auth-host.py`、`check-charge-policy-host.py`、`check-thermal-policy-host.py`、`check-aks-diag-export-host.py`、`check-qsh-als-host.py`、`check-sensors-fastrpc-host.py`、`check-qrtr-host.py`、Wi‑Fi 事件 15/扫描策略、音频与日志格式检查通过。
- 内核：XNU 4K 构建与预链接通过；prelink 包含 Compression/triggers/smbfs。
- payload/FAT 回读：kernel、ADT、Data、gpuaddon、trustcache 与 `unixnu.toml` 均与构建产物哈希一致；运行时 addon 中不再有 `org.unixnu.session-restorer`，有 `org.unixnu.spotlight-off.plist`。
- `verify-sheng-boot.py` 通过，ADT 含 locationd 修复。

## 尚未验证

尚未在当前镜像上做真机启动验收。建议先 `fastboot boot`，不写分区；重点检查：

1. 新的 NativeMetal 是否稳定、桌面和常用应用是否正常；shader 首次编译是否变快。
2. 自动亮度是否比旧版灵敏；`sysctl -n kern.unixnu_als_diag` 检查 ALS/HID 计数。
3. `sysctl -n kern.unixnu_charger_diag` 是否出现 `charger-thermal:`，检查 thermal level/FCC 写回和充电功率；包括拔插充电器、高温与睡眠唤醒。
4. `dpu-vblank=1` 后显示、锁屏、休眠唤醒是否稳定。
5. Spotlight 默认关闭是否符合预期；需要时应可通过创建 `/private/var/db/.unixnu-spotlight-enable` 并执行 `sudo mdutil -a -i on` 恢复。
6. 原有麦克风、地图/天气定位、电源键和 SMB 连接回归。
