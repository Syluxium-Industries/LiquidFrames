// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: MIT

#include "ffx_upscale.h"
#include "formats.hpp"

typedef void* HANDLE;
typedef void* HMODULE;
typedef unsigned long DWORD;
typedef int BOOL;
typedef long HRESULT;
typedef long long LARGE_INTEGER;
#define WINAPI __stdcall

extern "C" {
int _fltused = 1;
void* memset(void* d, int c, unsigned long long n) {
    unsigned char* p = static_cast<unsigned char*>(d);
    while (n--) *p++ = static_cast<unsigned char>(c);
    return d;
}
void* memcpy(void* d, const void* s, unsigned long long n) {
    unsigned char* p = static_cast<unsigned char*>(d);
    const unsigned char* q = static_cast<const unsigned char*>(s);
    while (n--) *p++ = *q++;
    return d;
}
__declspec(dllimport) HMODULE WINAPI LoadLibraryA(const char*);
__declspec(dllimport) void* WINAPI GetProcAddress(HMODULE, const char*);
__declspec(dllimport) DWORD WINAPI GetEnvironmentVariableA(const char*, char*, DWORD);
__declspec(dllimport) HANDLE WINAPI CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL WINAPI WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
__declspec(dllimport) BOOL WINAPI CloseHandle(HANDLE);
__declspec(dllimport) DWORD WINAPI GetCurrentProcessId();
__declspec(dllimport) BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER*);
__declspec(dllimport) BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER*);
__declspec(dllimport) HANDLE WINAPI GetProcessHeap();
__declspec(dllimport) void* WINAPI HeapAlloc(HANDLE, DWORD, unsigned long long);
__declspec(dllimport) BOOL WINAPI HeapFree(HANDLE, DWORD, void*);
__declspec(dllimport) DWORD WINAPI GetModuleFileNameA(HMODULE, char*, DWORD);
__declspec(dllimport) BOOL WINAPI ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
}

namespace {

enum Result : int {
    kSuccess = 0,
    kUnsupportedDevice = -1,
    kUninitialized = -3,
    kInvalidArgument = -4,
    kDevice = -6,
    kNotImplemented = -7,
    kInvalidContext = -8,
    kCantLoadLibrary = -11,
};

enum InitFlag : unsigned {
    kHighResMv = 1u << 0,
    kInvertedDepth = 1u << 1,
    kExposureTexture = 1u << 2,
    kResponsiveMask = 1u << 3,
    kNdcVelocity = 1u << 4,
    kLdrColor = 1u << 6,
    kJitteredMv = 1u << 7,
    kAutoExposure = 1u << 8,
};

#pragma pack(push, 8)
struct Version {
    unsigned short major, minor, patch, reserved;
};
struct Dim {
    unsigned x, y;
};
struct Properties {
    unsigned requiredDescriptorCount;
    unsigned long long tempBufferHeapSize;
    unsigned long long tempTextureHeapSize;
};
struct InitParams {
    Dim outputResolution;
    int qualitySetting;
    unsigned initFlags;
    unsigned creationNodeMask;
    unsigned visibleNodeMask;
    void* pTempBufferHeap;
    unsigned long long bufferHeapOffset;
    void* pTempTextureHeap;
    unsigned long long textureHeapOffset;
    void* pPipelineLibrary;
};
struct ExecuteParams {
    void* pColorTexture;
    void* pVelocityTexture;
    void* pDepthTexture;
    void* pExposureScaleTexture;
    void* pResponsivePixelMaskTexture;
    void* pOutputTexture;
    float jitterOffsetX;
    float jitterOffsetY;
    float exposureScale;
    unsigned resetHistory;
    unsigned inputWidth;
    unsigned inputHeight;
    Dim inputColorBase;
    Dim inputMotionVectorBase;
    Dim inputDepthBase;
    Dim inputResponsiveMaskBase;
    Dim reserved0;
    Dim outputColorBase;
    void* pDescriptorHeap;
    unsigned descriptorHeapOffset;
};
#pragma pack(pop)

static_assert(sizeof(InitParams) == 64, "xess_d3d12_init_params_t layout");
static_assert(sizeof(ExecuteParams) == 136, "xess_d3d12_execute_params_t layout");

struct ResourceDesc {
    unsigned dimension;
    unsigned long long alignment;
    unsigned long long width;
    unsigned height;
    unsigned short depth;
    unsigned short mips;
    unsigned format;
    unsigned sampleCount;
    unsigned sampleQuality;
    unsigned layout;
    unsigned flags;
};

struct BackendDx12 {
    ffxApiHeader header;
    void* device;
};

typedef void (*LogCallback)(const char*, int);
typedef ResourceDesc*(WINAPI* GetDescFn)(void*, ResourceDesc*);

struct Context {
    unsigned magic;
    void* device;
    ffxContext fsr;
    bool created;
    bool initialized;
    InitParams init;
    float jitterScaleX, jitterScaleY;
    float velocityScaleX, velocityScaleY;
    float exposureMultiplier;
    float maxResponsive;
    bool legacyScale;
    LogCallback logCallback;
    int logLevel;
    LARGE_INTEGER lastCounter;
    unsigned long long frames;
    unsigned failures;
    bool warnedBase;
};

constexpr unsigned kMagic = 0x4c465853u;

PfnFfxCreateContext fsrCreate = nullptr;
PfnFfxDestroyContext fsrDestroy = nullptr;
PfnFfxDispatch fsrDispatch = nullptr;
volatile long loadState = 0;
volatile long logLock = 0;
LARGE_INTEGER counterFrequency = 0;

struct Tuning {
    float jitterSignX = 1, jitterSignY = 1;
    float mvSignX = 1, mvSignY = 1;
    float sharpness = 0;
    float cameraNear = 0.1f, cameraFar = 10000.0f, fov = 1.0471976f;
    bool preferBundled = false;
    bool logOff = false;
    bool read = false;
} tuning;

HMODULE self = nullptr;
char folder[600] = {};
char logPath[700] = {};
volatile long logStarted = 0;

void append(char* dst, unsigned size, const char* src) {
    unsigned n = 0;
    while (n < size - 1 && dst[n]) ++n;
    while (n < size - 1 && *src) dst[n++] = *src++;
    dst[n] = 0;
}

void findFolder() {
    if (folder[0] || !self) return;
    char path[600];
    const DWORD len = GetModuleFileNameA(self, path, sizeof path);
    if (!len || len >= sizeof path) return;
    int cut = -1;
    for (DWORD k = 0; k < len; ++k)
        if (path[k] == '\\' || path[k] == '/') cut = int(k);
    if (cut < 0) return;
    path[cut + 1] = 0;
    folder[0] = 0;
    append(folder, sizeof folder, path);
    append(folder, sizeof folder, "liquidframes-fsr\\");
}

struct Line {
    char buf[1024];
    unsigned n = 0;
    Line& s(const char* t) {
        while (t && *t && n < sizeof buf - 2) buf[n++] = *t++;
        return *this;
    }
    Line& u(unsigned long long v) {
        char t[24];
        int i = 0;
        do { t[i++] = char('0' + v % 10); v /= 10; } while (v);
        while (i && n < sizeof buf - 2) buf[n++] = t[--i];
        return *this;
    }
    Line& i(long long v) {
        if (v < 0) { s("-"); v = -v; }
        return u(static_cast<unsigned long long>(v));
    }
    Line& x(unsigned long long v) {
        s("0x");
        bool any = false;
        for (int k = 60; k >= 0; k -= 4) {
            const unsigned d = unsigned(v >> k) & 15u;
            if (d || any || k == 0) { any = true; if (n < sizeof buf - 2) buf[n++] = "0123456789abcdef"[d]; }
        }
        return *this;
    }
    Line& f(double v) {
        if (v < 0) { s("-"); v = -v; }
        const unsigned long long whole = static_cast<unsigned long long>(v);
        u(whole).s(".");
        unsigned long long frac = static_cast<unsigned long long>((v - double(whole)) * 10000.0 + 0.5);
        char t[4];
        for (int k = 3; k >= 0; --k) { t[k] = char('0' + frac % 10); frac /= 10; }
        for (int k = 0; k < 4 && n < sizeof buf - 2; ++k) buf[n++] = t[k];
        return *this;
    }
    void write() {
        buf[n++] = '\n';
        while (__sync_lock_test_and_set(&logLock, 1)) {}
        if (!logPath[0]) {
            char env[512];
            const DWORD len = GetEnvironmentVariableA("LIQUIDFRAMES_XESS_LOG", env, sizeof env);
            findFolder();
            if (len && len < sizeof env) append(logPath, sizeof logPath, env);
            else if (folder[0]) {
                append(logPath, sizeof logPath, folder);
                append(logPath, sizeof logPath, "log.txt");
            }
        }
        if (!logPath[0] || tuning.logOff) {
            __sync_lock_release(&logLock);
            return;
        }
        const bool first = logStarted == 0;
        logStarted = 1;
        HANDLE h = CreateFileA(logPath, first ? 0x40000000u : 4u, 3, nullptr, first ? 2 : 4, 0x80, nullptr);
        if (h != reinterpret_cast<HANDLE>(-1LL)) {
            DWORD done = 0;
            WriteFile(h, buf, n, &done, nullptr);
            CloseHandle(h);
        }
        __sync_lock_release(&logLock);
    }
};

float parseFloat(const char* p, float fallback) {
    if (!p || !*p) return fallback;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; } else if (*p == '+') { ++p; }
    double v = 0;
    bool any = false;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); any = true; }
    if (*p == '.') {
        ++p;
        double scale = 0.1;
        while (*p >= '0' && *p <= '9') { v += (*p++ - '0') * scale; scale *= 0.1; any = true; }
    }
    if (!any) return fallback;
    return float(neg ? -v : v);
}

void readPair(const char* name, float& a, float& b) {
    char buf[64];
    const DWORD len = GetEnvironmentVariableA(name, buf, sizeof buf);
    if (!len || len >= sizeof buf) return;
    a = parseFloat(buf, a);
    for (char* p = buf; *p; ++p)
        if (*p == ',') { b = parseFloat(p + 1, b); return; }
    b = a;
}

void readOne(const char* name, float& v) {
    char buf[64];
    const DWORD len = GetEnvironmentVariableA(name, buf, sizeof buf);
    if (len && len < sizeof buf) v = parseFloat(buf, v);
}

void readSettingsFile() {
    findFolder();
    if (!folder[0]) return;
    char path[700] = {};
    append(path, sizeof path, folder);
    append(path, sizeof path, "settings.ini");
    HANDLE h = CreateFileA(path, 0x80000000u, 1, nullptr, 3, 0x80, nullptr);
    if (h == reinterpret_cast<HANDLE>(-1LL)) return;
    char text[4096];
    DWORD got = 0;
    ReadFile(h, text, sizeof text - 1, &got, nullptr);
    CloseHandle(h);
    text[got] = 0;
    char* line = text;
    while (*line) {
        char* end = line;
        while (*end && *end != '\n' && *end != '\r') ++end;
        const char saved = *end;
        *end = 0;
        char* eq = line;
        while (*eq && *eq != '=') ++eq;
        if (*eq == '=') {
            *eq = 0;
            const char* key = line;
            const char* value = eq + 1;
            auto is = [&](const char* k) {
                const char* a = key;
                while (*a && *k && *a == *k) { ++a; ++k; }
                return *a == 0 && *k == 0;
            };
            auto pair = [&](float& a, float& b) {
                a = parseFloat(value, a);
                b = a;
                for (const char* q = value; *q; ++q)
                    if (*q == ',') { b = parseFloat(q + 1, b); break; }
            };
            if (is("sharpness")) tuning.sharpness = parseFloat(value, tuning.sharpness);
            else if (is("fsr")) tuning.preferBundled = value[0] == 'b';
            else if (is("jitter")) pair(tuning.jitterSignX, tuning.jitterSignY);
            else if (is("mv")) pair(tuning.mvSignX, tuning.mvSignY);
            else if (is("near")) tuning.cameraNear = parseFloat(value, tuning.cameraNear);
            else if (is("far")) tuning.cameraFar = parseFloat(value, tuning.cameraFar);
            else if (is("fov")) tuning.fov = parseFloat(value, tuning.fov);
            else if (is("log")) tuning.logOff = value[0] == 'o' && value[1] == 'f';
        }
        *end = saved;
        line = end;
        while (*line == '\n' || *line == '\r') ++line;
    }
}

void readTuning() {
    if (tuning.read) return;
    readSettingsFile();
    readPair("LIQUIDFRAMES_XESS_JITTER", tuning.jitterSignX, tuning.jitterSignY);
    readPair("LIQUIDFRAMES_XESS_MV", tuning.mvSignX, tuning.mvSignY);
    readOne("LIQUIDFRAMES_XESS_SHARPNESS", tuning.sharpness);
    readOne("LIQUIDFRAMES_XESS_NEAR", tuning.cameraNear);
    readOne("LIQUIDFRAMES_XESS_FAR", tuning.cameraFar);
    readOne("LIQUIDFRAMES_XESS_FOV", tuning.fov);
    tuning.read = true;
}

bool loadFsr() {
    if (loadState == 2) return true;
    if (__sync_val_compare_and_swap(&loadState, 0, 1) != 0) {
        while (loadState == 1) {}
        return loadState == 2;
    }
    readTuning();
    char bundled[700] = {};
    append(bundled, sizeof bundled, folder);
    append(bundled, sizeof bundled, "amd_fidelityfx_dx12.dll");
    const char* order[3];
    const char* names[3];
    if (tuning.preferBundled) {
        order[0] = bundled; names[0] = "the FSR 3.1 copy LiquidFrames installed";
        order[1] = "amd_fidelityfx_loader_dx12.dll"; names[1] = "the game's amd_fidelityfx_loader_dx12.dll";
        order[2] = "amd_fidelityfx_dx12.dll"; names[2] = "the game's amd_fidelityfx_dx12.dll";
    } else {
        order[0] = "amd_fidelityfx_loader_dx12.dll"; names[0] = "the game's amd_fidelityfx_loader_dx12.dll";
        order[1] = "amd_fidelityfx_dx12.dll"; names[1] = "the game's amd_fidelityfx_dx12.dll";
        order[2] = bundled; names[2] = "the FSR 3.1 copy LiquidFrames installed";
    }
    HMODULE m = nullptr;
    const char* name = "";
    for (int k = 0; k < 3 && !m; ++k) {
        if (!order[k][0]) continue;
        m = LoadLibraryA(order[k]);
        name = names[k];
    }
    if (m) {
        fsrCreate = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(m, "ffxCreateContext"));
        fsrDestroy = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(m, "ffxDestroyContext"));
        fsrDispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(m, "ffxDispatch"));
    }
    const bool ok = fsrCreate && fsrDestroy && fsrDispatch;
    QueryPerformanceFrequency(&counterFrequency);
    Line l;
    l.s("LiquidFrames XeSS stand-in in process ").u(GetCurrentProcessId());
    if (ok) l.s(": FSR from ").s(name).s(", sharpness ").f(tuning.sharpness);
    else l.s(": no AMD FidelityFX library found, XeSS is unavailable");
    l.write();
    loadState = ok ? 2 : 3;
    return ok;
}

void fsrMessage(uint32_t type, const wchar_t* message) {
    Line l;
    l.s(type == FFX_API_MESSAGE_TYPE_ERROR ? "FSR error: " : "FSR warning: ");
    for (const wchar_t* p = message; p && *p && l.n < sizeof l.buf - 2; ++p)
        l.buf[l.n++] = (*p >= 32 && *p < 127) ? char(*p) : '?';
    l.write();
}

Context* get(void* handle) {
    Context* c = static_cast<Context*>(handle);
    return c && c->magic == kMagic ? c : nullptr;
}

FfxApiResource describe(void* resource, uint32_t state) {
    FfxApiResource r{};
    r.resource = resource;
    r.state = state;
    if (!resource) return r;
    ResourceDesc d{};
    reinterpret_cast<GetDescFn>((*reinterpret_cast<void***>(resource))[10])(resource, &d);
    if (d.dimension == 1) {
        r.description.type = FFX_API_RESOURCE_TYPE_BUFFER;
        r.description.size = static_cast<uint32_t>(d.width);
        r.description.stride = d.height;
        r.description.usage = FFX_API_RESOURCE_USAGE_UAV;
        return r;
    }
    r.description.width = static_cast<uint32_t>(d.width);
    r.description.height = d.height;
    r.description.depth = d.depth;
    r.description.mipCount = d.mips;
    r.description.type = d.dimension == 2 ? FFX_API_RESOURCE_TYPE_TEXTURE1D
                         : d.dimension == 4 ? FFX_API_RESOURCE_TYPE_TEXTURE3D
                         : d.depth == 6 ? FFX_API_RESOURCE_TYPE_TEXTURE_CUBE
                                        : FFX_API_RESOURCE_TYPE_TEXTURE2D;
    r.description.format = FFX_API_SURFACE_FORMAT_UNKNOWN;
    for (const auto& f : kDxgiToFfx)
        if (f.dxgi == d.format) { r.description.format = f.ffx; break; }
    if (d.format == 55 || d.format == 40) r.description.usage = FFX_API_RESOURCE_USAGE_DEPTHTARGET;
    else if (d.format == 45 || d.format == 20)
        r.description.usage = FFX_API_RESOURCE_USAGE_DEPTHTARGET | FFX_API_RESOURCE_USAGE_STENCILTARGET;
    else r.description.usage = FFX_API_RESOURCE_USAGE_READ_ONLY;
    if (d.flags & 0x4) r.description.usage |= FFX_API_RESOURCE_USAGE_UAV;
    return r;
}

float scaleFor(int quality, bool legacy) {
    switch (quality) {
        case 100: return 3.0f;
        case 101: return legacy ? 2.0f : 2.3f;
        case 102: return legacy ? 1.7f : 2.0f;
        case 103: return legacy ? 1.5f : 1.7f;
        case 104: return legacy ? 1.3f : 1.5f;
        case 105: return 1.3f;
        case 106: return 1.0f;
        default: return 0.0f;
    }
}

Dim inputFor(const Dim& out, float scale) {
    Dim d;
    d.x = unsigned(float(out.x) / scale + 0.5f);
    d.y = unsigned(float(out.y) / scale + 0.5f);
    if (d.x < 1) d.x = 1;
    if (d.y < 1) d.y = 1;
    return d;
}

void destroyFsr(Context* c) {
    if (c->created && fsrDestroy) fsrDestroy(&c->fsr, nullptr);
    c->created = false;
    c->fsr = nullptr;
}

}

#define XESS_EXPORT extern "C" __declspec(dllexport)

XESS_EXPORT int xessGetVersion(Version* v) {
    static volatile long calls = 0;
    if (__sync_fetch_and_add(&calls, 1) == 0) Line().s("version asked").write();
    if (!v) return kInvalidArgument;
    v->major = 3;
    v->minor = 0;
    v->patch = 0;
    v->reserved = 0;
    return kSuccess;
}

XESS_EXPORT int xessGetIntelXeFXVersion(void* handle, Version* v) {
    if (!get(handle)) return kInvalidContext;
    return xessGetVersion(v);
}

XESS_EXPORT int xessD3D12CreateContext(void* device, void** out) {
    if (!out) return kInvalidArgument;
    *out = nullptr;
    if (!device) return kInvalidArgument;
    if (!loadFsr()) return kCantLoadLibrary;
    Context* c = static_cast<Context*>(HeapAlloc(GetProcessHeap(), 8, sizeof(Context)));
    if (!c) return kDevice;
    c->magic = kMagic;
    c->device = device;
    c->jitterScaleX = c->jitterScaleY = 1;
    c->velocityScaleX = c->velocityScaleY = 1;
    c->exposureMultiplier = 1;
    c->maxResponsive = 1;
    *out = c;
    Line().s("context created").write();
    return kSuccess;
}

XESS_EXPORT int xessD3D12BuildPipelines(void* handle, void*, bool, unsigned) {
    return get(handle) ? kSuccess : kInvalidContext;
}

XESS_EXPORT int xessGetPipelineBuildStatus(void* handle) {
    return get(handle) ? kSuccess : kInvalidContext;
}

XESS_EXPORT int xessD3D12Init(void* handle, const InitParams* p) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!p || !p->outputResolution.x || !p->outputResolution.y) return kInvalidArgument;
    destroyFsr(c);
    c->init = *p;
    const unsigned f = p->initFlags;
    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.flags = FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    if (!(f & kLdrColor)) desc.flags |= FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;
    if (f & kHighResMv) desc.flags |= FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS;
    if (f & kJitteredMv) desc.flags |= FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION;
    if (f & kInvertedDepth) desc.flags |= FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
    if (f & kAutoExposure) desc.flags |= FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    desc.maxRenderSize.width = p->outputResolution.x;
    desc.maxRenderSize.height = p->outputResolution.y;
    desc.maxUpscaleSize.width = p->outputResolution.x;
    desc.maxUpscaleSize.height = p->outputResolution.y;
    desc.fpMessage = fsrMessage;
    BackendDx12 backend{};
    backend.header.type = FFX_API_MAKE_BACKEND_SUB_ID(FFX_API_BACKEND_ID_DX12, 0x02);
    backend.device = c->device;
    desc.header.pNext = &backend.header;
    const ffxReturnCode_t r = fsrCreate(&c->fsr, &desc.header, nullptr);
    c->created = r == FFX_API_RETURN_OK;
    c->initialized = c->created;
    c->frames = 0;
    c->lastCounter = 0;
    Line l;
    l.s("init ").u(p->outputResolution.x).s("x").u(p->outputResolution.y).s(" quality ").i(p->qualitySetting)
        .s(" flags ").x(f).s(" -> FSR flags ").x(desc.flags);
    if (c->created) l.s(", FSR ready");
    else l.s(", FSR context failed, code ").u(r);
    l.write();
    return c->created ? kSuccess : kDevice;
}

XESS_EXPORT int xessD3D12GetInitParams(void* handle, InitParams* p) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!p) return kInvalidArgument;
    if (!c->initialized) return kUninitialized;
    *p = c->init;
    return kSuccess;
}

XESS_EXPORT int xessD3D12Execute(void* handle, void* commandList, const ExecuteParams* p) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!c->initialized) return kUninitialized;
    if (!p || !commandList || !p->pColorTexture || !p->pVelocityTexture || !p->pOutputTexture) return kInvalidArgument;
    const unsigned f = c->init.initFlags;
    if (!c->warnedBase && (p->inputColorBase.x || p->inputColorBase.y || p->outputColorBase.x || p->outputColorBase.y ||
                           p->inputMotionVectorBase.x || p->inputMotionVectorBase.y || p->inputDepthBase.x || p->inputDepthBase.y)) {
        c->warnedBase = true;
        Line().s("the game uses texture offsets, which this stand-in ignores").write();
    }
    LARGE_INTEGER now = 0;
    QueryPerformanceCounter(&now);
    float delta = 16.6f;
    if (c->lastCounter && counterFrequency > 0) {
        delta = float(double(now - c->lastCounter) * 1000.0 / double(counterFrequency));
        if (delta <= 0 || delta > 200) delta = 16.6f;
    }
    c->lastCounter = now;

    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = commandList;
    d.color = describe(p->pColorTexture, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.depth = describe(p->pDepthTexture, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.motionVectors = describe(p->pVelocityTexture, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    if ((f & kExposureTexture) && p->pExposureScaleTexture)
        d.exposure = describe(p->pExposureScaleTexture, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    if ((f & kResponsiveMask) && p->pResponsivePixelMaskTexture)
        d.reactive = describe(p->pResponsivePixelMaskTexture, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.output = describe(p->pOutputTexture, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    d.jitterOffset.x = p->jitterOffsetX * c->jitterScaleX * tuning.jitterSignX;
    d.jitterOffset.y = p->jitterOffsetY * c->jitterScaleY * tuning.jitterSignY;
    float mvx = 1, mvy = 1;
    if (f & kNdcVelocity) {
        const float w = float((f & kHighResMv) ? c->init.outputResolution.x : p->inputWidth);
        const float h = float((f & kHighResMv) ? c->init.outputResolution.y : p->inputHeight);
        mvx = 0.5f * w;
        mvy = -0.5f * h;
    }
    d.motionVectorScale.x = mvx * c->velocityScaleX * tuning.mvSignX;
    d.motionVectorScale.y = mvy * c->velocityScaleY * tuning.mvSignY;
    d.renderSize.width = p->inputWidth;
    d.renderSize.height = p->inputHeight;
    d.upscaleSize.width = c->init.outputResolution.x;
    d.upscaleSize.height = c->init.outputResolution.y;
    d.enableSharpening = tuning.sharpness > 0;
    d.sharpness = tuning.sharpness;
    d.frameTimeDelta = delta;
    float exposure = p->exposureScale * c->exposureMultiplier;
    if (!(exposure > 0)) exposure = 1;
    d.preExposure = (f & kExposureTexture) ? 1.0f : 1.0f / exposure;
    d.reset = p->resetHistory != 0 || c->frames == 0;
    d.cameraNear = tuning.cameraNear;
    d.cameraFar = tuning.cameraFar;
    d.cameraFovAngleVertical = tuning.fov;
    d.viewSpaceToMetersFactor = 1;
    const ffxReturnCode_t r = fsrDispatch(&c->fsr, &d.header);
    if (c->frames == 0 || (c->frames < 600 && c->frames % 120 == 0)) {
        Line().s("frame ").u(c->frames).s(": ").u(p->inputWidth).s("x").u(p->inputHeight).s(" -> ")
            .u(c->init.outputResolution.x).s("x").u(c->init.outputResolution.y).s(", jitter ").f(p->jitterOffsetX).s(",")
            .f(p->jitterOffsetY).s(", color fmt ").u(d.color.description.format).s(", depth fmt ")
            .u(d.depth.description.format).s(", mv fmt ").u(d.motionVectors.description.format).s(", exposure ")
            .f(exposure).s(", dt ").f(delta).s(" ms, result ").u(r).write();
    }
    ++c->frames;
    if (r != FFX_API_RETURN_OK) {
        if (c->failures++ < 8) Line().s("FSR dispatch failed, code ").u(r).write();
        return kDevice;
    }
    return kSuccess;
}

XESS_EXPORT int xessDestroyContext(void* handle) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    destroyFsr(c);
    c->magic = 0;
    HeapFree(GetProcessHeap(), 0, c);
    Line().s("context destroyed").write();
    return kSuccess;
}

XESS_EXPORT int xessGetProperties(void* handle, const Dim*, Properties* p) {
    if (!get(handle)) return kInvalidContext;
    if (!p) return kInvalidArgument;
    p->requiredDescriptorCount = 16;
    p->tempBufferHeapSize = 65536;
    p->tempTextureHeapSize = 65536;
    return kSuccess;
}

XESS_EXPORT int xessGetInputResolution(void* handle, const Dim* out, int quality, Dim* in) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    const float s = scaleFor(quality, c->legacyScale);
    if (!out || !in || s <= 0) return kInvalidArgument;
    *in = inputFor(*out, s);
    static volatile long calls = 0;
    if (__sync_fetch_and_add(&calls, 1) < 4)
        Line().s("input resolution for ").u(out->x).s("x").u(out->y).s(" quality ").i(quality).s(": ").u(in->x).s("x").u(in->y).write();
    return kSuccess;
}

XESS_EXPORT int xessGetOptimalInputResolution(void* handle, const Dim* out, int quality, Dim* optimal, Dim* minimum,
                                              Dim* maximum) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    const float s = scaleFor(quality, c->legacyScale);
    if (!out || !optimal || s <= 0) return kInvalidArgument;
    *optimal = inputFor(*out, s);
    if (minimum) *minimum = inputFor(*out, 3.0f);
    if (maximum) *maximum = *out;
    return kSuccess;
}

XESS_EXPORT int xessGetJitterScale(void* handle, float* x, float* y) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!x || !y) return kInvalidArgument;
    *x = c->jitterScaleX;
    *y = c->jitterScaleY;
    return kSuccess;
}

XESS_EXPORT int xessSetJitterScale(void* handle, float x, float y) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    c->jitterScaleX = x;
    c->jitterScaleY = y;
    return kSuccess;
}

XESS_EXPORT int xessGetVelocityScale(void* handle, float* x, float* y) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!x || !y) return kInvalidArgument;
    *x = c->velocityScaleX;
    *y = c->velocityScaleY;
    return kSuccess;
}

XESS_EXPORT int xessSetVelocityScale(void* handle, float x, float y) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    c->velocityScaleX = x;
    c->velocityScaleY = y;
    Line().s("velocity scale ").f(x).s(",").f(y).write();
    return kSuccess;
}

XESS_EXPORT int xessSetExposureMultiplier(void* handle, float scale) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    c->exposureMultiplier = scale;
    return kSuccess;
}

XESS_EXPORT int xessGetExposureMultiplier(void* handle, float* scale) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!scale) return kInvalidArgument;
    *scale = c->exposureMultiplier;
    return kSuccess;
}

XESS_EXPORT int xessSetMaxResponsiveMaskValue(void* handle, float value) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    c->maxResponsive = value;
    return kSuccess;
}

XESS_EXPORT int xessGetMaxResponsiveMaskValue(void* handle, float* value) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    if (!value) return kInvalidArgument;
    *value = c->maxResponsive;
    return kSuccess;
}

XESS_EXPORT int xessSetLoggingCallback(void* handle, int level, LogCallback callback) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    c->logLevel = level;
    c->logCallback = callback;
    return kSuccess;
}

XESS_EXPORT int xessIsOptimalDriver(void* handle) {
    static volatile long calls = 0;
    if (__sync_fetch_and_add(&calls, 1) == 0) Line().s("optimal driver asked").write();
    return get(handle) ? kSuccess : kInvalidContext;
}

XESS_EXPORT int xessForceLegacyScaleFactors(void* handle, bool force) {
    Context* c = get(handle);
    if (!c) return kInvalidContext;
    c->legacyScale = force;
    return kSuccess;
}

XESS_EXPORT int xessSetContextParameterF(void* handle, int parameter, float value) {
    Context* c = get(handle);
    static volatile long calls = 0;
    if (__sync_fetch_and_add(&calls, 1) < 16) Line().s("context parameter ").i(parameter).s(" = ").f(value).write();
    return c ? kSuccess : kInvalidContext;
}

XESS_EXPORT int xessSelectNetworkModel(void* handle, int) {
    return get(handle) ? kSuccess : kInvalidContext;
}

XESS_EXPORT int xessStartDump(void*, const void*) { return kNotImplemented; }
XESS_EXPORT int xessGetProfilingData(void*, void**) { return kNotImplemented; }
XESS_EXPORT int xessD3D12GetResourcesToDump(void*, void**) { return kNotImplemented; }
XESS_EXPORT int xessD3D12GetProfilingData(void*, void**) { return kNotImplemented; }
XESS_EXPORT int xessD3D11CreateContext(void*, void** out) {
    if (out) *out = nullptr;
    return kUnsupportedDevice;
}
XESS_EXPORT int xessD3D11Init(void*, const void*) { return kInvalidContext; }
XESS_EXPORT int xessD3D11GetInitParams(void*, void*) { return kInvalidContext; }
XESS_EXPORT int xessD3D11Execute(void*, const void*) { return kInvalidContext; }
XESS_EXPORT int xessVKGetRequiredInstanceExtensions(unsigned* count, const char* const** names, unsigned* version) {
    if (count) *count = 0;
    if (names) *names = nullptr;
    if (version) *version = 0;
    return kUnsupportedDevice;
}
XESS_EXPORT int xessVKGetRequiredDeviceExtensions(void*, void*, unsigned* count, const char* const** names) {
    if (count) *count = 0;
    if (names) *names = nullptr;
    return kUnsupportedDevice;
}
XESS_EXPORT int xessVKGetRequiredDeviceFeatures(void*, void*, void** features) {
    if (features) *features = nullptr;
    return kUnsupportedDevice;
}
XESS_EXPORT int xessVKCreateContext(void*, void*, void*, void** out) {
    if (out) *out = nullptr;
    return kUnsupportedDevice;
}
XESS_EXPORT int xessVKBuildPipelines(void*, unsigned long long, bool, unsigned) { return kInvalidContext; }
XESS_EXPORT int xessVKInit(void*, const void*) { return kInvalidContext; }
XESS_EXPORT int xessVKGetInitParams(void*, void*) { return kInvalidContext; }
XESS_EXPORT int xessVKExecute(void*, void*, const void*) { return kInvalidContext; }
XESS_EXPORT int xessVKGetResourcesToDump(void*, void**) { return kNotImplemented; }

extern "C" BOOL WINAPI DllMain(HMODULE module, DWORD reason, void*) {
    if (reason == 1) self = module;
    return 1;
}
