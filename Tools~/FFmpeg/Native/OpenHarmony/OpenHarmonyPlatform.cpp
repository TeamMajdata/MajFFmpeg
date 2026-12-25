#include "../Bridge.h"
#include "../VulkanPortable.h"
#include "OpenHarmonyCodec.h"
#include "OpenHarmonyLog.h"
#include <hilog/log.h>
#include <cstdarg>
#include <cstdio>

// OpenHarmony implementation of the platform functions that Bridge.cpp calls and
// of the presenter exports. VulkanPlatform.cpp is its Linux and Android sibling.

void FfuOhosLog(const char* format, ...) {
    char text[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    OH_LOG_Print(LOG_APP, LOG_INFO, 0x4D46, "FFmpegBridge", "%{public}s", text);
}

namespace {
constexpr int PresentEvent = 11;
// Continues FfuCapability in Bridge.h.
constexpr int OpenHarmonyVulkanCapability = 512;
std::atomic<int> capability{0};
std::atomic<bool> loaded{false};
}
void FfuPlatformInitialize(IUnityInterfaces* interfaces, UnityGfxRenderer renderer) {
    capability = 0;
    // UnityPluginLoad makes the first call itself. Vulkan extensions can only be
    // added when the engine has no graphics device at that moment.
    if (!loaded.exchange(true))
        FfuOhosLog("Bridge loaded, ABI %d, renderer %d: the graphics device %s", ffu_abi_version(), renderer,
            renderer == kUnityGfxRendererNull ? "does not exist yet" : "ALREADY EXISTS, its creation cannot be extended");
    if (renderer == kUnityGfxRendererNull) return;
    if (renderer != kUnityGfxRendererVulkan) {
        FfuOhosLog("Renderer %d is not Vulkan: decoded frames are uploaded", renderer);
        return;
    }
    if (!FfuVkInitialize(interfaces)) {
        FfuOhosLog("The Vulkan device is not usable by the bridge, status %d", FfuVkStatus());
        return;
    }
    const int status = FfuOhosInitialize();
    if (status) FfuVkSetStatus(status);
    else capability = OpenHarmonyVulkanCapability;
    FfuOhosLog("Decoder to texture route without CPU copies: %s, status %d", status ? "UNAVAILABLE" : "available", status);
}
void FfuPlatformShutdown() { capability = 0; FfuVkShutdown(); }
int FfuPlatformCapabilities() { return capability.load(); }
int FfuPlatformStatus() { return FfuVkStatus(); }
void FfuPlatformRender(int event, void* data) {
    if (event == PresentEvent) FfuVkSubmit(data);
    else if (event == FfuDrain) FfuVkPoll(true);
}
FFU_EXPORT void* FFU_CALL ffu_vulkan_create() { return FfuVkPresenterCreate(); }
FFU_EXPORT void FFU_CALL ffu_vulkan_release(void* presenter) { FfuVkPresenterRelease(presenter); }
FFU_EXPORT int FFU_CALL ffu_vulkan_error(void* presenter) { return FfuVkPresenterError(presenter); }
FFU_EXPORT void FFU_CALL ffu_vulkan_cancel(void* packet) { FfuVkCancel(packet); }
FFU_EXPORT int FFU_CALL ffu_vulkan_poll() { FfuVkPoll(false); return FfuVkPendingCount(); }
// Entry points of other renderers, kept so that the managed declarations resolve.
FFU_EXPORT void* FFU_CALL ffu_d3d11_acquire_device() { return nullptr; }
FFU_EXPORT void* FFU_CALL ffu_d3d11_create() { return nullptr; }
FFU_EXPORT void* FFU_CALL ffu_d3d11_create_output(void*, int, int) { return nullptr; }
FFU_EXPORT void FFU_CALL ffu_d3d11_release_output(void*) {}
FFU_EXPORT void FFU_CALL ffu_d3d11_release(void*) {}
FFU_EXPORT void* FFU_CALL ffu_d3d11_prepare(void*, const AVFrame*, void*) { return nullptr; }
FFU_EXPORT int FFU_CALL ffu_d3d11_error(void*) { return -1; }
FFU_EXPORT int FFU_CALL ffu_metal_prepare(const AVFrame*, FfuMetalPlanes*) { return 0; }
FFU_EXPORT void FFU_CALL ffu_packet_cancel(void*) {}
