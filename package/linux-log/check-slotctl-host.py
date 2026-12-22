#!/usr/bin/env python3
"""Host fixture for slotctl.c: verifies GPT validation, refusal paths and exact
primary/backup updates around the Qualcomm boot_b success/unbootable bits."""
import shutil
import struct
import subprocess
import tempfile
import uuid
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if not (ROOT / 'package/linux-log/slotctl.c').is_file():
    ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'package/linux-log/slotctl.c'
SECTOR = 512
BLOCK = 4096
TOTAL = 4096


def make_disk(path, active_b=True, corrupt_backup=False, mismatch=False):
    entries = bytearray(128 * 128)
    for index, name in enumerate(('boot_a', 'boot_b', 'userdata')):
        attrs = 0
        if name == 'boot_a':
            attrs = (2 << 48) | (1 << 50) | (4 << 51) | (1 << 55)
        elif name == 'boot_b':
            attrs = (3 << 48) | ((1 if active_b else 0) << 50) | (0 << 51) | (1 << 55)
        encoded = name.encode('utf-16-le')
        entries[index * 128:(index + 1) * 128] = (
            uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le +
            uuid.uuid4().bytes_le + struct.pack('<QQQ', 100 + index * 10, 109 + index * 10, attrs) +
            encoded + b'\0' * (72 - len(encoded)))
    backup_entries = bytearray(entries)
    if mismatch:
        backup_entries[128 + 48] ^= 1
    ecrc = zlib.crc32(entries)
    becrc = zlib.crc32(backup_entries)

    def header(current, alternate, entries_lba, entries_crc, block):
        raw = bytearray(block)
        struct.pack_into('<8sIIIIQQQQ16sQIII', raw, 0, b'EFI PART', 0x10000, 92, 0, 0,
                         current, alternate, 34, TOTAL - 34, uuid.uuid4().bytes_le,
                         entries_lba, 128, 128, entries_crc)
        struct.pack_into('<I', raw, 16, zlib.crc32(raw[:92]))
        return raw

    image = bytearray(BLOCK * TOTAL)
    image[BLOCK:2 * BLOCK] = header(1, TOTAL - 1, 2, ecrc, BLOCK)
    image[2 * BLOCK:6 * BLOCK] = entries
    backup_header_lba = TOTAL - 1
    image[backup_header_lba * BLOCK:(backup_header_lba + 1) * BLOCK] = header(
        backup_header_lba, 1, backup_header_lba - 4, becrc, BLOCK)
    image[(backup_header_lba - 4) * BLOCK:backup_header_lba * BLOCK] = backup_entries
    if corrupt_backup:
        image[backup_header_lba * BLOCK + 32] ^= 1
    path.write_bytes(image)


def compile_host(work):
    clang = shutil.which('clang')
    if not clang:
        raise SystemExit('clang is required')
    out = work / 'slotctl-host'
    subprocess.run([clang, '-DSLOTCTL_HOST', '-O2', '-Wall', '-Wextra', '-Werror',
                    str(SOURCE), '-o', str(out)], check=True)
    return out


def attrs(path, entry=1):
    image = path.read_bytes()
    return struct.unpack_from('<Q', image, 2 * BLOCK + entry * 128 + 48)[0]


def main():
    with tempfile.TemporaryDirectory(prefix='slotctl-test-') as directory:
        work = Path(directory)
        tool = compile_host(work)
        good = work / 'good.img'
        make_disk(good)
        result = subprocess.run([str(tool), '--mark-b-success', str(good)], check=True, capture_output=True, text=True)
        assert 'boot_b marked successful (unbootable bit cleared)' in result.stdout, result.stdout
        assert 'primary and backup GPT verified' in result.stdout, result.stdout
        old = attrs(good)
        assert (old >> 54) & 1 and not ((old >> 55) & 1)
        assert ((old >> 48) & 3) == 3 and ((old >> 50) & 1) == 1 and ((old >> 51) & 7) == 0
        image = good.read_bytes()
        assert image[2 * BLOCK:6 * BLOCK] == image[(TOTAL - 5) * BLOCK:(TOTAL - 1) * BLOCK]
        # Both header CRCs and the shared entry-array CRC must validate.
        for at, lba in ((BLOCK, 1), ((TOTAL - 1) * BLOCK, TOTAL - 1)):
            hdr = image[at:at + 92]
            stored = struct.unpack_from('<I', hdr, 16)[0]
            assert zlib.crc32(hdr[:16] + b'\0\0\0\0' + hdr[20:]) == stored
            assert struct.unpack_from('<Q', hdr, 24)[0] == lba
        again = subprocess.run([str(tool), '--mark-b-success', str(good)], check=True, capture_output=True, text=True)
        assert 'already marked successful; nothing written' in again.stdout
        assert attrs(good) == old

        inactive = work / 'inactive.img'
        make_disk(inactive, active_b=False)
        before = inactive.read_bytes()
        refused = subprocess.run([str(tool), '--mark-b-success', str(inactive)], capture_output=True, text=True)
        assert refused.returncode == 3 and 'not the active boot slot' in refused.stderr
        assert inactive.read_bytes() == before

        corrupt = work / 'corrupt.img'
        make_disk(corrupt, corrupt_backup=True)
        before = corrupt.read_bytes()
        refused = subprocess.run([str(tool), '--mark-b-success', str(corrupt)], capture_output=True, text=True)
        assert refused.returncode != 0 and 'failed' in refused.stderr
        assert corrupt.read_bytes() == before

        mismatch = work / 'mismatch.img'
        make_disk(mismatch, mismatch=True)
        before = mismatch.read_bytes()
        refused = subprocess.run([str(tool), '--mark-b-success', str(mismatch)], capture_output=True, text=True)
        assert refused.returncode != 0 and 'failed' in refused.stderr
        assert mismatch.read_bytes() == before
    print('PASS: slotctl validates both GPTs, refuses inactive/corrupt writes, sets boot_b success, clears unbootable, preserves slot fields and is idempotent')


if __name__ == '__main__':
    main()
