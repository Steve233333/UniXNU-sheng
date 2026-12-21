#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify that a built sheng boot image carries the locationd text fixup."""
import argparse
from pathlib import Path
import re
import struct
import sys
import tempfile
import zlib


DEVICE = Path(__file__).resolve().parents[1]
FIXUP = b"locationd,a99070,80e26b39,20008052\x00"
ADT_PATH = "EFI/UniXNU/Payloads/kernel.macho.adt"


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def embedded_payload(blob):
    if len(blob) < 4096 or blob[:8] != b"ANDROID!" or u32(blob, 40) not in (3, 4):
        raise ValueError("expected an Android boot v3/v4 image")
    kernel_size, _, _, header_size = struct.unpack_from("<4I", blob, 8)
    page = 4096
    start = page * ((header_size + page - 1) // page)
    kernel = blob[start:start + kernel_size]
    if len(kernel) != kernel_size:
        raise ValueError("truncated boot kernel")
    if kernel[:2] == b"\x1f\x8b":
        kernel = zlib.decompress(kernel, 16 + zlib.MAX_WBITS)
    position = 0
    while True:
        position = kernel.find(b"UNXNFAT1", position)
        if position < 0:
            raise ValueError("UNXNFAT1 payload not found")
        if position + 24 <= len(kernel):
            _, size, chunk, count = struct.unpack_from("<8sQII", kernel, position)
            if (size and size % 512 == 0 and chunk == 1024 * 1024 and
                    count == (size + chunk - 1) // chunk and
                    position + 24 + count * 16 <= len(kernel)):
                return kernel[position:]
        position += 1


class Fat32:
    def __init__(self, image):
        self.data = image
        self.bps = u16(image, 11)
        self.spc = image[13]
        self.fat_size = u32(image, 36)
        self.root_cluster = u32(image, 44)
        reserved = u16(image, 14)
        fats = image[16]
        if (self.bps not in (512, 1024, 2048, 4096) or self.spc == 0 or
                self.spc & (self.spc - 1) or u16(image, 17) != 0 or fats == 0):
            raise ValueError("expected FAT32 payload")
        self.cluster_bytes = self.bps * self.spc
        self.fat = image[reserved * self.bps:(reserved + self.fat_size) * self.bps]
        self.data_offset = (reserved + fats * self.fat_size) * self.bps
        if len(self.fat) != self.fat_size * self.bps:
            raise ValueError("truncated FAT")

    def cluster_chain(self, cluster, limit=None):
        chunks = []
        seen = set()
        total = 0
        while 2 <= cluster < 0x0FFFFFF8:
            if cluster in seen:
                raise ValueError("FAT cluster loop")
            seen.add(cluster)
            offset = self.data_offset + (cluster - 2) * self.cluster_bytes
            chunk = self.data[offset:offset + self.cluster_bytes]
            if len(chunk) != self.cluster_bytes:
                raise ValueError("truncated FAT cluster")
            if limit is not None:
                chunk = chunk[:max(0, limit - total)]
            chunks.append(chunk)
            total += len(chunk)
            if limit is not None and total >= limit:
                break
            if cluster * 4 + 4 > len(self.fat):
                raise ValueError("FAT index outside table")
            cluster = u32(self.fat, cluster * 4) & 0x0FFFFFFF
        return b"".join(chunks)

    def entries(self, cluster):
        raw = self.cluster_chain(cluster)
        long_parts = []
        for offset in range(0, len(raw) - 31, 32):
            entry = raw[offset:offset + 32]
            if entry[0] == 0:
                break
            if entry[11] == 0x0F:
                sequence = entry[0] & 0x1F
                bits = entry[1:11] + entry[14:26] + entry[28:32]
                long_parts.append((sequence, bits))
                continue
            if entry[11] & 0x08:
                long_parts = []
                continue
            short = entry[0:8].decode("ascii", "replace").rstrip()
            extension = entry[8:11].decode("ascii", "replace").rstrip()
            short = short + ("." + extension if extension else "")
            name = short
            if long_parts:
                encoded = b"".join(part for _, part in sorted(long_parts))
                name = encoded.decode("utf-16le", "ignore").split("\x00", 1)[0] or short
            long_parts = []
            high = u16(entry, 20)
            low = u16(entry, 26)
            cluster = (high << 16) | low
            size = u32(entry, 28)
            yield name, entry[11], cluster, size

    def read(self, path):
        cluster = self.root_cluster
        for component in path.split("/"):
            match = None
            for name, _, child, _ in self.entries(cluster):
                if name.casefold() == component.casefold():
                    match = child
                    break
            if match is None:
                raise ValueError(f"{path}: missing component {component}")
            cluster = match
        size = None
        parent = self.root_cluster
        components = path.split("/")
        for component in components[:-1]:
            parent = next(child for name, _, child, _ in self.entries(parent)
                          if name.casefold() == component.casefold())
        for name, _, child, child_size in self.entries(parent):
            if name.casefold() == components[-1].casefold() and child == cluster:
                size = child_size
                break
        if size is None:
            raise ValueError(f"{path}: file entry not found")
        data = self.cluster_chain(cluster, size)
        if len(data) != size:
            raise ValueError(f"{path}: truncated file")
        return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boot", type=Path)
    parser.add_argument("--core", type=Path,
                        help="UniXNU checkout (default: board.toml package.unixnu)")
    parser.add_argument("--uefi", type=Path,
                        help="uefi-sheng checkout containing built BaseTools")
    parser.add_argument("--fixup", default=FIXUP.decode().rstrip("\x00"))
    args = parser.parse_args()
    board = (DEVICE / "board.toml").read_text(encoding="utf-8")
    match = re.search(r'^"unixnu"\s*=\s*"([^"]+)"', board, re.M)
    core = (args.core or (DEVICE / match.group(1))).resolve()
    uefi = (args.uefi or (DEVICE.parent / "uefi-sheng")).resolve()
    sys.path.insert(0, str(core / "scripts"))
    from unixnu import ramdisk

    payload = embedded_payload(args.boot.read_bytes())
    with tempfile.TemporaryDirectory(prefix="verify-sheng-boot-") as directory:
        work = Path(directory)
        packed, fat_path = work / "payload.packed", work / "payload.fat"
        packed.write_bytes(payload)
        roots = (uefi, uefi / "Mu_Basecore", core, core.parent,
                 core.parent / "mu_basecore", DEVICE.parent,
                 Path.cwd(), Path.cwd().parent)
        try:
            ramdisk.decode(packed, fat_path, *roots)
        except FileNotFoundError as error:
            raise SystemExit(f"{error}; pass --uefi pointing at the built uefi-sheng checkout") from error
        adt = Fat32(fat_path.read_bytes()).read(ADT_PATH)
    needle = args.fixup.encode() + b"\x00"
    if needle not in adt:
        raise SystemExit(f"FAIL: {ADT_PATH} does not contain {args.fixup}")
    print(f"PASS: {args.boot} carries {args.fixup} in {ADT_PATH}")


if __name__ == "__main__":
    main()
