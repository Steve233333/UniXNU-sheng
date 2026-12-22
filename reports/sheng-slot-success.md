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

`scripts/mark-sheng-slot-successful.py` boots the existing fastboot-only Linux
reader in RAM, uploads the 9,144-byte helper over its USB serial shell, runs it
against the UFS disk containing `partlabel=boot_b`, returns to Fastboot, and
checks `slot-successful:b`, `slot-unbootable:b`, `slot-retry-count:b` and
`current-slot` through Fastboot. Without `--write` it is read-only.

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
priority/active/retry, idempotency and refusal on inactive, corrupt or
inconsistent GPTs. The static aarch64 ELF is 9,144 bytes. Hardware execution
is pending until the tablet is next attached in Fastboot.
