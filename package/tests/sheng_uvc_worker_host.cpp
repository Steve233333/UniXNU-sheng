// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real bulk worker and failure drain with scripted sensor, USB and clock.
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include "../ShengUvcProto.h"
#include "../ShengCameraStream.h"
using namespace sheng_uvc;

static uint64_t ns;
static uint64_t nowNanoseconds() {return ns;}
static uint64_t mach_absolute_time() {return ns;}
static uint64_t nowMicroframes() {return ns/125000;}
static void IOSleep(unsigned ms) {ns+=ms*1000000ull;}
static unsigned counts[2][8], opened, stopped, seeds, lastCamera;
static struct {unsigned streamOpens, streamCloses, bulkFramesSent;} gUvcStats;
static void camStat(unsigned i, unsigned field) {++counts[i][field];}
static constexpr unsigned kFrameWaitMs=100, kMaxQueue=64;
static constexpr int kIOReturnSuccess=0, kIOReturnNotResponding=-1, kIOReturnNoMemory=-2;
static uint8_t frame[kFrameBytes];
static bool noMemory;
static void *IOMallocData(size_t bytes) {assert(bytes==sizeof frame); return noMemory ? nullptr : frame;}
static int startCode, grabCode=1;
static int qcom_camera_start(unsigned idx) {
    assert(opened==stopped);
    if (startCode) return startCode;
    ++opened; lastCamera=idx; return 0;
}
static void qcom_camera_stop(unsigned idx) {
    assert(idx==lastCamera && opened==stopped+1);
    ++stopped;
}
static int qcom_camera_grab_yuy2(unsigned idx,uint8_t *dst,unsigned w,unsigned h,uint32_t *seq,unsigned timeout) {
    assert(w==kFrameWidth && h==kFrameHeight && idx==lastCamera);
    if (!timeout) {++seeds; *seq=123; return 1;}
    assert(*seq>=123 && timeout==kFrameWaitMs);
    if (grabCode>0) ++*seq;
    std::memset(dst, 0x40+idx, kFrameBytes);
    return grabCode;
}
#include "neutral.inc"
struct IOMemoryDescriptor {
    bool failWrite=false;
    uint8_t flags=0, pixel=0;
    unsigned writeBytes(unsigned off, const uint8_t *data,unsigned size) {
        if (!off) flags=data[1];
        else {pixel=data[0]; if (failWrite) return size-1;}
        return size;
    }
};
struct Request {
    IOMemoryDescriptor buf;
    unsigned len=kFrameBytes+kHeaderBytes, bytes=0, completed=0;
    int status=-99;
};
static Request &request(void *p) {return *static_cast<Request *>(p);}
static IOMemoryDescriptor *uvc_req_get_buffer(void *p) {return &request(p).buf;}
static unsigned uvc_req_get_io_length(void *p) {return request(p).len;}
static void uvc_req_set_status(void *p,int rc) {request(p).status=rc;}
static void uvc_req_set_bytes_transferred(void *p,unsigned len) {request(p).bytes=len;}
static void uvc_req_set_timestamp(void *,uint64_t) {}
static void IOLockLock(bool &held) {assert(!held); held=true;}
static void IOLockUnlock(bool &held) {assert(held); held=false;}
struct QueuedReq {void *req; unsigned camIdx; bool isBulk; void *pipe=nullptr;};
struct IOService {
    IOService *createdDev=nullptr, *provider=nullptr;
    unsigned camIdx=0;
    IOService *getProvider() {return provider;}
};
static uint16_t uvc_dev_get_address(IOService *) {return 1;}
struct Routing {
    IOService *ports[2]{}, *devByCam[2]{};
    unsigned numPorts=2, portCamMap[3]={0,0,1};
#include "routing.inc"
};
struct Worker {
    uint8_t *yuy2Buf=nullptr;
    bool streamerStop=false, streamerRunning=true, qLock=false;
    size_t qCount=0;
    QueuedReq queue[kMaxQueue]{};
    Request req[16];
    unsigned cursor=0;
    void completeReqOnWorkLoop(void *p) {
        assert(!qLock && !request(p).completed);
        ++request(p).completed;
    }
    bool waitPopBulkReq(QueuedReq &q) {
        unsigned i=cursor++;
        assert(i<16);
        q={&req[i], i==0 || i>=10 ? 0u : 1u, true};
        grabCode=1; startCode=0; qCount=0;
        switch (i) {
        case 0: req[i].len=2048; break; // switch with a partial rear frame
        case 1: grabCode=0; break; // stale sequence on front at new open
        case 2: break;
        case 3: case 4: case 5: grabCode=0; break;
        case 6: grabCode=-1; break;
        case 7: break; // restart cooldown
        case 8: IOSleep(500); break;
        case 9: req[i].buf.failWrite=true; break;
        case 10: startCode=-1; break;
        case 11: IOSleep(500); break;
        case 12: qCount=1; queue[0]={&req[13],0,true}; return false; // requeue during idle close
        case 13: break;
        case 14: return false;
        default: std::abort();
        }
        return true;
    }
#include "failure.inc"
#include "worker.inc"
};
int main() {
    Routing route;
    IOService rear, front, unknown, port;
    route.devByCam[0]=&rear;
    route.ports[1]=&port; port.camIdx=1; front.provider=&port;
    assert(route.camForDevice(&front,true)==1);
    assert(route.camForDevice(&rear,true)==0);
    assert(route.camForDevice(&unknown,true)==kCamCount);
    assert(route.camForDevice(nullptr,true)==kCamCount);
    assert(route.camForDevice(&unknown,false)==0);
    Worker w;
    w.bulkStreamerLoop();
    assert(!w.streamerRunning && !w.qLock && opened==stopped && opened==seeds);
    assert(w.cursor==15 && gUvcStats.streamOpens==opened && gUvcStats.streamCloses==stopped);
    for (unsigned i=0;i<14;++i) {
        Request &r=w.req[i];
        if (i==12) continue;
        assert(r.completed==1);
        if (i==9) {assert(r.status==kIOReturnNotResponding && !r.bytes); continue;}
        const bool invalid=i==1 || i==5 || i==6 || i==7 || i==10;
        assert(r.bytes==r.len && r.status==0);
        assert(!!(r.buf.flags&0x40)==invalid);
        assert(!!(r.buf.flags&2)==(i!=0));
        assert(r.buf.pixel==(invalid ? 0x10 : (i==0 || i>10 ? 0x40 : 0x41)));
    }
    assert(counts[1][6]==1 && counts[1][7]==1 && counts[0][1]==1);
    assert(gUvcStats.bulkFramesSent==6);
    Worker fail;
    noMemory=true;
    fail.qCount=3;
    for(unsigned i=0;i<3;++i) fail.queue[i]={&fail.req[i],0,i!=1};
    fail.bulkStreamerLoop();
    assert(!fail.streamerRunning && !fail.qLock && fail.qCount==1 && !fail.queue[0].isBulk);
    assert(fail.req[0].completed && fail.req[2].completed && !fail.req[1].completed);
    assert(fail.req[0].status==kIOReturnNoMemory && fail.req[2].status==kIOReturnNoMemory);
    StreamHealth h{};
    for (unsigned shift=0; shift<8; ++shift) {
        uint64_t base=h.retryAt;
        h.failed(base);
        assert(h.retryAt-base==(500000000ull << (shift>3 ? 3 : shift)));
        assert(!h.mayOpen(h.retryAt-1) && h.mayOpen(h.retryAt));
    }
    assert(h.accept(1) && !h.restarts && !h.retryAt);
    std::puts("PASS dual camera worker, frame isolation, recovery and queue drain");
}
