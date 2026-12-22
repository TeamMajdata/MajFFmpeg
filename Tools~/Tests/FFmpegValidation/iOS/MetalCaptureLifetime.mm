// Run on Apple silicon with ASan/UBSan. The device Player checks Unity's
// render callback. Here we submit real Metal commands directly so that the
// capture owner can be destroyed at deterministic points in the GPU lifetime.
#include "MajVideoToolbox.mm"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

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

// A software codec reads the converted planes in place on the worker.
static void CheckMapping(PoolHandle pool, id<MTLDevice> device, id<MTLCommandQueue> queue) {
    auto description = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                          width:pool->width height:pool->height mipmapped:NO];
    description.storageMode = MTLStorageModeShared;
    auto image = [device newTextureWithDescriptor:description];
    // Bottom-first camera rows: the stored first half is the blue lower half of the picture.
    std::vector<uint32_t> colors(pool->width * pool->height, 0xffff0000u);
    std::fill_n(colors.begin(), colors.size() / 2, 0xff0000ffu);
    [image replaceRegion:MTLRegionMake2D(0, 0, pool->width, pool->height) mipmapLevel:0
               withBytes:colors.data() bytesPerRow:pool->width * 4];

    const uint8_t* y = nullptr;
    const uint8_t* uv = nullptr;
    int yStride = 0, uvStride = 0;
    auto token = ffu_vt_metal_reserve(&pool, (__bridge void*)image, 1);
    assert(ffu_vt_metal_wait(token) == GpuPending);
    assert(ffu_vt_metal_map(token, &y, &yStride, &uv, &uvStride) == GpuPending);
    auto command = [queue commandBuffer];
    Convert(Find(token, true), command);
    [command commit];
    int status = GpuPending;
    for (int attempt = 0; attempt < 250 && status == GpuPending; ++attempt) status = ffu_vt_metal_wait(token);
    assert(status == 0);
    assert(ffu_vt_metal_map(token, &y, &yStride, &uv, &uvStride) == 0);
    assert(yStride >= pool->width && uvStride >= pool->width);
    auto near = [](int actual, int expected) { return std::abs(actual - expected) <= 1; };
    for (int row : {0, pool->height / 2 - 4, pool->height / 2 + 4, pool->height - 1}) {
        // Limited-range BT.709: red is 63/102/240, blue is 32/240/118.
        const bool red = row < pool->height / 2;
        for (int x : {0, pool->width - 2}) {
            const auto* chroma = uv + row / 2 * uvStride + x;
            assert(near(y[row * yStride + x], red ? 63 : 32));
            assert(near(chroma[0], red ? 102 : 240) && near(chroma[1], red ? 240 : 118));
        }
    }
    assert(ffu_vt_metal_unmap(token) == 0);
    ffu_vt_metal_release(token);
    assert(ffu_vt_metal_wait(token) == InvalidInput);
    assert(ffu_vt_metal_map(token, &y, &yStride, &uv, &uvStride) == InvalidInput);
    assert(ffu_vt_metal_unmap(token) == InvalidInput);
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
        CheckMapping(pool, device, queue);
        CheckStream(pool, input, queue, false);
        CheckStream(pool, input, queue, true);
        puts("PASS: stale events, saturation, GPU retirement, mapped planes, 360 hardware frames, drain and PTS gaps");
    }
}
