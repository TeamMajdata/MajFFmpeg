#include "OpenHarmonyVulkan.h"
#include "OpenHarmonyLog.h"
#include "../VulkanVideoDecode.h"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

// OpenHarmony implementation of VulkanVideoDecode.h. VulkanPortable.cpp owns the
// engine's initialization hook and passes every vkCreateDevice call on to
// FfuVulkanVideoCreateDevice, which negotiates the import of OHCodec output
// buffers here. Its own list asks for Linux DMA-BUF extensions first: without
// them it passes the engine's request on unchanged, otherwise the request
// arrives with these harmless extensions added. If that request fails, it calls
// again with the original one. Both cases need no change in the shared file.
// Vulkan Video decoding is not implemented on OpenHarmony.

namespace {
enum Status {
    ExtensionMissing = 500, YcbcrMissing = 501, DeviceCreatedEarly = 502, AugmentedDeviceRejected = 504,
    VulkanVideoUnsupported = 417
};
struct Extension { const char* name; bool required; bool core11; };
const Extension wanted[] = {
    {VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME, true, false},
    {VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME, true, true},
    {VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, true, true},
    {VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, true, true},
    {VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME, true, true},
    {VK_KHR_BIND_MEMORY_2_EXTENSION_NAME, true, true},
    {VK_KHR_MAINTENANCE1_EXTENSION_NAME, true, true},
    {VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME, false, false},
};
// Outcome of the last vkCreateDevice call that passed through the bridge.
struct Negotiation {
    VkDevice device = VK_NULL_HANDLE;
    int status = DeviceCreatedEarly;
    bool foreignQueue = false;
};
std::mutex negotiationMutex;
Negotiation negotiated;

bool Contains(const std::vector<const char*>& names, const char* name) {
    return std::any_of(names.begin(), names.end(), [name](const char* value) { return !std::strcmp(value, name); });
}
bool SupportsYcbcr(PFN_vkGetInstanceProcAddr loader, VkInstance instance, VkPhysicalDevice physical) {
    auto getFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(loader(instance, "vkGetPhysicalDeviceFeatures2"));
    if (!getFeatures) getFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(loader(instance, "vkGetPhysicalDeviceFeatures2KHR"));
    if (!getFeatures) return false;
    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{};
    ycbcr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES;
    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2; features.pNext = &ycbcr;
    getFeatures(physical, &features);
    return ycbcr.samplerYcbcrConversion == VK_TRUE;
}
enum class EngineYcbcr { Absent, Enabled, Disabled };
EngineYcbcr FindEngineYcbcr(const void* chain) {
    for (auto* next = static_cast<const VkBaseInStructure*>(chain); next; next = next->pNext) {
        VkBool32 enabled = VK_FALSE;
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES)
            enabled = reinterpret_cast<const VkPhysicalDeviceSamplerYcbcrConversionFeatures*>(next)->samplerYcbcrConversion;
        else if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)
            enabled = reinterpret_cast<const VkPhysicalDeviceVulkan11Features*>(next)->samplerYcbcrConversion;
        else continue;
        return enabled ? EngineYcbcr::Enabled : EngineYcbcr::Disabled;
    }
    return EngineYcbcr::Absent;
}
// Adds the missing extensions to names. Returns 0 or the status that rejects the route.
int SelectExtensions(PFN_vkGetInstanceProcAddr loader, VkInstance instance, VkPhysicalDevice physical,
    std::vector<const char*>& names) {
    auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(loader(instance, "vkEnumerateDeviceExtensionProperties"));
    auto getProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(loader(instance, "vkGetPhysicalDeviceProperties"));
    uint32_t count = 0;
    if (!enumerate || !getProperties || enumerate(physical, nullptr, &count, nullptr) != VK_SUCCESS) return ExtensionMissing;
    std::vector<VkExtensionProperties> available(count);
    if (enumerate(physical, nullptr, &count, available.data()) != VK_SUCCESS) return ExtensionMissing;
    available.resize(count);
    VkPhysicalDeviceProperties properties{};
    getProperties(physical, &properties);
    FfuOhosLog("Vulkan device '%s', API %u.%u.%u, %u extensions offered, %zu enabled by the engine", properties.deviceName,
        VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
        VK_API_VERSION_PATCH(properties.apiVersion), count, names.size());
    int status = 0;
    for (const auto& extension : wanted) {
        const bool offered = std::any_of(available.begin(), available.end(),
            [&extension](const VkExtensionProperties& e) { return !std::strcmp(e.extensionName, extension.name); });
        const char* result = "enabled by the engine";
        if (!Contains(names, extension.name)) {
            if (offered) { names.push_back(extension.name); result = "offered, requested by the bridge"; }
            else if (extension.core11 && properties.apiVersion >= VK_API_VERSION_1_1) result = "part of Vulkan 1.1";
            else if (!extension.required) result = "missing, optional";
            else { result = "MISSING"; status = ExtensionMissing; }
        }
        FfuOhosLog("Vulkan extension %s: %s", extension.name, result);
    }
    return status;
}
void Record(VkDevice device, int status, bool foreignQueue) {
    std::lock_guard<std::mutex> lock(negotiationMutex);
    negotiated.device = device; negotiated.status = status; negotiated.foreignQueue = foreignQueue;
}
// Without a view of vkCreateDevice only the resolvable functions show what the
// engine enabled. An import function exists only for its enabled extension.
int InferStatus(const FfuVkContext& context) {
    const bool importer = context.Proc("vkGetNativeBufferPropertiesOHOS") != nullptr;
    const bool conversion = context.Proc("vkCreateSamplerYcbcrConversion") || context.Proc("vkCreateSamplerYcbcrConversionKHR");
    const bool feature = SupportsYcbcr(context.instance.getInstanceProcAddr, context.instance.instance, context.instance.physicalDevice);
    FfuOhosLog("Vulkan device was created without the bridge: native buffer import %s, YCbCr conversion %s, YCbCr feature %s",
        importer ? "available" : "missing", conversion ? "available" : "missing", feature ? "supported" : "missing");
    return importer && conversion && feature ? 0 : DeviceCreatedEarly;
}
void SelectHandleTypes(const FfuVkContext& context, FfuOhosVulkanSupport& support) {
    // The first value is known to every release, the second replaced it later.
    const VkExternalMemoryHandleTypeFlagBits types[] = {VK_EXTERNAL_MEMORY_HANDLE_TYPE_OHOS_NATIVE_BUFFER_BIT_OHOS,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS};
    support.handleTypes[0] = types[0]; support.handleTypes[1] = types[1];
    auto query = reinterpret_cast<PFN_vkGetPhysicalDeviceImageFormatProperties2>(context.InstanceProc("vkGetPhysicalDeviceImageFormatProperties2"));
    if (!query) query = reinterpret_cast<PFN_vkGetPhysicalDeviceImageFormatProperties2>(context.InstanceProc("vkGetPhysicalDeviceImageFormatProperties2KHR"));
    if (!query) { FfuOhosLog("Native buffer handle type: cannot be queried, trying 0x%x first", types[0]); return; }
    bool importable[2]{};
    for (int i = 0; i < 2; ++i) {
        VkPhysicalDeviceExternalImageFormatInfo external{};
        external.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO; external.handleType = types[i];
        VkPhysicalDeviceImageFormatInfo2 info{}; info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2; info.pNext = &external;
        info.format = VK_FORMAT_R8G8B8A8_UNORM; info.type = VK_IMAGE_TYPE_2D; info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        VkExternalImageFormatProperties result{}; result.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
        VkImageFormatProperties2 properties{}; properties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2; properties.pNext = &result;
        const VkResult code = query(context.instance.physicalDevice, &info, &properties);
        importable[i] = code == VK_SUCCESS &&
            (result.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT);
        FfuOhosLog("Native buffer handle type 0x%x: result %d, features 0x%x", types[i], code, result.externalMemoryProperties.externalMemoryFeatures);
    }
    if (!importable[0] && importable[1]) std::swap(support.handleTypes[0], support.handleTypes[1]);
}
} // namespace

PFN_vkVoidFunction FfuVulkanVideoInstanceProc(PFN_vkGetInstanceProcAddr loader, VkInstance instance, const char* name) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) FfuOhosLog("The engine initializes Vulkan through the bridge");
    return loader(instance, name);
}
VkResult FfuVulkanVideoCreateDevice(PFN_vkCreateDevice create, PFN_vkGetInstanceProcAddr loader, VkInstance instance,
    VkPhysicalDevice physical, const VkDeviceCreateInfo* original, const VkAllocationCallbacks* allocation, VkDevice* device) {
    std::vector<const char*> names;
    if (original->enabledExtensionCount)
        names.assign(original->ppEnabledExtensionNames, original->ppEnabledExtensionNames + original->enabledExtensionCount);
    int status = SelectExtensions(loader, instance, physical, names);
    const EngineYcbcr engine = FindEngineYcbcr(original->pNext);
    const bool supported = SupportsYcbcr(loader, instance, physical);
    FfuOhosLog("Vulkan YCbCr conversion feature: %s by the device, %s by the engine", supported ? "supported" : "NOT supported",
        engine == EngineYcbcr::Enabled ? "enabled" : engine == EngineYcbcr::Disabled ? "switched off" : "not requested");
    // The engine's feature chain is never modified, only extended.
    if (!status && (!supported || engine == EngineYcbcr::Disabled)) status = YcbcrMissing;
    if (!status) {
        VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{};
        ycbcr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES;
        ycbcr.samplerYcbcrConversion = VK_TRUE;
        VkDeviceCreateInfo info = *original;
        info.enabledExtensionCount = static_cast<uint32_t>(names.size()); info.ppEnabledExtensionNames = names.data();
        if (engine == EngineYcbcr::Absent) { ycbcr.pNext = const_cast<void*>(info.pNext); info.pNext = &ycbcr; }
        const VkResult result = create(physical, &info, allocation, device);
        FfuOhosLog("Vulkan device with the video import extensions: result %d", result);
        if (result == VK_SUCCESS) {
            Record(*device, 0, Contains(names, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME));
            return result;
        }
        status = AugmentedDeviceRejected;
    }
    const VkResult result = create(physical, original, allocation, device);
    FfuOhosLog("Vulkan device as requested by the engine: result %d, video import status %d", result, status);
    if (result == VK_SUCCESS) Record(*device, status, false);
    return result;
}
FfuOhosVulkanSupport FfuOhosVulkanQuery(const FfuVkContext& context) {
    FfuOhosVulkanSupport support;
    bool intercepted = false;
    {
        std::lock_guard<std::mutex> lock(negotiationMutex);
        intercepted = negotiated.device == context.instance.device;
        if (intercepted) {
            support.status = negotiated.status;
            if (negotiated.foreignQueue) support.producerQueueFamily = VK_QUEUE_FAMILY_FOREIGN_EXT;
        }
    }
    if (!intercepted) support.status = InferStatus(context);
    if (!support.status) SelectHandleTypes(context, support);
    return support;
}

bool FfuVulkanVideoAvailable() { return false; }
int FfuVulkanVideoStatus() { return VulkanVideoUnsupported; }
FFU_EXPORT int FFU_CALL ffu_vulkan_video_status() { return VulkanVideoUnsupported; }
FFU_EXPORT void* FFU_CALL ffu_vulkan_video_acquire_device() { return nullptr; }
FFU_EXPORT void* FFU_CALL ffu_vulkan_video_prepare(void*, const AVFrame*, void*) { return nullptr; }
FFU_EXPORT int FFU_CALL ffu_vulkan_video_configure_frames(void*) { return -1; }
FFU_EXPORT int FFU_CALL ffu_vulkan_video_frame_ready(const AVFrame*) { return -1; }
