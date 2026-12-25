#pragma once
#include "../VulkanPortable.h"

// Result of the device negotiation for importing OH_NativeBuffer images.
struct FfuOhosVulkanSupport {
    // 0 when images can be imported, otherwise a 5xx initialization status.
    int status = 0;
    // Queue family that owns a buffer while the decoder writes to it.
    uint32_t producerQueueFamily = VK_QUEUE_FAMILY_EXTERNAL;
    // Handle types to try, the one that the driver reports as importable first.
    VkExternalMemoryHandleTypeFlagBits handleTypes[2]{};
};
// Call after FfuVkInitialize; logs every reason for a rejection.
FfuOhosVulkanSupport FfuOhosVulkanQuery(const FfuVkContext& context);
