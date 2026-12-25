#pragma once
#include "../Bridge.h"

// FFmpeg OHCodec output surface -> OH_NativeBuffer -> Vulkan image. All pixels
// stay in the decoder's buffers. Capture and discard belong to the decode
// worker; prepare only imports GPU resources.
int FfuOhosInitialize(); // after FfuVkInitialize; 0 or an initialization status
FFU_EXPORT int FFU_CALL ffu_ohos_is_available();
FFU_EXPORT void* FFU_CALL ffu_ohos_create(int width, int height);
FFU_EXPORT AVBufferRef* FFU_CALL ffu_ohos_device(void* session); // new owned ref
// Renders the frame's output buffer and returns the image that arrives. Consumes
// frame->buf[0] and clears frame->data[3] in every case, also on failure, so
// that the later av_frame_unref cannot render the buffer a second time.
FFU_EXPORT void* FFU_CALL ffu_ohos_capture(void* session, AVFrame* frame, int timeoutMs);
// Marks the frame's output buffer so that its release does not render it.
FFU_EXPORT int FFU_CALL ffu_ohos_discard(const AVFrame* frame);
FFU_EXPORT void FFU_CALL ffu_ohos_image_release(void* image);
FFU_EXPORT void FFU_CALL ffu_ohos_flush(void* session);
FFU_EXPORT void FFU_CALL ffu_ohos_release(void* session);
FFU_EXPORT int FFU_CALL ffu_ohos_error(void* session);
FFU_EXPORT void* FFU_CALL ffu_ohos_prepare(void* presenter, void* image, void* unityTexture);
