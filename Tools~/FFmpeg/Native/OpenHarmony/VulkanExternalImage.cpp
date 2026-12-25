#include "VulkanExternalImage.h"

namespace {
// The engine may still request Vulkan 1.0 and enable the extension instead.
template<class T> T ConversionProc(const FfuVkContext& context, const char* name, const char* alias) {
    auto function = context.Proc(name);
    if (!function) function = context.Proc(alias);
    return reinterpret_cast<T>(function);
}
PFN_vkDestroySamplerYcbcrConversion DestroyConversionProc(const FfuVkContext& context) {
    return ConversionProc<PFN_vkDestroySamplerYcbcrConversion>(context, "vkDestroySamplerYcbcrConversion", "vkDestroySamplerYcbcrConversionKHR");
}
}

FfuVkExternalImage::~FfuVkExternalImage() {
    if (context) {
        std::lock_guard<std::recursive_mutex> lock(context->resources);
        if (context->active) {
#define DESTROY(name, value) if (value) reinterpret_cast<PFN_vk##name>(context->Proc("vk" #name))(context->instance.device, value, nullptr)
            DESTROY(DestroySampler, sampler);
            DESTROY(DestroyImageView, view);
            if (conversion) DestroyConversionProc(*context)(context->instance.device, conversion, nullptr);
            DESTROY(DestroyImage, image);
            DESTROY(FreeMemory, memory);
#undef DESTROY
        }
    }
    if (source) releaseSource(source);
}

int FfuVkExternalImage::Create(const FfuVkExternalImageInfo& info, FfuVkSample& sample, int missingFunction) {
#define LOAD(name) auto name = reinterpret_cast<PFN_vk##name>(context->Proc("vk" #name)); if (!name) return missingFunction;
    LOAD(CreateImage); LOAD(AllocateMemory); LOAD(BindImageMemory); LOAD(CreateSampler); LOAD(CreateImageView);
#undef LOAD
    auto CreateSamplerYcbcrConversion = ConversionProc<PFN_vkCreateSamplerYcbcrConversion>(*context,
        "vkCreateSamplerYcbcrConversion", "vkCreateSamplerYcbcrConversionKHR");
    if (!CreateSamplerYcbcrConversion || !DestroyConversionProc(*context)) return missingFunction;
    const auto device = context->instance.device;
    // PRIVATE decoder buffers commonly expose only an opaque external format.
    // The producer's suggested conversion describes its implementation layout.
    const bool external = info.externalFormat != 0;
    VkExternalMemoryImageCreateInfo externalMemory{}; externalMemory.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    externalMemory.handleTypes = info.handleType;
    externalMemory.pNext = external ? info.externalFormatInfo : nullptr;
    VkImageCreateInfo create{}; create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO; create.pNext = &externalMemory;
    create.imageType = VK_IMAGE_TYPE_2D; create.format = external ? VK_FORMAT_UNDEFINED : info.format;
    create.extent = {info.width, info.height, 1}; create.mipLevels = create.arrayLayers = 1;
    create.samples = VK_SAMPLE_COUNT_1_BIT; create.tiling = VK_IMAGE_TILING_OPTIMAL;
    create.usage = VK_IMAGE_USAGE_SAMPLED_BIT; create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    create.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult result = CreateImage(device, &create, nullptr, &image);
    if (result != VK_SUCCESS) return result;
    const int memoryType = context->MemoryType(info.memoryTypeBits);
    if (memoryType < 0) return VK_ERROR_FEATURE_NOT_PRESENT;
    VkMemoryDedicatedAllocateInfo dedicated{}; dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.pNext = info.importInfo; dedicated.image = image;
    VkMemoryAllocateInfo allocate{}; allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO; allocate.pNext = &dedicated;
    allocate.allocationSize = info.allocationSize; allocate.memoryTypeIndex = static_cast<uint32_t>(memoryType);
    result = AllocateMemory(device, &allocate, nullptr, &memory);
    if (result == VK_SUCCESS) result = BindImageMemory(device, image, memory, 0);
    if (result != VK_SUCCESS) return result;
    const bool rgb = !external && (info.format == VK_FORMAT_R8G8B8A8_UNORM || info.format == VK_FORMAT_B8G8R8A8_UNORM);
    VkSamplerYcbcrConversionInfo conversionInfo{}; conversionInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO;
    const VkFilter filter = (info.formatFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_YCBCR_CONVERSION_LINEAR_FILTER_BIT) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    if (!rgb) {
        VkSamplerYcbcrConversionCreateInfo convert{}; convert.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO;
        convert.pNext = external ? info.externalFormatInfo : nullptr; convert.format = create.format;
        convert.ycbcrModel = info.ycbcrModel; convert.ycbcrRange = info.ycbcrRange;
        convert.components = info.components;
        convert.xChromaOffset = info.xChromaOffset; convert.yChromaOffset = info.yChromaOffset;
        convert.chromaFilter = filter;
        if (info.colorSpace == AVCOL_SPC_BT709) convert.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709;
        else if (info.colorSpace == AVCOL_SPC_SMPTE170M || info.colorSpace == AVCOL_SPC_BT470BG)
            convert.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601;
        if (info.colorRange == AVCOL_RANGE_JPEG) convert.ycbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_FULL;
        else if (info.colorRange == AVCOL_RANGE_MPEG) convert.ycbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;
        result = CreateSamplerYcbcrConversion(device, &convert, nullptr, &conversion);
        if (result != VK_SUCCESS) return result;
        conversionInfo.conversion = conversion;
    }
    VkSamplerCreateInfo sampling{}; sampling.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampling.pNext = rgb ? nullptr : &conversionInfo;
    sampling.magFilter = sampling.minFilter = filter; sampling.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampling.addressModeU = sampling.addressModeV = sampling.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampling.maxLod = 0;
    result = CreateSampler(device, &sampling, nullptr, &sampler);
    VkImageViewCreateInfo viewing{}; viewing.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO; viewing.pNext = rgb ? nullptr : &conversionInfo;
    viewing.image = image; viewing.viewType = VK_IMAGE_VIEW_TYPE_2D; viewing.format = create.format;
    viewing.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (result == VK_SUCCESS) result = CreateImageView(device, &viewing, nullptr, &view);
    if (result != VK_SUCCESS) return result;
    sample.image[0] = image; sample.view[0] = view; sample.sampler[0] = sampler;
    sample.planeCount = 1;
    // External formats have no image-format descriptor-count query before
    // maintenance6. Reserve four entries, as the Android importer does.
    sample.combinedDescriptorCount = rgb ? 1 : 4;
    sample.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
    return 0;
}
