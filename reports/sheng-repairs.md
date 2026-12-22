# 小米平板 6S Pro（sheng）驱动修复测试分支

面向 8 GB 机型的 macOS 27.3、4 KiB 页配置。基于 [4f681ee](https://github.com/Steve233333/UniXNU-sheng/commit/4f681eef2cc57338d2ff3155438ee6582fc82a09)，保留此前的充电修订与[分析记录](sheng-driver-plans.md)。本分支改了板级驱动和测试，尚未完成目标内核构建或平板验收。仓库默认页大小及其他构建配置没有更改。

2026-12-22 真机回退：`99b89451` 对按键、平台休眠和背光时序的状态机改动在真机上出现锁屏后偶发无法亮屏。已把 `package/ButtonProbe.cpp`、`package/ShengSleep.cpp`、`package/ShengSleep.h` 和 `package/AppleARMBacklight.cpp` 恢复到 `4f681eef`（`99b89451` 之前）的已测试逻辑，并移除 `package/ShengKeyState.h`；定位、充电、Wi-Fi 扫描和摄像头改动保留。

## 在另一台电脑取回代码

在新目录的上一级运行以下命令。Git 会从各自的源仓库取回锁定的驱动子模块。GitHub 的源码 ZIP 只包含主仓库文件，不能代替递归检出。构建所需的其他公共依赖见[仓库说明](../README.md)。

```sh
git clone --recurse-submodules --single-branch --branch codex/sheng-8gb-driver-repairs https://github.com/Steve233333/UniXNU-sheng.git
cd UniXNU-sheng
git submodule status --recursive
```

要保留修复代码并对照旧版，可另建一个工作目录。以下命令只对照主仓库源码。

```sh
git worktree add --detach ../sheng-before-repairs 4f681eef2cc57338d2ff3155438ee6582fc82a09
```

## 改动和边界

| 路径 | 已实现 | 仍需验证 |
| --- | --- | --- |
| [电池管理](../package/ShengBattmgr.c) 与 [电池服务](../package/ShengBattery.cpp) | 标准 USB 端口仍只在在线、类型/适配器读数相符、总线电压为正且不超过 5.5 V 时沿用 SDP/CDP 限流。对实机报告的 Xiaomi HVDCP 3 Class-B（adapter 2、real 0x84、8.4 V、固件限流 1.6 A、端口上限 2.7 A），仅在电池温度 15–45°C、thermal level ≤1、输入未挂起且总线电压正常时每 5 秒最多升 400 mA，上限 2.7 A；升流期间每 10 秒刷新监测。过热、总线跌破 7 V、写入拒绝或超时会立即请求恢复原 1.6 A 并锁止。收到固件变更通知后撤销未发出的请求。[新增读数](../package/ShengChargeFlow.h)分开记录输入功率与双电芯净增量。 | 这是对已观测 HVDCP Class-B 场景的安全限流修正，不是小米专有 120 W 充电协议实现；实际能否提速、端口 AICL 如何回落仍需真机 15 分钟功率对照。没有任务期间强设电池电流、绕过认证或改写温控策略。 |
| [睡眠唤醒](../package/ShengSleep.cpp) | 已回退到 `4f681eef` 的已验证实现：平台休眠由 ArmCpu 等待，按键/合盖唤醒通知给电源管理；不做 `99b89451` 的候选源状态机改写。 | 99b 的状态机在真机锁屏唤醒偶发失败；回退版仍建议在真机做连续锁屏/亮屏验证，保持原核心级 PSCI 配置。 |
| [电源键](../package/ButtonProbe.cpp)与[背光](../package/AppleARMBacklight.cpp) | 已回退到 `4f681eef`：保留 420 ms 短按保持、唤醒键吞掉和原背光唤醒首帧时序；移除 `ShengKeyState.h` 的额外抑制/轮询状态机。 | 按键报告之后的行为由系统决定。未改锁屏验证、账号或密码。 |
| [Wi-Fi 定位输入](../package/WifiNet.cpp) 与 [locationd 支持修复](../board.toml) | `board.toml` 对 26C5035r 的 `locationd` 增加签名文本补丁，让 `+[CLWifiLocationProviderAdapter isSupported]` 返回真；目标偏移、原字节和替代码已用实际 26C5035r `/usr/libexec/locationd` arm64e 切片核对。`WifiNet.cpp` 在连接稳定 15 秒且周边记录过期时尝试异步刷新，常规间隔至少 60 秒、省电时 120 秒，并保护睡眠/连接中/已有扫描及过期回调。 | 之前的 `menu15` 实测镜像来自 `a8eeed12`，尚未包含 `4670f8` 的 `locationd` 补丁，所以旧机日志不能判定该修复失败。新镜像启动后仍需确认 `text-fixup: locationd+0xa99070 (4 bytes) applied`、`CLWifiLocationProviderSilo` 线程和地图/天气结果；没有伪造坐标或时间戳。 |
| [前后摄](../package/ShengVirtualUvc.cpp) | 仅对硬件初始化前可回退的分配或映射失败重试。视频传输要求识别设备，切换镜头或管道时丢弃残帧。每次打开先建立序号基准，同一会话内最多容许连续两帧重复。无效画面标记 UVC ERR，连续 4 次无新帧后关流，按 0.5、1、2、4 秒退避。关闭时复查队列。 | 共享相机数据通路，按单路使用和切换验证。没有启用双路并发，也没有把后置景深探测当作独立视频。真实传感器、图像颜色和方向、macOS 枚举仍需核实。 |

## 离线测试

在仓库根目录使用 Python 3、C11 和 C++17 编译器。脚本只编译主机用例，在临时目录运行，不会连接设备、下载组件或构建启动镜像。

```sh
python3 scripts/check-sheng-repairs.py
python3 scripts/check-sheng-repairs.py --debug
```

Windows 使用 `python` 也可。回退后保留电池管理、睡眠、盖子、扫描策略、UVC 协议和双摄工作线程测试。脚本从驱动提取实际函数，主机替代时钟、传感器、USB 和系统通知；99b 新增的按键/睡眠事件用例已随回退删除。没有编译完整 IOKit 或运行真实中断。

CI 在 package 后还会拆开 `boot-8gb.img` 的 v4 kernel → `UNXNFAT1` → FAT32 → `kernel.macho.adt`，硬检查其中存在 `locationd,a99070,80e26b39,20008052`。用同一个脚本检查此前实机运行的 `menu15` 镜像会因缺少该条目而失败；用已知存在的 `dyld_shared_cache_arm64e.11` 条目对照则通过，确认检查器不是固定报错。

## 上机核验

以下为带有本分支代码的测试系统中的只读命令，旧镜像没有新增字段。已有无法唤醒记录时，先观察普通锁屏操作，避免反复强制睡眠。保留可启动的原系统和恢复途径。

```sh
sysctl -n kern.unixnu_charger_diag | grep -E '^(battery|charger|charge-flow|hvdcp):'
sysctl -n kern.unixnu_disp_diag | grep -E '^\[(sleep|power key)'
sysctl -n kern.unixnu_wifi_diag | head -2
sysctl -n kern.unixnu_camera_diag
```

`hvdcp:` 行新增 `base_ma`（升流前的固件限流）和 `backoff`（是否已降档锁止）。`icl_sets_total`/`icl_tries` 与 `charger:` 的 `lim=` 共同说明写请求是否被接受、读回限制是否变化；`backoff=1` 后本根线不再请求升流。字段为负表示固件未提供该读数，不要当成零。按键/背光回退后，99b 的 `[power key]` 额外计数不再存在，使用旧版 `native_buttons_stats` 与 `sheng_sleep_stats` 观察。

1. 同充电头、线材、负载和相近电量温度下比较 15 分钟的变化。`usb_mw` 是当次读数估算的输入毫瓦数，负一表示不可用。`delta_mah` 是本次窗口内两路电量计的净变化，可为负。比较前确认 `samples` 递增且 `seconds` 覆盖对照窗口。断线、双电芯读数失效或采样相隔超过 180 秒会重置窗口。不要用型号额定功率判断实测速度。
2. 连续锁屏/亮屏多次，保持未解锁；回退版不提供 `from_sleep`/`from_blank`/`from_blank` 计数，观察旧版 `native_buttons_stats` 和 `sheng_sleep_stats` 的变化，确认每次按电源键都能亮屏。
3. 定位授权正常时对比地图请求前后的 `cached`、`refresh`、`done`、`stale` 和 `copied`，独立确认地图实际更新。计数不等于定位成功。
4. 分别预览后摄 `lens0`、前摄 `lens1`，再切回。检查 `probed`、`irq`、`hw`、`new` 和真实移动画面。持续增加的 `fill`、`grabfail` 或 `restart` 说明仍有问题。只需保留计数，无需共享图像、位置或无线网络标识。
