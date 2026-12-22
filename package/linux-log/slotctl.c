// slotctl: inspect or mark the active B boot slot successful in Qualcomm's
// Android A/B GPT attributes. This is the same GPT flag qbootctl -m writes;
// it does not touch XBL, bootloader, partition data, or retry counters.
//
// Target: static aarch64 Linux executable with no libc.
// Host:   compile with -DSLOTCTL_HOST for a macOS test binary.
//
// usage: slotctl --status DEVICE
//        slotctl --mark-b-success DEVICE
//        slotctl --activate-b-success DEVICE
//
// GPT attribute bits used by Qualcomm ABL (the high 16 bits of attributes):
//   48..49 priority | 50 active | 51..53 retry count | 54 successful | 55 unbootable

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;

#if defined(SLOTCTL_HOST)
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

enum {
  kBlock4k = 4096,
  kBlock512 = 512,
  kHeaderMin = 92,
  kEntrySize = 128,
  kMaxEntries = 512,
  kMaxEntryBytes = 65536,
  kMaxEntriesRaw = kMaxEntryBytes + kBlock4k,
  kOpenRdOnly = 0,
  kOpenRdWr = 2
};

static u8 gPrimary[kMaxEntriesRaw];
static u8 gBackup[kMaxEntriesRaw];
static u8 gPrimaryHeader[kBlock4k];
static u8 gBackupHeader[kBlock4k];

struct GptHeader {
  u32 header_size;
  u32 header_crc;
  u32 entries_crc;
  u32 count;
  u32 entry_size;
  u64 current_lba;
  u64 alternate_lba;
  u64 entries_lba;
};

struct GptDisk {
  int fd;
  u32 block_size;
  u32 primary_blocks;
  u32 backup_blocks;
  int boot_a;
  int boot_b;
  struct GptHeader primary;
  struct GptHeader backup;
};

static u64 slen(const char *s) {
  u64 n = 0;
  while (s[n]) ++n;
  return n;
}

static int seq(const char *a, const char *b) {
  while (*a && *a == *b) { ++a; ++b; }
  return (u8)*a == (u8)*b;
}

static void fill(u8 *p, u8 v, u64 n) {
  while (n--) *p++ = v;
}

static int bytes_equal(const u8 *a, const u8 *b, u64 n) {
  while (n--) if (*a++ != *b++) return 0;
  return 1;
}

static u32 ld32(const u8 *p) {
  return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u64 ld64(const u8 *p) {
  return (u64)ld32(p) | ((u64)ld32(p + 4) << 32);
}

static void st32(u8 *p, u32 v) {
  p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

static void st64(u8 *p, u64 v) {
  st32(p, (u32)v); st32(p + 4, (u32)(v >> 32));
}

static u32 crc32(const u8 *p, u64 n) {
  u32 c = 0xffffffffU;
  for (u64 i = 0; i < n; ++i) {
    c ^= p[i];
    for (unsigned bit = 0; bit < 8; ++bit) c = (c >> 1) ^ (0xedb88320U & (0U - (c & 1U)));
  }
  return ~c;
}

static void out(int fd, const char *s) {
#if defined(SLOTCTL_HOST)
  (void)!write(fd, s, (size_t)slen(s));
#else
  register s64 x8 __asm__("x8") = 64, x0 __asm__("x0") = fd, x1 __asm__("x1") = (s64)s, x2 __asm__("x2") = (s64)slen(s);
  __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory", "cc");
#endif
}

static void say(const char *s) { out(1, s); }
static void fail(const char *s) { out(2, s); }

static void put_u64(int fd, u64 v) {
  char b[24];
  int i = 23;
  b[i] = 0;
  do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
  out(fd, b + i);
}

static void put_hex(int fd, u64 v, unsigned digits) {
  static const char hex[] = "0123456789abcdef";
  char b[17];
  if (digits > 16) digits = 16;
  for (unsigned i = 0; i < digits; ++i) b[digits - 1 - i] = hex[(v >> (4 * i)) & 15U];
  b[digits] = 0;
  out(fd, b);
}

#if defined(SLOTCTL_HOST)
static s64 pread_at(int fd, void *buf, u64 n, u64 off) {
  const ssize_t r = pread(fd, buf, (size_t)n, (off_t)off);
  return r < 0 ? -(s64)errno : (s64)r;
}
static s64 pwrite_at(int fd, const void *buf, u64 n, u64 off) {
  const ssize_t r = pwrite(fd, buf, (size_t)n, (off_t)off);
  return r < 0 ? -(s64)errno : (s64)r;
}
static int file_open(const char *path, int write) {
  return open(path, write ? O_RDWR : O_RDONLY);
}
static int file_close(int fd) { return close(fd); }
static int file_fsync(int fd) { return fsync(fd); }
#else
static s64 sys6(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e, s64 f) {
  register s64 x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c,
                  x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
  __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
  return x0;
}
static s64 pread_at(int fd, void *buf, u64 n, u64 off) {
  return sys6(67, fd, (s64)buf, (s64)n, (s64)off, 0, 0);
}
static s64 pwrite_at(int fd, const void *buf, u64 n, u64 off) {
  return sys6(68, fd, (s64)buf, (s64)n, (s64)off, 0, 0);
}
static int file_open(const char *path, int write) {
  const s64 r = sys6(56, -100, (s64)path, write ? kOpenRdWr : kOpenRdOnly, 0, 0, 0);
  return r < 0 ? (int)r : (int)r;
}
static int file_close(int fd) { return (int)sys6(57, fd, 0, 0, 0, 0, 0); }
static int file_fsync(int fd) { return (int)sys6(82, fd, 0, 0, 0, 0, 0); }
#endif

static int read_full(int fd, u8 *dst, u64 n, u64 off) {
  while (n) {
    s64 r = pread_at(fd, dst, n, off);
    if (r == -4) continue;   // EINTR
    if (r <= 0) return -1;
    dst += r; off += (u64)r; n -= (u64)r;
  }
  return 0;
}

static int write_full(int fd, const u8 *src, u64 n, u64 off) {
  while (n) {
    s64 r = pwrite_at(fd, src, n, off);
    if (r == -4) continue;   // EINTR
    if (r <= 0) return -1;
    src += r; off += (u64)r; n -= (u64)r;
  }
  return 0;
}

static int fsync_retry(int fd) {
  int r;
  do { r = file_fsync(fd); } while (r == -4);
  return r;
}

static int parse_header(int fd, u32 block_size, u64 lba, struct GptHeader *h, u8 *raw) {
  if (!lba || read_full(fd, raw, block_size, lba * block_size)) return -1;
  if (!bytes_equal(raw, (const u8 *)"EFI PART", 8)) return -2;
  const u32 header_size = ld32(raw + 12);
  const u32 wanted_crc = ld32(raw + 16);
  if (header_size < kHeaderMin || header_size > block_size) return -3;
  st32(raw + 16, 0);
  const u32 got_crc = crc32(raw, header_size);
  st32(raw + 16, wanted_crc);
  if (got_crc != wanted_crc) return -4;

  h->header_size = header_size;
  h->header_crc = wanted_crc;
  h->current_lba = ld64(raw + 24);
  h->alternate_lba = ld64(raw + 32);
  h->entries_lba = ld64(raw + 72);
  h->count = ld32(raw + 80);
  h->entry_size = ld32(raw + 84);
  h->entries_crc = ld32(raw + 88);
  if (h->current_lba != lba || !h->alternate_lba || h->alternate_lba == lba) return -5;
  if (h->entries_lba < 2 || h->entry_size != kEntrySize || !h->count || h->count > kMaxEntries) return -6;
  if ((u64)h->count * h->entry_size > kMaxEntryBytes) return -7;
  return 0;
}

static int read_entries(int fd, u32 block_size, const struct GptHeader *h, u8 *raw, u32 *blocks_out) {
  const u64 bytes = (u64)h->count * h->entry_size;
  const u64 blocks = (bytes + block_size - 1) / block_size;
  if (blocks * block_size > kMaxEntriesRaw) return -1;
  if (read_full(fd, raw, blocks * block_size, h->entries_lba * block_size)) return -2;
  if (crc32(raw, bytes) != h->entries_crc) return -3;
  *blocks_out = (u32)blocks;
  return 0;
}

static int entry_name_is(const u8 *entry, const char *name) {
  u64 n = 0;
  while (name[n]) ++n;
  for (u64 i = 0; i < n; ++i) {
    const u32 ch = (u32)entry[56 + 2 * i] | ((u32)entry[57 + 2 * i] << 8);
    if (ch != (u8)name[i]) return 0;
  }
  return n < 36 && entry[56 + 2 * n] == 0 && entry[57 + 2 * n] == 0;
}

static int type_nonempty(const u8 *entry) {
  for (unsigned i = 0; i < 16; ++i) if (entry[i]) return 1;
  return 0;
}

static int find_partition(const u8 *entries, u32 count, const char *name) {
  int found = -1;
  for (u32 i = 0; i < count; ++i) {
    const u8 *e = entries + (u64)i * kEntrySize;
    if (!type_nonempty(e) || !entry_name_is(e, name)) continue;
    if (found >= 0) return -2;   // duplicate name
    found = (int)i;
  }
  return found;
}

static int open_gpt(const char *device, int write, struct GptDisk *d) {
  fill((u8 *)d, 0, sizeof *d);
  d->fd = file_open(device, write);
  d->boot_a = d->boot_b = -1;
  if (d->fd < 0) return -1;

  static const u32 sizes[] = {kBlock4k, kBlock512};
  for (unsigned i = 0; i < 2; ++i) {
    struct GptHeader h;
    if (parse_header(d->fd, sizes[i], 1, &h, gPrimaryHeader) == 0) {
      d->block_size = sizes[i];
      d->primary = h;
      break;
    }
  }
  if (!d->block_size) return -2;

  int rc = parse_header(d->fd, d->block_size, d->primary.alternate_lba, &d->backup, gBackupHeader);
  if (rc) return -3;
  if (d->backup.current_lba != d->primary.alternate_lba || d->backup.alternate_lba != 1) return -4;
  if (d->backup.count != d->primary.count || d->backup.entry_size != d->primary.entry_size) return -5;

  if (read_entries(d->fd, d->block_size, &d->primary, gPrimary, &d->primary_blocks)) return -6;
  if (read_entries(d->fd, d->block_size, &d->backup, gBackup, &d->backup_blocks)) return -7;

  d->boot_a = find_partition(gPrimary, d->primary.count, "boot_a");
  d->boot_b = find_partition(gPrimary, d->primary.count, "boot_b");
  if (d->boot_b < 0) return -8;
  if (find_partition(gBackup, d->primary.count, "boot_b") != d->boot_b) return -9;
  if (d->boot_a >= 0 && find_partition(gBackup, d->primary.count, "boot_a") != d->boot_a) return -10;
  if (!bytes_equal(gPrimary + (u64)d->boot_b * kEntrySize, gBackup + (u64)d->boot_b * kEntrySize, kEntrySize)) return -11;
  if (d->boot_a >= 0 && !bytes_equal(gPrimary + (u64)d->boot_a * kEntrySize, gBackup + (u64)d->boot_a * kEntrySize, kEntrySize)) return -12;
  return 0;
}

static void print_header(const char *label, const struct GptHeader *h) {
  say(label);
  say(" header_crc="); put_hex(1, h->header_crc, 8);
  say(" entries_crc="); put_hex(1, h->entries_crc, 8);
  say(" entries_lba="); put_u64(1, h->entries_lba);
  say(" entries="); put_u64(1, h->count);
  say("\n");
}

static void print_slot(const char *name, int index, const u8 *entry) {
  if (index < 0) {
    say(name); say(": missing\n");
    return;
  }
  const u64 attr = ld64(entry + 48);
  say(name);
  say(": index="); put_u64(1, (u64)index);
  say(" attrs=0x"); put_hex(1, attr, 16);
  say(" priority="); put_u64(1, (attr >> 48) & 3U);
  say(" active="); put_u64(1, (attr >> 50) & 1U);
  say(" retry="); put_u64(1, (attr >> 51) & 7U);
  say(" success="); put_u64(1, (attr >> 54) & 1U);
  say(" unbootable="); put_u64(1, (attr >> 55) & 1U);
  say(" first_lba="); put_u64(1, ld64(entry + 32));
  say(" last_lba="); put_u64(1, ld64(entry + 40));
  say("\n");
}

static void print_status(const struct GptDisk *d) {
  say("slotctl: device block_size="); put_u64(1, d->block_size);
  say(" primary_blocks="); put_u64(1, d->primary_blocks);
  say(" backup_blocks="); put_u64(1, d->backup_blocks); say("\n");
  print_header("gpt-primary", &d->primary);
  print_header("gpt-backup ", &d->backup);
  print_slot("boot_a", d->boot_a, d->boot_a >= 0 ? gPrimary + (u64)d->boot_a * kEntrySize : gPrimary);
  print_slot("boot_b", d->boot_b, gPrimary + (u64)d->boot_b * kEntrySize);
}

static void refresh_header_crc(u8 *raw, u32 header_size) {
  st32(raw + 16, 0);
  st32(raw + 16, crc32(raw, header_size));
}

static int entry_name_ascii(const u8 *entry, char *name, u32 capacity) {
  u32 n = 0;
  for (; n < 36; ++n) {
    const u32 lo = entry[56 + 2 * n], hi = entry[57 + 2 * n];
    if (!lo && !hi) {
      if (!n || n >= capacity) return -1;
      name[n] = 0;
      return (int)n;
    }
    if (hi || lo < 0x20 || lo > 0x7e || n + 1 >= capacity) return -1;
    name[n] = (char)lo;
  }
  return -1;
}

static int slot_suffix(const char *name, int length) {
  if (length < 3 || name[length - 2] != '_') return -1;
  if (name[length - 1] == 'a') return 0;
  if (name[length - 1] == 'b') return 1;
  return -1;
}

static int find_slot_partner(const u8 *entries, u32 count, const char *name, int length) {
  char other[40];
  if ((u32)length >= sizeof other) return -1;
  for (u32 i = 0; i < count; ++i) {
    const u8 *e = entries + (u64)i * kEntrySize;
    if (!type_nonempty(e)) continue;
    const int n = entry_name_ascii(e, other, sizeof other);
    if (n != length) continue;
    int same = 1;
    for (int k = 0; k < length - 1; ++k) if (other[k] != name[k]) same = 0;
    if (same && other[length - 1] != name[length - 1]) return (int)i;
  }
  return -1;
}

static void swap_type_guid(u8 *a, u8 *b) {
  for (unsigned i = 0; i < 16; ++i) {
    const u8 t = a[i]; a[i] = b[i]; b[i] = t;
  }
}

static int activate_b_and_mark_successful(struct GptDisk *d) {
  if (d->boot_a < 0 || d->boot_b < 0) return -1;
  const u64 a_attr_off = (u64)d->boot_a * kEntrySize + 48;
  const u64 b_attr_off = (u64)d->boot_b * kEntrySize + 48;
  const u64 old_a = ld64(gPrimary + a_attr_off);
  const u64 old_b = ld64(gPrimary + b_attr_off);
  const int a_active = (int)((old_a >> 50) & 1U);
  const int b_active = (int)((old_b >> 50) & 1U);
  if (a_active == b_active) return -2;
  const int need_swap = a_active && !b_active;

  // Replicate Qualcomm ABL's SetActiveSlot + SwitchPtnSlots + MarkPtnActive:
  // swap paired type GUIDs when moving A -> B, then set active bit 50 on
  // every B partition and clear it on every A partition in both GPT copies.
  for (u32 i = 0; i < d->primary.count; ++i) {
    const u8 *primary = gPrimary + (u64)i * kEntrySize;
    if (!type_nonempty(primary)) continue;
    char name[40];
    const int length = entry_name_ascii(primary, name, sizeof name);
    const int suffix = length < 0 ? -1 : slot_suffix(name, length);
    if (suffix != 0) continue;
    const int partner = find_slot_partner(gPrimary, d->primary.count, name, length);
    if (partner == -2) return -3;
    if (partner < 0) continue;
    const int backup_partner = find_slot_partner(gBackup, d->primary.count, name, length);
    if (backup_partner != partner) return -4;
    u8 *pa = gPrimary + (u64)i * kEntrySize;
    u8 *pb = gPrimary + (u64)partner * kEntrySize;
    u8 *ba = gBackup + (u64)i * kEntrySize;
    u8 *bb = gBackup + (u64)partner * kEntrySize;
    if (!bytes_equal(pa, ba, kEntrySize) || !bytes_equal(pb, bb, kEntrySize)) return -5;
    if (need_swap) {
      swap_type_guid(pa, pb);
      swap_type_guid(ba, bb);
    }
    u64 aa = ld64(pa + 48), ab = ld64(pb + 48);
    aa &= ~(1ULL << 50);
    ab |= (1ULL << 50);
    st64(pa + 48, aa); st64(pb + 48, ab);
    st64(ba + 48, aa); st64(bb + 48, ab);
  }

  // Match Qualcomm SetActiveSlot for the boot entries, then mark B's boot
  // partition successful (bit 54) with unbootable (bit 55) cleared.
  const u64 new_a = (old_a & ~((3ULL << 48) | (1ULL << 50))) | (2ULL << 48);
  const u64 new_b = (old_b & ~((3ULL << 48) | (1ULL << 50) | (7ULL << 51) | (1ULL << 55))) |
                    (3ULL << 48) | (1ULL << 50) | (7ULL << 51) | (1ULL << 54);
  st64(gPrimary + a_attr_off, new_a);
  st64(gPrimary + b_attr_off, new_b);
  st64(gBackup + a_attr_off, new_a);
  st64(gBackup + b_attr_off, new_b);
  return 0;
}

static int verify_slot_state(const char *device, int want_active_b) {
  struct GptDisk d;
  const int rc = open_gpt(device, 0, &d);
  if (rc) return 2;
  const u64 a_attr = d.boot_a >= 0 ? ld64(gPrimary + (u64)d.boot_a * kEntrySize + 48) : 0;
  const u64 b_attr = ld64(gPrimary + (u64)d.boot_b * kEntrySize + 48);
  if (!((b_attr >> 54) & 1U) || ((b_attr >> 55) & 1U)) return 3;
  if (want_active_b && (!((b_attr >> 50) & 1U) || ((a_attr >> 50) & 1U))) return 4;
  file_close(d.fd);
  return 0;
}

static int commit_gpt(const char *device, struct GptDisk *d) {
  (void)device;
  const u32 entries_crc = crc32(gPrimary, (u64)d->primary.count * kEntrySize);
  d->primary.entries_crc = entries_crc;
  d->backup.entries_crc = entries_crc;
  st32(gPrimaryHeader + 88, entries_crc);
  st32(gBackupHeader + 88, entries_crc);
  refresh_header_crc(gPrimaryHeader, d->primary.header_size);
  refresh_header_crc(gBackupHeader, d->backup.header_size);
  const u64 backup_entries_at = d->backup.entries_lba * d->block_size;
  const u64 backup_header_at = d->backup.current_lba * d->block_size;
  const u64 primary_entries_at = d->primary.entries_lba * d->block_size;
  const u64 primary_header_at = d->primary.current_lba * d->block_size;
  if (write_full(d->fd, gBackup, (u64)d->backup_blocks * d->block_size, backup_entries_at) ||
      fsync_retry(d->fd) ||
      write_full(d->fd, gBackupHeader, d->block_size, backup_header_at) ||
      fsync_retry(d->fd) ||
      write_full(d->fd, gPrimary, (u64)d->primary_blocks * d->block_size, primary_entries_at) ||
      fsync_retry(d->fd) ||
      write_full(d->fd, gPrimaryHeader, d->block_size, primary_header_at) ||
      fsync_retry(d->fd)) return -1;
  return 0;
}

static int mark_b_successful(const char *device, int activate) {
  struct GptDisk d;
  int rc = open_gpt(device, 1, &d);
  if (rc) {
    fail("slotctl: refusing to write: GPT validation failed rc=");
    put_u64(2, (u64)(-rc));
    fail("\n");
    return 2;
  }

  print_status(&d);
  const u64 b_off = (u64)d.boot_b * kEntrySize + 48;
  const int was_unbootable = (int)((ld64(gPrimary + b_off) >> 55) & 1U);
  if (activate) {
    rc = activate_b_and_mark_successful(&d);
    if (rc) {
      fail("slotctl: refusing to activate B: GPT layout error rc=");
      put_u64(2, (u64)(-rc));
      fail("\n");
      file_close(d.fd);
      return 3;
    }
  } else {
    const u64 old_attr = ld64(gPrimary + b_off);
    const int was_success = (int)((old_attr >> 54) & 1U);
    const int active = (int)((old_attr >> 50) & 1U);
    const u64 priority = (old_attr >> 48) & 3U;
    if (!active || !priority) {
      fail("slotctl: refusing to write: boot_b is not the active boot slot\n");
      file_close(d.fd);
      return 3;
    }
    if (was_success && !was_unbootable) {
      say("slotctl: boot_b is already marked successful; nothing written\n");
      file_close(d.fd);
      return 0;
    }
    const u64 new_attr = (old_attr & ~(1ULL << 55)) | (1ULL << 54);
    st64(gPrimary + b_off, new_attr);
    st64(gBackup + b_off, new_attr);
  }
  if (commit_gpt(device, &d)) {
    fail("slotctl: write failed\n");
    file_close(d.fd);
    return 4;
  }
  file_close(d.fd);

  rc = verify_slot_state(device, activate);
  if (rc) {
    fail("slotctl: write verification failed rc=");
    put_u64(2, (u64)rc);
    fail("\n");
    return 5;
  }
  if (activate) say("slotctl: boot_b activated and marked successful");
  else say("slotctl: boot_b marked successful");
  if (was_unbootable) say(" (unbootable bit cleared)");
  say("; primary and backup GPT verified\n");
  return 0;
}

int main(int argc, char **argv) {
  if (argc != 3) {
    fail("usage: slotctl --status DEVICE | --mark-b-success DEVICE | --activate-b-success DEVICE\n");
    return 1;
  }
  if (seq(argv[1], "--mark-b-success")) return mark_b_successful(argv[2], 0);
  if (seq(argv[1], "--activate-b-success")) return mark_b_successful(argv[2], 1);
  if (!seq(argv[1], "--status")) {
    fail("usage: slotctl --status DEVICE | --mark-b-success DEVICE | --activate-b-success DEVICE\n");
    return 1;
  }
  struct GptDisk d;
  const int rc = open_gpt(argv[2], 0, &d);
  if (rc) {
    fail("slotctl: GPT validation failed rc="); put_u64(2, (u64)(-rc)); fail("\n");
    return 2;
  }
  print_status(&d);
  file_close(d.fd);
  return 0;
}

#if !defined(SLOTCTL_HOST)
__asm__(".globl _start\n_start:\n ldr x0, [sp]\n add x1, sp, #8\n bl main\n mov x8, #94\n svc #0\n");
#endif
