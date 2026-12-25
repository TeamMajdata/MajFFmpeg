#pragma once
#include "../VulkanPortable.h"
extern "C" {
#include <libavutil/pixfmt.h>
}

// Platform-independent part of importing a decoder image into Vulkan. The caller
// queries its buffer and passes on what the driver reported.
// AndroidMediaCodec.cpp contains the same import code. It can use this file when
// the Android bridge is rebuilt next; until then its bytes must not change.
struct FfuVkExternalImageInfo {
    uint32_t width = 0, height = 0; // whole buffer, including padding
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint64_t externalFormat = 0; // nonzero selects an opaque driver format
    const void* externalFormatInfo = nullptr; // platform VkExternalFormat* structure
    VkFormatFeatureFlags formatFeatures = 0;
    VkComponentMapping components{};
    VkSamplerYcbcrModelConversion ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY;
    VkSamplerYcbcrRange ycbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_FULL;
    VkChromaLocation xChromaOffset = VK_CHROMA_LOCATION_COSITED_EVEN;
    VkChromaLocation yChromaOffset = VK_CHROMA_LOCATION_COSITED_EVEN;
    VkExternalMemoryHandleTypeFlagBits handleType{};
    const void* importInfo = nullptr; // platform VkImport*Info structure
    VkDeviceSize allocationSize = 0;
    uint32_t memoryTypeBits = 0;
    // Colour description of the stream; overrides the driver's suggestion.
    AVColorSpace colorSpace = AVCOL_SPC_UNSPECIFIED;
    AVColorRange colorRange = AVCOL_RANGE_UNSPECIFIED;
};

// Vulkan objects around one imported buffer. The common queue layer keeps it as
// FfuVkSample::owner until the GPU fence completes, then the decoder image goes
// back to its producer.
struct FfuVkExternalImage {
    std::shared_ptr<FfuVkContext> context;
    void* source = nullptr;
    void (*releaseSource)(void* source) = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkSamplerYcbcrConversion conversion = VK_NULL_HANDLE;
    ~FfuVkExternalImage();
    // Requires the caller to hold context->resources. Fills the image, view,
    // sampler and descriptor fields of sample. Returns 0, a VkResult, or
    // missingFunction when the device lacks a required function.
    int Create(const FfuVkExternalImageInfo& info, FfuVkSample& sample, int missingFunction);
};
