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
    names = ('boot_a', 'boot_b', 'system_a', 'system_b', 'vendor_a', 'vendor_b', 'userdata')
    for index, name in enumerate(names):
        slotted = name[-2:] in ('_a', '_b')
        active = slotted and ((name[-1] == 'b') == active_b)
        attrs = (1 << 50) if active else 0
        if name.startswith('boot_'):
            if name == 'boot_b':
                attrs |= (3 if active else 2) << 48 | (7 << 51)
                if not active:
                    attrs |= 1 << 55
                if active and not active_b:
                    attrs |= 1 << 54
            else:
                attrs |= (3 if active else 2) << 48 | (7 << 51) | (1 << 54)
        encoded = name.encode('utf-16-le')
        base = name[:-2] if slotted else name
        tag = 1 if name.endswith('_a') else 2 if name.endswith('_b') else 2
        pair_guid = uuid.UUID(bytes=bytes([(sum(base.encode()) + tag) & 255]) * 16).bytes_le
        entries[index * 128:(index + 1) * 128] = (
            pair_guid +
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


def entries(path):
    image = path.read_bytes()
    raw = image[2 * BLOCK:2 * BLOCK + 128 * 128]
    result = {}
    order = []
    for index in range(128):
        entry = raw[index * 128:(index + 1) * 128]
        if not any(entry[:16]):
            continue
        name = entry[56:128].decode('utf-16-le').split('\0', 1)[0]
        result[name] = entry
        order.append(name)
    return result, order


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
        assert 'boot_b marked successful' in result.stdout, result.stdout
        assert 'primary and backup GPT verified' in result.stdout, result.stdout
        old = attrs(good)
        assert (old >> 54) & 1 and not ((old >> 55) & 1)
        assert ((old >> 48) & 3) == 3 and ((old >> 50) & 1) == 1 and ((old >> 51) & 7) == 7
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

        activate = work / 'activate.img'
        make_disk(activate, active_b=False)
        before_parts, _ = entries(activate)
        activated = subprocess.run([str(tool), '--activate-b-success', str(activate)],
                                   check=True, capture_output=True, text=True)
        assert 'boot_b activated and marked successful' in activated.stdout
        assert 'primary and backup GPT verified' in activated.stdout
        after_parts, _ = entries(activate)
        b = struct.unpack_from('<Q', after_parts['boot_b'], 48)[0]
        a = struct.unpack_from('<Q', after_parts['boot_a'], 48)[0]
        assert ((b >> 48) & 3, (b >> 50) & 1, (b >> 51) & 7, (b >> 54) & 1, (b >> 55) & 1) == (3, 1, 7, 1, 0)
        assert ((a >> 48) & 3, (a >> 50) & 1, (a >> 54) & 1, (a >> 55) & 1) == (2, 0, 1, 0)
        assert before_parts['boot_a'][:16] == after_parts['boot_b'][:16]
        assert before_parts['boot_b'][:16] == after_parts['boot_a'][:16]
        for base in ('system', 'vendor'):
            aa = struct.unpack_from('<Q', after_parts[base + '_a'], 48)[0]
            bb = struct.unpack_from('<Q', after_parts[base + '_b'], 48)[0]
            assert not ((aa >> 50) & 1) and ((bb >> 50) & 1)
            assert before_parts[base + '_a'][:16] == after_parts[base + '_b'][:16]
            assert before_parts[base + '_b'][:16] == after_parts[base + '_a'][:16]
        assert before_parts['userdata'] == after_parts['userdata']
        image = activate.read_bytes()
        assert image[2 * BLOCK:6 * BLOCK] == image[(TOTAL - 5) * BLOCK:(TOTAL - 1) * BLOCK]
        again = subprocess.run([str(tool), '--activate-b-success', str(activate)],
                               check=True, capture_output=True, text=True)
        assert 'boot_b activated and marked successful' in again.stdout
    print('PASS: slotctl validates both GPTs, refuses inactive/corrupt writes, sets boot_b success, clears unbootable, '
          'switches A/B GUIDs and active flags, preserves slot fields and is idempotent')


if __name__ == '__main__':
    main()
