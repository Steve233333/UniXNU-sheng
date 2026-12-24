# Android A/B permanent boot for sheng

Qualcomm ABL decrements `slot-retry-count` on every persistent cold boot while
`slot-successful` is false. The initial counter is 7. Once it reaches 0,
`FindBootableSlot()` marks the slot unbootable and tries the other slot. On this
tablet slot A is already unbootable, so exhausting B returns the device to
Fastboot. A temporary `fastboot boot` image does not consume this counter, which
is why testing with `fastboot boot` continued to work before the persistent
seven-boot limit ran out.

Qualcomm stores the state in the high 16 bits of GPT partition attributes:
bits 48..49 priority, bit 50 active, bits 51..53 retry count, bit 54 successful
and bit 55 unbootable. The Linux `qbootctl -m` implementation sets the
successful bit (and clears unbootable when needed); it does not change the retry
counter. Once bit 54 is set on the active `boot_b`, ABL selects that slot
without decrementing the counter. `fastboot set_active b` is not equivalent:
it resets the counter to 7 and clears the successful bit.

## Maintenance helper

`package/linux-log/slotctl.c` is a static, libc-free aarch64 Linux helper. It:

- reads and validates the primary and backup GPT headers and entry-array CRCs;
- requires matching `boot_b` entries and an active B slot;
- refuses to write if either GPT copy is corrupt or inconsistent;
- clears unbootable and sets successful on `boot_b` in both copies;
- updates the entry-array CRC and both header CRCs;
- writes backup first and primary last, fsyncs, then reads back and verifies.

`slotctl --activate-b-success DEVICE` also performs ABL's active-slot switch:
it swaps the paired A/B partition type GUIDs, sets active bit 50 on every B
partition and clears it on A, gives B priority 3 and retry 7, and sets B's
success bit. `package/linux-log/ufs-bootlun.c` selects UFS boot LUN 2 (B)
through `/dev/ufs-bsg0` and reads the attribute back; boot LUN 1 restores A.

The original fastboot-only Linux reader did not bring up its USB gadget on
this unit, so the working maintenance path uses the installed TWRP recovery
on slot A instead. From TWRP (root ADB):

1. Push and run `ufs-bootlun 2` to select boot LUN B.
2. Run `slotctl --activate-b-success /dev/block/sde` (the disk containing
   `/dev/block/by-name/boot_b` on this layout; boot_b is `/dev/block/sde44`).
3. Verify `boot_a` is inactive/priority 2, `boot_b` is active/priority 3,
   retry 7, success 1, unbootable 0, and `ufs-bootlun --get` is 2.
4. `sync` and reboot. If GPT validation fails after boot LUN is changed, run
   `ufs-bootlun 1` before retrying.

Run it only after the image currently flashed in `boot_b` has actually booted
macOS. Do not run it while only a temporary `fastboot boot` candidate has
booted, because that candidate need not match the image stored in `boot_b`.
If a later update is re-armed with `fastboot set_active b`, run the helper
again after validating that new stored image.

## References

- [linux-msm/qbootctl bootctrl_impl.c](https://github.com/linux-msm/qbootctl/blob/39a6e6daaf029fb0a083777679a15ea2c18f72de/bootctrl_impl.c)
  (`mark_boot_successful`)
- [Qualcomm ABL PartitionTableUpdate.c](https://github.com/edk2-porting/oh-my-abl/blob/e14382cb3e20de3c0b5352c0d1254be142315bc5/QcomModulePkg/Library/BootLib/PartitionTableUpdate.c)
  (`FindBootableSlot`, `SetActiveSlot`, `HandleActiveSlotUnbootable`)
- [Qualcomm ABL PartitionTableUpdate.h](https://github.com/edk2-porting/oh-my-abl/blob/e14382cb3e20de3c0b5352c0d1254be142315bc5/QcomModulePkg/Include/Library/PartitionTableUpdate.h)
  (attribute bit definitions)
- [Qualcomm ABL FastbootCmds.c](https://github.com/edk2-porting/oh-my-abl/blob/e14382cb3e20de3c0b5352c0d1254be142315bc5/QcomModulePkg/Library/FastbootLib/FastbootCmds.c)
  (`CmdSetActive` and the registered Fastboot command table)
- [postmarketOS Android A/B slots](https://wiki.postmarketos.org/wiki/Android_AB_Slots)

## Verification

Host fixture `package/linux-log/check-slotctl-host.py` passes. It covers
primary/backup writes, CRC recalculation, clearing unbootable, preserving
priority/active/retry, active-slot GUID and bit switching, idempotency and
refusal on inactive, corrupt or inconsistent GPTs.

Observed on the tablet on 2026-12-22 from TWRP recovery (current slot A,
`ufs-bootlun --get` = 1): after the write, read-back showed `boot_a` active 0
priority 2, `boot_b` active 1 priority 3 retry 7 success 1 unbootable 0, UFS
boot LUN 2, and matching primary/backup GPT CRCs. After reboot the tablet
reached the installed macOS desktop without a cable or Fastboot return.

Repeated on 2026-12-24 after flashing the lock-screen-capsule image:
`fastboot flash boot_b` again cleared `slot-successful:b` and reset
`slot-retry-count:b` to 7. Booting the installed TWRP in `boot_a`, selecting
UFS boot LUN 2 with `ufs-bootlun`, and running
`slotctl --activate-b-success /dev/block/sde` restored:

```text
boot_b: priority=3 active=1 retry=7 success=1 unbootable=0
boot_a: priority=2 active=0 retry=6 success=0 unbootable=0
ufs-bootlun: boot_lun=2
```

After rebooting to Fastboot, `getvar` reported `current-slot: b`,
`slot-successful:b: yes`, `slot-unbootable:b: no`, and
`slot-retry-count:b: 7`. The bootloader-visible state is authoritative and
prevents ABL from consuming the seven-boot counter.
