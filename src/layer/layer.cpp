// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "common/config.hpp"
#include "common/gpu_env.hpp"
#include "common/hook_ipc.hpp"
#include "common/paths.hpp"
#include "common/reported_gpu.hpp"
#include "framegen/engine.hpp"
#include "layer/upscaler_detect.hpp"
#include "layer/fg_swapchain.hpp"
#include "layer/game_data.hpp"
#include "layer/scaler.hpp"
#include "layer/dual_swapchain.hpp"
#include "layer/remote_swapchain.hpp"
#include "layer/surface_hooks.hpp"

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define LIQUIDFRAMES_EXPORT extern "C" __attribute__((visibility("default")))

namespace liquidframes::layer {
std::atomic<const char*> g_presentStep{"idle"};
void presentStep(const char* step) { g_presentStep.store(step, std::memory_order_relaxed); }
}

namespace {

using Clock = std::chrono::steady_clock;

bool verbose() {
    static const bool v = [] {
        const char* e = std::getenv("LIQUIDFRAMES_LOG");
        return e && *e && std::strcmp(e, "0") != 0;
    }();
    return v;
}

void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void keep(const char* line) {
    static std::mutex lock;
    static int kept = 0;
    static FILE* file = nullptr;
    if (!*line) return;
    std::lock_guard g(lock);
    static Clock::time_point lastStats{};
    static bool statsOpen = false;
    if (*line == ' ' || (*line >= '0' && *line <= '9')) {
        const auto now = Clock::now();
        if (*line != ' ') {
            statsOpen = now - lastStats >= std::chrono::seconds(10);
            if (statsOpen) lastStats = now;
        }
        if (!statsOpen) return;
    }
    if (kept >= 400) return;
    if (!file) {
        std::error_code ec;
        std::filesystem::create_directories(liquidframes::ipc::runtimeDir(), ec);
        file = std::fopen((liquidframes::ipc::runtimeDir() / (std::to_string(getpid()) + ".log")).c_str(), "w");
        if (!file) { kept = 400; return; }
    }
    char when[16] = "";
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    std::strftime(when, sizeof when, "%H:%M:%S", &tm);
    std::fprintf(file, "%s %s\n", when, line);
    std::fflush(file);
    ++kept;
}

void log(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "liquidframes: %s\n", line);
    keep(line);
}

struct Session {
    std::mutex lock;
    bool initialized = false;
    std::string process;
    int pid = 0;
    bool launchMode = false;
    bool active = false;
    liquidframes::Profile profile;
    bool engineReady = false;
    std::string note;
    uint64_t commandSeq = 0;
    Clock::time_point nextCommandCheck{};
    bool registered = false;
    VkExtent2D extent{};
    std::string gameGpu;
    std::string frameGenGpu;
    uint32_t upscalers = liquidframes::layer::kUpscalerNone;
    uint32_t builtIn = liquidframes::layer::kUpscalerNone;
    std::string xessFile;
    uint64_t upscalerPolls = 0;
    std::string ourScaling;
    bool gameRoute = false;
    uint32_t gameSource = 0;
    uint64_t gameFrameId = 0;
    Clock::time_point gameSeen{};
    std::string route;
};
Session g_session;

std::string upscalingRoute(const Session& s) {
    if (s.gameRoute) {
        static const char* names[] = {"upscaler", "FSR", "XeSS", "DLSS"};
        return std::string("Game's ") + names[s.gameSource < 4 ? s.gameSource : 0] + " in use, data shared";
    }
    if (s.upscalers) return liquidframes::layer::describeUpscalers(s.upscalers) + " available (on or off unknown)";
    if (s.builtIn) return liquidframes::layer::describeUpscalers(s.builtIn) + " built in (on or off unknown)";
    if (!s.ourScaling.empty()) return "LiquidFrames " + s.ourScaling;
    return "";
}

void noteGameData(Session& s, const liquidframes::layer::GameDataBlock& b) {
    if (b.frameId == s.gameFrameId) return;
    s.gameFrameId = b.frameId;
    s.gameSeen = Clock::now();
    s.gameSource = b.source;
    s.gameRoute = true;
}

void updateRoute(Session& s) {
    if (s.gameRoute && Clock::now() - s.gameSeen > std::chrono::seconds(3)) s.gameRoute = false;
    const std::string now = upscalingRoute(s);
    if (now == s.route) return;
    s.route = now;
    log("upscaling route: %s", now.empty() ? "none (the game renders at full size)" : now.c_str());
}

struct BuiltInScan {
    std::thread thread;
    std::atomic<bool> done{false};
    std::atomic<uint32_t> found{0};
    std::string exe;
    void start() {
        static std::once_flag once;
        std::call_once(once, [this] {
            thread = std::thread([this] {
                exe = liquidframes::layer::gameExecutable();
                found = liquidframes::layer::builtInUpscalers(exe);
                done = true;
            });
        });
    }
    ~BuiltInScan() {
        if (thread.joinable()) thread.join();
    }
};
BuiltInScan g_builtInScan;

void watchUpscalers(Session& s) {
    g_builtInScan.start();
    if (g_builtInScan.done && !s.builtIn && g_builtInScan.found) {
        s.builtIn = g_builtInScan.found;
        log("the game has %s built in (whether it is switched on cannot be seen from outside the game)",
            liquidframes::layer::describeUpscalers(s.builtIn).c_str());
    }
    updateRoute(s);
    if (s.upscalerPolls++ % 300 != 0) return;
    s.xessFile = liquidframes::layer::loadedXessFile();
    const uint32_t now = liquidframes::layer::loadedUpscalers();
    if (now == s.upscalers) return;
    s.upscalers = now;
    log("upscalers the game has loaded: %s; %s", liquidframes::layer::describeUpscalers(now).c_str(),
        now ? "the game offers its own upscaler; whether it is on is only known when a LiquidFrames helper reports it"
            : "LiquidFrames upscaling is used when the game renders below the window size");
}

void applyProfile(Session& s, const std::string& request) {
    std::string err;
    const auto cfg = liquidframes::loadConfig(liquidframes::defaultConfigPath(), &err);
    if (!err.empty()) log("config error, using defaults: %s", err.c_str());
    const char* byName = (request.empty() || request == "auto") ? std::getenv("LIQUIDFRAMES_PROFILE") : request.c_str();
    s.profile = cfg.resolve(s.process, byName);
    s.note.clear();
    const std::string mode = !s.profile.adaptive        ? std::to_string(s.profile.multiplier) + "x fixed" +
                                                            (s.profile.limitGame ? ", game limited to refresh / multiplier" : "")
                             : s.profile.fpsLimit > 0 ? "adaptive up to " + std::to_string(s.profile.fpsLimit) + " fps"
                                                      : std::string("adaptive, match display");
    const std::string quality = s.profile.bestQuality ? ", best quality" : "";
    log("%s: profile \"%s\" (frame gen %s, %s%s, flow %.2f, scaling %s at %.0f%%)", s.process.c_str(),
        s.profile.name.c_str(), s.profile.frameGen ? "on" : "off", mode.c_str(), quality.c_str(), s.profile.flowScale,
        std::string(liquidframes::toString(s.profile.scaling)).c_str(), s.profile.renderScale * 100.0);

    s.engineReady = s.profile.frameGen;
    if (!s.engineReady) return;
    log("frame generation ready (Syluxium Motion)");
}

void ensureSession() {
    std::lock_guard g(g_session.lock);
    auto& s = g_session;
    if (s.initialized) return;
    s.initialized = true;
    s.process = liquidframes::currentProcessName();
    s.pid = int(getpid());
    const char* env = std::getenv("LIQUIDFRAMES");
    s.launchMode = env && std::strcmp(env, "1") == 0;
    if (s.launchMode) {
        s.active = true;
        applyProfile(s, "auto");
    }
}

void writeStatusLocked(Session& s, double fps = 0, double outFps = 0, double latencyMs = 0, double jitterMs = 0,
                       double spreadMs = 0, double evenShare = 0) {
    liquidframes::ipc::LayerStatus st;
    st.pid = s.pid;
    st.process = s.process;
    st.active = s.active;
    st.profile = s.active ? s.profile.name : "";
    st.width = s.extent.width;
    st.height = s.extent.height;
    st.fps = fps;
    st.outputFps = outFps;
    st.latencyMs = latencyMs;
    st.jitterMs = jitterMs;
    st.spreadMs = spreadMs;
    st.evenShare = evenShare;
    st.note = s.note;
    st.gameGpu = s.gameGpu;
    st.frameGenGpu = s.active ? s.frameGenGpu : "";
    st.upscaling = s.route;
    if (g_builtInScan.done) st.gameExe = g_builtInScan.exe;
    st.xessFile = s.xessFile;
    liquidframes::ipc::writeStatus(st);
    s.registered = true;
}

void unregister() {
    if (g_session.registered) liquidframes::ipc::removeStatus(g_session.pid);
}

bool pollCommandLocked(Session& s) {
    const auto now = Clock::now();
    if (now < s.nextCommandCheck) return false;
    s.nextCommandCheck = now + std::chrono::milliseconds(250);
    auto cmd = liquidframes::ipc::readCommand(s.pid);
    if (!cmd || cmd->sequence == s.commandSeq) return false;
    s.commandSeq = cmd->sequence;
    if (cmd->active) {
        log("%s: hooked from the app", s.process.c_str());
        s.active = true;
        applyProfile(s, cmd->profile);
    } else {
        if (!s.active) return false;
        log("%s: unhooked", s.process.c_str());
        s.active = false;
        s.note.clear();
    }
    writeStatusLocked(s);
    return true;
}

VkPresentModeKHR toVk(liquidframes::PresentMode m) {
    switch (m) {
        case liquidframes::PresentMode::Mailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
        case liquidframes::PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
        case liquidframes::PresentMode::FifoRelaxed: return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
        default: return VK_PRESENT_MODE_FIFO_KHR;
    }
}

template <typename T>
void* key(T handle) { return *reinterpret_cast<void**>(handle); }

struct InstanceData {
    VkInstance instance;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkDestroyInstance destroyInstance;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR getSurfacePresentModes;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR getSurfaceCaps;
    PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR getSurfaceCaps2;
    bool caps2Enabled = false;
    PFN_vkGetPhysicalDeviceProperties2 getProps2;
    PFN_vkGetPhysicalDeviceProperties getProps;
    PFN_vkGetPhysicalDeviceFeatures2 getFeatures2 = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties enumDeviceExts = nullptr;
    std::optional<liquidframes::ReportedGpu> reportGpu;
    PFN_vkGetPhysicalDeviceMemoryProperties getMemProps;
    PFN_vkGetPhysicalDeviceFormatProperties getFormatProps;
};

struct SwapchainData {
    VkExtent2D extent;
    VkFormat format;
    uint32_t imageCount;
    std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now();
    uint32_t frames = 0;
    uint64_t generatedAtWindowStart = 0;
};

struct DeviceData {
    VkDevice device;
    VkPhysicalDevice physical;
    InstanceData* instance;
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkDestroyDevice destroyDevice;
    PFN_vkCreateSwapchainKHR createSwapchain;
    PFN_vkDestroySwapchainKHR destroySwapchain;
    PFN_vkGetSwapchainImagesKHR getSwapchainImages;
    PFN_vkQueuePresentKHR queuePresent;
    PFN_vkGetDeviceQueue getDeviceQueue;
    PFN_vkGetDeviceQueue2 getDeviceQueue2;
    std::unordered_map<VkSwapchainKHR, SwapchainData> swapchains;
    std::unique_ptr<liquidframes::layer::GameDevice> game;
    std::unordered_map<VkSwapchainKHR, std::unique_ptr<liquidframes::layer::Generator>> fg;
    std::unordered_map<VkSwapchainKHR, std::unique_ptr<liquidframes::layer::Scaler>> scalers;
    std::unordered_map<VkSwapchainKHR, std::unique_ptr<liquidframes::layer::RemoteSwapchain>> remotes;
    std::unique_ptr<liquidframes::layer::GameData> gameData;
    uint64_t gameDataPresents = 0;
    int gameDataDumps = 0;
    bool gameDataLogged = false;
    PFN_vkGetSwapchainImagesKHR nextGetSwapchainImages;
    PFN_vkAcquireNextImageKHR acquireNext;
    PFN_vkAcquireNextImage2KHR acquireNext2;
    PFN_vkGetSwapchainStatusKHR getSwapchainStatus;
    PFN_vkWaitForPresentKHR waitForPresent;
    PFN_vkReleaseSwapchainImagesEXT releaseImages;
    PFN_vkSetHdrMetadataEXT setHdrMetadata;
    PFN_vkQueueSubmit queueSubmit;
    PFN_vkQueueSubmit2 queueSubmit2;
    PFN_vkQueueSubmit2 queueSubmit2KHR;
    PFN_vkQueueBindSparse queueBindSparse;
    PFN_vkQueueWaitIdle queueWaitIdle;
    VkQueue anyQueue = VK_NULL_HANDLE;
    VkQueue lastPresentQueue = VK_NULL_HANDLE;
};

std::mutex g_lock;
std::unordered_map<void*, InstanceData> g_instances;
std::unordered_map<void*, DeviceData> g_devices;
std::unordered_map<VkPhysicalDevice, InstanceData*> g_physicalToInstance;
std::unordered_map<VkQueue, uint32_t> g_queueFamily;

std::unordered_map<VkQueue, std::unique_ptr<std::mutex>>& queueLocks() {
    static auto* m = new std::unordered_map<VkQueue, std::unique_ptr<std::mutex>>;
    return *m;
}
std::mutex& queueLock(VkQueue q) {
    std::lock_guard g(g_lock);
    auto& slot = queueLocks()[q];
    if (!slot) slot = std::make_unique<std::mutex>();
    return *slot;
}

std::mutex g_engineLock;
liquidframes::fg::Device* g_engine = nullptr;
std::string* g_engineKey = new std::string;

std::string hex(const std::array<uint8_t, 16>& u) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (auto b : u) { s += d[b >> 4]; s += d[b & 15]; }
    return s;
}

using liquidframes::kGpuSelectionVars;
using liquidframes::UnfilteredGpuEnv;

std::string fileNames(const char* list) {
    std::string out, all(list);
    size_t start = 0;
    while (start <= all.size()) {
        size_t end = all.find(':', start);
        if (end == std::string::npos) end = all.size();
        const std::string part = all.substr(start, end - start);
        if (!part.empty()) {
            if (!out.empty()) out += ' ';
            out += std::filesystem::path(part).filename().string();
        }
        start = end + 1;
    }
    return out;
}

std::string gpuSelectionSettings() {
    std::string s;
    auto add = [&s](const std::string& item) {
        if (!s.empty()) s += ", ";
        s += item;
    };
    for (const char* name : kGpuSelectionVars)
        if (const char* v = std::getenv(name)) add(std::string(name) + "=" + v);
    for (const char* name : {"VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES"})
        if (const char* v = std::getenv(name)) add(std::string(name) + " (" + fileNames(v) + ")");
    std::error_code ec;
    if (std::filesystem::exists("/run/pressure-vessel", ec)) add("inside Steam's runtime container");
    return s.empty() ? "none" : s;
}

liquidframes::fg::Device* engineFor(const std::string& uuid, bool performance, bool dual = false, bool present = false,
                                     bool unfiltered = false) {
    std::lock_guard g(g_engineLock);
    const std::string key = uuid + (performance ? ":perf" : ":quality") + (dual ? ":dual" : "") + (present ? ":present" : "") +
                            (unfiltered ? ":unfiltered" : "");
    if (!g_engine || *g_engineKey != key) {
        delete g_engine;
        g_engine = nullptr;
        std::optional<UnfilteredGpuEnv> env;
        if (unfiltered) env.emplace();
        g_engine = new liquidframes::fg::Device(
            liquidframes::fg::DeviceOptions{
                         .gpuUuid = uuid, .performance = performance, .interop = !dual, .hostImport = dual, .present = present,
                         .disableLayerEnv = "DISABLE_LIQUIDFRAMES"});
        *g_engineKey = key;
        log("frame generation engine on %s (%s mode)", g_engine->name().c_str(), performance ? "performance" : "quality");
    }
    return g_engine;
}

std::string visibleGpus(const InstanceData* inst) {
    if (!inst || !inst->gipa || !inst->getProps) return "unknown";
    auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(inst->gipa(inst->instance, "vkEnumeratePhysicalDevices"));
    if (!enumerate) return "unknown";
    uint32_t n = 0;
    if (enumerate(inst->instance, &n, nullptr) != VK_SUCCESS) return "unknown";
    std::vector<VkPhysicalDevice> pds(n);
    enumerate(inst->instance, &n, pds.data());
    std::string s;
    for (uint32_t i = 0; i < n; ++i) {
        VkPhysicalDeviceProperties p{};
        inst->getProps(pds[i], &p);
        if (!s.empty()) s += ", ";
        s += p.deviceName;
    }
    return s.empty() ? "none" : s;
}

std::unordered_set<std::string>& unfilteredGpus() {
    static auto* s = new std::unordered_set<std::string>;
    return *s;
}

liquidframes::fg::Device* engineOnGpu(const std::string& uuid, bool performance, bool present, const InstanceData* inst) {
    if (unfilteredGpus().count(uuid)) return engineFor(uuid, performance, true, present, true);
    auto* engine = engineFor(uuid, performance, true, present);
    if (hex(engine->deviceUuid()) == uuid) return engine;
    log("the selected frame generation GPU isn't visible in this game; GPUs the game sees: %s; GPU selection settings: %s",
        visibleGpus(inst).c_str(), gpuSelectionSettings().c_str());
    engine = engineFor(uuid, performance, true, present, true);
    if (hex(engine->deviceUuid()) == uuid) {
        unfilteredGpus().insert(uuid);
        log("found the selected frame generation GPU by ignoring the game's GPU selection settings");
    }
    return engine;
}

InstanceData* instanceOf(void* k) {
    auto it = g_instances.find(k);
    return it == g_instances.end() ? nullptr : &it->second;
}
DeviceData* deviceOf(void* k) {
    auto it = g_devices.find(k);
    return it == g_devices.end() ? nullptr : &it->second;
}

liquidframes::layer::RemoteSwapchain* remoteFor(DeviceData* d, VkSwapchainKHR sc);

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* alloc,
                                              VkInstance* out) {
    auto* link = static_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(ci->pNext));
    while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                     link->function == VK_LAYER_LINK_INFO))
        link = static_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(link->pNext));
    if (!link)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    VkInstanceCreateInfo withCaps2 = *ci;
    std::vector<const char*> exts(ci->ppEnabledExtensionNames, ci->ppEnabledExtensionNames + ci->enabledExtensionCount);
    bool caps2 = std::any_of(exts.begin(), exts.end(),
                             [](const char* e) { return std::strcmp(e, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) == 0; });
    if (!caps2) {
        exts.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
        withCaps2.enabledExtensionCount = uint32_t(exts.size());
        withCaps2.ppEnabledExtensionNames = exts.data();
        caps2 = true;
    }
    VkResult r = create(&withCaps2, alloc, out);
    if (r != VK_SUCCESS && withCaps2.enabledExtensionCount != ci->enabledExtensionCount) {
        caps2 = false;
        r = create(ci, alloc, out);
    }
    if (r != VK_SUCCESS)
        return r;

    InstanceData d{};
    d.instance = *out;
    d.gipa = gipa;
    d.destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(gipa(*out, "vkDestroyInstance"));
    d.getSurfacePresentModes = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(
        gipa(*out, "vkGetPhysicalDeviceSurfacePresentModesKHR"));
    d.getSurfaceCaps = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
        gipa(*out, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
    d.getSurfaceCaps2 = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR>(
        gipa(*out, "vkGetPhysicalDeviceSurfaceCapabilities2KHR"));
    d.caps2Enabled = caps2;
    d.getMemProps = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(gipa(*out, "vkGetPhysicalDeviceMemoryProperties"));
    d.getFormatProps = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(gipa(*out, "vkGetPhysicalDeviceFormatProperties"));
    d.getProps2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(gipa(*out, "vkGetPhysicalDeviceProperties2"));
    if (!d.getProps2)
        d.getProps2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(gipa(*out, "vkGetPhysicalDeviceProperties2KHR"));
    d.getProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(*out, "vkGetPhysicalDeviceProperties"));
    d.getFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa(*out, "vkGetPhysicalDeviceFeatures2"));
    if (!d.getFeatures2)
        d.getFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa(*out, "vkGetPhysicalDeviceFeatures2KHR"));
    d.enumDeviceExts = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(gipa(*out, "vkEnumerateDeviceExtensionProperties"));
    {
        std::string err;
        const auto cfg = liquidframes::loadConfig(liquidframes::defaultConfigPath(), &err);
        const auto prof = cfg.resolve(liquidframes::currentProcessName(), std::getenv("LIQUIDFRAMES_PROFILE"));
        d.reportGpu = liquidframes::parseReportedGpu(prof.reportGpu);
        if (d.reportGpu)
            log("%s: reporting the GPU as %s (%04x:%04x)", liquidframes::currentProcessName().c_str(), d.reportGpu->name.c_str(),
                d.reportGpu->vendor, d.reportGpu->device);
    }
    auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(*out, "vkEnumeratePhysicalDevices"));

    std::lock_guard g(g_lock);
    auto& stored = g_instances[key(*out)] = d;
    uint32_t n = 0;
    enumerate(*out, &n, nullptr);
    std::vector<VkPhysicalDevice> pds(n);
    enumerate(*out, &n, pds.data());
    for (auto pd : pds)
        g_physicalToInstance[pd] = &stored;
    ensureSession();
    liquidframes::layer::setNextInstanceProc([](VkInstance instance, const char* name) -> PFN_vkVoidFunction {
        PFN_vkGetInstanceProcAddr gipa = nullptr;
        {
            std::lock_guard g(g_lock);
            if (auto* d = instanceOf(key(instance))) gipa = d->gipa;
        }
        return gipa ? gipa(instance, name) : nullptr;
    });
    static std::once_flag atExit;
    std::call_once(atExit, [] { std::atexit(unregister); });
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks* alloc) {
    PFN_vkDestroyInstance next;
    {
        std::lock_guard g(g_lock);
        auto* d = instanceOf(key(instance));
        if (!d) return;
        next = d->destroyInstance;
        for (auto it = g_physicalToInstance.begin(); it != g_physicalToInstance.end();)
            it = it->second == d ? g_physicalToInstance.erase(it) : std::next(it);
        g_instances.erase(key(instance));
    }
    next(instance, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo* ci,
                                            const VkAllocationCallbacks* alloc, VkDevice* out) {
    auto* link = static_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(ci->pNext));
    while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
                     link->function == VK_LAYER_LINK_INFO))
        link = static_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(link->pNext));
    if (!link)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;

    InstanceData* inst;
    {
        std::lock_guard g(g_lock);
        auto it = g_physicalToInstance.find(pd);
        inst = it == g_physicalToInstance.end() ? nullptr : it->second;
    }
    PFN_vkSetDeviceLoaderData setLoaderData = nullptr;
    for (auto* c = static_cast<const VkLayerDeviceCreateInfo*>(ci->pNext); c;
         c = static_cast<const VkLayerDeviceCreateInfo*>(c->pNext))
        if (c->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && c->function == VK_LOADER_DATA_CALLBACK) {
            setLoaderData = c->u.pfnSetDeviceLoaderData;
            break;
        }

    auto create = reinterpret_cast<PFN_vkCreateDevice>(gipa(inst ? inst->instance : VK_NULL_HANDLE, "vkCreateDevice"));
    liquidframes::layer::DeviceCreateInjection inj;
    if (inst) liquidframes::layer::injectDeviceRequirements(pd, ci, gipa, inst->instance, inj);
    VkResult r = inj.interop ? create(pd, &inj.info, alloc, out) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (r != VK_SUCCESS && inj.presentTiming) {
        inj = {};
        liquidframes::layer::injectDeviceRequirements(pd, ci, gipa, inst->instance, inj, false);
        r = inj.interop ? create(pd, &inj.info, alloc, out) : VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    bool interop = r == VK_SUCCESS;
    if (r != VK_SUCCESS) {
        r = create(pd, ci, alloc, out);
        if (r != VK_SUCCESS)
            return r;
    }

    DeviceData d{};
    d.device = *out;
    d.physical = pd;
    d.instance = inst;
    d.gdpa = gdpa;
#define LOAD(field, name) d.field = reinterpret_cast<PFN_##name>(gdpa(*out, #name))
    LOAD(destroyDevice, vkDestroyDevice);
    LOAD(createSwapchain, vkCreateSwapchainKHR);
    LOAD(destroySwapchain, vkDestroySwapchainKHR);
    LOAD(getSwapchainImages, vkGetSwapchainImagesKHR);
    LOAD(queuePresent, vkQueuePresentKHR);
    LOAD(getDeviceQueue, vkGetDeviceQueue);
    LOAD(getDeviceQueue2, vkGetDeviceQueue2);
    LOAD(acquireNext, vkAcquireNextImageKHR);
    LOAD(acquireNext2, vkAcquireNextImage2KHR);
    LOAD(getSwapchainStatus, vkGetSwapchainStatusKHR);
    LOAD(waitForPresent, vkWaitForPresentKHR);
    LOAD(releaseImages, vkReleaseSwapchainImagesEXT);
    LOAD(setHdrMetadata, vkSetHdrMetadataEXT);
    LOAD(queueSubmit, vkQueueSubmit);
    LOAD(queueSubmit2, vkQueueSubmit2);
    LOAD(queueBindSparse, vkQueueBindSparse);
    LOAD(queueWaitIdle, vkQueueWaitIdle);
    d.queueSubmit2KHR = reinterpret_cast<PFN_vkQueueSubmit2>(gdpa(*out, "vkQueueSubmit2KHR"));
#undef LOAD
    d.game = std::make_unique<liquidframes::layer::GameDevice>();
    d.game->device = *out;
    d.game->physical = pd;
    d.game->setLoaderData = setLoaderData;
    d.game->interop = interop;
    d.game->hostImport = interop && inj.hostImport;
    d.game->presentTiming = interop && inj.presentTiming;
    d.game->load(gdpa);
    d.nextGetSwapchainImages = d.getSwapchainImages;
    if (inst) {
        d.game->getMemoryProperties = inst->getMemProps;
        d.game->getFormatProperties = inst->getFormatProps;
    }
    if (inst && inst->getProps2) {
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
        inst->getProps2(pd, &p2);
        std::memcpy(d.game->uuid.data(), id.deviceUUID, 16);
    }

    std::lock_guard g(g_lock);
    g_devices[key(*out)] = std::move(d);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc) {
    PFN_vkDestroyDevice next;
    {
        std::lock_guard g(g_lock);
        auto* d = deviceOf(key(device));
        if (!d) return;
        next = d->destroyDevice;
        d->fg.clear();
        d->scalers.clear();
        d->remotes.clear();
        g_devices.erase(key(device));
    }
    next(device, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* ci,
                                                  const VkAllocationCallbacks* alloc, VkSwapchainKHR* out) {
    DeviceData* d;
    {
        std::lock_guard g(g_lock);
        d = deviceOf(key(device));
    }
    if (!d)
        return VK_ERROR_INITIALIZATION_FAILED;

    VkSwapchainCreateInfoKHR info = *ci;
    bool active;
    liquidframes::PresentMode presentMode;
    liquidframes::Profile profile;
    bool engineReady = false;
    {
        std::lock_guard g(g_session.lock);
        active = g_session.active;
        presentMode = g_session.profile.presentMode;
        profile = g_session.profile;
        if (profile.allowTearing) presentMode = profile.presentMode = liquidframes::PresentMode::Immediate;
        engineReady = g_session.engineReady;
    }
    const int fpsLimit = profile.adaptive && !profile.allowTearing ? profile.fpsLimit : 0;
    double refreshPeriod = 0;
    if (fpsLimit > 0)
        if (auto w = liquidframes::layer::windowForSurface(ci->surface)) refreshPeriod = liquidframes::layer::windowRefreshPeriod(*w);
    const bool aboveRefresh = fpsLimit > 0 && refreshPeriod > 0 && double(fpsLimit) * refreshPeriod > 1.02;
    if (!profile.frameGenGpu.empty() && d->instance && d->instance->getProps2 && d->instance->gipa) {
        auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
            d->instance->gipa(d->instance->instance, "vkEnumeratePhysicalDevices"));
        uint32_t n = 0;
        std::vector<VkPhysicalDevice> pds;
        if (enumerate && enumerate(d->instance->instance, &n, nullptr) == VK_SUCCESS && n) {
            pds.resize(n);
            enumerate(d->instance->instance, &n, pds.data());
            pds.resize(n);
        }
        std::vector<liquidframes::GpuIdentity> present;
        for (auto pd : pds) {
            VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
            d->instance->getProps2(pd, &p2);
            if (p2.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
            std::array<uint8_t, 16> u{};
            std::memcpy(u.data(), id.deviceUUID, 16);
            present.push_back({hex(u), p2.properties.vendorID, p2.properties.deviceID, p2.properties.deviceName});
        }
        const std::string now = liquidframes::resolveGpu(profile.frameGenGpu, profile.frameGenGpuModel, present);
        if (now != profile.frameGenGpu) {
            log("the frame generation GPU moved (%s); using it at its new place", profile.frameGenGpuModel.c_str());
            profile.frameGenGpu = now;
        }
    }
    bool oldIsRemote = false;
    if (ci->oldSwapchain) {
        std::lock_guard g(g_lock);
        auto it = d->remotes.find(ci->oldSwapchain);
        if (it != d->remotes.end()) {
            it->second->retire();
            oldIsRemote = true;
        }
    }
    if (oldIsRemote) info.oldSwapchain = VK_NULL_HANDLE;

    if (active && profile.frameGen && engineReady && d->game && d->game->interop && d->game->hostImport &&
        profile.displayOnFrameGenGpu && !profile.frameGenGpu.empty() && profile.frameGenGpu != hex(d->game->uuid) &&
        !liquidframes::layerUpscales(profile.scaling)) {
        std::string why;
        auto window = liquidframes::layer::windowForSurface(ci->surface);
        if (window && window->platform == liquidframes::fg::NativeWindow::Platform::Wayland &&
            !std::getenv("LIQUIDFRAMES_REMOTE_WAYLAND")) {
            why = "native Wayland windows aren't supported yet (X11/XWayland are; LIQUIDFRAMES_REMOTE_WAYLAND=1 to try)";
            window.reset();
        }
        if (window) {
            try {
                auto* engine = engineOnGpu(profile.frameGenGpu, profile.performanceMode, true, d->instance);
                if (hex(engine->deviceUuid()) != profile.frameGenGpu)
                    throw std::runtime_error("the selected frame generation GPU was not found");
                const uint32_t gen = uint32_t(std::clamp(profile.adaptive ? 8 : profile.multiplier, 2, 8) - 1);
                liquidframes::layer::PacerConfig pc;
                pc.adaptive = profile.adaptive;
                pc.minBaseFps = profile.minBaseFps;
                pc.forceHdr = profile.hdr;
                pc.limitGame = profile.limitGame;
                pc.fusion = profile.bestQuality;
                if (profile.allowTearing) { pc.targetFps = profile.tearingTargetFps; pc.maxQueued = 64; }
                else if (fpsLimit > 0) { pc.targetFps = fpsLimit; if (aboveRefresh) pc.maxQueued = 64; }
                auto remote = std::make_unique<liquidframes::layer::RemoteSwapchain>(
                    *d->game, *engine, *window, *ci, gen, float(profile.flowScale), toVk(profile.presentMode), pc);
                *out = remote->handle();
                {
                    std::lock_guard g(g_lock);
                    d->swapchains[*out] = SwapchainData{ci->imageExtent, ci->imageFormat, 0};
                    d->remotes[*out] = std::move(remote);
                }
                log("dual-GPU, display on %s: game renders here, frames are shown by that GPU", engine->name().c_str());
                std::lock_guard sg(g_session.lock);
                g_session.extent = ci->imageExtent;
                g_session.note.clear();
                g_session.gameGpu = hex(d->game->uuid);
                g_session.frameGenGpu = profile.frameGenGpu;
                writeStatusLocked(g_session);
                return VK_SUCCESS;
            } catch (const std::exception& e) {
                why = e.what();
            }
        } else if (why.empty()) {
            why = "the game's window is unknown (surface created before the layer loaded)";
        }
        log("showing frames on the frame generation GPU isn't possible: %s; using the game's GPU", why.c_str());
        std::lock_guard sg(g_session.lock);
        g_session.note = "display on the frame generation GPU failed: " + why;
    }

    if (ci->oldSwapchain) {
        std::unique_ptr<liquidframes::layer::Generator> old;
        {
            std::lock_guard g(g_lock);
            auto it = d->fg.find(ci->oldSwapchain);
            if (it != d->fg.end()) { old = std::move(it->second); d->fg.erase(it); }
        }
        std::unique_ptr<liquidframes::layer::Scaler> oldScaler;
        {
            std::lock_guard g(g_lock);
            auto it = d->scalers.find(ci->oldSwapchain);
            if (it != d->scalers.end()) { oldScaler = std::move(it->second); d->scalers.erase(it); }
        }
    }
    const bool wantFg = active && profile.frameGen && engineReady && d->game && d->game->interop;
    const uint32_t generated = uint32_t(std::clamp(profile.adaptive ? 8 : profile.multiplier, 2, 8) - 1);

    liquidframes::layer::PacingSetup pacing;
    pacing.pacer.adaptive = profile.adaptive;
    pacing.pacer.minBaseFps = profile.minBaseFps;
    pacing.pacer.forceHdr = profile.hdr;
    pacing.pacer.limitGame = profile.limitGame;
    pacing.pacer.fusion = profile.bestQuality;
    pacing.lowLatency = profile.lowLatency;
    if (profile.allowTearing) {
        pacing.tearing = true;
        pacing.pacer.targetFps = profile.tearingTargetFps;
        pacing.pacer.maxQueued = 64;
    } else if (fpsLimit > 0) {
        pacing.pacer.targetFps = fpsLimit;
        if (aboveRefresh) {
            pacing.tearing = true;
            pacing.pacer.maxQueued = 64;
        }
    }
    if (wantFg && d->game->presentTiming && d->instance && d->instance->caps2Enabled && d->instance->getSurfaceCaps2) {
        VkPresentTimingSurfaceCapabilitiesEXT ptc{VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT};
        VkSurfaceCapabilities2KHR c2{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR, &ptc};
        VkPhysicalDeviceSurfaceInfo2KHR si{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
        si.surface = ci->surface;
        if (d->instance->getSurfaceCaps2(d->physical, &si, &c2) == VK_SUCCESS && ptc.presentTimingSupported) {
            pacing.stage = (ptc.presentStageQueries & VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT)
                               ? VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT
                           : (ptc.presentStageQueries & VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT)
                               ? VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT
                               : VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT;
            pacing.relative = ptc.presentAtRelativeTimeSupported;
            pacing.timing = (ptc.presentStageQueries & pacing.stage) != 0 &&
                            pacing.stage != VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT;
        }
    }
    if (wantFg)
        if (auto window = liquidframes::layer::windowForSurface(ci->surface))
            pacing.refreshFallback = liquidframes::layer::windowRefreshPeriod(*window);
    if (pacing.timing) info.flags |= VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT;
    if (wantFg) {
        const bool maybeDual = !profile.frameGenGpu.empty() && profile.frameGenGpu != hex(d->game->uuid);
        info.minImageCount += generated + 1 + (maybeDual ? 1 : 0);
        info.minImageCount = std::min(info.minImageCount, std::max(ci->minImageCount, 8u));
        if (d->instance && d->instance->getSurfaceCaps) {
            VkSurfaceCapabilitiesKHR caps{};
            if (d->instance->getSurfaceCaps(d->physical, ci->surface, &caps) == VK_SUCCESS && caps.maxImageCount)
                info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
        }
    }

    if (active && d->instance && d->instance->getSurfacePresentModes) {
        const VkPresentModeKHR wanted = toVk(presentMode);
        uint32_t n = 0;
        d->instance->getSurfacePresentModes(d->physical, ci->surface, &n, nullptr);
        std::vector<VkPresentModeKHR> modes(n);
        d->instance->getSurfacePresentModes(d->physical, ci->surface, &n, modes.data());
        if (std::find(modes.begin(), modes.end(), wanted) != modes.end())
            info.presentMode = wanted;
        if (aboveRefresh && info.presentMode != VK_PRESENT_MODE_MAILBOX_KHR && info.presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR) {
            if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) info.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
            else if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end()) info.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }
    static thread_local std::vector<VkPresentModeKHR> modeList;
    if (active)
        for (auto* b = static_cast<const VkBaseInStructure*>(info.pNext); b; b = b->pNext)
            if (b->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT) {
                auto* m = const_cast<VkSwapchainPresentModesCreateInfoEXT*>(reinterpret_cast<const VkSwapchainPresentModesCreateInfoEXT*>(b));
                modeList.assign(m->pPresentModes, m->pPresentModes + m->presentModeCount);
                if (std::find(modeList.begin(), modeList.end(), info.presentMode) == modeList.end()) {
                    modeList.push_back(info.presentMode);
                    m->presentModeCount = uint32_t(modeList.size());
                    m->pPresentModes = modeList.data();
                }
                log("the game switches present modes per frame (%u listed): keeping %d while hooked",
                    m->presentModeCount, int(info.presentMode));
            }
    bool scaling = false;
    VkExtent2D realExtent = ci->imageExtent;
    if (active && liquidframes::layerUpscales(profile.scaling) && d->instance && d->instance->getSurfaceCaps) {
        VkSurfaceCapabilitiesKHR caps{};
        if (d->instance->getSurfaceCaps(d->physical, ci->surface, &caps) == VK_SUCCESS &&
            caps.currentExtent.width != 0xFFFFFFFFu && ci->imageExtent.width < caps.currentExtent.width &&
            ci->imageExtent.height <= caps.currentExtent.height) {
            scaling = true;
            realExtent = caps.currentExtent;
            info.imageExtent = realExtent;
        }
    }
    info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    VkResult r = d->createSwapchain(device, &info, alloc, out);
    if (r != VK_SUCCESS) {
        r = d->createSwapchain(device, ci, alloc, out);
        if (r != VK_SUCCESS)
            return r;
        info = *ci;
        scaling = false;
        pacing.timing = false;
    }
    std::string problem;
    {
        std::lock_guard g(g_lock);
        g_session.ourScaling.clear();
    }
    if (scaling) {
        try {
            auto sc = std::make_unique<liquidframes::layer::Scaler>(*d->game, *out, *ci, realExtent, profile.scaling,
                                                              profile.sharpness);
            std::lock_guard g(g_lock);
            d->scalers[*out] = std::move(sc);
            const auto used = d->scalers[*out]->mode();
            g_session.ourScaling = std::string(liquidframes::displayName(used));
            log("upscaling %ux%u -> %ux%u (%s%s)", ci->imageExtent.width, ci->imageExtent.height, realExtent.width,
                realExtent.height, std::string(liquidframes::toString(used)).c_str(),
                used != profile.scaling ? ", FSR 1 is not available for this picture format" : "");
        } catch (const std::exception& e) {
            problem = std::string("upscaling could not start: ") + e.what();
            log("%s", problem.c_str());
            d->destroySwapchain(device, *out, alloc);
            info = *ci;
            info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (pacing.timing) info.flags |= VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT;
            r = d->createSwapchain(device, &info, alloc, out);
            if (r != VK_SUCCESS) return r;
        }
    }
    pacing.vsync = info.presentMode == VK_PRESENT_MODE_FIFO_KHR || info.presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    pacing.mode = info.presentMode;

    uint32_t images = 0;
    d->getSwapchainImages(device, *out, &images, nullptr);
    {
        std::lock_guard g(g_lock);
        if (ci->oldSwapchain)
            d->swapchains.erase(ci->oldSwapchain);
        d->swapchains[*out] = SwapchainData{info.imageExtent, info.imageFormat, images};
    }
    std::string usedFrameGenGpu;
    if (wantFg) {
        try {
            const std::string gpu = hex(d->game->uuid);
            const std::string want = profile.frameGenGpu.empty() ? gpu : profile.frameGenGpu;
            const bool formatOk = liquidframes::layer::dualFrameFormat(info.imageFormat) != VK_FORMAT_UNDEFINED;
            bool dual = want != gpu;
            if (dual && !d->game->hostImport) {
                problem = "dual-GPU needs host memory import on the game's GPU; using the game's GPU";
                dual = false;
            } else if (dual && !formatOk) {
                problem = "dual-GPU doesn't support this swapchain format yet; using the game's GPU";
                dual = false;
            }
            liquidframes::fg::Device* engine = nullptr;
            if (dual) {
                try {
                    engine = engineOnGpu(want, profile.performanceMode, false, d->instance);
                    if (hex(engine->deviceUuid()) != want) {
                        problem = "the selected frame generation GPU was not found; using the game's GPU";
                        dual = false;
                    }
                } catch (const std::exception& e) {
                    problem = std::string("the selected frame generation GPU can't be used (") + e.what() +
                              "); using the game's GPU";
                    dual = false;
                }
            }
            std::unique_ptr<liquidframes::layer::Generator> fgs;
            if (!problem.empty()) log("%s", problem.c_str());
            if (dual) {
                if (!pacing.tearing) { pacing.pacer.maxQueued = 4; pacing.pacer.targetWaiting = 1.5; pacing.pacer.batched = true; }
                fgs = std::make_unique<liquidframes::layer::DualGpuSwapchain>(*d->game, *engine, *out, info, generated,
                                                                        float(profile.flowScale), pacing);
                log("dual-GPU: game on this GPU, frame generation on %s", engine->name().c_str());
            } else {
                engine = engineFor(gpu, profile.performanceMode);
                fgs = std::make_unique<liquidframes::layer::FgSwapchain>(*d->game, *engine, *out, info, generated,
                                                                   float(profile.flowScale), pacing);

            }
            log("pacing: %s%s, present timing %s%s",
                !profile.adaptive ? "fixed"
                : fpsLimit > 0    ? (aboveRefresh ? ("adaptive up to " + std::to_string(fpsLimit) + " fps, above the refresh rate").c_str()
                                                  : ("adaptive up to " + std::to_string(fpsLimit) + " fps").c_str())
                                  : "adaptive (fills the refresh rate)",
                pacing.vsync ? " with V-Sync" : "", pacing.timing ? "on" : "unavailable",
                pacing.timing ? (pacing.relative ? " (feedback + target times)" : " (feedback)") : "");
            usedFrameGenGpu = dual ? want : gpu;
            std::lock_guard g(g_lock);
            d->fg[*out] = std::move(fgs);
            log("frame generation on: %ux%u, %ux (%u generated per frame)", info.imageExtent.width,
                info.imageExtent.height, generated + 1, generated);
        } catch (const std::exception& e) {
            problem = std::string("frame generation could not start: ") + e.what();
            log("%s", problem.c_str());
        }
    } else if (active && profile.frameGen) {
        if (!d->game || !d->game->interop)
            problem = "this GPU driver can't share frames (external memory/timeline semaphores missing)";
        else if (!engineReady)
            problem = g_session.note.empty() ? "frame generation unavailable" : g_session.note;
    }
    {
        std::lock_guard g(g_session.lock);
        g_session.extent = info.imageExtent;
        if (d->game) g_session.gameGpu = hex(d->game->uuid);
        g_session.frameGenGpu = usedFrameGenGpu;
        if (!problem.empty()) g_session.note = problem;
        else if (wantFg) g_session.note.clear();
        writeStatusLocked(g_session);
    }
    if (active || verbose())
        log("swapchain %ux%u, format %d, %u images, present mode %d%s", info.imageExtent.width,
            info.imageExtent.height, int(info.imageFormat), images, int(info.presentMode), active ? " (hooked)" : "");
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                               const VkAllocationCallbacks* alloc) {
    DeviceData* d;
    std::unique_ptr<liquidframes::layer::RemoteSwapchain> remote;
    {
        std::lock_guard g(g_lock);
        d = deviceOf(key(device));
        if (!d) return;
        d->swapchains.erase(swapchain);
        auto it = d->remotes.find(swapchain);
        if (it != d->remotes.end()) { remote = std::move(it->second); d->remotes.erase(it); }
    }
    if (remote) return;
    std::unique_ptr<liquidframes::layer::Generator> fgs;
    {
        std::lock_guard g(g_lock);
        auto it = d->fg.find(swapchain);
        if (it != d->fg.end()) { fgs = std::move(it->second); d->fg.erase(it); }
    }
    std::unique_ptr<liquidframes::layer::Scaler> scaler;
    {
        std::lock_guard g(g_lock);
        auto it = d->scalers.find(swapchain);
        if (it != d->scalers.end()) { scaler = std::move(it->second); d->scalers.erase(it); }
    }
    fgs.reset();
    scaler.reset();
    d->destroySwapchain(device, swapchain, alloc);
}

std::atomic<int64_t> g_presentEnter{0}, g_presentExit{0};

int64_t nowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

struct Watchdog {
    std::thread thread;
    std::atomic<bool> stop{false};
    void start() {
        static std::once_flag once;
        std::call_once(once, [this] {
            thread = std::thread([this] {
                bool stuck = false, idle = false;
                int ticks = 0;
                while (!stop) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    if (++ticks % 10) continue;
                    const int64_t now = nowNs(), enter = g_presentEnter, exit = g_presentExit;
                    if (enter && now - enter > 3'000'000'000ll) {
                        if (!stuck) log("watchdog: a frame has been inside LiquidFrames for %.1f s, at: %s", double(now - enter) * 1e-9,
                                        liquidframes::layer::g_presentStep.load());
                        stuck = true;
                    } else if (stuck && !enter) {
                        log("watchdog: the stuck frame left LiquidFrames");
                        stuck = false;
                    }
                    if (!enter && exit && now - exit > 5'000'000'000ll) {
                        if (!idle) log("watchdog: the game has sent no frame for 5 s; LiquidFrames is not holding one");
                        idle = true;
                    } else if (idle && now - exit < 2'000'000'000ll) {
                        log("watchdog: the game is sending frames again");
                        idle = false;
                    }
                }
            });
        });
    }
    ~Watchdog() {
        stop = true;
        if (thread.joinable()) thread.join();
    }
};
Watchdog g_watchdog;

struct PresentScope {
    PresentScope() {
        g_presentEnter = nowNs();
        liquidframes::layer::presentStep("waiting for the queue lock");
        g_watchdog.start();
    }
    ~PresentScope() {
        g_presentExit = nowNs();
        g_presentEnter = 0;
        liquidframes::layer::presentStep("idle");
    }
};

VKAPI_ATTR VkResult VKAPI_CALL QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    PresentScope presentScope;
    DeviceData* d;
    {
        std::lock_guard g(g_lock);
        d = deviceOf(key(queue));
        if (d) d->lastPresentQueue = queue;
    }
    if (!d)
        return VK_ERROR_DEVICE_LOST;
    std::lock_guard queueGuard(queueLock(queue));
    liquidframes::layer::presentStep("starting");
    watchUpscalers(g_session);

    liquidframes::layer::GameDataBlock gb{};
    [[maybe_unused]] bool haveGameData = false;
    if (d->game) {
        if (!d->gameData) d->gameData = std::make_unique<liquidframes::layer::GameData>(d->device);
        if (d->gameData->snapshot(gb)) {
            haveGameData = true;
            noteGameData(g_session, gb);
        }
    }

    if (info->swapchainCount == 1) {
        liquidframes::layer::RemoteSwapchain* remote = nullptr;
        uint32_t family = 0;
        {
            std::lock_guard g(g_lock);
            auto it = d->remotes.find(info->pSwapchains[0]);
            if (it != d->remotes.end()) remote = it->second.get();
            auto q = g_queueFamily.find(queue);
            if (q != g_queueFamily.end()) family = q->second;
        }
        if (remote) {
            bool recreate = false, active = false;
            {
                std::lock_guard sg(g_session.lock);
                recreate = pollCommandLocked(g_session);
                active = g_session.active;
            }
            VkResult r = remote->present(queue, family, info->pImageIndices[0], info->pWaitSemaphores,
                                         info->waitSemaphoreCount, info->pNext);
            if (remote->failed()) {
                std::lock_guard sg(g_session.lock);
                g_session.note = "display on the frame generation GPU stopped: " + remote->failure();
            }
            {
                std::lock_guard g(g_lock);
                auto it = d->swapchains.find(info->pSwapchains[0]);
                if (it != d->swapchains.end()) {
                    auto& sc = it->second;
                    ++sc.frames;
                    const auto now = Clock::now();
                    const double secs = std::chrono::duration<double>(now - sc.windowStart).count();
                    if (secs >= 1.0) {
                        const double fps = sc.frames / secs;
                        const uint64_t shown = remote->generatedShown();
                        const double outFps = fps + double(shown - sc.generatedAtWindowStart) / secs;
                        sc.generatedAtWindowStart = shown;
                        if (verbose()) {
                            log("%.1f fps (game), %.1f fps shown (on the frame generation GPU)", fps, outFps);
                            const auto st = remote->pacingStats();
                            log("  pacing: game %.2f ms, refresh %.2f ms, step %.3f (x%.2f), %d presents waiting, display jitter %.2f ms, spread %.2f ms, %.0f%% within 2 ms",
                                st.gameMs, st.refreshMs, st.step, st.correction, st.waiting, st.jitterMs, st.spreadMs, st.evenShare * 100.0);
                        }
                        if (active) {
                            const auto st = remote->pacingStats();
                            std::lock_guard sg(g_session.lock);
                            writeStatusLocked(g_session, fps, outFps, st.latencyMs, st.jitterMs, st.spreadMs, st.evenShare);
                        }
                        sc.frames = 0;
                        sc.windowStart = now;
                    }
                }
            }
            if (info->pResults) info->pResults[0] = r;
            if ((recreate || !active) && r == VK_SUCCESS) return VK_ERROR_OUT_OF_DATE_KHR;
            return r;
        }
    }

    bool recreate = false, active = false;
    {
        std::lock_guard g(g_session.lock);
        recreate = pollCommandLocked(g_session);
        active = g_session.active;
    }

    liquidframes::layer::Generator* fgs = nullptr;
    liquidframes::layer::Scaler* scaler = nullptr;
    uint32_t family = 0;
    if (info->swapchainCount == 1) {
        std::lock_guard g(g_lock);
        if (active) {
            auto it = d->fg.find(info->pSwapchains[0]);
            if (it != d->fg.end()) fgs = it->second.get();
        }
        auto sit = d->scalers.find(info->pSwapchains[0]);
        if (sit != d->scalers.end()) scaler = sit->second.get();
        auto q = g_queueFamily.find(queue);
        if (q != g_queueFamily.end()) family = q->second;
    }
    VkPresentInfoKHR scaledInfo;
    VkSemaphore scaledSem = VK_NULL_HANDLE;
    if (scaler) {
        try {
            scaledSem = scaler->scale(queue, family, info->pImageIndices[0], info->pWaitSemaphores, info->waitSemaphoreCount);
            scaledInfo = *info;
            scaledInfo.waitSemaphoreCount = 1;
            scaledInfo.pWaitSemaphores = &scaledSem;
            info = &scaledInfo;
        } catch (const std::exception& e) {
            log("upscaling failed: %s", e.what());
        }
    }

    if (active || verbose()) {
        std::lock_guard g(g_lock);
        for (uint32_t i = 0; i < info->swapchainCount; ++i) {
            auto it = d->swapchains.find(info->pSwapchains[i]);
            if (it == d->swapchains.end()) continue;
            auto& sc = it->second;
            ++sc.frames;
            const auto now = Clock::now();
            const double secs = std::chrono::duration<double>(now - sc.windowStart).count();
            if (secs >= 1.0) {
                const double fps = sc.frames / secs;
                double outFps = fps;
                if (fgs) {
                    const uint64_t shown = fgs->stats().generatedShown;
                    outFps = fps + double(shown - sc.generatedAtWindowStart) / secs;
                    sc.generatedAtWindowStart = shown;
                }
                if (verbose()) {
                    log("%.1f fps (game), %.1f fps shown, %ux%u", fps, outFps, sc.extent.width, sc.extent.height);
                    if (fgs && fgs->stats().refreshMs > 0) {
                        const auto& st = fgs->stats();
                        log("  pacing: game %.2f ms, refresh %.2f ms, step %.3f (x%.2f), %d presents waiting, display jitter %.2f ms, spread %.2f ms, %.0f%% within 2 ms, latency %.1f ms, from frame start %.1f ms",
                            st.gameMs, st.refreshMs, st.step, st.correction, st.waiting, st.jitterMs, st.spreadMs, st.evenShare * 100.0, st.latencyMs, st.startLatencyMs);
                    }
                }
                if (active) {
                    std::lock_guard sg(g_session.lock);
                    writeStatusLocked(g_session, fps, outFps, fgs ? fgs->stats().latencyMs : 0, fgs ? fgs->stats().jitterMs : 0,
                                      fgs ? fgs->stats().spreadMs : 0, fgs ? fgs->stats().evenShare : 0);
                }
                sc.frames = 0;
                sc.windowStart = now;
            }
        }
    }

    VkResult r;
    if (fgs) {
        try {
            r = fgs->present(queue, family, info, d->queuePresent);
        } catch (const std::exception& e) {
            log("frame generation stopped: %s", e.what());
            {
                std::lock_guard sg(g_session.lock);
                g_session.note = std::string("frame generation stopped: ") + e.what();
            }
            {
                std::lock_guard g(g_lock);
                d->fg.erase(info->pSwapchains[0]);
            }
            r = d->queuePresent(queue, info);
        }
    } else {
        r = d->queuePresent(queue, info);
    }
    if (r != VK_SUCCESS && verbose()) {
        static std::atomic<int> logged{0};
        if (logged++ < 20) log("present returned %d%s", int(r), fgs ? " (frame generation)" : "");
    }
    if (recreate && (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR))
        return VK_ERROR_OUT_OF_DATE_KHR;
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count,
                                                     VkImage* images) {
    DeviceData* d;
    const std::vector<VkImage>* virt = nullptr;
    {
        std::lock_guard g(g_lock);
        d = deviceOf(key(device));
        if (!d) return VK_ERROR_DEVICE_LOST;
        auto it = d->scalers.find(swapchain);
        if (it != d->scalers.end()) virt = &it->second->gameImages();
        if (auto* remote = remoteFor(d, swapchain)) return remote->getImages(count, images);
    }
    if (!virt) return d->nextGetSwapchainImages(device, swapchain, count, images);
    if (!images) {
        *count = uint32_t(virt->size());
        return VK_SUCCESS;
    }
    const uint32_t n = std::min<uint32_t>(*count, uint32_t(virt->size()));
    std::copy_n(virt->begin(), n, images);
    *count = n;
    return n < virt->size() ? VK_INCOMPLETE : VK_SUCCESS;
}

void adjustSurfaceCaps(VkSurfaceCapabilitiesKHR& c) {
    if (c.currentExtent.width == 0xFFFFFFFFu) return;
    liquidframes::ScalingMode mode;
    double scale;
    {
        std::lock_guard g(g_session.lock);
        if (!g_session.active) return;
        mode = g_session.profile.scaling;
        scale = g_session.profile.renderScale;
    }
    const VkExtent2D e = liquidframes::layer::renderExtent(c.currentExtent, mode, scale);
    c.currentExtent = e;
    c.minImageExtent.width = std::min(c.minImageExtent.width, e.width);
    c.minImageExtent.height = std::min(c.minImageExtent.height, e.height);
}

InstanceData* instanceForPhysical(VkPhysicalDevice pd) {
    std::lock_guard g(g_lock);
    auto it = g_physicalToInstance.find(pd);
    return it == g_physicalToInstance.end() ? nullptr : it->second;
}

void reportAs(const InstanceData* inst, VkPhysicalDeviceProperties& p) {
    if (!inst || !inst->reportGpu) return;
    p.vendorID = inst->reportGpu->vendor;
    p.deviceID = inst->reportGpu->device;
    std::snprintf(p.deviceName, sizeof p.deviceName, "%s", inst->reportGpu->name.c_str());
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties* props) {
    InstanceData* inst = instanceForPhysical(pd);
    if (!inst || !inst->getProps) return;
    inst->getProps(pd, props);
    reportAs(inst, *props);
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2* props) {
    InstanceData* inst = instanceForPhysical(pd);
    if (!inst || !inst->getProps2) return;
    inst->getProps2(pd, props);
    reportAs(inst, props->properties);
}

static bool hidePresentTiming() {
    static const bool hide = std::getenv("LIQUIDFRAMES_GAME_PRESENT_TIMING") == nullptr &&
                             (std::getenv("WINEPREFIX") || std::getenv("STEAM_COMPAT_DATA_PATH") || std::getenv("WINELOADER"));
    return hide;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2* f) {
    InstanceData* inst = instanceForPhysical(pd);
    if (!inst || !inst->getFeatures2) return;
    inst->getFeatures2(pd, f);
    if (!hidePresentTiming()) return;
    for (auto* s = static_cast<VkBaseOutStructure*>(f->pNext); s; s = s->pNext)
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT) {
            auto* p = reinterpret_cast<VkPhysicalDevicePresentTimingFeaturesEXT*>(s);
            p->presentTiming = p->presentAtAbsoluteTime = p->presentAtRelativeTime = VK_FALSE;
        }
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char* layer, uint32_t* count,
                                                                  VkExtensionProperties* props) {
    if (layer && std::strcmp(layer, "VK_LAYER_LIQUIDFRAMES_frame_generation") == 0) { *count = 0; return VK_SUCCESS; }
    InstanceData* inst = instanceForPhysical(pd);
    if (!inst || !inst->enumDeviceExts) return VK_ERROR_INITIALIZATION_FAILED;
    if (layer || !hidePresentTiming()) return inst->enumDeviceExts(pd, layer, count, props);
    uint32_t n = 0;
    VkResult r = inst->enumDeviceExts(pd, nullptr, &n, nullptr);
    if (r != VK_SUCCESS) return r;
    std::vector<VkExtensionProperties> all(n);
    r = inst->enumDeviceExts(pd, nullptr, &n, all.data());
    if (r < 0) return r;
    all.resize(n);
    std::erase_if(all, [](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, VK_EXT_PRESENT_TIMING_EXTENSION_NAME) == 0; });
    if (!props) { *count = uint32_t(all.size()); return VK_SUCCESS; }
    const uint32_t k = std::min(*count, uint32_t(all.size()));
    std::copy_n(all.begin(), k, props);
    *count = k;
    return k < all.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice pd, VkSurfaceKHR surface,
                                                                       VkSurfaceCapabilitiesKHR* caps) {
    InstanceData* inst = instanceForPhysical(pd);
    if (!inst || !inst->getSurfaceCaps) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult r = inst->getSurfaceCaps(pd, surface, caps);
    if (r == VK_SUCCESS) adjustSurfaceCaps(*caps);
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice pd,
                                                                        const VkPhysicalDeviceSurfaceInfo2KHR* info,
                                                                        VkSurfaceCapabilities2KHR* caps) {
    InstanceData* inst = instanceForPhysical(pd);
    if (!inst || !inst->getSurfaceCaps2) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult r = inst->getSurfaceCaps2(pd, info, caps);
    if (r == VK_SUCCESS) adjustSurfaceCaps(caps->surfaceCapabilities);
    return r;
}

liquidframes::layer::RemoteSwapchain* remoteFor(DeviceData* d, VkSwapchainKHR sc) {
    auto it = d->remotes.find(sc);
    return it == d->remotes.end() ? nullptr : it->second.get();
}

DeviceData* deviceFor(VkDevice device) {
    std::lock_guard g(g_lock);
    return deviceOf(key(device));
}

VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImageKHR(VkDevice device, VkSwapchainKHR sc, uint64_t timeout,
                                                   VkSemaphore semaphore, VkFence fence, uint32_t* index) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    liquidframes::layer::RemoteSwapchain* remote;
    VkQueue q;
    {
        std::lock_guard g(g_lock);
        remote = remoteFor(d, sc);
        q = d->lastPresentQueue ? d->lastPresentQueue : d->anyQueue;
    }
    if (!remote) return d->acquireNext(device, sc, timeout, semaphore, fence, index);
    if (!q) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(q));
    return remote->acquire(timeout, semaphore, fence, index, q);
}

VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR* ai, uint32_t* index) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    liquidframes::layer::RemoteSwapchain* remote;
    VkQueue q;
    {
        std::lock_guard g(g_lock);
        remote = remoteFor(d, ai->swapchain);
        q = d->lastPresentQueue ? d->lastPresentQueue : d->anyQueue;
    }
    if (!remote) return d->acquireNext2 ? d->acquireNext2(device, ai, index) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!q) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(q));
    return remote->acquire(ai->timeout, ai->semaphore, ai->fence, index, q);
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainStatusKHR(VkDevice device, VkSwapchainKHR sc) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    liquidframes::layer::RemoteSwapchain* remote;
    {
        std::lock_guard g(g_lock);
        remote = remoteFor(d, sc);
    }
    if (remote) return remote->failed() ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUCCESS;
    return d->getSwapchainStatus ? d->getSwapchainStatus(device, sc) : VK_SUCCESS;
}

int generatorWait(DeviceData* d, VkSwapchainKHR sc, uint64_t presentId, uint64_t timeoutNs) {
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        {
            std::lock_guard g(g_lock);
            auto it = d->fg.find(sc);
            if (it == d->fg.end() || !it->second || !it->second->answersPresentWait()) return -1;
            if (it->second->presentAccepted(presentId)) return 1;
        }
        if (uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count()) >= timeoutNs)
            return 0;
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
}

VKAPI_ATTR VkResult VKAPI_CALL WaitForPresentKHR(VkDevice device, VkSwapchainKHR sc, uint64_t presentId, uint64_t timeout) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    liquidframes::layer::RemoteSwapchain* remote;
    {
        std::lock_guard g(g_lock);
        remote = remoteFor(d, sc);
    }
    if (remote) return remote->waitForPresent(presentId, timeout);
    if (const int w = generatorWait(d, sc, presentId, timeout); w >= 0) return w ? VK_SUCCESS : VK_TIMEOUT;
    return d->waitForPresent ? d->waitForPresent(device, sc, presentId, timeout) : VK_SUCCESS;
}

template <typename Fn>
Fn nextDeviceFn(DeviceData* d, VkDevice device, const char* name) {
    return reinterpret_cast<Fn>(d->gdpa(device, name));
}

VKAPI_ATTR VkResult VKAPI_CALL WaitForPresent2KHR(VkDevice device, VkSwapchainKHR sc, const VkPresentWait2InfoKHR* info) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    liquidframes::layer::RemoteSwapchain* remote;
    {
        std::lock_guard g(g_lock);
        remote = remoteFor(d, sc);
    }
    if (remote) return remote->waitForPresent(info->presentId, info->timeout);
    if (const int w = generatorWait(d, sc, info->presentId, info->timeout); w >= 0) return w ? VK_SUCCESS : VK_TIMEOUT;
    auto next = nextDeviceFn<PFN_vkWaitForPresent2KHR>(d, device, "vkWaitForPresent2KHR");
    return next ? next(device, sc, info) : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL SetSwapchainPresentTimingQueueSizeEXT(VkDevice device, VkSwapchainKHR sc, uint32_t size) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, sc)) return VK_SUCCESS;
        auto it = d->fg.find(sc);
        if (it != d->fg.end() && it->second->timing() && it->second->timing()->enabled()) return VK_SUCCESS;
    }
    auto next = nextDeviceFn<PFN_vkSetSwapchainPresentTimingQueueSizeEXT>(d, device, "vkSetSwapchainPresentTimingQueueSizeEXT");
    return next ? next(device, sc, size) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainTimingPropertiesEXT(VkDevice device, VkSwapchainKHR sc,
                                                               VkSwapchainTimingPropertiesEXT* props, uint64_t* counter) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, sc)) {
            props->refreshDuration = 0;
            props->refreshInterval = 0;
            if (counter) *counter = 0;
            return VK_SUCCESS;
        }
    }
    auto next = nextDeviceFn<PFN_vkGetSwapchainTimingPropertiesEXT>(d, device, "vkGetSwapchainTimingPropertiesEXT");
    return next ? next(device, sc, props, counter) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainTimeDomainPropertiesEXT(VkDevice device, VkSwapchainKHR sc,
                                                                   VkSwapchainTimeDomainPropertiesEXT* props, uint64_t* counter) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, sc)) {
            props->timeDomainCount = 0;
            if (counter) *counter = 0;
            return VK_SUCCESS;
        }
    }
    auto next = nextDeviceFn<PFN_vkGetSwapchainTimeDomainPropertiesEXT>(d, device, "vkGetSwapchainTimeDomainPropertiesEXT");
    return next ? next(device, sc, props, counter) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPastPresentationTimingEXT(VkDevice device, const VkPastPresentationTimingInfoEXT* info,
                                                            VkPastPresentationTimingPropertiesEXT* props) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, info->swapchain)) {
            props->presentationTimingCount = 0;
            return VK_SUCCESS;
        }
    }
    liquidframes::layer::PresentTiming* timing = nullptr;
    {
        std::lock_guard g(g_lock);
        auto it = d->fg.find(info->swapchain);
        if (it != d->fg.end() && it->second->timing() && it->second->timing()->enabled()) timing = it->second->timing();
    }
    if (timing) return timing->gameReports(props);
    auto next = nextDeviceFn<PFN_vkGetPastPresentationTimingEXT>(d, device, "vkGetPastPresentationTimingEXT");
    return next ? next(device, info, props) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL GetRefreshCycleDurationGOOGLE(VkDevice device, VkSwapchainKHR sc,
                                                             VkRefreshCycleDurationGOOGLE* props) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, sc)) { props->refreshDuration = 16'666'667; return VK_SUCCESS; }
    }
    auto next = nextDeviceFn<PFN_vkGetRefreshCycleDurationGOOGLE>(d, device, "vkGetRefreshCycleDurationGOOGLE");
    return next ? next(device, sc, props) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPastPresentationTimingGOOGLE(VkDevice device, VkSwapchainKHR sc, uint32_t* count,
                                                               VkPastPresentationTimingGOOGLE* timings) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, sc)) { *count = 0; return VK_SUCCESS; }
    }
    auto next = nextDeviceFn<PFN_vkGetPastPresentationTimingGOOGLE>(d, device, "vkGetPastPresentationTimingGOOGLE");
    return next ? next(device, sc, count, timings) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainCounterEXT(VkDevice device, VkSwapchainKHR sc, VkSurfaceCounterFlagBitsEXT bit,
                                                      uint64_t* value) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    {
        std::lock_guard g(g_lock);
        if (remoteFor(d, sc)) { *value = 0; return VK_SUCCESS; }
    }
    auto next = nextDeviceFn<PFN_vkGetSwapchainCounterEXT>(d, device, "vkGetSwapchainCounterEXT");
    return next ? next(device, sc, bit, value) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VKAPI_ATTR VkResult VKAPI_CALL ReleaseSwapchainImagesEXT(VkDevice device, const VkReleaseSwapchainImagesInfoEXT* ri) {
    DeviceData* d = deviceFor(device);
    if (!d) return VK_ERROR_DEVICE_LOST;
    liquidframes::layer::RemoteSwapchain* remote;
    {
        std::lock_guard g(g_lock);
        remote = remoteFor(d, ri->swapchain);
    }
    if (remote) {
        remote->release(ri->imageIndexCount, ri->pImageIndices);
        return VK_SUCCESS;
    }
    return d->releaseImages ? d->releaseImages(device, ri) : VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL SetHdrMetadataEXT(VkDevice device, uint32_t count, const VkSwapchainKHR* scs,
                                            const VkHdrMetadataEXT* metadata) {
    DeviceData* d = deviceFor(device);
    if (!d || !d->setHdrMetadata) return;
    std::vector<VkSwapchainKHR> real;
    std::vector<VkHdrMetadataEXT> meta;
    {
        std::lock_guard g(g_lock);
        for (uint32_t i = 0; i < count; ++i)
            if (!remoteFor(d, scs[i])) {
                real.push_back(scs[i]);
                meta.push_back(metadata[i]);
            }
    }
    if (!real.empty()) d->setHdrMetadata(device, uint32_t(real.size()), real.data(), meta.data());
}

VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    DeviceData* d = deviceFor(reinterpret_cast<VkDevice>(queue));
    if (!d) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(queue));
    return d->queueSubmit(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2* submits, VkFence fence) {
    DeviceData* d = deviceFor(reinterpret_cast<VkDevice>(queue));
    if (!d) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(queue));
    return (d->queueSubmit2 ? d->queueSubmit2 : d->queueSubmit2KHR)(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2KHR(VkQueue queue, uint32_t count, const VkSubmitInfo2* submits, VkFence fence) {
    DeviceData* d = deviceFor(reinterpret_cast<VkDevice>(queue));
    if (!d) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(queue));
    return (d->queueSubmit2KHR ? d->queueSubmit2KHR : d->queueSubmit2)(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL QueueBindSparse(VkQueue queue, uint32_t count, const VkBindSparseInfo* binds, VkFence fence) {
    DeviceData* d = deviceFor(reinterpret_cast<VkDevice>(queue));
    if (!d) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(queue));
    return d->queueBindSparse(queue, count, binds, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL QueueWaitIdle(VkQueue queue) {
    DeviceData* d = deviceFor(reinterpret_cast<VkDevice>(queue));
    if (!d) return VK_ERROR_DEVICE_LOST;
    std::lock_guard qg(queueLock(queue));
    return d->queueWaitIdle(queue);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* queue) {
    DeviceData* d;
    {
        std::lock_guard g(g_lock);
        d = deviceOf(key(device));
    }
    if (!d) return;
    d->getDeviceQueue(device, family, index, queue);
    std::lock_guard g(g_lock);
    if (*queue) {
        g_queueFamily[*queue] = family;
        if (!d->anyQueue) d->anyQueue = *queue;
    }
}

VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* qi, VkQueue* queue) {
    DeviceData* d;
    {
        std::lock_guard g(g_lock);
        d = deviceOf(key(device));
    }
    if (!d || !d->getDeviceQueue2) return;
    d->getDeviceQueue2(device, qi, queue);
    std::lock_guard g(g_lock);
    if (*queue) {
        g_queueFamily[*queue] = qi->queueFamilyIndex;
        if (!d->anyQueue) d->anyQueue = *queue;
    }
}

PFN_vkVoidFunction intercept(const char* name) {
#define HOOK(fn) if (std::strcmp(name, "vk" #fn) == 0) return reinterpret_cast<PFN_vkVoidFunction>(fn)
    HOOK(CreateInstance);
    HOOK(DestroyInstance);
    HOOK(CreateDevice);
    HOOK(DestroyDevice);
    HOOK(CreateSwapchainKHR);
    HOOK(DestroySwapchainKHR);
    HOOK(QueuePresentKHR);
    HOOK(GetDeviceQueue);
    HOOK(GetDeviceQueue2);
    HOOK(GetSwapchainImagesKHR);
    HOOK(GetPhysicalDeviceSurfaceCapabilitiesKHR);
    HOOK(GetPhysicalDeviceProperties);
    HOOK(GetPhysicalDeviceProperties2);
    HOOK(GetPhysicalDeviceFeatures2);
    if (std::strcmp(name, "vkGetPhysicalDeviceFeatures2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(GetPhysicalDeviceFeatures2);
    HOOK(EnumerateDeviceExtensionProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties2KHR") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(GetPhysicalDeviceProperties2);
    HOOK(GetPhysicalDeviceSurfaceCapabilities2KHR);
    HOOK(AcquireNextImageKHR);
    HOOK(AcquireNextImage2KHR);
    HOOK(GetSwapchainStatusKHR);
    HOOK(WaitForPresentKHR);
    HOOK(WaitForPresent2KHR);
    HOOK(SetSwapchainPresentTimingQueueSizeEXT);
    HOOK(GetSwapchainTimingPropertiesEXT);
    HOOK(GetSwapchainTimeDomainPropertiesEXT);
    HOOK(GetPastPresentationTimingEXT);
    HOOK(GetRefreshCycleDurationGOOGLE);
    HOOK(GetPastPresentationTimingGOOGLE);
    HOOK(GetSwapchainCounterEXT);
    HOOK(ReleaseSwapchainImagesEXT);
    HOOK(SetHdrMetadataEXT);
    HOOK(QueueSubmit);
    HOOK(QueueSubmit2);
    HOOK(QueueSubmit2KHR);
    HOOK(QueueBindSparse);
    HOOK(QueueWaitIdle);
    if (auto f = liquidframes::layer::surfaceHook(name)) return f;
#undef HOOK
    return nullptr;
}

}

LIQUIDFRAMES_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name);

LIQUIDFRAMES_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(vkGetInstanceProcAddr);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(vkGetDeviceProcAddr);
    if (auto f = intercept(name))
        return f;
    if (!instance)
        return nullptr;
    PFN_vkGetInstanceProcAddr next;
    {
        std::lock_guard g(g_lock);
        auto* d = instanceOf(key(instance));
        if (!d) return nullptr;
        next = d->gipa;
    }
    return next(instance, name);
}

LIQUIDFRAMES_EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(vkGetDeviceProcAddr);
    if (std::strcmp(name, "vkCreateInstance") != 0 && std::strcmp(name, "vkDestroyInstance") != 0 &&
        std::strcmp(name, "vkCreateDevice") != 0)
        if (auto f = intercept(name))
            return f;
    PFN_vkGetDeviceProcAddr next;
    {
        std::lock_guard g(g_lock);
        auto* d = deviceOf(key(device));
        if (!d) return nullptr;
        next = d->gdpa;
    }
    return next(device, name);
}

LIQUIDFRAMES_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* v) {
    if (!v || v->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (v->loaderLayerInterfaceVersion > 2)
        v->loaderLayerInterfaceVersion = 2;
    v->pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
    v->pfnGetDeviceProcAddr = vkGetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
