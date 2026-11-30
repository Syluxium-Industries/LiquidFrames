// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "gpu/gpu.hpp"

#include "common/gpu_env.hpp"
#include "gpu/vulkan_loader.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace liquidframes {

namespace {

GpuVendor vendorFromId(uint32_t id) {
    switch (id) {
        case 0x1002: case 0x1022: return GpuVendor::AMD;
        case 0x10DE: return GpuVendor::NVIDIA;
        case 0x8086: return GpuVendor::Intel;
        case 0x106B: return GpuVendor::Apple;
        case 0x5143: return GpuVendor::Qualcomm;
        case 0x13B5: return GpuVendor::Arm;
        case 0x10005: return GpuVendor::Software;
        default: return GpuVendor::Other;
    }
}

GpuType typeFrom(VkPhysicalDeviceType t) {
    switch (t) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return GpuType::Discrete;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return GpuType::Integrated;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return GpuType::Virtual;
        case VK_PHYSICAL_DEVICE_TYPE_CPU: return GpuType::Cpu;
        default: return GpuType::Other;
    }
}

std::string versionString(uint32_t v) {
    return std::to_string(VK_API_VERSION_MAJOR(v)) + "." + std::to_string(VK_API_VERSION_MINOR(v)) + "." +
           std::to_string(VK_API_VERSION_PATCH(v));
}

std::string driverVersionFallback(uint32_t vendorId, uint32_t v) {
    if (vendorId == 0x10DE)
        return std::to_string((v >> 22) & 0x3FF) + "." + std::to_string((v >> 14) & 0xFF);
    return versionString(v);
}

}

std::string_view vendorName(GpuVendor v) {
    switch (v) {
        case GpuVendor::AMD: return "AMD";
        case GpuVendor::NVIDIA: return "NVIDIA";
        case GpuVendor::Intel: return "Intel";
        case GpuVendor::Apple: return "Apple";
        case GpuVendor::Qualcomm: return "Qualcomm";
        case GpuVendor::Arm: return "Arm";
        case GpuVendor::Software: return "Software";
        default: return "Other";
    }
}

std::string_view typeName(GpuType t) {
    switch (t) {
        case GpuType::Discrete: return "Discrete";
        case GpuType::Integrated: return "Integrated";
        case GpuType::Virtual: return "Virtual";
        case GpuType::Cpu: return "CPU";
        default: return "Other";
    }
}

std::string GpuInfo::uuidString() const {
    std::string s;
    char buf[3];
    for (auto b : uuid) {
        std::snprintf(buf, sizeof buf, "%02x", b);
        s += buf;
    }
    return s;
}

bool GpuInfo::canRunFrameGen() const {
    return externalMemoryFd && externalSemaphoreFd && type != GpuType::Cpu;
}

bool GpuInfo::canShareAcrossGpus() const { return hostMemoryImport && type != GpuType::Cpu; }

std::vector<GpuInfo> enumerateGpus(std::string* error) {
    if (!loadVulkan(error)) return {};
    setenv("DISABLE_LIQUIDFRAMES", "1", 1);

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "LiquidFrames";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;

    VkInstance instance = VK_NULL_HANDLE;
    std::vector<VkPhysicalDevice> devices;
    {
        UnfilteredGpuEnv everyCard;
        if (VkResult r = vkCreateInstance(&ici, nullptr, &instance); r != VK_SUCCESS) {
            if (error) *error = "vkCreateInstance failed (" + std::to_string(r) + "); is a Vulkan driver installed?";
            return {};
        }
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        devices.resize(count);
        if (count && vkEnumeratePhysicalDevices(instance, &count, devices.data()) < 0) count = 0;
        devices.resize(count);
    }

    std::vector<GpuInfo> out, software;
    std::set<std::string> seenUuids;
    for (VkPhysicalDevice pd : devices) {
        uint32_t extCount = 0;
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> exts(extCount);
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &extCount, exts.data());
        std::set<std::string> ext;
        for (const auto& e : exts)
            ext.insert(e.extensionName);

        VkPhysicalDeviceProperties base{};
        vkGetPhysicalDeviceProperties(pd, &base);

        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceDriverProperties drv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        const bool hasPci = ext.count(VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
        const bool hasHost = ext.count(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
        VkPhysicalDeviceExternalMemoryHostPropertiesEXT hostProps{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
        const bool hasDriver = base.apiVersion >= VK_API_VERSION_1_2;
        props.pNext = &id;
        if (hasDriver) { drv.pNext = props.pNext; props.pNext = &drv; }
        if (hasPci) { pci.pNext = props.pNext; props.pNext = &pci; }
        if (hasHost) { hostProps.pNext = props.pNext; props.pNext = &hostProps; }
        vkGetPhysicalDeviceProperties2(pd, &props);

        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 feats{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        if (base.apiVersion >= VK_API_VERSION_1_2)
            feats.pNext = &f12;
        vkGetPhysicalDeviceFeatures2(pd, &feats);

        VkPhysicalDeviceMemoryProperties mem{};
        vkGetPhysicalDeviceMemoryProperties(pd, &mem);

        GpuInfo g;
        g.name = base.deviceName;
        g.vendorId = base.vendorID;
        g.deviceId = base.deviceID;
        g.vendor = vendorFromId(base.vendorID);
        g.type = typeFrom(base.deviceType);
        g.apiVersion = versionString(base.apiVersion);
        std::memcpy(g.uuid.data(), id.deviceUUID, VK_UUID_SIZE);
        if (hasDriver) {
            g.driverName = drv.driverName;
            g.driverVersion = drv.driverInfo;
        }
        if (g.driverVersion.empty())
            g.driverVersion = driverVersionFallback(base.vendorID, base.driverVersion);
        if (hasPci) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%04x:%02x:%02x.%x", pci.pciDomain, pci.pciBus, pci.pciDevice,
                          pci.pciFunction);
            g.pciAddress = buf;
        }
        for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
            if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                g.localMemoryBytes = std::max<uint64_t>(g.localMemoryBytes, mem.memoryHeaps[i].size);
        g.shaderFloat16 = f12.shaderFloat16;
        g.externalMemoryFd = ext.count(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        g.dmaBuf = ext.count(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
        g.externalSemaphoreFd = ext.count(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
        g.drmModifiers = ext.count(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME);
        g.hostMemoryImport = hasHost;
        g.hostPointerAlignment = hasHost ? hostProps.minImportedHostPointerAlignment : 0;

        if (seenUuids.insert(g.uuidString() + g.driverName).second)
            (g.type == GpuType::Cpu ? software : out).push_back(std::move(g));
    }

    vkDestroyInstance(instance, nullptr);
    if (out.empty()) out = std::move(software);
    return out;
}

}
