# Sheng 非充电修复与 2026-12-22 本地测试镜像

本轮只处理非充电问题，充电驱动保持不动。分支 `codex/sheng-noncharging-fixes` 基于已恢复旧电源键/背光路径的 `e12ed248`。

## 包含的提交

- `3054ec50` `fix(audio): default to 2 ms on macOS when microphone capture is enabled`
  - 来自上游 `018065f2`。
  - macOS 启用麦克风（`audio` 含 `4`）时默认 2 ms 周期，使 48 kHz mono S16 每周期为 192 字节并保持 64 字节 cache-line 对齐；纯播放仍为 1 ms，显式 `audio-period-ms` 参数继续优先。
  - 仅改 `package/AudioProbe.cpp` 和对应记录；没有改 ADSP 固件或音频路由。
- `98b96487` `fix(wifi): publish scan cache updates for location`
  - `WifiNet.cpp` 在真正上空的扫描前记录非连接 BSS 的 BSSID、频率和 `age_ms`。
  - 扫描完成先发 Apple80211 事件 10（`SCAN_DONE`），仅在出现新 BSS，或非连接 BSS 的年龄表明它在本次扫描中被听到时，再发事件 15（`SCAN_CACHE_UPDATED`，无 payload）。
  - 缓存回包、合并到已有扫描的后续请求、Wi-Fi 关闭、睡眠、扫描失败和已连接 BSS 的固定 age 0 都不会伪造事件 15。
  - 保留 `board.toml` 中 `locationd,a99070,80e26b39,20008052` 的 provider 支持补丁。

## 未改动的部分

- `ShengBattery.cpp`、`ShengBattmgr.c/h`、`ShengChargeFlow.h`、`ShengChargeAuth.c`、FCC/ICL/PPS/PD 和热策略未改。
- `ButtonProbe.cpp`、`ShengSleep.cpp/h`、`AppleARMBacklight.cpp` 保持 `e12ed248` 的旧可唤醒逻辑。
- macOS 27.3 `26C5035r`、8 GB、4 KiB 页、现有自动登录 Data 种子均未改变。

## 主机测试

本机 Xcode 26 的 ASan runtime 在该 macOS 27.3 主机上连最小程序也无法启动，因此主机测试改用 Homebrew LLVM 23 运行；设备内核仍使用原构建链。

已通过：

- `python3 scripts/check-audio-mic-host.py`
- `python3 scripts/check-audio-lifecycle-host.py`（26635 checks）
- `python3 scripts/check-audioreach-host.py`（5787 checks）
- `python3 scripts/check-wifi-scan-cache-host.py`
- `python3 scripts/check-wifi-scan-policy-host.py`（110 checks）
- `python3 scripts/check-wifi-scan-host.py`（58 checks）
- `python3 scripts/check-wifi-scan-result-host.py`（19 checks）
- `python3 scripts/check-wifi-log-export-host.py`（11 checks）
- `python3 scripts/check-wifi-link-host.py`
- `python3 scripts/check-sheng-sleep-host.py`（467 checks）
- `python3 scripts/check-log-formats.py`（154 checks）

旧的 `check-wifi-association.py` 精简提取器已跟不上本分支的 `WifiNet.cpp`（缺若干 mock），本轮新增的独立 event 15 测试直接提取当前生产函数覆盖该路径。

## 本地构建

旧内核：149,045,248 字节，payload JSON 中 `kernel_sha256` 为 `f96aa74f...`。新增代码使 `__TEXT` 跨过链接边界；新内核：149,061,632 字节，SHA-256 为：

`707d27e5a2d6fd1f175fa17f84e99a1dd992c82d3557d4feea5f4cb3effe10e2`

构建时发现本地 UniXNU 的 `patch-xnu-entry-probe.py` 只接受零填充，但当前链接器在入口 cave 填入 ARM64 NOP（`0xD503201F`），且 panic screen 为 `0xa36` 字节，比设计值多 6 字节。只在生成的构建树副本中允许 NOP 填充，并把剩余的 8 字节 NOP 填充分配给 panic screen；未改设备仓库的探测逻辑。最终日志确认 stage 1/2、panic screen 和 source corecrypto POST 校验均完成。

本轮未重跑云端/本地 runtime builder；因为本机 `hdiutil attach` 权限被拒，沿用已通过实机启动验证的 runtime 资产：

- Data 种子：`05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`（`Steve233` / `0000` / 自动登录）
- GPU addon：`39ac2d845c0ce0bb4cc242013cec4e399a9c21fcba4f8f61a4153ee6f82ee264`
- owner trust：`1a54ba043c037b0ab15b22f116496655619b71dce714cd72ca59f39ab275d459`

保留旧 UEFI/BootShim 前缀和原追加 DTB；仅替换 `UNXNFAT1` payload 并更新 ARM64 `image_size`。payload 解码后的 FAT 与 `payload.img` SHA-256 完全一致，`verify-sheng-boot.py` 通过，ADT 含 `locationd,a99070,80e26b39,20008052`。

## 临时启动镜像

- 路径：`/Volumes/Untitled/sheng-local-build-20261222/artifacts/noncharging-fixes-20261222/boot-8gb-4k-noncharging-fixes.img`
- 大小：70,549,504 字节
- SHA-256：`e835d3d9bca5ac2fc77463799e94282ceb3227052896fb2201173ae7d08a83c2`
- packed payload：`82edd21d04d61c4904ca4f78c2f95f3521ca11c4ff75e57ef9691a5b16096111`
- payload 内核（探测后）：`4067baf70fc4f5c44581b233b360d75a468672ecbcdeb8b0a87c909dffcbb45f`
- 配置：8 GB / 4 KiB / macOS 27.3 `26C5035r`；菜单超时 1 秒，默认第一项 `Boot`，第二项 `Initialize macOS Data and boot` 仍只在确认后加 `data-reset=1`。

尚未在新镜像上做真机验收。建议用 `fastboot boot` 临时启动，不写分区：

1. Voice Memos 或 QuickTime 连续录 10 秒，并回放确认。
2. 地图/天气看定位；终端 `/usr/bin/log stream --level debug --predicate 'process == "locationd" OR eventMessage CONTAINS[c] "wifi-net: event 15"'` 观察是否出现 `event 15 bytes 0 -> 0`。可信定位仍取决于 Wi‑Fi 扫描结果、位置数据库可达和 Apple 服务权限，不能只凭单个事件判断。
3. 桌面和锁屏密码页短按电源键回归熄屏/亮屏，确认旧 `e12ed248` 行为未回退。
