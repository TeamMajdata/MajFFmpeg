// Host test of the complete OpenHarmony bridge. It compiles every source of the
// library against the NDK headers and replaces Unity, the system libraries and
// the Vulkan driver with the fakes below. It proves negotiation and ownership
// rules, not that the driver or decoder of a device behaves this way.
#include "../Bridge.cpp"
#include "../VulkanPortable.cpp"
#include "../OpenHarmony/OpenHarmonyPlatform.cpp"
#include "../OpenHarmony/OpenHarmonyVulkan.cpp"
#include "../OpenHarmony/OpenHarmonyCodec.cpp"
#include "../OpenHarmony/VulkanExternalImage.cpp"
#include <fcntl.h>
#include <cstdlib>
#include <deque>
#include <set>
#include <string>

#define REQUIRE(value) do { if (!(value)) { std::printf("FAIL line %d: %s\n", __LINE__, #value); std::exit(1); } } while (0)

// ---- System log. FFU_TEST_VERBOSE prints what a device would write. ----
extern "C" int OH_LOG_Print(LogType, LogLevel, unsigned int, const char* tag, const char* format, ...) {
    static const bool verbose = std::getenv("FFU_TEST_VERBOSE") != nullptr;
    REQUIRE(!std::strcmp(format, "%{public}s"));
    va_list arguments;
    va_start(arguments, format);
    if (verbose) std::printf("%s: %s\n", tag, va_arg(arguments, const char*));
    va_end(arguments);
    return 0;
}

// ---- Consumer surface and native buffers ----
struct NativeWindowBuffer { int id; int fence = -1; bool acquired = false; };
struct OH_NativeBuffer { int references = 0; };
struct NativeWindow { int unused; };
struct OH_NativeImage { OH_OnFrameAvailableListener listener{}; NativeWindow window{}; };
static std::mutex queueMutex;
static std::deque<NativeWindowBuffer*> queued;
static std::vector<int> returned;
static OH_NativeBuffer nativeBuffers[64];
static int nextBuffer = 0, liveImages = 0, bufferWidth = 1920, bufferHeight = 1088;
static bool listenerFails = false, conversionFails = false;
static OH_NativeImage* activeImage = nullptr;
static void Produce(int fence = -1) {
    auto* buffer = new NativeWindowBuffer{nextBuffer++, fence};
    { std::lock_guard<std::mutex> lock(queueMutex); queued.push_back(buffer); }
    if (activeImage && activeImage->listener.onFrameAvailable) activeImage->listener.onFrameAvailable(activeImage->listener.context);
}
extern "C" {
OH_NativeImage* OH_ConsumerSurface_Create(void) { ++liveImages; return activeImage = new OH_NativeImage(); }
void OH_NativeImage_Destroy(OH_NativeImage** image) {
    --liveImages;
    if (activeImage == *image) activeImage = nullptr;
    delete *image; *image = nullptr;
}
int32_t OH_ConsumerSurface_SetDefaultUsage(OH_NativeImage*, uint64_t usage) { REQUIRE(usage & NATIVEBUFFER_USAGE_HW_TEXTURE); return 0; }
int32_t OH_NativeImage_SetOnFrameAvailableListener(OH_NativeImage* image, OH_OnFrameAvailableListener listener) {
    if (listenerFails) return NATIVE_ERROR_INVALID_ARGUMENTS;
    image->listener = listener; return 0;
}
int32_t OH_NativeImage_UnsetOnFrameAvailableListener(OH_NativeImage* image) { image->listener = {}; return 0; }
OHNativeWindow* OH_NativeImage_AcquireNativeWindow(OH_NativeImage* image) { return &image->window; }
int32_t OH_NativeImage_AcquireNativeWindowBuffer(OH_NativeImage*, OHNativeWindowBuffer** buffer, int* fence) {
    std::lock_guard<std::mutex> lock(queueMutex);
    if (queued.empty()) return NATIVE_ERROR_NO_BUFFER;
    *buffer = queued.front(); queued.pop_front(); (*buffer)->acquired = true; *fence = (*buffer)->fence;
    return 0;
}
int32_t OH_NativeImage_ReleaseNativeWindowBuffer(OH_NativeImage* image, OHNativeWindowBuffer* buffer, int fence) {
    REQUIRE(image && buffer->acquired);
    if (fence >= 0) close(fence);
    std::lock_guard<std::mutex> lock(queueMutex);
    returned.push_back(buffer->id); delete buffer; return 0;
}
int32_t OH_NativeWindow_NativeWindowHandleOpt(OHNativeWindow*, int, ...) { return 0; }
int32_t OH_NativeBuffer_FromNativeWindowBuffer(OHNativeWindowBuffer* window, OH_NativeBuffer** buffer) {
    if (conversionFails) return -1;
    *buffer = &nativeBuffers[window->id % 64]; return 0;
}
int32_t OH_NativeBuffer_Reference(OH_NativeBuffer* buffer) { ++buffer->references; return 0; }
int32_t OH_NativeBuffer_Unreference(OH_NativeBuffer* buffer) { --buffer->references; return 0; }
void OH_NativeBuffer_GetConfig(OH_NativeBuffer*, OH_NativeBuffer_Config* config) { config->width = bufferWidth; config->height = bufferHeight; }
}

// ---- Decoder output buffers, released as FFmpeg's ohdec.c does ----
struct OH_AVBuffer { OH_AVCodecBufferAttr attributes{}; bool renders = true; int fence = -1; };
static int rendered = 0, freed = 0;
static bool attributesFail = false;
extern "C" {
OH_AVErrCode OH_AVBuffer_GetBufferAttr(OH_AVBuffer* buffer, OH_AVCodecBufferAttr* attributes) { *attributes = buffer->attributes; return AV_ERR_OK; }
OH_AVErrCode OH_AVBuffer_SetBufferAttr(OH_AVBuffer* buffer, const OH_AVCodecBufferAttr* attributes) {
    if (attributesFail) return AV_ERR_INVALID_VAL;
    buffer->attributes = *attributes; return AV_ERR_OK;
}
}
static void ReleaseDecoderBuffer(void*, uint8_t* data) {
    auto* buffer = reinterpret_cast<OH_AVBuffer*>(data);
    if (buffer->attributes.flags & AVCODEC_BUFFER_FLAGS_DISCARD) ++freed;
    else { ++rendered; if (buffer->renders) Produce(buffer->fence); }
    delete buffer;
}
static AVFrame* Frame(bool renders = true, int fence = -1) {
    auto* buffer = new OH_AVBuffer(); buffer->renders = renders; buffer->fence = fence;
    AVFrame* frame = av_frame_alloc();
    frame->format = AV_PIX_FMT_OHCODEC; frame->width = 1920; frame->height = 1080; frame->pts = 42;
    frame->buf[0] = av_buffer_create(reinterpret_cast<uint8_t*>(buffer), sizeof(*buffer), ReleaseDecoderBuffer, nullptr, 0);
    frame->data[3] = frame->buf[0]->data;
    return frame;
}

// ---- Vulkan driver ----
struct Driver {
    std::set<std::string> extensions{VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME, VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    uint32_t version = VK_API_VERSION_1_1;
    bool ycbcr = true, rejectAugmented = false, exposesImport = true;
    VkExternalMemoryHandleTypeFlags importable = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OHOS_NATIVE_BUFFER_BIT_OHOS;
    VkFormatFeatureFlags formatFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    VkResult fence = VK_NOT_READY;
    std::vector<std::string> enabled;
    bool ycbcrRequested = false;
    int createCalls = 0, importedObjects = 0, submissions = 0;
    uint32_t producerFamily = 0;
    VkSamplerYcbcrConversionCreateInfo conversion{};
    VkExternalMemoryHandleTypeFlags usedHandle = 0;
};
static Driver driver;
static VkDevice Device(uintptr_t value) { return reinterpret_cast<VkDevice>(value); }
template<class T> static T Object() { ++driver.importedObjects; return (T)(uintptr_t)0x1000; }
static VkResult VKAPI_CALL FakeEnumerate(VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties* values) {
    if (values) { uint32_t i = 0; for (const auto& name : driver.extensions) std::strcpy(values[i++].extensionName, name.c_str()); }
    *count = static_cast<uint32_t>(driver.extensions.size()); return VK_SUCCESS;
}
static void VKAPI_CALL FakeProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* value) { value->apiVersion = driver.version; std::strcpy(value->deviceName, "fake"); }
static void VKAPI_CALL FakeMemory(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* value) { value->memoryTypeCount = 1; }
static void VKAPI_CALL FakeQueues(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* value) {
    *count = 1;
    if (value) value->queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
}
static void VKAPI_CALL FakeFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures2* value) {
    static_cast<VkPhysicalDeviceSamplerYcbcrConversionFeatures*>(value->pNext)->samplerYcbcrConversion = driver.ycbcr;
}
static VkResult VKAPI_CALL FakeImageFormat(VkPhysicalDevice, const VkPhysicalDeviceImageFormatInfo2* info, VkImageFormatProperties2* value) {
    const auto type = static_cast<const VkPhysicalDeviceExternalImageFormatInfo*>(info->pNext)->handleType;
    if (!(driver.importable & type)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    static_cast<VkExternalImageFormatProperties*>(value->pNext)->externalMemoryProperties.externalMemoryFeatures = VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL FakeCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info, const VkAllocationCallbacks*, VkDevice* device) {
    static uintptr_t next = 100;
    ++driver.createCalls;
    if (driver.rejectAugmented && info->enabledExtensionCount > 1) return VK_ERROR_EXTENSION_NOT_PRESENT;
    driver.enabled.assign(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
    driver.ycbcrRequested = FindEngineYcbcr(info->pNext) == EngineYcbcr::Enabled;
    *device = Device(++next); return VK_SUCCESS;
}
static VkResult VKAPI_CALL FakeBufferProperties(VkDevice, const OH_NativeBuffer* buffer, VkNativeBufferPropertiesOHOS* value) {
    REQUIRE(buffer->references > 0);
    value->allocationSize = 4096; value->memoryTypeBits = 1;
    auto* format = static_cast<VkNativeBufferFormatPropertiesOHOS*>(value->pNext);
    format->externalFormat = 77; format->formatFeatures = driver.formatFeatures;
    format->suggestedYcbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601; format->suggestedYcbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;
    return VK_SUCCESS;
}
// The common queue layer creates objects as well; only imported ones are counted.
static VkResult VKAPI_CALL FakeCreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* image) {
    const auto* memory = static_cast<const VkExternalMemoryImageCreateInfo*>(info->pNext);
    if (!memory) return VK_SUCCESS;
    REQUIRE(info->format == VK_FORMAT_UNDEFINED && static_cast<const VkExternalFormatOHOS*>(memory->pNext)->externalFormat == 77);
    REQUIRE(info->extent.width == static_cast<uint32_t>(bufferWidth) && info->extent.height == static_cast<uint32_t>(bufferHeight));
    if (!(memory->handleTypes & driver.importable)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    driver.usedHandle = memory->handleTypes; *image = Object<VkImage>(); return VK_SUCCESS;
}
static VkResult VKAPI_CALL FakeAllocate(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* memory) {
    const auto* dedicated = static_cast<const VkMemoryDedicatedAllocateInfo*>(info->pNext);
    if (!dedicated) return VK_SUCCESS;
    REQUIRE(dedicated->image && static_cast<const VkImportNativeBufferInfoOHOS*>(dedicated->pNext)->buffer);
    *memory = Object<VkDeviceMemory>(); return VK_SUCCESS;
}
static void VKAPI_CALL FakeRequirements(VkDevice, VkImage, VkMemoryRequirements* value) { value->size = 4096; value->memoryTypeBits = 1; }
static VkResult VKAPI_CALL FakeConversion(VkDevice, const VkSamplerYcbcrConversionCreateInfo* info, const VkAllocationCallbacks*, VkSamplerYcbcrConversion* value) {
    driver.conversion = *info; *value = Object<VkSamplerYcbcrConversion>(); return VK_SUCCESS;
}
static VkResult VKAPI_CALL FakeSampler(VkDevice, const VkSamplerCreateInfo* info, const VkAllocationCallbacks*, VkSampler* value) {
    REQUIRE(info->pNext); *value = Object<VkSampler>(); return VK_SUCCESS;
}
static VkResult VKAPI_CALL FakeView(VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* value) {
    if (info->pNext) *value = Object<VkImageView>();
    return VK_SUCCESS;
}
template<class T> static void VKAPI_CALL FakeDestroy(VkDevice, T value, const VkAllocationCallbacks*) { if (value) --driver.importedObjects; }
static void VKAPI_CALL FakeBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t, const VkMemoryBarrier*,
    uint32_t, const VkBufferMemoryBarrier*, uint32_t count, const VkImageMemoryBarrier* barriers) {
    if (count == 2) driver.producerFamily = barriers[0].srcQueueFamilyIndex;
}
static VkResult VKAPI_CALL FakeSubmit(VkQueue, uint32_t, const VkSubmitInfo* info, VkFence) {
    REQUIRE(info->waitSemaphoreCount == 0);
    ++driver.submissions; return VK_SUCCESS;
}
static VkResult VKAPI_CALL FakeCreateFence(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* fence) { *fence = (VkFence)(uintptr_t)1; return VK_SUCCESS; }
static VkResult VKAPI_CALL FakeFenceStatus(VkDevice, VkFence) { return driver.fence; }
static VkResult VKAPI_CALL Succeed() { return VK_SUCCESS; }
static PFN_vkVoidFunction VKAPI_CALL FakeDeviceProc(VkDevice, const char* name) {
#define FUNCTION(text, function) if (!std::strcmp(name, text)) return reinterpret_cast<PFN_vkVoidFunction>(function)
    if (!driver.exposesImport && !std::strcmp(name, "vkGetNativeBufferPropertiesOHOS")) return nullptr;
    // Only the extension's names resolve, as with an engine on Vulkan 1.0.
    if (!std::strcmp(name, "vkCreateSamplerYcbcrConversion") || !std::strcmp(name, "vkDestroySamplerYcbcrConversion")) return nullptr;
    FUNCTION("vkCreateSamplerYcbcrConversionKHR", FakeConversion);
    FUNCTION("vkDestroySamplerYcbcrConversionKHR", FakeDestroy<VkSamplerYcbcrConversion>);
    FUNCTION("vkGetNativeBufferPropertiesOHOS", FakeBufferProperties);
    FUNCTION("vkCreateImage", FakeCreateImage); FUNCTION("vkDestroyImage", FakeDestroy<VkImage>);
    FUNCTION("vkGetImageMemoryRequirements", FakeRequirements);
    FUNCTION("vkAllocateMemory", FakeAllocate); FUNCTION("vkFreeMemory", FakeDestroy<VkDeviceMemory>);
    FUNCTION("vkCreateSampler", FakeSampler); FUNCTION("vkDestroySampler", FakeDestroy<VkSampler>);
    FUNCTION("vkCreateImageView", FakeView); FUNCTION("vkDestroyImageView", FakeDestroy<VkImageView>);
    FUNCTION("vkCmdPipelineBarrier", FakeBarrier); FUNCTION("vkQueueSubmit", FakeSubmit);
    FUNCTION("vkCreateFence", FakeCreateFence); FUNCTION("vkGetFenceStatus", FakeFenceStatus);
    // The remaining objects of the common layer stay null handles.
    return reinterpret_cast<PFN_vkVoidFunction>(Succeed);
}
static PFN_vkVoidFunction VKAPI_CALL FakeInstanceProc(VkInstance, const char* name) {
    FUNCTION("vkCreateDevice", FakeCreateDevice);
    FUNCTION("vkGetDeviceProcAddr", FakeDeviceProc);
    FUNCTION("vkEnumerateDeviceExtensionProperties", FakeEnumerate);
    FUNCTION("vkGetPhysicalDeviceProperties", FakeProperties);
    FUNCTION("vkGetPhysicalDeviceMemoryProperties", FakeMemory);
    FUNCTION("vkGetPhysicalDeviceQueueFamilyProperties", FakeQueues);
    FUNCTION("vkGetPhysicalDeviceFeatures2KHR", FakeFeatures);
    FUNCTION("vkGetPhysicalDeviceImageFormatProperties2", FakeImageFormat);
#undef FUNCTION
    return nullptr;
}

// ---- Engine ----
static UnityGfxRenderer renderer = kUnityGfxRendererNull;
static IUnityGraphicsDeviceEventCallback deviceEvent = nullptr;
static UnityVulkanInitCallback initialization = nullptr;
static VkDevice engineDevice = VK_NULL_HANDLE;
static IUnityGraphics unityGraphics;
static IUnityGraphicsVulkanV2 unityVulkan;
static IUnityInterfaces unityInterfaces;
static void LoadBridge() {
    unityGraphics.GetRenderer = [] { return renderer; };
    unityGraphics.RegisterDeviceEventCallback = [](IUnityGraphicsDeviceEventCallback callback) { deviceEvent = callback; };
    unityGraphics.UnregisterDeviceEventCallback = [](IUnityGraphicsDeviceEventCallback) { deviceEvent = nullptr; };
    unityGraphics.ReserveEventIDRange = [](int) { return 1000; };
    unityVulkan.InterceptInitialization = [](UnityVulkanInitCallback callback, void*) { initialization = callback; return true; };
    unityVulkan.ConfigureEvent = [](int, const UnityVulkanPluginEventConfig*) {};
    unityVulkan.Instance = [] {
        UnityVulkanInstance value{}; value.device = engineDevice; value.graphicsQueue = reinterpret_cast<VkQueue>(uintptr_t(1));
        value.getInstanceProcAddr = FakeInstanceProc; return value;
    };
    unityVulkan.AccessTexture = [](void*, const VkImageSubresource*, VkImageLayout, VkPipelineStageFlags, VkAccessFlags,
        UnityVulkanResourceAccessMode, UnityVulkanImage* image) {
        image->format = VK_FORMAT_R8G8B8A8_UNORM; image->usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT; image->extent = {1920, 1080, 1}; return true;
    };
    unityVulkan.AccessQueue = [](UnityRenderingEventAndData callback, int event, void* data, bool) { callback(event, data); };
    unityInterfaces.GetInterfaceSplit = [](unsigned long long high, unsigned long long low) -> IUnityInterface* {
        const auto id = GetUnityInterfaceGUID<IUnityGraphics>();
        if (high == id.m_GUIDHigh && low == id.m_GUIDLow) return &unityGraphics;
        const auto vulkan = GetUnityInterfaceGUID<IUnityGraphicsVulkanV2>();
        return high == vulkan.m_GUIDHigh && low == vulkan.m_GUIDLow ? &unityVulkan : nullptr;
    };
    UnityPluginLoad(&unityInterfaces);
}
// Creates the engine's device through the intercepted loader, or behind the
// bridge's back, and announces it. Returns the initialization status.
static int StartDevice(const void* features = nullptr, bool intercepted = true) {
    deviceEvent(kUnityGfxDeviceEventShutdown);
    const auto loader = intercepted ? initialization(FakeInstanceProc, nullptr) : FakeInstanceProc;
    const auto create = reinterpret_cast<PFN_vkCreateDevice>(loader(VK_NULL_HANDLE, "vkCreateDevice"));
    const char* const names[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info{}; info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO; info.pNext = features;
    info.enabledExtensionCount = 1; info.ppEnabledExtensionNames = names;
    REQUIRE(create(VK_NULL_HANDLE, &info, nullptr, &engineDevice) == VK_SUCCESS);
    REQUIRE(info.pNext == features && info.enabledExtensionCount == 1);
    renderer = kUnityGfxRendererVulkan;
    deviceEvent(kUnityGfxDeviceEventInitialize);
    REQUIRE(ffu_capabilities() == (ffu_initialization_status() ? 0 : 512));
    return ffu_initialization_status();
}
static bool Enabled(const char* name) { return std::find(driver.enabled.begin(), driver.enabled.end(), name) != driver.enabled.end(); }

static void TestNegotiation() {
    REQUIRE(ffu_abi_version() == 4 && ffu_capabilities() == 0 && deviceEvent && initialization);
    driver = Driver();
    REQUIRE(StartDevice() == 0 && driver.createCalls == 1 && driver.ycbcrRequested);
    REQUIRE(Enabled(VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME) && Enabled(VK_KHR_SWAPCHAIN_EXTENSION_NAME));
    REQUIRE(support.producerQueueFamily == VK_QUEUE_FAMILY_FOREIGN_EXT && support.handleTypes[0] == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OHOS_NATIVE_BUFFER_BIT_OHOS);

    driver = Driver(); driver.extensions.erase(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
    driver.importable = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS;
    REQUIRE(StartDevice() == 0 && support.producerQueueFamily == VK_QUEUE_FAMILY_EXTERNAL);
    REQUIRE(support.handleTypes[0] == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS);

    // A driver that also offers what VulkanPortable.cpp asks for on Linux.
    driver = Driver();
    for (const char* name : required) driver.extensions.insert(name);
    REQUIRE(StartDevice() == 0 && driver.createCalls == 1 && Enabled(VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME));
    std::set<std::string> unique(driver.enabled.begin(), driver.enabled.end());
    REQUIRE(unique.size() == driver.enabled.size());
    driver.extensions.erase(VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME);
    REQUIRE(StartDevice() == 500);

    driver = Driver(); driver.extensions.erase(VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME);
    REQUIRE(StartDevice() == 500 && driver.enabled.size() == 1 && !driver.ycbcrRequested);
    driver = Driver(); driver.version = VK_API_VERSION_1_0; // core 1.1 functionality without its extensions
    REQUIRE(StartDevice() == 500);
    driver = Driver(); driver.ycbcr = false;
    REQUIRE(StartDevice() == 501 && driver.enabled.size() == 1);
    VkPhysicalDeviceVulkan11Features features{}; features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    driver = Driver();
    REQUIRE(StartDevice(&features) == 501 && !features.samplerYcbcrConversion);
    features.samplerYcbcrConversion = VK_TRUE;
    REQUIRE(StartDevice(&features) == 0 && driver.ycbcrRequested);
    driver = Driver(); driver.rejectAugmented = true;
    REQUIRE(StartDevice() == 504 && driver.createCalls == 2 && driver.enabled.size() == 1);

    // A device that never passed through the bridge.
    driver = Driver();
    REQUIRE(StartDevice(nullptr, false) == 0);
    driver.exposesImport = false;
    REQUIRE(StartDevice(nullptr, false) == 502 && !ffu_ohos_is_available() && !ffu_ohos_create(1920, 1080));
    REQUIRE(ffu_ohos_error(nullptr) == VulkanUnavailable);

    deviceEvent(kUnityGfxDeviceEventShutdown); renderer = kUnityGfxRendererOpenGLES30;
    deviceEvent(kUnityGfxDeviceEventInitialize);
    REQUIRE(ffu_capabilities() == 0 && ffu_initialization_status() == 100);
}

// The frame lost its output buffer, so that freeing it renders nothing more.
static void ExpectConsumed(AVFrame* frame) {
    REQUIRE(!frame->buf[0] && !frame->data[3] && frame->width == 1920 && frame->pts == 42);
    const int before = rendered + freed;
    av_frame_free(&frame);
    REQUIRE(rendered + freed == before);
}
static void ResetCounters() { rendered = freed = 0; returned.clear(); }
static void TestCapture() {
    driver = Driver(); REQUIRE(StartDevice() == 0 && ffu_ohos_is_available());
    listenerFails = true;
    REQUIRE(!ffu_ohos_create(1920, 1080) && ffu_ohos_error(nullptr) == SurfaceFailure && liveImages == 0);
    listenerFails = false;
    void* session = ffu_ohos_create(1920, 1080); REQUIRE(session);

    // Each output is rendered exactly once and its image stays out of the queue.
    ResetCounters();
    AVFrame* frame = Frame();
    void* image = ffu_ohos_capture(session, frame, 500);
    REQUIRE(image && rendered == 1 && returned.empty()); ExpectConsumed(frame);
    ffu_ohos_image_release(image); REQUIRE(returned.size() == 1);

    // Images that libavcodec rendered before never replace the requested frame.
    ResetCounters(); Produce(); Produce(); const int expected = nextBuffer;
    frame = Frame(); image = ffu_ohos_capture(session, frame, 500);
    REQUIRE(image && static_cast<CapturedImage*>(image)->windowBuffer->id == expected && returned.size() == 2);
    ExpectConsumed(frame); ffu_ohos_image_release(image);

    // An image that arrives later than the call.
    ResetCounters(); frame = Frame(false);
    std::thread producer([] { std::this_thread::sleep_for(std::chrono::milliseconds(30)); Produce(); });
    image = ffu_ohos_capture(session, frame, 500); producer.join();
    REQUIRE(image); ExpectConsumed(frame); ffu_ohos_image_release(image);

    // Discarded outputs are never rendered. If marking fails, the image is dropped.
    ResetCounters(); frame = Frame(); REQUIRE(ffu_ohos_discard(frame) == 0); av_frame_free(&frame);
    REQUIRE(rendered == 0 && freed == 1 && queued.empty());
    attributesFail = true; frame = Frame(); REQUIRE(ffu_ohos_discard(frame) == ImageFailure); av_frame_free(&frame); attributesFail = false;
    ffu_ohos_flush(session); REQUIRE(queued.empty() && returned.size() == 1);

    // Every failure consumes the frame, too.
    ResetCounters(); frame = Frame(false);
    const auto start = Clock::now();
    REQUIRE(!ffu_ohos_capture(session, frame, 50) && ffu_ohos_error(session) == CaptureTimeout);
    REQUIRE(Clock::now() - start >= std::chrono::milliseconds(45)); ExpectConsumed(frame);
    ResetCounters(); frame = Frame(); frame->color_trc = AVCOL_TRC_SMPTE2084;
    REQUIRE(!ffu_ohos_capture(session, frame, 50) && ffu_ohos_error(session) == UnsupportedColor && rendered == 0 && freed == 1);
    ExpectConsumed(frame);
    frame = Frame(); AVFrame* clone = av_frame_clone(frame);
    REQUIRE(!ffu_ohos_capture(session, frame, 50) && ffu_ohos_error(session) == SharedFrame); ExpectConsumed(frame);
    av_frame_free(&clone); REQUIRE(rendered == 0 && freed == 2);
    conversionFails = true; frame = Frame();
    REQUIRE(!ffu_ohos_capture(session, frame, 50) && ffu_ohos_error(session) == ImageFailure); ExpectConsumed(frame);
    conversionFails = false;

    // The worker waits for the producer's fence, which is always closed.
    int fence[2]; REQUIRE(pipe(fence) == 0); ResetCounters(); frame = Frame(true, fence[0]);
    std::thread signal([&fence] { std::this_thread::sleep_for(std::chrono::milliseconds(30)); REQUIRE(write(fence[1], "x", 1) == 1); });
    image = ffu_ohos_capture(session, frame, 500); signal.join();
    REQUIRE(image && fcntl(fence[0], F_GETFD) == -1); ExpectConsumed(frame); ffu_ohos_image_release(image); close(fence[1]);
    REQUIRE(pipe(fence) == 0); ResetCounters(); frame = Frame(true, fence[0]);
    REQUIRE(!ffu_ohos_capture(session, frame, 30) && ffu_ohos_error(session) == FenceTimeout);
    REQUIRE(returned.size() == 1 && fcntl(fence[0], F_GETFD) == -1); ExpectConsumed(frame); close(fence[1]);

    // An image outlives its session.
    frame = Frame(); image = ffu_ohos_capture(session, frame, 500); ExpectConsumed(frame);
    ffu_ohos_release(session); REQUIRE(image && liveImages == 1);
    ffu_ohos_image_release(image); REQUIRE(liveImages == 0);
}

static void* CaptureImage(void* session, AVColorSpace space = AVCOL_SPC_UNSPECIFIED, AVColorRange range = AVCOL_RANGE_UNSPECIFIED) {
    AVFrame* frame = Frame(); frame->colorspace = space; frame->color_range = range;
    void* image = ffu_ohos_capture(session, frame, 500);
    REQUIRE(image); ExpectConsumed(frame);
    return image;
}
static void TestPresentation() {
    int texture = 0;
    const auto submit = ffu_render_callback();
    driver = Driver(); REQUIRE(StartDevice() == 0);
    void* presenter = ffu_vulkan_create(); void* session = ffu_ohos_create(1920, 1080);
    void* image = CaptureImage(session, AVCOL_SPC_BT709, AVCOL_RANGE_JPEG);
    ResetCounters();
    void* packet = ffu_ohos_prepare(presenter, image, &texture);
    REQUIRE(packet && ffu_vulkan_error(presenter) == 0);
    REQUIRE(driver.conversion.ycbcrModel == VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709 && driver.conversion.ycbcrRange == VK_SAMPLER_YCBCR_RANGE_ITU_FULL);
    const auto& sample = static_cast<PortableJob*>(packet)->sample;
    REQUIRE(sample.width == 1920 && sample.height == 1080 && sample.planeCount == 1 && sample.combinedDescriptorCount == 4);
    REQUIRE(sample.uvScaleOffset[0] == 1.0f && sample.uvScaleOffset[1] == 1080.0f / 1088.0f);
    // The managed frame and the player may go away first. Only the GPU fence
    // returns the buffer to the decoder and destroys the surface.
    ffu_ohos_image_release(image); ffu_ohos_release(session);
    submit(ffu_event_id(11), packet);
    REQUIRE(driver.submissions == 1 && driver.producerFamily == VK_QUEUE_FAMILY_FOREIGN_EXT && ffu_vulkan_error(presenter) == 0);
    REQUIRE(ffu_vulkan_poll() == 1 && returned.empty() && liveImages == 1 && driver.importedObjects == 5);
    driver.fence = VK_SUCCESS;
    REQUIRE(ffu_vulkan_poll() == 0 && returned.size() == 1 && liveImages == 0 && driver.importedObjects == 0);

    // A cancelled packet returns the buffer without GPU work.
    session = ffu_ohos_create(1920, 1080); image = CaptureImage(session); ResetCounters();
    packet = ffu_ohos_prepare(presenter, image, &texture); ffu_ohos_image_release(image); REQUIRE(packet && returned.empty());
    ffu_vulkan_cancel(packet); REQUIRE(returned.size() == 1 && driver.importedObjects == 0);

    // The driver refuses the preferred handle type: the other one is tried and kept.
    image = CaptureImage(session);
    driver.importable = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS;
    packet = ffu_ohos_prepare(presenter, image, &texture);
    REQUIRE(packet && driver.usedHandle == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS);
    REQUIRE(support.handleTypes[0] == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS);
    ffu_vulkan_cancel(packet);
    REQUIRE(IsBridgeError(SurfaceFailure) && IsBridgeError(SharedFrame) && !IsBridgeError(0) && !IsBridgeError(VK_ERROR_UNKNOWN));
    REQUIRE(!IsBridgeError(VK_ERROR_INVALID_EXTERNAL_HANDLE) && !IsBridgeError(VK_ERROR_OUT_OF_DEVICE_MEMORY));

    // Failures release everything that was created and name their reason.
    const auto expectFailure = [&](int error) {
        REQUIRE(!ffu_ohos_prepare(presenter, image, &texture) && ffu_vulkan_error(presenter) == error && driver.importedObjects == 0);
    };
    driver.importable = 0; expectFailure(VK_ERROR_INVALID_EXTERNAL_HANDLE);
    driver.importable = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OH_NATIVE_BUFFER_BIT_OHOS;
    driver.formatFeatures = 0; expectFailure(VulkanUnavailable);
    driver.formatFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    bufferWidth = 1280; ffu_ohos_image_release(image); image = CaptureImage(session); expectFailure(InvalidSize);
    bufferWidth = 1920; ffu_ohos_image_release(image); image = CaptureImage(session);

    // The device disappears while an image is held.
    deviceEvent(kUnityGfxDeviceEventShutdown); expectFailure(VulkanUnavailable);
    ffu_ohos_image_release(image); ffu_ohos_release(session); ffu_vulkan_release(presenter);
    REQUIRE(liveImages == 0 && queued.empty());
    for (const auto& buffer : nativeBuffers) REQUIRE(buffer.references == 0);
}

int main() {
    LoadBridge();
    TestNegotiation();
    TestCapture();
    TestPresentation();
    UnityPluginUnload();
    std::puts("PASS: OpenHarmony negotiation, capture, discard, import and retirement");
    return 0;
}
