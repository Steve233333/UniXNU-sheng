# Sheng virtual-keyboard Dictation + official core update (2026-12-25)

Target: Xiaomi Pad 6S Pro (`sheng`), macOS 27.3 `26C5035r`, 4 KiB CPU pages,
8 GiB RAM, existing `Steve233 / 0000` auto-login and preserved Data seed.

## User-visible Dictation path

- The desktop keyboard bottom row now carries a native `mic.fill` key in the
  compact, portrait and landscape layouts.
- The `0x2717:0x6f02` Feature Report 7 control packet gained Consumer tap op 3.
  Bytes 1-2 carry the 16-bit Consumer usage; the kernel validates the checksum,
  range and reserved bytes before submitting Report ID 4 to the virtual boot
  keyboard.
- The microphone key sends two `0x029D` Globe taps 120 ms apart. macOS treats
  that usage as the Globe/Fn modifier and routes the double tap to the system
  Dictation shortcut, without CGEvent/Accessibility/TCC injection.
- The existing CGEvent Fn double-tap remains as a fallback for an older control
  surface. The login-window password keyboard intentionally hides Dictation:
  macOS login password fields do not accept Dictation, so exposing a dead key
  there would be misleading.

## Official core updates carried in this build

- `68ce043acc774480778e968da1fb05d04cf8dd6b`: SecureToken now uses the
  SIP-safe `org.unixnu.securetoken-disable` LaunchDaemon; `apfs_boot_util`
  returns to the minimal read-only mount shim.
- `4a9aab78c1f42c1819ad8e994da7743e4ad1e14a`: eight generic arm64e XNU
  patches:
  `kqueue-wl-discover-only`, `jetsam-thread-wake-guard`,
  `prelinked-corecrypto-start`, `rootvnode-union-refcount`,
  `host-vm-stats-count-ratelimit`, `memwired-booter-size-accounting`,
  `swapin-io-priority`, and `shared-region-size`.
- These are stability fixes, not new visible UI: they reduce kqueue/thread
  hangs, shutdown union-reference leaks, Jetsam races, memory-stat stalls,
  swap-in latency and 8 GiB shared-region pressure. Password changes through
  the SecureToken path use the official LaunchDaemon instead of the earlier
  temporary mechanism.

## Build and verification

- Local keyboard/core source worktree:
  `/Users/steve233/.codex-deepseek/worktrees/sheng-old-wake`, branch
  `codex/sheng-final-thermal-charge`.
- Submodule `drivers/ShengHidInput` updated locally on
  `codex/virtual-keyboard`; no upstream push.
- Host tests:
  - `python3 drivers/ShengHidInput/test_virtual_keyboard.py`: PASS
  - `python3 drivers/ShengHidInput/test_touch_send.py`: PASS
  - `python3 scripts/check-sheng-keyboard-host.py`: PASS
  - `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`: PASS
  - `SHENG_NO_SANITIZE=1 python3 scripts/check-battery-host.py`: PASS
  - `python3 scripts/check-sleep-notifier-host.py`: PASS
  - `python3 scripts/check-sheng-repairs.py`: PASS
- New signed `ShengKeyboard.app`:
  - CDHash: `6099b304a5d1aa304ab5596d611d62045e39c1fa`
  - executable SHA-256:
    `d59a4fa2e29f0ee2efdb6f9d80cc588a92aded9c05b36024194fc6a84114b968`
  - arm64e, `__CGPreLoginApp`, strict codesign verification PASS.
- Runtime addon: 401 entries (all previous entries preserved; keyboard app
  entries replaced):
  - `sheng-dictation-addon.bin`
    - bytes: 15,136,600
    - SHA-256:
      `576d223dd1e9b124054f29c59283b64f5e7d111029fe96008e724e7c90f66869`
  - `sheng-dictation-trust.bundle`
    - bytes: 451,956
    - SHA-256:
      `1bf78bcb1cdb21bb6c4cf54f0dfb61e9e1ab28cd7ef4e95c2887c47855c84f78`
- Full 4 KiB `26C5035r` XNU build + prelink:
  - kernel source/prelink SHA-256:
    `b3ed480db499c2ad5b9937fca740ad5a9bb0866d98d6146cd4a650c7f3ea8288`
  - NativeHidInput source SHA-256:
    `837f775ba700dcd81236c335af7976c83c4c292a7f9cf445f3939154432a4de6`
  - compiled `NativeHidInput.o` SHA-256:
    `b25604e1dc122c0221d1bbf8639c451e4df0d1a573af0dd30384a89c460e5620`
    and its strings include `vkConsumerAction`, `vkSubmitConsumer`,
    `kVkConsumerReportId`, `kVkOpConsumer`.

Payload FAT read-back from the final boot image:

- `kernel.macho`: 149,127,168 bytes,
  `d43b36daec63606cc584c8c6853bdea42c6a40a050275a72c91b02d3f0c6eddf`
- `kernel.macho.adt`: 19,416 bytes,
  `6a915836e27cf2c9528e8b4aa4f46ccb816204aaf6a773f9577501ad5e7e9689`
- `kernel.macho.gpuaddon`: 15,136,600 bytes,
  `576d223dd1e9b124054f29c59283b64f5e7d111029fe96008e724e7c90f66869`
- `kernel.macho.trustcache`: 451,956 bytes,
  `1bf78bcb1cdb21bb6c4cf54f0dfb61e9e1ab28cd7ef4e95c2887c47855c84f78`
- `scratch-data.img`: 21,524,640 bytes,
  `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`
- `scripts/verify-sheng-boot.py`: PASS (locationd fixup present in ADT).

Final temporary boot image:

- `/Volumes/Untitled/sheng-local-build-20261222/artifacts/dictation-core-update-20261225/boot-8gb-4k-dictation.img`
- bytes: 71,725,056
- SHA-256:
  `6786003059ccaf147d1faf61d6296cec05d88347fae6c97dda3426cbc86b07a6`

The image was first verified with `fastboot boot`; the user confirmed normal
startup and working Dictation before persistence.  It was then written only
to `boot_b`.  The pre-flash persistent image was saved as
`backup-boot_b-20261225/boot_b-before-dictation.img` with SHA-256
`91e0e939a19914274eb7ff6057f9ae0c463aa6bd5137c4bd0135af91dd0889aa`.

TWRP read-back of the first 71,725,056 bytes of `/dev/block/by-name/boot_b`
from UFS boot LUN 2 produced exactly:

`6786003059ccaf147d1faf61d6296cec05d88347fae6c97dda3426cbc86b07a6`

`fastboot flash boot_b` cleared the Qualcomm successful bit, as expected.
TWRP on slot A then selected UFS boot LUN 2 and ran
`slotctl --activate-b-success /dev/block/sde`, restoring:

- `boot_a`: priority 2, active 0, retry 6, success 0, unbootable 0
- `boot_b`: priority 3, active 1, retry 7, success 1, unbootable 0
- primary/backup GPT header CRCs `50cf3c25` / `05feb612`, entry-array CRC
  `41f85850`
- `ufs-bootlun`: boot_lun 2

The tablet was then rebooted; TWRP ADB and Fastboot disconnected and
`192.168.31.108` responded to ICMP again.  Partition contents other than
`boot_b` were not written: `boot_a`, `vendor_boot_b`, `userdata`, the Data
seed and the partition layout remain intact.  Only the Qualcomm A/B slot
attribute bits in the two GPT copies were updated to retain the B-slot
success state.
