#nullable enable
#if UNITY_IOS && !UNITY_EDITOR
using FFmpeg.AutoGen;
using System;
using System.Runtime.InteropServices;
using System.Threading;
using UnityEngine;
using UnityEngine.Rendering;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Records render-thread conversions from a resolved Unity texture to NV12 surfaces shared with the encoder worker.</summary>
    /// <remarks>VideoToolbox consumes the surfaces directly. Software codecs copy their planes on the worker, so neither route moves pixels on the Unity thread.</remarks>
    internal sealed unsafe class MetalCapture : IDisposable
    {
        /// <summary>Holds the native texture cache and compute pipeline while capture is enabled.</summary>
        private IntPtr _pool;
        /// <summary>Unity rendering event callback, invoked after the source's last draw.</summary>
        private readonly IntPtr _callback;
        /// <summary>Flags for memory row order and linear-to-sRGB conversion.</summary>
        private readonly uint _flags;
        /// <summary>Identifies a stable, resolved camera color between renders.</summary>
        private RenderTexture? _source;
        /// <summary>Cached Metal handle to avoid a render-thread synchronization on every frame.</summary>
        private IntPtr _texture;

        /// <summary>Owns the native pool on the Unity thread.</summary>
        /// <param name="pool">A checked native capture pool.</param>
        /// <param name="callback">The render event function.</param>
        /// <param name="flip">True for bottom-first camera textures.</param>
        private MetalCapture(IntPtr pool, IntPtr callback, bool flip)
        {
            _pool = pool;
            _callback = callback;
            _flags = (flip ? 1u : 0u) | (QualitySettings.activeColorSpace == ColorSpace.Linear ? 2u : 0u);
        }

        /// <summary>Checks the renderer and native NV12 plane mappings before selecting Metal input.</summary>
        /// <param name="options">The immutable settings snapshot. Every codec accepts the converted planes.</param>
        /// <param name="flip">True for bottom-first camera textures.</param>
        /// <returns>A pool when Metal conversion is supported, otherwise null for normal readback.</returns>
        internal static MetalCapture? TryCreate(EncoderOptions options, bool flip)
        {
            if (SystemInfo.graphicsDeviceType != GraphicsDeviceType.Metal)
            {
                return null;
            }

            var pool = Open(options.Width, options.Height, out var callback, out var status);
            if (pool == IntPtr.Zero)
            {
                FFmpegLog.LogWarning($"[Capturer] Metal NV12 input unavailable (status {status}). Using readback.");
                return null;
            }

            return new MetalCapture(pool, callback, flip);
        }

        /// <summary>Enqueues one conversion without a readback or a second camera color copy.</summary>
        /// <param name="source">A live single-sample color target, stable until Unity replaces its wrapper.</param>
        /// <param name="commands">The command list following the resolve.</param>
        /// <returns>A ticket that the encoder worker must release, even on cancellation.</returns>
        /// <exception cref="InvalidOperationException">The source or native reservation is unavailable.</exception>
        internal IntPtr Record(RenderTexture? source, CommandBuffer commands)
        {
            if (source == null || !source.IsCreated() || source.antiAliasing != 1 || source.dimension != TextureDimension.Tex2D)
            {
                throw new InvalidOperationException("Metal capture requires a resolved 2D camera color.");
            }

            if (!ReferenceEquals(source, _source))
            {
                _texture = source.GetNativeTexturePtr();
                _source = source;
            }

            var ticket = Reserve(_pool, _texture, _flags);
            if (ticket == IntPtr.Zero)
            {
                throw new InvalidOperationException("Cannot reserve a Metal capture surface.");
            }

            try
            {
                commands.IssuePluginEventAndData(_callback, 0, ticket);
                return ticket;
            }
            catch
            {
                Release(ticket);
                throw;
            }
        }

        /// <summary>Waits on the encoder worker until the GPU has finished a conversion.</summary>
        /// <param name="ticket">The render reservation, retained by the caller.</param>
        /// <param name="token">Cancels the wait when a render event is discarded during shutdown.</param>
        /// <returns>False if the bounded surface pool was exhausted before the GPU started this frame.</returns>
        /// <exception cref="InvalidOperationException">The conversion failed or its render event timed out.</exception>
        /// <exception cref="OperationCanceledException">The recording was cancelled.</exception>
        internal static bool WaitForGpu(IntPtr ticket, CancellationToken token)
        {
            const int surfaceBusy = 1;
            const int gpuPending = 2;
            var start = Environment.TickCount;
            while (true)
            {
                token.ThrowIfCancellationRequested();
                var status = Wait(ticket);
                if (status == surfaceBusy)
                {
                    return false;
                }
                if (status != gpuPending)
                {
                    Check(status, "convert the camera color");
                    return true;
                }
                if (unchecked(Environment.TickCount - start) >= 5000)
                {
                    throw new InvalidOperationException("Timed out waiting for the Metal camera conversion.");
                }
            }
        }

        /// <summary>Copies a finished conversion into a software codec's input frame on the encoder worker.</summary>
        /// <param name="ticket">A reservation accepted by <see cref="WaitForGpu"/>, retained by the caller.</param>
        /// <param name="width">The even frame width in pixels.</param>
        /// <param name="height">The even frame height in pixels.</param>
        /// <param name="destination">The writable YUV420P or NV12 frame with these dimensions.</param>
        /// <exception cref="InvalidOperationException">The surface cannot be mapped or unmapped.</exception>
        /// <exception cref="ArgumentException">The mapped rows are shorter than the frame.</exception>
        /// <exception cref="NotSupportedException">The codec's frame has another layout or size.</exception>
        internal static void CopyTo(IntPtr ticket, int width, int height, AVFrame* destination)
        {
            Check(Map(ticket, out var luma, out var lumaStride, out var chroma, out var chromaStride), "map the converted planes");
            var unmapped = 0;
            try
            {
                CaptureFrameConverter.CopyNv12(luma, lumaStride, chroma, chromaStride, width, height, destination);
            }
            finally
            {
                unmapped = Unmap(ticket);
            }

            Check(unmapped, "unmap the converted planes");
        }

        /// <summary>Reports a native capture error.</summary>
        /// <param name="status">Zero for success, otherwise a CoreVideo or bridge error.</param>
        /// <param name="operation">The operation used for diagnostics.</param>
        /// <exception cref="InvalidOperationException">The operation failed.</exception>
        private static void Check(int status, string operation)
        {
            if (status != 0)
            {
                throw new InvalidOperationException($"Metal capture failed to {operation} (status {status}).");
            }
        }

        /// <summary>Stops new reservations. Already scheduled commands hold independent native references.</summary>
        public void Dispose()
        {
            if (_pool != IntPtr.Zero)
            {
                Close(_pool);
                _pool = IntPtr.Zero;
                _source = null;
                _texture = IntPtr.Zero;
            }
        }

        /// <summary>Creates a pool on the Unity Metal device.</summary>
        /// <param name="width">Output width.</param>
        /// <param name="height">Output height.</param>
        /// <param name="callback">Unity render event entry point.</param>
        /// <param name="status">Native error code, zero for success.</param>
        /// <returns>The native pool or zero when unsupported.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_open", CallingConvention = CallingConvention.Cdecl)]
        private static extern IntPtr Open(int width, int height, out IntPtr callback, out int status);

        /// <summary>Retains the source until the GPU completes.</summary>
        /// <param name="pool">The capture pool.</param>
        /// <param name="texture">A borrowed Metal texture.</param>
        /// <param name="flags">Bit zero flips rows, bit one encodes linear RGB as sRGB.</param>
        /// <returns>A nonzero generation token, or zero when unavailable.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_reserve", CallingConvention = CallingConvention.Cdecl)]
        private static extern IntPtr Reserve(IntPtr pool, IntPtr texture, uint flags);

        /// <summary>Waits briefly for the GPU on the calling worker.</summary>
        /// <param name="ticket">The generation token.</param>
        /// <returns>Zero when converted, one for a full surface pool, two while pending, or a native error.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_wait", CallingConvention = CallingConvention.Cdecl)]
        private static extern int Wait(IntPtr ticket);

        /// <summary>Locks the converted planes for reading until <see cref="Unmap"/>.</summary>
        /// <param name="ticket">The generation token.</param>
        /// <param name="luma">Borrowed top-first luma rows.</param>
        /// <param name="lumaStride">Luma pitch in bytes.</param>
        /// <param name="chroma">Borrowed interleaved Cb, Cr rows.</param>
        /// <param name="chromaStride">Chroma pitch in bytes.</param>
        /// <returns>Zero on success, or a status of <see cref="Wait"/>.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_map", CallingConvention = CallingConvention.Cdecl)]
        private static extern int Map(IntPtr ticket, out byte* luma, out int lumaStride, out byte* chroma, out int chromaStride);

        /// <summary>Unlocks the planes before their reservation is released.</summary>
        /// <param name="ticket">The generation token passed to <see cref="Map"/>.</param>
        /// <returns>Zero on success.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_unmap", CallingConvention = CallingConvention.Cdecl)]
        private static extern int Unmap(IntPtr ticket);

        /// <summary>Invalidates a reservation without waiting for a late render event.</summary>
        /// <param name="ticket">The generation token.</param>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_release", CallingConvention = CallingConvention.Cdecl)]
        internal static extern void Release(IntPtr ticket);

        /// <summary>Releases the main thread's pool reference.</summary>
        /// <param name="pool">The pool returned by Open.</param>
        [DllImport("__Internal", EntryPoint = "ffu_vt_metal_close", CallingConvention = CallingConvention.Cdecl)]
        private static extern void Close(IntPtr pool);
    }
}
#endif
