# sheng 8 GB 的 macOS 驱动修复方案与主机测试

适用于小米平板 6S Pro，macOS 27.3（26C5035r），4 KiB 页。基于设备树版本 [2798987](https://github.com/Steve233333/UniXNU-sheng/commit/27989871307bbfed5ba2d384ebd102d6adfbdc78)。这是独立测试分支上的工程方案。充电已有代码变更，其他项目处于验证设计阶段。未对实机故障作确诊，模拟结果不代表硬件已修好。

| 优先级 | 现象 | 第一项改动 | 通过条件 |
|---|---|---|---|
| P0 | 睡眠后按键无响应或保持黑屏 | 验证可用唤醒源，区分 CPU、系统通知和首帧 | 连续多轮能恢复且不向未授权用户显示桌面 |
| P1 | 亮到密码界面后再次短按偶尔不灭屏 | 区分唤醒按键和下一次真实按键 | 每次独立短按只对应一次请求，仍保持锁定 |
| P1 | 锁屏亮屏偶发慢 | 每轮只建立一次时间基准，核对有效帧 | 缩短慢路径且没有旧画面闪现 |
| P1 | 充电慢 | 防止类型切换时写入错误输入限流，核对固件状态 | 同条件下稳定提升电量增速且保护措施正常 |
| P2 | 地图无法自动定位 | 区分提供程序、扫描、过期过滤与定位成功 | 无需手动扫描，重新唤醒后也能正常更新 |
| P2 | 前摄、后摄不可用或黑屏 | 分镜头记录探测、启动、帧序号和 UVC 数据 | 两个镜头分别能提供持续更新的真实画面，切换无残留 |

## 1　睡眠与电源键唤醒

[启动策略](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/BootWatchdogPolicy.c#L91-L99)包含 `platform-sleep=1`。[XNU](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/patches/xnu-12377/sheng-platform-sleep.patch#L99-L108)只在平台钩子安装后解除默认禁用。[板级默认值](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengSleep.cpp#L203-L229)为核心级 0x40000004，实际执行还取决于 ArmCpu。不要启用[上游实测可能重启到 fastboot 的整簇断电模式](https://github.com/UniXNU/UniXNU-sheng/commit/0d003387e44240ef33cf131d22ac4c1978ef68c6)。

- **进入前。** [板级](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengSleep.cpp#L141-L170)检查按键与盖子状态用于打印。[CPU](https://github.com/UniXNU/ArmCpu/blob/13a27d44b1693cfe9073af6ab6264f8a307eccf7/ArmCpu.cpp#L1613-L1625)依靠中断使能位判断是否有唤醒源。要按本轮交集核对按键就绪、盖子策略、实际中断与定时退路。若都不可用，应中止深睡、恢复已暂停的设备。不要把共享中断的使能位直接视作可用的开盖动作。
- **恢复时。** [候选选择](https://github.com/UniXNU/ArmCpu/blob/13a27d44b1693cfe9073af6ab6264f8a307eccf7/ArmCpuSleep.h#L99-L109)取最小编号。[断电恢复](https://github.com/UniXNU/ArmCpu/blob/13a27d44b1693cfe9073af6ab6264f8a307eccf7/ArmCpu.cpp#L1753-L1781)只尝试一项。模拟同时挂起 240 与 513，盖子候选 240 被板级拒绝后，电源键 513 仍可有效。建议遍历本轮已挂起的候选，每个只确认一次，区分唤醒来源和需要抑制的物理按键，避免重复请求用户活跃状态。
- **可观测性。** 在每轮进入前清除上一轮的来源，分别记录睡眠通知、板级准备、CPU 返回、系统已醒、显示重绘、背光目标。现有 [SL 行](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/BootLog.c#L953-L968)两个 `n` 分别为准备次数和 CPU 等待返回次数。`why=4` 指断电恢复，[文字映射](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengSleep.h#L80-L88)缺这一项，可能打印为 `nothing`。不应把该字符串当作从未唤醒的证据。
- 有硬复位历史时先保留已有的只读计数，停止反复强制睡眠。待恢复手段和中止保护验证完成，再比较普通等待与核心断电路径。把原有[8 GB 入睡后立刻返回记录](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/reports/macos-sleep-wake.md)作为另一条回归用例。

## 2　密码界面的第二次短按与亮屏延时

期望行为是第一次短按点亮锁屏，完整松手后第二次短按请求熄屏，保持锁定。是否进入系统睡眠由电源管理策略决定。保留长按行为，不改变身份认证或登录设置。

1. [中断线程](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ButtonProbe.cpp#L129-L143)只记录事件次数，工作线程读取当下的按键电平。[唤醒过滤](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengSleep.h#L71-L78)直到第一次读到松手才解除。若工作线程未看到两次按下之间的释放，第二次按下仍被吞掉。主机时序模型确实可复现。应在可安全取样的上下文保留带顺序号的按下、释放记录。只过滤本次唤醒对应的那一对，读取失败需标为未知，必要时进行有界复采。不要靠等待固定时间后无条件清空状态。
2. 对没有走唤醒过滤的普通输入，[420 毫秒延长逻辑](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ButtonProbe.cpp#L191-L240)可能把快速两次独立短按合在一起。模型中，间隔 250 毫秒只生成一对报告，间隔 500 毫秒且按时处理释放则生成两对。建议分开记录真实电平和合成按住状态，保留已确认的新按键。不可直接删除延时，需兼顾登录界面的去抖行为。
3. 加入每轮按键的匿名计数，分别记录物理边沿、过滤原因、HID 接收器就绪、实际提交结果、显示熄灭通知。现有 `btn_rpts` 只说明调用了接收器，[HID 层](https://github.com/UniXNU/ShengHidInput/blob/57ad33add7ec79c129c0c657307e009c2f09ff3a/NativeHidInput.cpp#L385-L407)可能提前返回。若提交成功却没有熄屏请求，再排查 [loginwindow 的电源键策略](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengPowerPolicy.cpp#L40-L46)。没有证据表明密码本身阻止灭屏。
4. [系统恢复回调](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/AppleARMBacklight.cpp#L399-L408)和[显示重新开启](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/AppleARMBacklight.cpp#L854-L874)都可重新记录时间和帧计数。[背光等待](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/LidClamshell.h#L57-L70)通常需要计数增加两次，否则有计数时等到 1500 毫秒，无计数时等 600 毫秒。计数是拷贝、翻转和锁存之和，不能直接视作两个独立显示帧。建议给每轮唤醒分配序号，保留首次时间和同一截止时间，另行确认锁屏的新画面已实际呈现。若显示仍关或盖子闭合，禁止强亮背光。不要将“看到画面但不能触摸”混入这个统计，[触控恢复](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/TouchProbe.cpp#L959-L975)另有检查。

## 3　充电

已提交的 [2fd939e](https://github.com/Steve233333/UniXNU-sheng/commit/2fd939e20e2a59565dbcd769d0f81e97df3993c8) 收紧了标准 USB 限流的写入条件，移除语义不可靠的手动电流覆盖，并补充 HVDCP 诊断。拔线、适配器未知、识别字段矛盾时不应写入旧的 SDP/CDP 限流。有效标准端口仍按策略处理。跳过写入不等于设为零，也不证明既有的固件限制已清除。

- 同电量区间、温度、负载、充电器与线材下，对比接入后的类型变化、实际 USB 电压和电流、电池净电流、限流写入次数及 15 分钟电量增量。额定功率或协议字段不能代替实测输入功率。
- 已稳定识别为 HVDCP 时，旧版和测试版可能都不写限流。若提速不明显，应继续追踪固件协商、温度调节与输入限制，不强设电流、不绕过充电保护。仅在可恢复的临时启动环境验证。

## 4　Wi-Fi 定位

[设备配置](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/board.toml#L325-L335)包含针对该系统版本的 Wi-Fi 定位启用项。先在本机确认授权、系统版本和提供程序是否在请求时运行。[Mac 定位服务](https://support.apple.com/zh-cn/guide/mac-help/mh35873/27/mac/27)使用本地 Wi-Fi 信息。可联网或 IP 显示城市均不足以证明定位成功。

- [驱动快照](https://github.com/UniXNU/Ath12kWifi/blob/aa9a1b024ffb5ca782fda6a4f43c23e32f5383af/src/nw_mainline.c#L199-L221)计数与[逐条结果读取](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/WifiNet.cpp#L887-L896)分离。连接中的记录读取时年龄为零，超过 60 秒的周边记录会被跳过。模拟 18 条记录中 17 条不再刷新，第 60,001 毫秒只剩一条通过筛选。没有假设 Apple 的最低热点数。
- 同一地点对比静置后地图定位、[无线诊断](https://support.apple.com/zh-cn/guide/mac-help/mchlf4de377f/mac)手动扫描后立即定位及等时不扫描三组。若手扫可持续恢复，按轮统计缓存使用、真正的扫描完成、通知、过期过滤和成功读取数。仅在有明确需求且邻居全过期时尝试一次异步刷新，保留连接保护、省电和退避逻辑。不要伪造时间戳。
- 新记录充足仍失败时，继续检查定位提供程序初始化、系统服务可达性与地点覆盖。公开诊断只保留聚合计数，不输出网络标识或坐标。

## 5　前置与后置摄像头

[小米规格](https://www.mi.com/global/product/xiaomi-pad-6s-pro-124/)与[锁定的 QcomCamera 版本](https://github.com/UniXNU/QcomCamera/blob/e84684dd850a3c9e4bd5dd3c1ed680af861c92af/README.md)显示这套适配的目标是前摄、后置主摄和后置景深探测。实际模组需按读回的芯片 ID 核对。[构建脚本](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/scripts/build-gop-legacy-display-27.py#L835-L858)会在满足条件时编入相机和虚拟 UVC。[板级入口](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/CameraProbe.cpp#L15-L37)在目标 macOS 默认启用，异步等待约 4.5 秒后探测。只为探测成功的镜头建立端口。先确认是否枚举，再判断是否出帧。

| 目标 | 对应的数据通路 | 首先验证 |
|---|---|---|
| 前置 32 MP | OV32D40，CCI1 M1，CSIPHY4，CSID_LITE1，VFE_LITE1，BGGR | 读回 0x563244，核查 MCLK4 与复位。单独测前摄中断、帧序号、横屏旋转和预览镜像。 |
| 后置主摄 50 MP | S5KJN1，CCI0 M1，CSIPHY3，CSID_LITE0，VFE_LITE0，GRBG | 读回 0x38E1，核查 MCLK2 与复位。单独测后摄中断、RAW10 行跨度、颜色和方向。 |
| 后置景深 2 MP | OV02B1B，CCI1 M0 | 当前只计划探测，不将其声明为第三路视频。 |

### 建议的修复次序

1. **无设备。** 新增独立的只读相机状态行。分别报告板级获取资源、传感器应答、后置和前置中断绑定、DMA 分配、UVC 发布和设备打开状态。现有 [UVC 报告函数](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengVirtualUvc.cpp#L911-L926)可复用。不要因单个探测失败伪造设备。遇到初始化时序问题再加有界重试，避免拖慢系统启动。
2. **设备可见但黑屏或定格。** [底层取帧](https://github.com/UniXNU/QcomCamera/blob/e84684dd850a3c9e4bd5dd3c1ed680af861c92af/kernel/QcomCameraDarwin.cpp#L490-L513)返回 1 表示帧序号推进，0 表示序号未变，负值表示失败。[UVC 层](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengVirtualUvc.cpp#L717-L750)把非负结果都视为可发送，失败时填充黑帧，帧尾仍可能计数。应分别计数新帧、重复帧、补黑、超时、启动失败。先定位第一个不增长的计数，再依次查 CSID 中断、共享 DMA、SMMU 映射和格式转换。不要凭发送总数宣布成功。
3. **切换与重新打开。** 两个镜头[共用两个 DMA 缓冲区](https://github.com/UniXNU/QcomCamera/blob/e84684dd850a3c9e4bd5dd3c1ed680af861c92af/kernel/QcomCameraDarwin.cpp#L412-L439)，现有发送线程切换前先停旧镜头。坚持串行切换，清理上一镜头未发送完的负载、序号基线及失败重试状态。测试单镜头、前后互切、打开失败后重试、空闲 500 毫秒后边界重开。观察旧线程退出和新请求入队之间是否有遗漏。禁止跨镜头交付上一帧。
4. **验收。** 在用户明确授权相机权限后，用本地预览分别选择前后摄，先验证 [1280×720 YUY2 的 UVC 模式](https://github.com/Steve233333/UniXNU-sheng/blob/27989871307bbfed5ba2d384ebd102d6adfbdc78/package/ShengUvcProto.h#L11-L24)，30 fps 是声明目标。通过移动测试卡确认画面在更新，记录 60 秒真实帧率、首帧时间、掉帧和重复帧。每路关闭后应停止采集并释放资源。先各自通过，再测试切换和睡眠恢复。无需上传画面、序列号或私有日志。

## 可复现的主机测试

在设备仓库根目录执行以下命令。无需相机、平板或网络。可额外指定 [ArmCpu 13a27d4](https://github.com/UniXNU/ArmCpu/blob/13a27d44b1693cfe9073af6ab6264f8a307eccf7/ArmCpuSleep.h) 头文件目录以运行双中断用例，缺少时该用例明确跳过。

```sh
c++ -std=c++17 -O2 -Ipackage reports/sheng-driver-check.cpp -o sheng-check
./sheng-check
c++ -std=c++17 -O2 package/tests/sheng_uvc_host.cpp -o uvc-check
./uvc-check
```

本轮在 Windows 主机通过上述模拟用例、原有 UVC 协议测试和四组电源相关 C 测试。后者共 1,803 项检查。模拟中的按键状态机和返回值判断按源码建模，无法验证物理按键中断、实际相机画面、系统登录策略、定位数据库或充电提速。
