#nullable enable
using System;
using UnityEngine;
using UnityEngine.Rendering;

namespace MajdataPlay.FFmpeg
{
    /// <summary>Optionally provides the resolved camera texture for native recording without GPU readback.</summary>
    /// <remarks>Use a stable texture wrapper per native allocation. Replace it when resizing or recreating the surface.</remarks>
    public interface IFFmpegTextureCaptureBridge : IFFmpegCaptureBridge
    {
        /// <summary>Registers a main-thread callback that inserts commands immediately after the camera resolve.</summary>
        /// <param name="camera">The camera whose display color is requested.</param>
        /// <param name="action">Receives a resolved, single-sample texture and the corresponding command buffer.</param>
        /// <exception cref="ArgumentNullException">The camera or callback is missing.</exception>
        void AddTextureCaptureAction(Camera camera, Action<RenderTexture, CommandBuffer> action);

        /// <summary>Unregisters the callback, including when its original camera was destroyed.</summary>
        /// <param name="camera">The camera reference supplied at registration.</param>
        /// <param name="action">The exact callback to remove.</param>
        void RemoveTextureCaptureAction(Camera camera, Action<RenderTexture, CommandBuffer> action);
    }
}
