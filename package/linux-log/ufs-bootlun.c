// ufs-bootlun: read or set UFS bBootLunEn (attribute idn 0) through the
// kernel's UFS BSG transport. Matches qbootctl's SG_IO query path.
//
// usage:
//   ufs-bootlun --get
//   ufs-bootlun 1       (select boot LUN A)
//   ufs-bootlun 2       (select boot LUN B)
//
// Static aarch64 Linux executable, no libc.

typedef unsigned char u8;
typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;

enum {
  kSysOpenat = 56,
  kSysClose = 57,
  kSysWrite = 64,
  kSysIoctl = 29,
  kSysExit = 94,
  kSgIo = 0x2285,
  kBsgProtocolScsi = 0,
  kBsgSubprotocolScsiTransport = 2,
  kQueryReq = 0x16,
  kQueryRsp = 0x36,
  kQueryFuncRead = 0x01,
  kQueryFuncWrite = 0x81,
  kQueryOpReadAttr = 0x03,
  kQueryOpWriteAttr = 0x04,
  kBootLuEn = 0x00
};

struct SgIoV4 {
  s32 guard;
  u32 protocol;
  u32 subprotocol;
  u32 request_len;
  u64 request;
  u64 request_tag;
  u32 request_attr;
  u32 request_priority;
  u32 request_extra;
  u32 max_response_len;
  u64 response;
  u32 dout_iovec_count;
  u32 dout_xfer_len;
  u32 din_iovec_count;
  u32 din_xfer_len;
  u64 dout_xferp;
  u64 din_xferp;
  u32 timeout;
  u32 flags;
  u64 usr_ptr;
  u32 spare_in;
  u32 driver_status;
  u32 transport_status;
  u32 device_status;
  u32 retry_delay;
  u32 info;
  u32 duration;
  u32 response_len;
  s32 din_resid;
  s32 dout_resid;
  u64 generated_tag;
  u32 spare_out;
  u32 padding;
};

struct UfsRequest {
  u32 msgcode;
  u8 upiu[32];
};

struct UfsReply {
  s32 result;
  u32 reply_payload_rcv_len;
  u8 upiu[32];
};

_Static_assert(sizeof(struct SgIoV4) == 160, "sg_io_v4 layout");
_Static_assert(sizeof(struct UfsRequest) == 36, "ufs_bsg_request layout");
_Static_assert(sizeof(struct UfsReply) == 40, "ufs_bsg_reply layout");

static s64 sys6(s64 n, s64 a, s64 b, s64 c, s64 d, s64 e, s64 f) {
  register s64 x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c,
                  x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
  __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
  return x0;
}

static void out(int fd, const char *s) {
  u64 n = 0;
  while (s[n]) ++n;
  sys6(kSysWrite, fd, (s64)s, (s64)n, 0, 0, 0);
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

static int seq(const char *a, const char *b) {
  while (*a && *a == *b) { ++a; ++b; }
  return (u8)*a == (u8)*b;
}

static u64 parse_u64(const char *s, const char **end) {
  u64 v = 0;
  while (*s >= '0' && *s <= '9') v = v * 10 + (u64)(*s++ - '0');
  *end = s;
  return v;
}

static void zero(u8 *p, u64 n) {
  while (n--) *p++ = 0;
}

static void put_le32(u8 *p, u32 v) {
  p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

static void put_be32(u8 *p, u32 v) {
  p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}

static u32 get_be32(const u8 *p) {
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static void build_query(struct UfsRequest *req, u8 function, u8 opcode, u32 value) {
  zero((u8 *)req, sizeof *req);
  put_le32((u8 *)&req->msgcode, kQueryReq);
  req->upiu[0] = kQueryReq;              // transaction code
  req->upiu[5] = function;               // query function
  req->upiu[12] = opcode;                // query opcode
  req->upiu[13] = kBootLuEn;             // attribute idn
  put_be32(req->upiu + 20, value);       // query value (offset 12 + 8)
}

static int query(int fd, u8 opcode, u32 value, u32 *result_value, const char **why) {
  struct UfsRequest req;
  struct UfsReply rsp;
  struct SgIoV4 sg;
  zero((u8 *)&rsp, sizeof rsp);
  zero((u8 *)&sg, sizeof sg);
  build_query(&req, opcode == kQueryOpWriteAttr ? kQueryFuncWrite : kQueryFuncRead, opcode, value);
  sg.guard = 'Q';
  sg.protocol = kBsgProtocolScsi;
  sg.subprotocol = kBsgSubprotocolScsiTransport;
  sg.request_len = sizeof req;
  sg.request = (u64)(s64)&req;
  sg.max_response_len = sizeof rsp;
  sg.response = (u64)(s64)&rsp;
  const s64 rc = sys6(kSysIoctl, fd, kSgIo, (s64)&sg, 0, 0, 0);
  if (rc < 0) { *why = "ioctl"; return (int)rc; }
  if (sg.info || rsp.result || sg.device_status || sg.transport_status || sg.driver_status) {
    *why = "query status";
    return -5;
  }
  if ((rsp.upiu[0] & 0x3fU) != kQueryRsp) { *why = "response opcode"; return -6; }
  if (result_value) *result_value = get_be32(rsp.upiu + 20);
  return 0;
}

static int open_bsg(const char **which) {
  static const char *paths[] = {"/dev/bsg/ufs-bsg0", "/dev/ufs-bsg0"};
  for (unsigned i = 0; i < 2; ++i) {
    const s64 fd = sys6(kSysOpenat, -100, (s64)paths[i], 2, 0, 0, 0);
    if (fd >= 0) {
      *which = paths[i];
      return (int)fd;
    }
  }
  return -1;
}

static void print_query_error(const char *why, int rc) {
  fail("ufs-bootlun: ");
  fail(why);
  fail(" failed rc=");
  put_u64(2, rc < 0 ? (u64)(-rc) : (u64)rc);
  fail("\n");
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fail("usage: ufs-bootlun --get | 1 | 2\n");
    return 1;
  }
  const char *device = "";
  const int fd = open_bsg(&device);
  if (fd < 0) {
    fail("ufs-bootlun: cannot open /dev/bsg/ufs-bsg0 or /dev/ufs-bsg0\n");
    return 2;
  }
  u32 current = 0;
  const char *why = "";
  int rc = query(fd, kQueryOpReadAttr, 0, &current, &why);
  if (rc) {
    print_query_error(why, rc);
    sys6(kSysClose, fd, 0, 0, 0, 0, 0);
    return 3;
  }
  if (seq(argv[1], "--get")) {
    say("ufs-bootlun: device="); say(device); say(" boot_lun="); put_u64(1, current); say("\n");
    sys6(kSysClose, fd, 0, 0, 0, 0, 0);
    return 0;
  }
  const char *end = 0;
  const u64 wanted = parse_u64(argv[1], &end);
  if (*end || (wanted != 1 && wanted != 2)) {
    fail("ufs-bootlun: expected 1 or 2\n");
    sys6(kSysClose, fd, 0, 0, 0, 0, 0);
    return 1;
  }
  rc = query(fd, kQueryOpWriteAttr, (u32)wanted, 0, &why);
  if (rc) {
    print_query_error(why, rc);
    sys6(kSysClose, fd, 0, 0, 0, 0, 0);
    return 4;
  }
  u32 after = 0;
  rc = query(fd, kQueryOpReadAttr, 0, &after, &why);
  sys6(kSysClose, fd, 0, 0, 0, 0, 0);
  if (rc) {
    print_query_error(why, rc);
    return 5;
  }
  say("ufs-bootlun: "); put_u64(1, current); say(" -> "); put_u64(1, after);
  say(after == wanted ? " verified\n" : " MISMATCH\n");
  return after == wanted ? 0 : 6;
}

__asm__(".globl _start\n_start:\n ldr x0, [sp]\n add x1, sp, #8\n bl main\n mov x8, #94\n svc #0\n");
