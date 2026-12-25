#include "OpenHarmonyCodec.h"
#include "OpenHarmonyLog.h"
#include "OpenHarmonyVulkan.h"
#include "VulkanExternalImage.h"
#include <multimedia/player_framework/native_avbuffer.h>
#include <native_buffer/native_buffer.h>
#include <native_image/native_image.h>
#include <native_window/external_window.h>
#include <native_window/graphic_error_code.h>
#include <poll.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_oh.h>
}

namespace {
using Clock = std::chrono::steady_clock;
enum Error { SurfaceFailure = -3001, DeviceFailure = -3002, InvalidFrame = -3003, CaptureTimeout = -3004,
    ImageFailure = -3005, VulkanUnavailable = -3006, InvalidSize = -3007, UnsupportedColor = -3008,
    FenceTimeout = -3009, SharedFrame = -3010 };
// Vulkan's extension errors are about -1000000000, so only this range is ours.
bool IsBridgeError(int error) { return error <= SurfaceFailure && error >= SharedFrame; }
std::atomic<int> lastError{0};
std::mutex supportMutex;
FfuOhosVulkanSupport support; // of the current graphics device
bool supported = false;

// The listener runs on a system thread and must not call back into the image.
// One process-wide signal needs no session pointer, so a late callback can never
// touch a destroyed session. It is intentionally never destroyed.
struct FrameSignal {
    std::mutex mutex;
    std::condition_variable arrived;
    uint64_t count = 0;
};
FrameSignal& Signal() { static auto* signal = new FrameSignal(); return *signal; }
void OnFrameAvailable(void*) {
    auto& signal = Signal();
    { std::lock_guard<std::mutex> lock(signal.mutex); ++signal.count; }
    signal.arrived.notify_all();
}
uint64_t ArrivedFrames() {
    auto& signal = Signal();
    std::lock_guard<std::mutex> lock(signal.mutex);
    return signal.count;
}
// A short upper bound keeps capture working if a listener call gets lost.
void WaitForFrame(uint64_t seen, Clock::time_point deadline) {
    auto& signal = Signal();
    std::unique_lock<std::mutex> lock(signal.mutex);
    signal.arrived.wait_until(lock, std::min(deadline, Clock::now() + std::chrono::milliseconds(5)),
        [&signal, seen] { return signal.count != seen; });
}

struct Session {
    std::atomic<int> references{1};
    std::atomic<int> error{0};
    std::atomic<int> heldImages{0};
    std::mutex captures; // one capture or flush at a time
    std::mutex api; // OH_NativeImage functions are not thread safe; never held while waiting
    OH_NativeImage* image = nullptr;
    OHNativeWindow* window = nullptr; // owned by image
    uint64_t captured = 0;
    bool timeoutLogged = false;
    void Retain() { ++references; }
    void Release() { if (--references == 0) delete this; }
    ~Session() {
        if (!image) return;
        OH_NativeImage_UnsetOnFrameAvailableListener(image);
        OH_NativeImage_Destroy(&image);
    }
};
void FreeDevice(AVHWDeviceContext* device) { static_cast<Session*>(device->user_opaque)->Release(); }
int Fail(Session* session, int error) { if (session) session->error = error; lastError = error; return error; }

// Closes fence. The buffer goes back to the queue of the decoder.
void ReturnBuffer(Session& session, OHNativeWindowBuffer* buffer, int fence) {
    std::lock_guard<std::mutex> lock(session.api);
    OH_NativeImage_ReleaseNativeWindowBuffer(session.image, buffer, fence);
}
bool AcquireBuffer(Session& session, OHNativeWindowBuffer*& buffer, int& fence) {
    std::lock_guard<std::mutex> lock(session.api);
    buffer = nullptr; fence = -1;
    return OH_NativeImage_AcquireNativeWindowBuffer(session.image, &buffer, &fence) == NATIVE_ERROR_OK && buffer;
}
int QueueSize(Session& session) {
    std::lock_guard<std::mutex> lock(session.api);
    int32_t size = -1;
    OH_NativeWindow_NativeWindowHandleOpt(session.window, GET_BUFFERQUEUE_SIZE, &size);
    return size;
}
void Drain(Session& session) {
    // Bounded: images that are held for presentation are not in the queue.
    for (int i = 0; i < 64; ++i) {
        OHNativeWindowBuffer* buffer = nullptr; int fence = -1;
        if (!AcquireBuffer(session, buffer, fence)) return;
        ReturnBuffer(session, buffer, fence);
    }
}
bool AcquireNewest(Session& session, OHNativeWindowBuffer*& buffer, int& fence) {
    if (!AcquireBuffer(session, buffer, fence)) return false;
    OHNativeWindowBuffer* newer = nullptr; int newerFence = -1;
    while (AcquireBuffer(session, newer, newerFence)) {
        ReturnBuffer(session, buffer, fence);
        buffer = newer; fence = newerFence;
    }
    return true;
}
// The decode worker may block briefly; the render thread never waits for the producer.
bool WaitForFence(int fence, Clock::time_point deadline) {
    if (fence < 0) return true;
    for (;;) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        pollfd descriptor{fence, POLLIN, 0};
        const int result = poll(&descriptor, 1, static_cast<int>(std::max<long long>(remaining, 0)));
        if (result > 0) return (descriptor.revents & (POLLERR | POLLNVAL)) == 0;
        if (result == 0 || errno != EINTR) return false;
    }
}

struct CapturedImage {
    std::atomic<int> references{1};
    Session* session = nullptr;
    OHNativeWindowBuffer* windowBuffer = nullptr;
    OH_NativeBuffer* buffer = nullptr; // referenced
    OH_NativeBuffer_Config config{};
    int width = 0, height = 0;
    AVColorSpace colorSpace = AVCOL_SPC_UNSPECIFIED;
    AVColorRange colorRange = AVCOL_RANGE_UNSPECIFIED;
    void Retain() { ++references; }
    void Release() { if (--references == 0) delete this; }
    ~CapturedImage() {
        // The GPU has finished or never started, so no release fence is needed.
        ReturnBuffer(*session, windowBuffer, -1);
        if (buffer) OH_NativeBuffer_Unreference(buffer);
        --session->heldImages;
        session->Release();
    }
};

bool SupportedColor(const AVFrame& frame) {
    // The conversion shader handles SDR only; the caller falls back otherwise.
    if (frame.color_trc == AVCOL_TRC_SMPTE2084 || frame.color_trc == AVCOL_TRC_ARIB_STD_B67) return false;
    if (frame.color_primaries == AVCOL_PRI_BT2020 || frame.color_primaries == AVCOL_PRI_SMPTE431 ||
        frame.color_primaries == AVCOL_PRI_SMPTE432) return false;
    return frame.colorspace == AVCOL_SPC_UNSPECIFIED || frame.colorspace == AVCOL_SPC_BT709 ||
        frame.colorspace == AVCOL_SPC_BT470BG || frame.colorspace == AVCOL_SPC_SMPTE170M;
}
int ValidateFrame(const AVFrame& frame) {
    if (frame.format != AV_PIX_FMT_OHCODEC || !frame.data[3] || !frame.buf[0] ||
        frame.width <= 0 || frame.height <= 0 || frame.width > 16384 || frame.height > 16384) return InvalidFrame;
    if (!SupportedColor(frame)) return UnsupportedColor;
    // Another reference would postpone the rendering beyond this call.
    if (av_buffer_get_ref_count(frame.buf[0]) != 1) return SharedFrame;
    return 0;
}
// FFmpeg renders an output buffer when its last reference goes away, unless the
// buffer carries the discard flag.
void ReleaseOutputBuffer(AVFrame& frame) {
    av_buffer_unref(&frame.buf[0]);
    frame.data[3] = nullptr;
}
CapturedImage* Wrap(Session& session, const AVFrame& frame, OHNativeWindowBuffer* windowBuffer) {
    auto* captured = new (std::nothrow) CapturedImage();
    if (!captured) { ReturnBuffer(session, windowBuffer, -1); Fail(&session, AVERROR(ENOMEM)); return nullptr; }
    captured->session = &session; session.Retain(); ++session.heldImages;
    captured->windowBuffer = windowBuffer;
    captured->width = frame.width; captured->height = frame.height;
    captured->colorSpace = frame.colorspace; captured->colorRange = frame.color_range;
    OH_NativeBuffer* buffer = nullptr;
    int result = OH_NativeBuffer_FromNativeWindowBuffer(windowBuffer, &buffer);
    if (!result && buffer) result = OH_NativeBuffer_Reference(buffer);
    if (result || !buffer) {
        FfuOhosLog("Output image has no native buffer, result %d", result);
        captured->Release(); Fail(&session, ImageFailure); return nullptr;
    }
    captured->buffer = buffer;
    OH_NativeBuffer_GetConfig(buffer, &captured->config);
    return captured;
}

int ImportBuffer(const std::shared_ptr<FfuVkContext>& context, CapturedImage* source, const FfuOhosVulkanSupport& device,
    VkExternalMemoryHandleTypeFlagBits handleType, FfuVkSample& sample) {
    static std::atomic<bool> logged{false};
    auto GetNativeBufferProperties = reinterpret_cast<PFN_vkGetNativeBufferPropertiesOHOS>(context->Proc("vkGetNativeBufferPropertiesOHOS"));
    if (!GetNativeBufferProperties) return VulkanUnavailable;
    VkNativeBufferFormatPropertiesOHOS format{}; format.sType = VK_STRUCTURE_TYPE_NATIVE_BUFFER_FORMAT_PROPERTIES_OHOS;
    VkNativeBufferPropertiesOHOS properties{}; properties.sType = VK_STRUCTURE_TYPE_NATIVE_BUFFER_PROPERTIES_OHOS;
    properties.pNext = &format;
    const VkResult result = GetNativeBufferProperties(context->instance.device, source->buffer, &properties);
    if (!logged.exchange(true))
        FfuOhosLog("First native buffer on the Vulkan device: result %d, format %d, external format 0x%llx, features 0x%x, "
            "YCbCr model %d, range %d, size %llu, memory types 0x%x, handle type 0x%x", result, format.format,
            static_cast<unsigned long long>(format.externalFormat), format.formatFeatures, format.suggestedYcbcrModel,
            format.suggestedYcbcrRange, static_cast<unsigned long long>(properties.allocationSize), properties.memoryTypeBits, handleType);
    if (result != VK_SUCCESS) return result;
    if (!(format.formatFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) return VulkanUnavailable;
    // Same rule as on Android: an sRGB view would decode the gamma twice.
    if (format.format == VK_FORMAT_R8G8B8A8_SRGB || format.format == VK_FORMAT_B8G8R8A8_SRGB) return UnsupportedColor;
    if (source->config.width < source->width || source->config.height < source->height) return InvalidSize;
    VkExternalFormatOHOS externalFormat{}; externalFormat.sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_OHOS;
    externalFormat.externalFormat = format.externalFormat;
    VkImportNativeBufferInfoOHOS imported{}; imported.sType = VK_STRUCTURE_TYPE_IMPORT_NATIVE_BUFFER_INFO_OHOS;
    imported.buffer = source->buffer;
    FfuVkExternalImageInfo info;
    info.width = static_cast<uint32_t>(source->config.width); info.height = static_cast<uint32_t>(source->config.height);
    info.format = format.format; info.externalFormat = format.externalFormat; info.externalFormatInfo = &externalFormat;
    info.formatFeatures = format.formatFeatures; info.components = format.samplerYcbcrConversionComponents;
    info.ycbcrModel = format.suggestedYcbcrModel; info.ycbcrRange = format.suggestedYcbcrRange;
    info.xChromaOffset = format.suggestedXChromaOffset; info.yChromaOffset = format.suggestedYChromaOffset;
    info.handleType = handleType; info.importInfo = &imported;
    info.allocationSize = properties.allocationSize; info.memoryTypeBits = properties.memoryTypeBits;
    info.colorSpace = source->colorSpace; info.colorRange = source->colorRange;
    auto resource = std::make_shared<FfuVkExternalImage>(); resource->context = context;
    resource->source = source; source->Retain();
    resource->releaseSource = [](void* image) { static_cast<CapturedImage*>(image)->Release(); };
    const int created = resource->Create(info, sample, VulkanUnavailable);
    if (created) return created;
    sample.width = source->width; sample.height = source->height;
    sample.foreignQueue = device.producerQueueFamily;
    // Decoder buffers are padded on the right and at the bottom only.
    sample.uvScaleOffset[0] = static_cast<float>(source->width) / source->config.width;
    sample.uvScaleOffset[1] = static_cast<float>(source->height) / source->config.height;
    sample.owner = resource;
    sample.context = context;
    return 0;
}
int Import(const std::shared_ptr<FfuVkContext>& context, CapturedImage* source, FfuVkSample& sample) {
    std::lock_guard<std::recursive_mutex> lock(context->resources);
    if (!context->active) return VulkanUnavailable;
    FfuOhosVulkanSupport device;
    {
        std::lock_guard<std::mutex> guard(supportMutex);
        if (!supported) return VulkanUnavailable;
        device = support;
    }
    const int error = ImportBuffer(context, source, device, device.handleTypes[0], sample);
    if (error == 0 || IsBridgeError(error)) return error; // independent of the handle type
    const int retry = ImportBuffer(context, source, device, device.handleTypes[1], sample);
    FfuOhosLog("Native buffer import with handle type 0x%x failed with %d, with 0x%x: %d", device.handleTypes[0], error, device.handleTypes[1], retry);
    if (retry) return error;
    std::lock_guard<std::mutex> guard(supportMutex);
    std::swap(support.handleTypes[0], support.handleTypes[1]);
    return 0;
}
} // namespace

int FfuOhosInitialize() {
    const auto context = FfuVkCurrent();
    std::lock_guard<std::mutex> lock(supportMutex);
    supported = false;
    if (!context) return 100;
    support = FfuOhosVulkanQuery(*context);
    supported = support.status == 0;
    return support.status;
}
FFU_EXPORT int FFU_CALL ffu_ohos_is_available() {
    std::lock_guard<std::mutex> lock(supportMutex);
    return supported ? 1 : 0;
}
FFU_EXPORT void* FFU_CALL ffu_ohos_create(int width, int height) {
    if (!ffu_ohos_is_available()) { Fail(nullptr, VulkanUnavailable); return nullptr; }
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) { Fail(nullptr, InvalidFrame); return nullptr; }
    auto* session = new (std::nothrow) Session();
    if (!session) { Fail(nullptr, AVERROR(ENOMEM)); return nullptr; }
    session->image = OH_ConsumerSurface_Create();
    int result = session->image ? 0 : SurfaceFailure;
    // The consumer's usage joins the usage that the decoder requests.
    if (!result) result = OH_ConsumerSurface_SetDefaultUsage(session->image, NATIVEBUFFER_USAGE_HW_TEXTURE);
    // The buffer queue refuses to work without a listener.
    if (!result) result = OH_NativeImage_SetOnFrameAvailableListener(session->image, {nullptr, OnFrameAvailable});
    if (!result) session->window = OH_NativeImage_AcquireNativeWindow(session->image);
    FfuOhosLog("Decoder output surface for %dx%d: %s, result %d", width, height, session->window ? "created" : "FAILED", result);
    if (!session->window) { Fail(nullptr, SurfaceFailure); session->Release(); return nullptr; }
    lastError = 0;
    return session;
}
FFU_EXPORT AVBufferRef* FFU_CALL ffu_ohos_device(void* pointer) {
    auto* session = static_cast<Session*>(pointer);
    if (!session) return nullptr;
    AVBufferRef* reference = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_OHCODEC);
    if (!reference) {
        FfuOhosLog("The FFmpeg libraries have no OHCodec device support");
        Fail(session, DeviceFailure); return nullptr;
    }
    auto* device = reinterpret_cast<AVHWDeviceContext*>(reference->data);
    static_cast<AVOHCodecDeviceContext*>(device->hwctx)->native_window = session->window;
    device->free = FreeDevice; device->user_opaque = session; session->Retain();
    const int result = av_hwdevice_ctx_init(reference);
    if (result < 0) { Fail(session, result); av_buffer_unref(&reference); return nullptr; }
    return reference;
}
FFU_EXPORT int FFU_CALL ffu_ohos_discard(const AVFrame* frame) {
    if (!frame || frame->format != AV_PIX_FMT_OHCODEC || !frame->data[3]) return InvalidFrame;
    auto* buffer = reinterpret_cast<OH_AVBuffer*>(frame->data[3]);
    OH_AVCodecBufferAttr attributes{};
    // Without readable attributes FFmpeg frees the buffer and does not render it.
    int result = OH_AVBuffer_GetBufferAttr(buffer, &attributes);
    if (result != AV_ERR_OK) return 0;
    attributes.flags |= AVCODEC_BUFFER_FLAGS_DISCARD;
    result = OH_AVBuffer_SetBufferAttr(buffer, &attributes);
    if (result == AV_ERR_OK) return 0;
    // The buffer will be rendered; the next capture drops its image.
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) FfuOhosLog("Output buffers cannot be marked as discarded, result %d", result);
    return ImageFailure;
}
FFU_EXPORT void* FFU_CALL ffu_ohos_capture(void* pointer, AVFrame* frame, int timeoutMs) {
    auto* session = static_cast<Session*>(pointer);
    if (!session || !frame) { Fail(session, InvalidFrame); return nullptr; }
    std::lock_guard<std::mutex> lock(session->captures);
    const int invalid = ValidateFrame(*frame);
    if (invalid) {
        ffu_ohos_discard(frame);
        ReleaseOutputBuffer(*frame);
        Fail(session, invalid); return nullptr;
    }
    // libavcodec drops frames by itself and thereby renders them: the frames of
    // packets with the discard flag (an MP4 edit list before the first visible
    // picture) and the frame it holds back when it flushes. Up to API 13 an image
    // carries no public identity that the decoder side knows as well, so older
    // images leave the queue first and the newest one that arrives belongs to
    // this frame. A dropped image that is still on its way here is mistaken for
    // it. That shifts pictures by one frame at the start of such a stream. It
    // ends at the first capture after a pause, because all images have arrived
    // then: the presentation queue holds three frames, so the worker soon waits.
    Drain(*session);
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(1, std::min(timeoutMs, 500)));
    ReleaseOutputBuffer(*frame);
    OHNativeWindowBuffer* buffer = nullptr; int fence = -1;
    for (;;) {
        const uint64_t seen = ArrivedFrames();
        if (AcquireNewest(*session, buffer, fence)) break;
        if (Clock::now() >= deadline) {
            if (!session->timeoutLogged) {
                session->timeoutLogged = true;
                FfuOhosLog("No decoder image within %d ms after %llu images: %d images are held for presentation, queue size %d, %llu callbacks",
                    timeoutMs, static_cast<unsigned long long>(session->captured), session->heldImages.load(), QueueSize(*session),
                    static_cast<unsigned long long>(seen));
            }
            Fail(session, CaptureTimeout); return nullptr;
        }
        WaitForFrame(seen, deadline);
    }
    const bool fenced = fence >= 0;
    if (!WaitForFence(fence, deadline)) {
        FfuOhosLog("The decoder did not finish an output image in time");
        ReturnBuffer(*session, buffer, fence); // closes the fence
        Fail(session, FenceTimeout); return nullptr;
    }
    if (fenced) close(fence);
    auto* captured = Wrap(*session, *frame, buffer);
    if (!captured) return nullptr;
    if (session->captured++ == 0) {
        FfuOhosLog("First decoder image: frame %dx%d, buffer %dx%d, format %d, stride %d, usage 0x%x, fence %s, queue size %d",
            frame->width, frame->height, captured->config.width, captured->config.height, captured->config.format,
            captured->config.stride, captured->config.usage, fenced ? "yes" : "no", QueueSize(*session));
    }
    session->error = 0;
    return captured;
}
FFU_EXPORT void FFU_CALL ffu_ohos_flush(void* pointer) {
    auto* session = static_cast<Session*>(pointer);
    if (!session) return;
    std::lock_guard<std::mutex> lock(session->captures);
    Drain(*session);
    session->error = 0;
}
FFU_EXPORT void FFU_CALL ffu_ohos_image_release(void* pointer) { if (pointer) static_cast<CapturedImage*>(pointer)->Release(); }
FFU_EXPORT void FFU_CALL ffu_ohos_release(void* pointer) { if (pointer) static_cast<Session*>(pointer)->Release(); }
FFU_EXPORT int FFU_CALL ffu_ohos_error(void* pointer) { return pointer ? static_cast<Session*>(pointer)->error.load() : lastError.load(); }
FFU_EXPORT void* FFU_CALL ffu_ohos_prepare(void* presenter, void* pointer, void* unityTexture) {
    auto* source = static_cast<CapturedImage*>(pointer);
    if (!source || !presenter || !unityTexture) return nullptr;
    const auto context = FfuVkCurrent();
    if (!context) { FfuVkPresenterSetError(presenter, VulkanUnavailable); return nullptr; }
    FfuVkSample sample{};
    const int error = Import(context, source, sample);
    if (error) { FfuVkPresenterSetError(presenter, error); return nullptr; }
    return FfuVkPrepare(presenter, sample, unityTexture, source->colorRange == AVCOL_RANGE_JPEG,
        source->colorSpace == AVCOL_SPC_BT709 || (source->colorSpace == AVCOL_SPC_UNSPECIFIED && source->height >= 720));
}
