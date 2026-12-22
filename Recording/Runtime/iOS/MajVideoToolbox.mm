// Unity compiles this file into UnityFramework with ARC. It deliberately uses
// only public Apple APIs. The FFmpeg owner thread still owns AVIO and muxing.
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#import <Metal/Metal.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>

#if !__has_feature(objc_arc)
#error "MajVideoToolbox requires Objective-C ARC"
#endif

#define FFU_VT_API extern "C" __attribute__((visibility("default")))

namespace {
constexpr int InvalidInput = -1;
constexpr int NotHardware = -2;
constexpr int MissingConfiguration = -3;
constexpr int DroppedFrame = -4;
constexpr int PacketOverflow = -5;
constexpr int MetalFailure = -6;
// Positive results are reserved for recoverable submit states; OSStatus
// failures from VideoToolbox and CoreVideo use negative values.
constexpr int SurfaceBusy = 1;
constexpr int GpuPending = 2;
// The camera may have eight more GPU commands in flight while the worker
// hands earlier surfaces to VT. Never spend the entire pool on delayed frames.
constexpr int MaxInFlight = 8;
constexpr int MaxSurfaces = MaxInFlight + 8;

// An IOSurface-backed pool, rather than a permanent CVPixelBuffer per slot,
// lets the encoder retain images past EncodeFrame without racing the GPU.
NSDictionary* PixelAttributes(int width, int height) {
    return @{
        (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (id)kCVPixelBufferWidthKey: @(width),
        (id)kCVPixelBufferHeightKey: @(height),
        (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
        (id)kCVPixelBufferMetalCompatibilityKey: @YES
    };
}

CVReturn Acquire(CVPixelBufferPoolRef pool, CVPixelBufferRef* pixel) {
    if (!pool) return kCVReturnInvalidArgument;
    static NSDictionary* const limits = @{(id)kCVPixelBufferPoolAllocationThresholdKey: @(MaxSurfaces)};
    return CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(nullptr, pool,
        (__bridge CFDictionaryRef)limits, pixel);
}

// The hardware-only specification and the direct verification property
// arrived on iOS 17.4. Older systems can bind a listed hardware encoder by
// its public ID and verify the actual session ID, never by a name heuristic.
NSString* HardwareEncoderId(CMVideoCodecType codec) {
    CFArrayRef encoders = nullptr;
    if (VTCopyVideoEncoderList(nullptr, &encoders) != noErr || !encoders) return nil;
    NSArray* candidates = CFBridgingRelease(encoders);
    for (NSDictionary* item in candidates) {
        NSNumber* type = item[(id)kVTVideoEncoderList_CodecType];
        NSNumber* hardware = item[(id)kVTVideoEncoderList_IsHardwareAccelerated];
        NSString* identifier = item[(id)kVTVideoEncoderList_EncoderID];
        if (type.unsignedIntValue == codec && hardware.boolValue && identifier.length) return identifier;
    }
    return nil;
}

struct Encoder {
    VTCompressionSessionRef session = nullptr;
    int width, height, fps;
    bool hevc;
    // VT delivers decode-order samples on its own threads. With reordering
    // disabled these are also in display order. No callbacks enter IL2CPP.
    std::mutex gate;
    std::condition_variable outputReady;
    std::array<CMSampleBufferRef, MaxInFlight> samples{};
    unsigned head = 0, count = 0;
    int error = 0;
    int64_t submitted = 0, consumed = 0;
    explicit Encoder(int w, int h, int rate, bool h265) : width(w), height(h), fps(rate), hevc(h265) {}
    ~Encoder() {
        if (session) {
            VTCompressionSessionInvalidate(session);
            CFRelease(session);
        }
        for (auto sample : samples) if (sample) CFRelease(sample);
    }

    static void Output(void* context, void*, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
        auto& encoder = *static_cast<Encoder*>(context);
        std::lock_guard<std::mutex> lock(encoder.gate);
        // Wake the worker on both success and failure. It acquires this
        // lock only after the sample or the error has been published.
        encoder.outputReady.notify_one();
        if (encoder.error) return;
        if (status || (flags & kVTEncodeInfo_FrameDropped) || !sample || !CMSampleBufferDataIsReady(sample)) {
            encoder.error = status ? status : DroppedFrame;
            return;
        }
        if (encoder.count == encoder.samples.size()) {
            encoder.error = PacketOverflow;
            return;
        }
        CFRetain(sample);
        encoder.samples[(encoder.head + encoder.count++) % encoder.samples.size()] = sample;
    }

    int Open(int target, int maximum, bool constant, const char** stage) {
        *stage = "select hardware encoder";
        const auto codec = hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;
        NSDictionary* spec;
        NSString* identifier = nil;
        if (@available(iOS 17.4, macOS 13.0, *)) {
            spec = @{(id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder: @YES};
        } else {
            identifier = HardwareEncoderId(codec);
            if (!identifier) return NotHardware;
            spec = @{(id)kVTVideoEncoderSpecification_EncoderID: identifier};
        }
        *stage = "create hardware compression session";
        auto status = VTCompressionSessionCreate(nullptr, width, height,
            codec,
            (__bridge CFDictionaryRef)spec, (__bridge CFDictionaryRef)PixelAttributes(width, height),
            nullptr, Output, this, &session);
        if (status) return status;
        auto set = [&](CFStringRef key, id value, const char* name) {
            *stage = name;
            return VTSessionSetProperty(session, key, (__bridge CFTypeRef)value);
        };
        if ((status = set(kVTCompressionPropertyKey_RealTime, @YES, "real-time mode")) ||
            (status = set(kVTCompressionPropertyKey_AllowFrameReordering, @NO, "disable frame reordering")) ||
            (status = set(kVTCompressionPropertyKey_ExpectedFrameRate, @(fps), "frame rate")) ||
            (status = set(kVTCompressionPropertyKey_MaxKeyFrameInterval, @(2 * fps), "keyframe interval")) ||
            (status = set(kVTCompressionPropertyKey_ProfileLevel, hevc ? (id)kVTProfileLevel_HEVC_Main_AutoLevel
                : (id)kVTProfileLevel_H264_High_AutoLevel, "codec profile")) ||
            (status = set(kVTCompressionPropertyKey_ColorPrimaries, (id)kCVImageBufferColorPrimaries_ITU_R_709_2, "primaries")) ||
            (status = set(kVTCompressionPropertyKey_YCbCrMatrix, (id)kCVImageBufferYCbCrMatrix_ITU_R_709_2, "matrix")) ||
            (status = set(kVTCompressionPropertyKey_TransferFunction, (id)kCVImageBufferTransferFunction_sRGB, "transfer"))) {
            return status;
        }
        // Speed and the capacity hint are optional, unlike the requested rate control.
        set(kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, @YES, "speed");
        set(kVTCompressionPropertyKey_MaxFrameDelayCount, @2, "frame delay");
        if (@available(iOS 18.0, macOS 15.0, *)) {
            set(kVTCompressionPropertyKey_MaximumRealTimeFrameRate, @(fps), "maximum real-time frame rate");
        }
        if (constant) {
            if (@available(iOS 16.0, macOS 13.0, *)) {
                status = set(kVTCompressionPropertyKey_ConstantBitRate, @(target), "constant bitrate");
            } else {
                *stage = "constant bitrate requires iOS 16";
                return kVTPropertyNotSupportedErr;
            }
        } else {
            status = set(kVTCompressionPropertyKey_AverageBitRate, @(target), "average bitrate");
            if (!status) status = set(kVTCompressionPropertyKey_DataRateLimits, @[@(maximum / 8), @1], "one-second bitrate limit");
        }
        if (status) return status;
        *stage = "prepare encoder";
        status = VTCompressionSessionPrepareToEncodeFrames(session);
        if (status) return status;
        *stage = "verify hardware acceleration";
        CFTypeRef actual = nullptr;
        bool verified;
        if (@available(iOS 17.4, macOS 13.0, *)) {
            status = VTSessionCopyProperty(session, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
                                           nullptr, &actual);
            verified = actual && CFEqual(actual, kCFBooleanTrue);
        } else {
            status = VTSessionCopyProperty(session, kVTCompressionPropertyKey_EncoderID, nullptr, &actual);
            verified = actual && CFEqual(actual, (__bridge CFStringRef)identifier);
        }
        if (actual) CFRelease(actual);
        if (status || !verified) return status ? status : NotHardware;
        return 0;
    }

    int Send(CVPixelBufferRef pixel, int64_t index) {
        if (!pixel || CVPixelBufferGetWidth(pixel) != static_cast<size_t>(width) ||
            CVPixelBufferGetHeight(pixel) != static_cast<size_t>(height) ||
            CVPixelBufferGetPixelFormatType(pixel) != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) return InvalidInput;
        VTEncodeInfoFlags flags = 0;
        auto result = VTCompressionSessionEncodeFrame(session, pixel, CMTimeMake(index, fps), CMTimeMake(1, fps),
                                                       nullptr, nullptr, &flags);
        if (result) return result;
        if (flags & kVTEncodeInfo_FrameDropped) return DroppedFrame;
        ++submitted;
        // Keep the hardware pipeline full without forcing a full drain every
        // few frames. Only the worker waits for backpressure. Some codecs
        // ignore MaxFrameDelayCount, so force progress on an extended stall.
        if (submitted - consumed >= MaxInFlight) {
            std::unique_lock<std::mutex> lock(gate);
            if (outputReady.wait_for(lock, std::chrono::milliseconds(100), [&]{ return count || error; })) return error;
            lock.unlock();
            return Flush();
        }
        return 0;
    }

    int Flush() {
        auto result = VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
        if (result) return result;
        std::lock_guard<std::mutex> lock(gate);
        if (error) return error;
        return submitted == consumed + count ? 0 : DroppedFrame;
    }
};
} // namespace

FFU_VT_API Encoder* ffu_vt_open(int width, int height, int fps, int hevc, int target, int maximum,
                                int constant, int* error, const char** stage) {
    @autoreleasepool {
        *stage = "configuration";
        *error = InvalidInput;
        if (width <= 0 || height <= 0 || (width | height) & 1 || fps < 1 || fps > 240 ||
            target < 1000 || maximum < target) return nullptr;
        std::unique_ptr<Encoder> encoder(new (std::nothrow) Encoder(width, height, fps, hevc != 0));
        if (!encoder) return nullptr;
        *error = encoder->Open(target, maximum, constant != 0, stage);
        return *error ? nullptr : encoder.release();
    }
}

// Standalone CPU input only. The Metal camera path never maps the pixel planes.
FFU_VT_API int ffu_vt_send_nv12(Encoder* encoder, const uint8_t* y, int yStride,
                                const uint8_t* uv, int uvStride, int64_t index) {
    @autoreleasepool {
        if (!encoder || !y || !uv || yStride < encoder->width || uvStride < encoder->width) return InvalidInput;
        CVPixelBufferRef pixel = nullptr;
        auto result = Acquire(VTCompressionSessionGetPixelBufferPool(encoder->session), &pixel);
        if (result) return result;
        result = CVPixelBufferLockBaseAddress(pixel, 0);
        if (!result) {
            for (size_t plane = 0; plane < 2; ++plane) {
                auto* dst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixel, plane));
                const size_t pitch = CVPixelBufferGetBytesPerRowOfPlane(pixel, plane);
                const int rows = plane ? encoder->height / 2 : encoder->height;
                if (!dst || pitch < static_cast<size_t>(encoder->width) ||
                    CVPixelBufferGetHeightOfPlane(pixel, plane) < static_cast<size_t>(rows)) {
                    result = InvalidInput;
                    break;
                }
                for (int row = 0; row < rows; ++row) {
                    memcpy(dst + row * pitch, plane ? uv + row * uvStride : y + row * yStride, encoder->width);
                }
            }
            auto unlock = CVPixelBufferUnlockBaseAddress(pixel, 0);
            if (!result) result = unlock;
        }
        if (!result) result = encoder->Send(pixel, index);
        CFRelease(pixel);
        return result;
    }
}

FFU_VT_API int ffu_vt_flush(Encoder* encoder) {
    @autoreleasepool { return encoder->Flush(); }
}

// The owner calls peek, copies configuration if necessary and consumes the
// packet before peeking again. The retained sample owns all borrowed pointers.
FFU_VT_API int ffu_vt_peek(Encoder* encoder, int* size, int64_t* index, int* key,
                          const uint8_t** config, int* configSize) {
    @autoreleasepool {
        std::lock_guard<std::mutex> lock(encoder->gate);
        *size = 0;
        *config = nullptr;
        *configSize = 0;
        if (encoder->error || !encoder->count) return encoder->error;
        auto sample = encoder->samples[encoder->head];
        auto block = CMSampleBufferGetDataBuffer(sample);
        auto pts = CMSampleBufferGetPresentationTimeStamp(sample);
        if (!block || !CMTIME_IS_NUMERIC(pts) || CMSampleBufferGetNumSamples(sample) != 1) return InvalidInput;
        const size_t length = CMBlockBufferGetDataLength(block);
        if (!length || length > INT32_MAX) return InvalidInput;
        *size = static_cast<int>(length);
        *index = CMTimeConvertScale(pts, encoder->fps, kCMTimeRoundingMethod_Default).value;
        auto attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
        CFTypeRef notSync = nullptr;
        if (attachments && CFArrayGetCount(attachments)) {
            auto properties = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
            notSync = CFDictionaryGetValue(properties, kCMSampleAttachmentKey_NotSync);
        }
        *key = !(notSync && CFEqual(notSync, kCFBooleanTrue));
        if (!encoder->consumed) {
            auto description = CMSampleBufferGetFormatDescription(sample);
            if (!description || !*key) return MissingConfiguration;
            auto atoms = static_cast<CFDictionaryRef>(CMFormatDescriptionGetExtension(description,
                kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms));
            if (!atoms || CFGetTypeID(atoms) != CFDictionaryGetTypeID()) return MissingConfiguration;
            auto bytes = static_cast<CFDataRef>(CFDictionaryGetValue(atoms, encoder->hevc ? CFSTR("hvcC") : CFSTR("avcC")));
            if (!bytes || CFGetTypeID(bytes) != CFDataGetTypeID() || CFDataGetLength(bytes) <= 0 ||
                CFDataGetLength(bytes) > 1048576) return MissingConfiguration;
            *config = CFDataGetBytePtr(bytes);
            *configSize = static_cast<int>(CFDataGetLength(bytes));
        }
        return 0;
    }
}

FFU_VT_API int ffu_vt_read(Encoder* encoder, uint8_t* destination, int size) {
    @autoreleasepool {
        std::lock_guard<std::mutex> lock(encoder->gate);
        if (!encoder->count || !destination || size <= 0) return InvalidInput;
        auto& sample = encoder->samples[encoder->head];
        auto block = CMSampleBufferGetDataBuffer(sample);
        if (CMBlockBufferGetDataLength(block) != static_cast<size_t>(size)) return InvalidInput;
        auto status = CMBlockBufferCopyDataBytes(block, 0, size, destination);
        CFRelease(sample);
        sample = nullptr;
        encoder->head = (encoder->head + 1) % encoder->samples.size();
        --encoder->count;
        ++encoder->consumed;
        return status;
    }
}

FFU_VT_API void ffu_vt_close(Encoder* encoder) {
    @autoreleasepool { delete encoder; }
}

// The renderer hands us a resolved Metal texture. One GPU pass scales, flips
// and converts it directly into the IOSurface planes read by VideoToolbox, or
// by a software codec on the FFmpeg worker.
#include "Unity/IUnityGraphics.h"
#include "Unity/IUnityGraphicsMetal.h"

extern "C" void UnityRegisterPlugin(void (UNITY_INTERFACE_API *load)(IUnityInterfaces*),
                                    void (UNITY_INTERFACE_API *unload)());

namespace {
std::atomic<IUnityGraphicsMetalV2*> metal{nullptr};

void UNITY_INTERFACE_API Load(IUnityInterfaces* interfaces) {
    metal.store(interfaces->Get<IUnityGraphicsMetalV2>());
}

void UNITY_INTERFACE_API Unload() {
    metal.store(nullptr);
}

constexpr const char* Conversion = R"msl(
#include <metal_stdlib>
using namespace metal;

float3 rgb(texture2d<float> src, uint2 p, float2 inverseSize, uint flags) {
    constexpr sampler filter(coord::normalized, address::clamp_to_edge, filter::linear);
    float2 uv = (float2(p) + 0.5f) * inverseSize;
    if (flags & 1u) uv.y = 1.f - uv.y;
    float3 c = saturate(src.sample(filter, uv, level(0)).rgb);
    if (flags & 2u) c = select(12.92f * c, 1.055f * powr(c, float3(1.f / 2.4f)) - 0.055f, c > 0.0031308f);
    return c;
}

kernel void capture(texture2d<float> src [[texture(0)]],
                    texture2d<float, access::write> y [[texture(1)]],
                    texture2d<float, access::write> uv [[texture(2)]],
                    constant uint& flags [[buffer(0)]], uint2 block [[thread_position_in_grid]]) {
    if (block.x >= uv.get_width() || block.y >= uv.get_height()) return;
    const float2 inverseSize = 1.f / float2(y.get_width(), y.get_height());
    float3 average = 0;
    for (uint i = 0; i < 4; ++i) {
        uint2 p = 2 * block + uint2(i & 1u, i >> 1);
        float3 c = rgb(src, p, inverseSize, flags);
        float luma = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
        y.write(float4((16.f + 219.f * luma) / 255.f), p);
        average += c * 0.25f;
    }
    float luma = dot(average, float3(0.2126f, 0.7152f, 0.0722f));
    float2 chroma = (average.br - luma) / float2(1.8556f, 1.5748f);
    uv.write(float4((128.f + 224.f * chroma) / 255.f, 0, 1), block);
}
)msl";

struct SurfacePool {
    id<MTLComputePipelineState> pipeline = nil;
    CVPixelBufferPoolRef pixels = nullptr;
    CVMetalTextureCacheRef cache = nullptr;
    int width, height;
    SurfacePool(int w, int h) : width(w), height(h) {}
    ~SurfacePool() {
        if (cache) CFRelease(cache);
        if (pixels) CFRelease(pixels);
    }

    int Open(id<MTLDevice> device) {
        if (!device) return MetalFailure;
        NSError* error = nil;
        auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:Conversion] options:nil error:&error];
        auto function = [library newFunctionWithName:@"capture"];
        if (!function) return MetalFailure;
        pipeline = [device newComputePipelineStateWithFunction:function error:&error];
        if (!pipeline) return MetalFailure;
        auto status = CVMetalTextureCacheCreate(nullptr, nullptr, device, nullptr, &cache);
        if (status) return status;
        return CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)PixelAttributes(width, height), &pixels);
    }
};

// Each outstanding render event has an independent lease. Unity can discard
// a command list on shutdown or execute it after cancellation, so event data
// is a generation number, never a pointer into a disposed recording.
struct MetalFrame {
    std::shared_ptr<SurfacePool> pool;
    id<MTLTexture> source = nil;
    CVPixelBufferRef pixel = nullptr;
    CVMetalTextureRef luma = nullptr, chroma = nullptr;
    uint32_t flags;
    std::mutex gate;
    std::condition_variable ready;
    bool finished = false;
    int status = 0;
    explicit MetalFrame(std::shared_ptr<SurfacePool> owner) : pool(std::move(owner)) {}
    ~MetalFrame() {
        if (luma) CFRelease(luma);
        if (chroma) CFRelease(chroma);
        if (pixel) CFRelease(pixel);
    }

    int Prepare() {
        auto result = Acquire(pool->pixels, &pixel);
        if (result == kCVReturnWouldExceedAllocationThreshold) {
            CVMetalTextureCacheFlush(pool->cache, 0);
            result = Acquire(pool->pixels, &pixel);
        }
        if (result) return result;
        static NSDictionary* const usage = @{(id)kCVMetalTextureUsage: @(MTLTextureUsageShaderWrite)};
        auto attributes = (__bridge CFDictionaryRef)usage;
        result = CVMetalTextureCacheCreateTextureFromImage(nullptr, pool->cache, pixel, attributes,
            MTLPixelFormatR8Unorm, pool->width, pool->height, 0, &luma);
        if (result) return result;
        result = CVMetalTextureCacheCreateTextureFromImage(nullptr, pool->cache, pixel, attributes,
            MTLPixelFormatRG8Unorm, pool->width / 2, pool->height / 2, 1, &chroma);
        if (result) return result;
        return CVMetalTextureGetTexture(luma) && CVMetalTextureGetTexture(chroma) ? 0 : MetalFailure;
    }

    void Finish(int result) {
        std::lock_guard<std::mutex> lock(gate);
        finished = true;
        status = result;
        ready.notify_one();
    }

    // Zero once the planes hold the converted image. The short timeout lets
    // the caller observe cancellation while a command is still pending.
    int Wait() {
        std::unique_lock<std::mutex> lock(gate);
        if (!ready.wait_for(lock, std::chrono::milliseconds(20), [&]{ return finished; })) return GpuPending;
        return status == kCVReturnWouldExceedAllocationThreshold ? SurfaceBusy : status;
    }
};

using PoolHandle = std::shared_ptr<SurfacePool>;
using FrameHandle = std::shared_ptr<MetalFrame>;
struct Pending {
    uintptr_t id = 0;
    FrameHandle frame;
    bool scheduled = false;
};

// Bounded across cameras as well as by the managed 1..8 slot pool per camera.
std::mutex registryGate;
std::array<Pending, 64> registry;
uintptr_t nextId = 1;

FrameHandle Find(uintptr_t id, bool schedule) {
    std::lock_guard<std::mutex> lock(registryGate);
    auto& pending = registry[id % registry.size()];
    if (!id || pending.id != id || (schedule && pending.scheduled)) return {};
    if (schedule) pending.scheduled = true;
    return pending.frame;
}

void Convert(const FrameHandle& frame, id<MTLCommandBuffer> command) {
    if (!command || !frame->source || frame->source.device != command.device ||
        frame->source.framebufferOnly || frame->source.textureType != MTLTextureType2D) {
        frame->Finish(MetalFailure);
        return;
    }
    int status = frame->Prepare();
    if (status) {
        frame->Finish(status);
        return;
    }
    auto compute = [command computeCommandEncoder];
    if (!compute) {
        frame->Finish(MetalFailure);
        return;
    }
    compute.label = @"MajFFmpeg Metal to NV12";
    [compute setComputePipelineState:frame->pool->pipeline];
    [compute setTexture:frame->source atIndex:0];
    [compute setTexture:CVMetalTextureGetTexture(frame->luma) atIndex:1];
    [compute setTexture:CVMetalTextureGetTexture(frame->chroma) atIndex:2];
    [compute setBytes:&frame->flags length:sizeof(frame->flags) atIndex:0];
    [compute dispatchThreadgroups:MTLSizeMake((frame->pool->width + 15) / 16, (frame->pool->height + 15) / 16, 1)
            threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    [compute endEncoding];
    // Capture by value: both plane views and the source must survive even
    // if the managed worker is cancelled before the GPU retires this command.
    FrameHandle lease = frame;
    [command addCompletedHandler:^(id<MTLCommandBuffer> completed) {
        lease->Finish(completed.status == MTLCommandBufferStatusCompleted ? 0 : MetalFailure);
    }];
}

void UNITY_INTERFACE_API Render(int, void* data) {
    @autoreleasepool {
        auto frame = Find(reinterpret_cast<uintptr_t>(data), true);
        if (!frame) return;
        auto api = metal.load();
        if (!api) {
            frame->Finish(MetalFailure);
            return;
        }
        api->EndCurrentCommandEncoder();
        Convert(frame, api->CurrentCommandBuffer());
    }
}
} // namespace

FFU_VT_API PoolHandle* ffu_vt_metal_open(int width, int height, UnityRenderingEventAndData* callback, int* error) {
    @autoreleasepool {
        static dispatch_once_t once;
        dispatch_once(&once, ^{ UnityRegisterPlugin(Load, Unload); });
        auto api = metal.load();
        *error = MetalFailure;
        if (!api) return nullptr;
        auto pool = std::make_shared<SurfacePool>(width, height);
        *error = pool->Open(api->MetalDevice());
        if (*error) return nullptr;
        // Check actual IOSurface plane mapping before switching off readback.
        MetalFrame probe(pool);
        *error = probe.Prepare();
        if (*error) return nullptr;
        *callback = Render;
        return new (std::nothrow) PoolHandle(pool);
    }
}

FFU_VT_API uintptr_t ffu_vt_metal_reserve(PoolHandle* pool, void* texture, uint32_t flags) {
    if (!pool || !texture) return 0;
    std::lock_guard<std::mutex> lock(registryGate);
    for (size_t i = 0; i < registry.size(); ++i) {
        uintptr_t token = nextId++;
        auto& slot = registry[token % registry.size()];
        if (!token || slot.frame) continue;
        auto frame = std::make_shared<MetalFrame>(*pool);
        frame->source = (__bridge id<MTLTexture>)texture;
        frame->flags = flags;
        slot = {token, std::move(frame), false};
        return token;
    }
    return 0;
}

FFU_VT_API void ffu_vt_metal_release(uintptr_t id) {
    @autoreleasepool {
        FrameHandle lease;
        std::lock_guard<std::mutex> lock(registryGate);
        auto& slot = registry[id % registry.size()];
        if (slot.id != id) return;
        lease = std::move(slot.frame);
        slot.id = 0;
    }
}

FFU_VT_API void ffu_vt_metal_close(PoolHandle* pool) {
    @autoreleasepool { delete pool; }
}

// Only the FFmpeg worker waits. A delayed or discarded command cannot hang stop.
FFU_VT_API int ffu_vt_metal_wait(uintptr_t id) {
    @autoreleasepool {
        auto frame = Find(id, false);
        return frame ? frame->Wait() : InvalidInput;
    }
}

FFU_VT_API int ffu_vt_send_metal(Encoder* encoder, uintptr_t id, int64_t index) {
    @autoreleasepool {
        auto frame = Find(id, false);
        if (!frame) return InvalidInput;
        auto status = frame->Wait();
        return status ? status : encoder->Send(frame->pixel, index);
    }
}

// Software codecs read the converted planes in place on the FFmpeg worker. The
// ticket keeps the surface alive, so unmap before releasing the ticket.
FFU_VT_API int ffu_vt_metal_map(uintptr_t id, const uint8_t** y, int* yStride, const uint8_t** uv, int* uvStride) {
    @autoreleasepool {
        auto frame = Find(id, false);
        if (!frame) return InvalidInput;
        auto status = frame->Wait();
        if (status) return status;
        auto pixel = frame->pixel;
        status = CVPixelBufferLockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly);
        if (status) return status;
        *y = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixel, 0));
        *uv = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixel, 1));
        *yStride = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixel, 0));
        *uvStride = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixel, 1));
        if (*y && *uv) return 0;
        CVPixelBufferUnlockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly);
        return InvalidInput;
    }
}

FFU_VT_API int ffu_vt_metal_unmap(uintptr_t id) {
    @autoreleasepool {
        auto frame = Find(id, false);
        return frame ? CVPixelBufferUnlockBaseAddress(frame->pixel, kCVPixelBufferLock_ReadOnly) : InvalidInput;
    }
}
