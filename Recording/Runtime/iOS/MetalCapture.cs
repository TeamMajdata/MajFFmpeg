#nullable enable
#if UNITY_IOS && !UNITY_EDITOR
using System;
using System.Runtime.InteropServices;
using UnityEngine;
using UnityEngine.Rendering;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Records render-thread conversions from a resolved Unity texture to VideoToolbox input surfaces.</summary>
    internal sealed class MetalCapture : IDisposable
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
        /// <param name="options">The immutable settings snapshot.</param>
        /// <param name="flip">True for bottom-first camera textures.</param>
        /// <returns>A pool when Metal conversion is supported, otherwise null for normal readback.</returns>
        internal static MetalCapture? TryCreate(EncoderOptions options, bool flip)
        {
            if (options.PreferredEncoderType != VideoEncoderType.Hardware ||
                (options.Format != VideoEncodingFormat.H264 && options.Format != VideoEncodingFormat.HEVC) ||
                SystemInfo.graphicsDeviceType != GraphicsDeviceType.Metal)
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
