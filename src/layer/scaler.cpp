// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "layer/scaler.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "fsr_easu_spv.hpp"
#include "fsr_rcas_spv.hpp"
#include "fsr_rcas10_spv.hpp"
#include "fsr_rcas16_spv.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
#pragma GCC diagnostic ignored "-Wignored-qualifiers"
#define A_CPU 1
#include "ffx_a.h"
#include "ffx_fsr1.h"
#pragma GCC diagnostic pop

namespace liquidframes::layer {

namespace {

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw fg::VulkanError(r, what);
}

VkFormat samplingFormat(VkFormat f) {
    switch (f) {
        case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
        case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return VK_FORMAT_A8B8G8R8_UNORM_PACK32;
        default: return f;
    }
}

bool isBgra(VkFormat f) { return f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB; }
bool is8Bit(VkFormat f) {
    return isBgra(f) || f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB ||
           f == VK_FORMAT_A8B8G8R8_UNORM_PACK32 || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}
bool is10Bit(VkFormat f) { return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32; }

VkFormat rcasOutput(VkFormat f) {
    if (is8Bit(f)) return VK_FORMAT_R8G8B8A8_UNORM;
    if (is10Bit(f)) return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    if (f == VK_FORMAT_R16G16B16A16_SFLOAT) return VK_FORMAT_R16G16B16A16_SFLOAT;
    return VK_FORMAT_UNDEFINED;
}

VkImageMemoryBarrier barrier(VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

uint32_t integerFactor(double renderScale) { return std::max(1u, uint32_t(std::lround(1.0 / std::max(0.05, renderScale)))); }

}

VkExtent2D renderExtent(VkExtent2D real, ScalingMode mode, double renderScale) {
    if (mode == ScalingMode::Off || real.width == 0 || real.width == 0xFFFFFFFFu) return real;
    if (mode == ScalingMode::Integer) {
        const uint32_t k = integerFactor(renderScale);
        if (k <= 1) return real;
        return {std::max(1u, real.width / k), std::max(1u, real.height / k)};
    }
    if (renderScale >= 0.999) return real;
    return {std::max(1u, uint32_t(std::lround(real.width * renderScale))),
            std::max(1u, uint32_t(std::lround(real.height * renderScale)))};
}

Scaler::Scaler(GameDevice& gd, VkSwapchainKHR real, const VkSwapchainCreateInfoKHR& game, VkExtent2D realExtent,
               ScalingMode mode, double sharpness)
    : gd_(gd), real_(real), format_(game.imageFormat), gameExtent_(game.imageExtent), realExtent_(realExtent),
      mode_(mode), sharpness_(sharpness) {
    bgra_ = isBgra(format_);
    rcasFormat_ = rcasOutput(format_);
    swapRB_ = bgra_ || format_ == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    if (mode_ == ScalingMode::FSR1 && rcasFormat_ != VK_FORMAT_UNDEFINED && gd_.getFormatProperties) {
        VkFormatProperties fp{};
        gd_.getFormatProperties(gd_.physical, rcasFormat_, &fp);
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) rcasFormat_ = VK_FORMAT_UNDEFINED;
    }
    if (mode_ == ScalingMode::FSR1 && rcasFormat_ == VK_FORMAT_UNDEFINED) mode_ = ScalingMode::Bilinear;
    try {
        uint32_t n = 0;
        gd_.vkGetSwapchainImagesKHR(gd_.device, real_, &n, nullptr);
        realImages_.resize(n);
        gd_.vkGetSwapchainImagesKHR(gd_.device, real_, &n, realImages_.data());

        const VkImageUsageFlags usage = game.imageUsage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        for (uint32_t i = 0; i < n; ++i) {
            VkDeviceMemory mem;
            gameImages_.push_back(makeImage(gameExtent_, format_, usage, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, &mem));
            gameMemory_.push_back(mem);
            gameViews_.push_back(makeView(gameImages_.back(), samplingFormat(format_)));
            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkSemaphore s;
            check(gd_.vkCreateSemaphore(gd_.device, &sci, nullptr, &s), "semaphore");
            done_.push_back(s);
        }
        if (mode_ == ScalingMode::FSR1) createFsr();
    } catch (...) {
        cleanup();
        throw;
    }
}

Scaler::~Scaler() { cleanup(); }

void Scaler::cleanup() {
    const VkDevice d = gd_.device;
    if (!d) return;
    gd_.vkDeviceWaitIdle(d);
    if (pool_) gd_.vkDestroyCommandPool(d, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    cmd_.clear();
    for (auto s : done_) gd_.vkDestroySemaphore(d, s, nullptr);
    done_.clear();
    for (auto v : gameViews_) gd_.vkDestroyImageView(d, v, nullptr);
    gameViews_.clear();
    for (auto i : gameImages_) gd_.vkDestroyImage(d, i, nullptr);
    gameImages_.clear();
    for (auto m : gameMemory_) gd_.vkFreeMemory(d, m, nullptr);
    gameMemory_.clear();
    if (descPool_) gd_.vkDestroyDescriptorPool(d, descPool_, nullptr);
    if (easu_) gd_.vkDestroyPipeline(d, easu_, nullptr);
    if (rcas_) gd_.vkDestroyPipeline(d, rcas_, nullptr);
    if (layout_) gd_.vkDestroyPipelineLayout(d, layout_, nullptr);
    if (setLayout_) gd_.vkDestroyDescriptorSetLayout(d, setLayout_, nullptr);
    if (sampler_) gd_.vkDestroySampler(d, sampler_, nullptr);
    for (auto v : {easuView_, rcasView_})
        if (v) gd_.vkDestroyImageView(d, v, nullptr);
    for (auto i : {easuImg_, rcasImg_})
        if (i) gd_.vkDestroyImage(d, i, nullptr);
    for (auto m : {easuMem_, rcasMem_})
        if (m) gd_.vkFreeMemory(d, m, nullptr);
    descPool_ = VK_NULL_HANDLE;
    easu_ = rcas_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    setLayout_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE;
    easuView_ = rcasView_ = VK_NULL_HANDLE;
    easuImg_ = rcasImg_ = VK_NULL_HANDLE;
    easuMem_ = rcasMem_ = VK_NULL_HANDLE;
}

VkImage Scaler::makeImage(VkExtent2D e, VkFormat f, VkImageUsageFlags usage, VkImageCreateFlags flags,
                          VkDeviceMemory* mem) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.flags = flags;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = f;
    ici.extent = {e.width, e.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkImage img;
    check(gd_.vkCreateImage(gd_.device, &ici, nullptr, &img), "scaler image");
    VkMemoryRequirements mr;
    gd_.vkGetImageMemoryRequirements(gd_.device, img, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = gd_.deviceLocalMemoryType(mr.memoryTypeBits);
    VkResult r = gd_.vkAllocateMemory(gd_.device, &mai, nullptr, mem);
    if (r != VK_SUCCESS) {
        gd_.vkDestroyImage(gd_.device, img, nullptr);
        throw fg::VulkanError(r, "scaler image memory");
    }
    check(gd_.vkBindImageMemory(gd_.device, img, *mem, 0), "bind scaler memory");
    return img;
}

VkImageView Scaler::makeView(VkImage img, VkFormat f) {
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = f;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView v;
    check(gd_.vkCreateImageView(gd_.device, &vci, nullptr, &v), "image view");
    return v;
}

void Scaler::createFsr() {
    const VkDevice d = gd_.device;
    easuImg_ = makeImage(realExtent_, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         0, &easuMem_);
    rcasImg_ = makeImage(realExtent_, rcasFormat_, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, 0, &rcasMem_);
    easuView_ = makeView(easuImg_, VK_FORMAT_R16G16B16A16_SFLOAT);
    rcasView_ = makeView(rcasImg_, rcasFormat_);

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    check(gd_.vkCreateSampler(d, &sci, nullptr, &sampler_), "sampler");

    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount = 2;
    dsl.pBindings = b;
    check(gd_.vkCreateDescriptorSetLayout(d, &dsl, nullptr, &setLayout_), "set layout");
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &setLayout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    check(gd_.vkCreatePipelineLayout(d, &pl, nullptr, &layout_), "pipeline layout");

    auto pipeline = [&](const uint32_t* code, size_t bytes) {
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize = bytes;
        sm.pCode = code;
        VkShaderModule mod;
        check(gd_.vkCreateShaderModule(d, &sm, nullptr, &mod), "shader module");
        VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cp.stage.module = mod;
        cp.stage.pName = "main";
        cp.layout = layout_;
        VkPipeline p;
        const VkResult r = gd_.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &cp, nullptr, &p);
        gd_.vkDestroyShaderModule(d, mod, nullptr);
        check(r, "FSR pipeline");
        return p;
    };
    easu_ = pipeline(kFsrEasuSpv, sizeof kFsrEasuSpv);
    if (rcasFormat_ == VK_FORMAT_A2B10G10R10_UNORM_PACK32) rcas_ = pipeline(kFsrRcas10Spv, sizeof kFsrRcas10Spv);
    else if (rcasFormat_ == VK_FORMAT_R16G16B16A16_SFLOAT) rcas_ = pipeline(kFsrRcas16Spv, sizeof kFsrRcas16Spv);
    else rcas_ = pipeline(kFsrRcasSpv, sizeof kFsrRcasSpv);

    const uint32_t n = uint32_t(gameImages_.size());
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, n + 1},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, n + 1}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = n + 1;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = sizes;
    check(gd_.vkCreateDescriptorPool(d, &dp, nullptr, &descPool_), "descriptor pool");
    auto allocSet = [&](VkImageView sampled, VkImageLayout sampledLayout, VkImageView storage) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = descPool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &setLayout_;
        VkDescriptorSet set;
        check(gd_.vkAllocateDescriptorSets(d, &ai, &set), "descriptor set");
        VkDescriptorImageInfo in{sampler_, sampled, sampledLayout};
        VkDescriptorImageInfo out{VK_NULL_HANDLE, storage, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        w[0].dstSet = w[1].dstSet = set;
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[0].pImageInfo = &in;
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[1].pImageInfo = &out;
        gd_.vkUpdateDescriptorSets(d, 2, w, 0, nullptr);
        return set;
    };
    for (auto v : gameViews_) easuSets_.push_back(allocSet(v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, easuView_));
    rcasSet_ = allocSet(easuView_, VK_IMAGE_LAYOUT_GENERAL, rcasView_);

    FsrEasuCon(&easuCon_[0], &easuCon_[4], &easuCon_[8], &easuCon_[12], float(gameExtent_.width),
               float(gameExtent_.height), float(gameExtent_.width), float(gameExtent_.height), float(realExtent_.width),
               float(realExtent_.height));
    FsrRcasCon(&rcasCon_[0], float((1.0 - std::clamp(sharpness_, 0.0, 1.0)) * 2.0));
    rcasCon_[4] = swapRB_ ? 1u : 0u;
}

void Scaler::ensurePool(uint32_t family) {
    if (pool_ && poolFamily_ == family) return;
    if (pool_) {
        gd_.vkDeviceWaitIdle(gd_.device);
        gd_.vkDestroyCommandPool(gd_.device, pool_, nullptr);
        cmd_.clear();
    }
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = family;
    check(gd_.vkCreateCommandPool(gd_.device, &cpi, nullptr, &pool_), "command pool");
    poolFamily_ = family;
    cmd_.resize(gameImages_.size());
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = uint32_t(cmd_.size());
    check(gd_.vkAllocateCommandBuffers(gd_.device, &ai, cmd_.data()), "command buffers");
    for (auto cb : cmd_)
        if (gd_.setLoaderData) gd_.setLoaderData(gd_.device, cb);
}

VkSemaphore Scaler::scale(VkQueue queue, uint32_t family, uint32_t index, const VkSemaphore* waits, uint32_t waitCount) {
    ensurePool(family);
    VkCommandBuffer cb = cmd_.at(index);
    VkImage src = gameImages_.at(index), dst = realImages_.at(index);
    gd_.vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    gd_.vkBeginCommandBuffer(cb, &bi);

    const VkImageLayout present = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    if (mode_ == ScalingMode::FSR1) {
        VkImageMemoryBarrier pre[3] = {
            barrier(src, present, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
            barrier(easuImg_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT),
            barrier(rcasImg_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT)};
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                                 0, nullptr, 3, pre);
        const uint32_t gx = (realExtent_.width + 15) / 16, gy = (realExtent_.height + 15) / 16;
        gd_.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, easu_);
        gd_.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &easuSets_.at(index), 0, nullptr);
        gd_.vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof easuCon_, easuCon_);
        gd_.vkCmdDispatch(cb, gx, gy, 1);
        VkImageMemoryBarrier mid = barrier(easuImg_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                                           VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                                 nullptr, 0, nullptr, 1, &mid);
        gd_.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, rcas_);
        gd_.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &rcasSet_, 0, nullptr);
        gd_.vkCmdPushConstants(cb, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof rcasCon_, rcasCon_);
        gd_.vkCmdDispatch(cb, gx, gy, 1);
        VkImageMemoryBarrier toCopy[2] = {
            barrier(rcasImg_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT),
            barrier(dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 2, toCopy);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {realExtent_.width, realExtent_.height, 1};
        gd_.vkCmdCopyImage(cb, rcasImg_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &region);
        VkImageMemoryBarrier post[2] = {
            barrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, present, VK_ACCESS_TRANSFER_WRITE_BIT, 0),
            barrier(src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, present, VK_ACCESS_SHADER_READ_BIT, 0)};
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2, post);
    } else {
        VkImageMemoryBarrier pre[2] = {
            barrier(src, present, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
            barrier(dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 2, pre);
        VkImageBlit region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[1] = {int32_t(gameExtent_.width), int32_t(gameExtent_.height), 1};
        region.dstOffsets[1] = {int32_t(realExtent_.width), int32_t(realExtent_.height), 1};
        if (mode_ == ScalingMode::Integer) {
            const uint32_t k = std::max(1u, std::min(realExtent_.width / gameExtent_.width,
                                                     realExtent_.height / gameExtent_.height));
            const int32_t w = int32_t(gameExtent_.width * k), h = int32_t(gameExtent_.height * k);
            const int32_t x = (int32_t(realExtent_.width) - w) / 2, y = (int32_t(realExtent_.height) - h) / 2;
            region.dstOffsets[0] = {x, y, 0};
            region.dstOffsets[1] = {x + w, y + h, 1};
            VkClearColorValue black{};
            VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            gd_.vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
            VkImageMemoryBarrier clr = barrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                               VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
            gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                     nullptr, 1, &clr);
        }
        const VkFilter filter = mode_ == ScalingMode::Bilinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        gd_.vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &region, filter);
        VkImageMemoryBarrier post[2] = {
            barrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, present, VK_ACCESS_TRANSFER_WRITE_BIT, 0),
            barrier(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, present, VK_ACCESS_TRANSFER_READ_BIT, 0)};
        gd_.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                                 nullptr, 2, post);
    }
    check(gd_.vkEndCommandBuffer(cb), "record upscale");

    std::vector<VkPipelineStageFlags> stages(waitCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = waitCount;
    si.pWaitSemaphores = waits;
    si.pWaitDstStageMask = stages.data();
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &done_.at(index);
    check(gd_.vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "submit upscale");
    return done_[index];
}

void Scaler::dump(VkQueue queue, uint32_t index) {
    (void)queue;
    (void)index;
}

}
