// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal kernel object model for exercising KeyboardBacklightHidService.cpp on the host.
#pragma once
#include <cstdint>
#include <map>
#include <string>

using IOReturn = int;
using UInt32 = uint32_t;
constexpr int kIOReturnSuccess = 0, kIOReturnBadArgument = 1, kIOReturnUnsupported = 4;
inline unsigned liveObjects = 0;
inline bool failWorkLoop = false;
inline unsigned baseSetCalls = 0;
inline IOReturn baseSetResult = kIOReturnSuccess;

class OSObject {
    unsigned references = 1;
public:
    OSObject() {++liveObjects;}
    virtual ~OSObject() {--liveObjects;}
    void retain() {++references;}
    void release() {
        if (--references == 0) free();
    }
    virtual void free() {delete this;}
};

#define OSDeclareDefaultStructors(type)
#define OSDefineMetaClassAndStructors(type, super)
#define OSDynamicCast(type, object) dynamic_cast<type *>(object)
#define OSSafeReleaseNULL(object) do {if (object) {(object)->release(); (object) = nullptr;}} while (0)

class OSString : public OSObject {
public:
    std::string value;
    static OSString *withCString(const char *text) {
        auto *object = new OSString;
        if (text) object->value = text;
        return object;
    }
    bool isEqualTo(const char *text) const {return text && value == text;}
};

class OSNumber : public OSObject {
public:
    uint64_t value = 0;
    static OSNumber *withNumber(unsigned long long number, unsigned) {
        auto *object = new OSNumber;
        object->value = number;
        return object;
    }
    uint32_t unsigned32BitValue() const {return static_cast<uint32_t>(value);}
};

class OSDictionary : public OSObject {
    std::map<std::string, OSObject *> objects;
public:
    static OSDictionary *withCapacity(size_t) {return new OSDictionary;}
    ~OSDictionary() override {
        for (auto &entry : objects)
            if (entry.second) entry.second->release();
    }
    bool setObject(const char *key, OSObject *object) {
        if (!key || !object) return false;
        auto found = objects.find(key);
        if (found != objects.end() && found->second) found->second->release();
        object->retain();
        objects[key] = object;
        return true;
    }
    OSObject *getObject(const char *key) const {
        auto found = objects.find(key ? key : "");
        return found == objects.end() ? nullptr : found->second;
    }
    size_t getCount() const {return objects.size();}
};

class IOWorkLoop : public OSObject {
public:
    static IOWorkLoop *workLoop() {return failWorkLoop ? nullptr : new IOWorkLoop;}
};

class IOService : public OSObject {
public:
    std::map<std::string, bool> boolProperties;
    std::map<std::string, uint64_t> numberProperties;
    std::map<std::string, std::string> stringProperties;
    std::map<std::string, OSObject *> objectProperties;
    ~IOService() override {
        for (auto &entry : objectProperties)
            if (entry.second) entry.second->release();
    }
    virtual IOWorkLoop *getWorkLoop() const {return nullptr;}
    virtual bool init() {return true;}
    virtual bool attach(IOService *) {return true;}
    virtual void detach(IOService *) {}
    virtual bool start(IOService *) {return true;}
    virtual void stop(IOService *) {}
    bool setProperty(const char *key, bool value) {
        boolProperties[key ? key : ""] = value;
        return true;
    }
    bool setProperty(const char *key, unsigned long long value, unsigned) {
        numberProperties[key ? key : ""] = value;
        return true;
    }
    bool setProperty(const char *key, const char *value) {
        stringProperties[key ? key : ""] = value ? value : "";
        return true;
    }
    bool setProperty(const char *key, OSObject *value) {
        if (!key || !value) return false;
        const std::string name(key);
        auto found = objectProperties.find(name);
        if (found != objectProperties.end() && found->second) found->second->release();
        value->retain();
        objectProperties[name] = value;
        return true;
    }
};

class IOHIDEventService : public IOService {
public:
    bool start(IOService *provider) override {
        return IOService::start(provider) && handleStart(provider);
    }
    void stop(IOService *provider) override {
        handleStop(provider);
        IOService::stop(provider);
    }
    virtual bool handleStart(IOService *) {return true;}
    virtual void handleStop(IOService *) {}
    virtual IOReturn setProperties(OSObject *) {
        ++baseSetCalls;
        return baseSetResult;
    }
    virtual IOReturn setSystemProperties(OSDictionary *) {return kIOReturnSuccess;}
    virtual OSString *getTransport() {return nullptr;}
    virtual OSString *getManufacturer() {return nullptr;}
    virtual OSString *getProduct() {return nullptr;}
    virtual UInt32 getLocationID() {return 0;}
    virtual UInt32 getVendorID() {return 0;}
    virtual UInt32 getProductID() {return 0;}
    virtual UInt32 getPrimaryUsagePage() {return 0;}
    virtual UInt32 getPrimaryUsage() {return 0;}
};
