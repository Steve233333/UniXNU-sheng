# UniXNU core upstream merge (2026-12-25)

Device branch: `codex/sheng-final-thermal-charge` (`87c13733`)
Core worktree: `/Volumes/Untitled/sheng-local-build-20261222/src/UniXNU`
Core branch: `codex/sheng-core-merge-20261225`

## Merged upstream

- `68ce043acc774480778e968da1fb05d04cf8dd6b` — disable SecureToken through
  sip-safe `org.unixnu.securetoken-disable` LaunchDaemon, restore
  `apfs_boot_util` to the minimal read-only mount shim.
- `4a9aab78c1f42c1819ad8e994da7743e4ad1e14a` — promote eight generic XNU
  12377 arm64e patches:
  - `kqueue-wl-discover-only.patch`
  - `jetsam-thread-wake-guard.patch`
  - `prelinked-corecrypto-start.patch`
  - `rootvnode-union-refcount.patch`
  - `host-vm-stats-count-ratelimit.patch`
  - `memwired-booter-size-accounting.patch`
  - `swapin-io-priority.patch`
  - `shared-region-size.patch`

Local commits in the core worktree:

- `df8a09f` — offline source mirror and restored kernel probe tooling
- `bc09453` — official SecureToken LaunchDaemon change
- `31fec66` — eight promoted XNU patches

The local `ArmDTPlatform` commit `ff185ac` allowing `IODTNVRAM` to own
`options` remains in the core submodule pointer.  No device-side thermal,
charging, keyboard, sleep, camera, display or battery source was changed.

## Runtime rebuild

The full runtime rebuild was exercised from the cached 26C5035r OS image.
Two host-only filesystem issues were worked around without source changes:
`hdiutil` rejects a mount point inside the exFAT output volume, and the
Bluetooth firmware cache in the device worktree is incomplete when GitHub
returns 503.

The verified incremental runtime was built through the official
`scripts/build-boot-runtime.py` helpers:

- rebuilt `bootshim/apfs_boot_util` from the new minimal C source and signed
  it (`CDHash f81a42b5a7ff2c1d425a1ed4f0865cfe5dca8c61`);
- overlaid it into the existing 400-entry runtime addon;
- added `Library/LaunchDaemons/org.unixnu.securetoken-disable.plist`
  from the official `securetoken_disable_job()`;
- verified all 401 entries and CDHashes; the existing owner trust bundle
  already covers the new CDHash;
- preserved every other addon entry, the Data seed and the trust bundle.

Runtime addon:

- `sheng-core-update-addon.bin`
- 15,136,016 bytes
- SHA-256 `3033d5505401628192c1fd8e45a138ddb82a080d3e25bbd10816682e6d67506a`
- old entry `bootshim/apfs_boot_util` SHA-256
  `22cc0df3f9aab9b98f4b5fa8b6085d5fb1bf90a2c0e33d238fe0d48763339315`
  replaced by
  `cc6f5403d82bf89e98e2b07e0e5c25e4c6fb37f803f7f88f64d2c1e9537b09ae`;
- LaunchDaemon label `org.unixnu.securetoken-disable`, `RunAtLoad=true`.

Owner trust bundle:

- `sheng-core-update-trust.bundle`
- 451,904 bytes
- SHA-256 `d2bec1adb8a6a20ef01d57f497d7dacd9bb954049adb59d61a3d00dde321bd9b`
  (unchanged; already contains the new bootshim CDHash).

## Build verification

- `python3 tests/macos/test_apfs_boot_util.py`: PASS, 2 tests.
- `SHENG_NO_SANITIZE=1 python3 scripts/check-battery-host.py`: PASS
  (19,306 checks + 73 source contract checks).
- `SHENG_NO_SANITIZE=1 python3 scripts/check-charge-thermal-host.py`: PASS
  (114 charging architecture checks + C++17 header + 22 ShengBattery
  contract checks).
- Full 4 KiB macOS 27.3 `26C5035r`, 8 GiB kernel: PASS.
- Kernel prelink: PASS.
- Package step: PASS.
- Payload construction and FAT read-back: PASS.
- `scripts/verify-sheng-boot.py`: PASS; `locationd,a99070,80e26b39,20008052`
  present in `kernel.macho.adt`.

Payload FAT read-back:

- `EFI/UniXNU/Payloads/kernel.macho`:
  `c126f3d545eec925fc849f01d6784df42bcef690776ceff553d35ef47ee3bb11`
- `EFI/UniXNU/Payloads/kernel.macho.adt`:
  `7e064e2860b1f9ad7d759dad81ee9411d3eecc5bf99ebd444a1f2242f5f44bc2`
- `EFI/UniXNU/Payloads/kernel.macho.gpuaddon`:
  `3033d5505401628192c1fd8e45a138ddb82a080d3e25bbd10816682e6d67506a`
- `EFI/UniXNU/Payloads/kernel.macho.trustcache`:
  `d2bec1adb8a6a20ef01d57f497d7dacd9bb954049adb59d61a3d00dde321bd9b`
- `EFI/UniXNU/Payloads/scratch-data.img`:
  `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`

## Artifact

Directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/core-upstream-merge-20261225`

- Boot image: `boot-8gb-4k-core-upstream.img`
  - bytes: 71,725,056
  - SHA-256:
    `7f39b816456f64393e0dd21aacd0fb25fe6732039f63c7ce40118af0a0e9d23f`
- Prelinked source kernel: `kernel.macho`
  - 149,127,168 bytes
  - SHA-256:
    `cb4ca78beb27eca478e7e5ac653bb6a7eebd97795f6522681002bc811d8fb973`
- Payload FAT: `payload.img`
  - SHA-256:
    `4d62d7034240d72ef85ff40e844c6f66f15725b41c7ed7d60fb6b3a4dd7ed8fc`
- UEFI FD SHA-256:
  `edac994e1edb1e682cf399c25adedbfa47ebc96af55950d169a5c68a6480013f`

The image was not booted on hardware in this step and no partition was
written.  `boot_b` remains unchanged pending the next device validation
window.
