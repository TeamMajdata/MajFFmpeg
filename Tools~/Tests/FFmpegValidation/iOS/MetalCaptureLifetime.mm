// Run on Apple silicon with ASan/UBSan. The device Player checks Unity's
// render callback. Here we submit real Metal commands directly so that the
// capture owner can be destroyed at deterministic points in the GPU lifetime.
#include "MajVideoToolbox.mm"
#include <cassert>
#include <cstdio>

extern "C" void UnityRegisterPlugin(void (*)(IUnityInterfaces*), void (*)()) {}

static void CheckRetirement(const PoolHandle& pool, id<MTLTexture> input, id<MTLCommandQueue> queue) {
    auto owner = pool;
    auto reserve = [&] { return ffu_vt_metal_reserve(&owner, (__bridge void*)input, 1); };
    std::array<uintptr_t, 64> tokens;
    for (auto& token : tokens) {
        token = reserve();
        assert(token);
    }
    assert(reserve() == 0);
    for (auto token : tokens) ffu_vt_metal_release(token);

    // A cancelled command must not consume or release a replacement in the same slot.
    auto current = reserve();
    for (auto token : tokens) {
        ffu_vt_metal_release(token);
        Render(0, reinterpret_cast<void*>(token));
        assert(!Find(token, false));
    }
    assert(Find(current, false));
    assert(ffu_vt_send_metal(nullptr, current, 0) == GpuPending);
    ffu_vt_metal_release(current);

    // Cancel between scheduling and commit. The command buffer must retain
    // all three textures until the GPU completion handler runs.
    for (int i = 0; i < 32; ++i) {
        auto token = reserve();
        auto command = [queue commandBuffer];
        Convert(Find(token, true), command);
        ffu_vt_metal_release(token);
        [command commit];
        [command waitUntilCompleted];
        assert(!Find(token, false));
        assert(command.status == MTLCommandBufferStatusCompleted);
    }
}

static void CheckStream(PoolHandle pool, id<MTLTexture> input, id<MTLCommandQueue> queue, bool hevc) {
    int status;
    const char* stage;
    auto encoder = ffu_vt_open(322, 192, 60, hevc, 1000000, 2000000, 0, &status, &stage);
    if (!encoder) fprintf(stderr, "Failed to %s (%d)\n", stage, status);
    assert(encoder);
    int written = 0;
    auto drain = [&] {
        for (;;) {
            int size = 0, key = 0, configSize = 0;
            int64_t pts = -1;
            const uint8_t* config = nullptr;
            assert(ffu_vt_peek(encoder, &size, &pts, &key, &config, &configSize) == 0);
            if (!size) break;
            assert(pts == (written < 90 ? written : written + 5));
            if (!written) assert(key && config && configSize > 0);
            std::unique_ptr<uint8_t[]> bytes(new uint8_t[size]);
            assert(ffu_vt_read(encoder, bytes.get(), size) == 0);
            ++written;
        }
    };
    for (int i = 0; i < 180; ++i) {
        @autoreleasepool {
            auto token = ffu_vt_metal_reserve(&pool, (__bridge void*)input, 1);
            assert(token);
            auto command = [queue commandBuffer];
            Convert(Find(token, true), command);
            [command commit];
            for (int attempt = 0; attempt < 250; ++attempt) {
                status = ffu_vt_send_metal(encoder, token, i < 90 ? i : i + 5);
                if (status != GpuPending) break;
            }
            assert(status == 0);
            ffu_vt_metal_release(token);
            drain();
        }
    }
    assert(ffu_vt_flush(encoder) == 0);
    drain();
    assert(written == 180);
    ffu_vt_close(encoder);
}

int main() {
    @autoreleasepool {
        auto device = MTLCreateSystemDefaultDevice();
        auto queue = [device newCommandQueue];
        auto pool = std::make_shared<SurfacePool>(322, 192);
        assert(pool->Open(device) == 0);
        auto description = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                              width:320 height:240 mipmapped:NO];
        auto input = [device newTextureWithDescriptor:description];
        assert(input && queue);
        CheckRetirement(pool, input, queue);
        CheckStream(pool, input, queue, false);
        CheckStream(pool, input, queue, true);
        puts("PASS: stale events, saturation, GPU retirement, 360 hardware frames, drain and PTS gaps");
    }
}
