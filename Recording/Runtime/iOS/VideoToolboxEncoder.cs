#nullable enable
#if UNITY_IOS && !UNITY_EDITOR
using FFmpeg.AutoGen;
using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Owns one verified VideoToolbox compression session on the FFmpeg worker.</summary>
    internal sealed unsafe class VideoToolboxEncoder : IDisposable
    {
        /// <summary>Holds the native compression session and its bounded compressed sample queue.</summary>
        private IntPtr _handle;
        /// <summary>Detects timestamps that would violate the muxer's decode order.</summary>
        private long _lastPacket = -1;

        /// <summary>Takes ownership of an opened native session.</summary>
        /// <param name="handle">The session returned by the native bridge.</param>
        private VideoToolboxEncoder(IntPtr handle)
        {
            _handle = handle;
        }

        /// <summary>Requests hardware-only encoding and checks the actual selection before creating any output.</summary>
        /// <param name="options">The validated settings snapshot.</param>
        /// <param name="failures">Receives the rejection stage and status for the fallback policy.</param>
        /// <returns>An owned session, or null when hardware cannot satisfy the request.</returns>
        internal static VideoToolboxEncoder? TryOpen(EncoderOptions options, StringBuilder failures)
        {
            if (options.Format != VideoEncodingFormat.H264 && options.Format != VideoEncodingFormat.HEVC)
            {
                failures.Append("VideoToolbox recording supports H264 and HEVC only; ");
                return null;
            }

            var handle = Open(options.Width, options.Height, options.FrameRate, options.Format == VideoEncodingFormat.HEVC ? 1 : 0,
                (int)options.BitRate, (int)options.MaximumBitRate, options.RateControlMode == VideoRateControlMode.CBR ? 1 : 0,
                out var status, out var stage);
            if (handle == IntPtr.Zero)
            {
                failures.Append("VideoToolbox: ").Append(Marshal.PtrToStringAnsi(stage)).Append(" (status ").Append(status).Append("); ");
                return null;
            }

            return new VideoToolboxEncoder(handle);
        }

        /// <summary>Submits the NV12 planes of a converted CPU input frame.</summary>
        /// <param name="frame">An aligned, top-first NV12 frame borrowed during submission.</param>
        /// <exception cref="InvalidOperationException">The driver rejects the image.</exception>
        internal void Send(AVFrame* frame)
        {
            Check(SendNv12(_handle, frame->data[0], frame->linesize[0], frame->data[1], frame->linesize[1], frame->pts), "submit NV12");
        }

        /// <summary>Waits on the worker for a Metal completion, then submits the same IOSurface.</summary>
        /// <param name="ticket">The render reservation, retained by the caller.</param>
        /// <param name="index">The frame timestamp in recording frame periods.</param>
        /// <param name="token">Cancels the wait when a render event is discarded during shutdown.</param>
        /// <returns>False if the bounded pool was exhausted before the GPU started this frame.</returns>
        /// <exception cref="InvalidOperationException">The GPU or driver rejects the image or the render event times out.</exception>
        /// <exception cref="OperationCanceledException">The recording was cancelled.</exception>
        internal bool SendMetal(IntPtr ticket, long index, CancellationToken token)
        {
            const int surfaceBusy = 1;
            const int gpuPending = 2;
            var start = Environment.TickCount;
            while (true)
            {
                token.ThrowIfCancellationRequested();
                var status = SendSurface(_handle, ticket, index);
                if (status == surfaceBusy)
                {
                    return false;
                }
                if (status != gpuPending)
                {
                    Check(status, "submit Metal surface");
                    return true;
                }
                if (unchecked(Environment.TickCount - start) >= 5000)
                {
                    throw new InvalidOperationException("Timed out waiting for the Metal camera conversion.");
                }
            }
        }

        /// <summary>Waits for all accepted frames and verifies the output count.</summary>
        /// <exception cref="InvalidOperationException">The session failed or the driver dropped an accepted frame.</exception>
        internal void Flush()
        {
            Check(Complete(_handle), "drain");
        }

        /// <summary>Copies one compressed sample and, on the first keyframe, its avcC or hvcC configuration.</summary>
        /// <param name="parameters">The output stream parameters that own the codec configuration.</param>
        /// <param name="packet">An empty, reusable FFmpeg packet receiving length-prefixed NAL units.</param>
        /// <returns>True for the first sample of the stream, false for subsequent samples or an empty queue.</returns>
        /// <exception cref="InvalidOperationException">An invalid or out-of-order sample was returned.</exception>
        /// <exception cref="OutOfMemoryException">FFmpeg cannot allocate the packet or codec configuration.</exception>
        internal bool Receive(AVCodecParameters* parameters, AVPacket* packet)
        {
            Check(Peek(_handle, out var size, out var index, out var key, out var config, out var length), "receive packet");
            if (size == 0)
            {
                return false;
            }

            if (index <= _lastPacket)
            {
                throw new InvalidOperationException("VideoToolbox returned a non-increasing presentation timestamp.");
            }

            if (length > 0)
            {
                var data = (byte*)ffmpeg.av_mallocz((nuint)(length + ffmpeg.AV_INPUT_BUFFER_PADDING_SIZE));
                if (data == null)
                {
                    throw new OutOfMemoryException("Cannot allocate VideoToolbox codec configuration.");
                }

                Buffer.MemoryCopy(config, data, length, length);
                parameters->extradata = data;
                parameters->extradata_size = length;
            }

            if (ffmpeg.av_new_packet(packet, size) < 0)
            {
                throw new OutOfMemoryException("Cannot allocate compressed VideoToolbox packet.");
            }

            Check(Read(_handle, packet->data, size), "copy compressed sample");
            packet->pts = index;
            packet->dts = index;
            packet->duration = 1;
            packet->flags = key != 0 ? ffmpeg.AV_PKT_FLAG_KEY : 0;
            _lastPacket = index;
            return length > 0;
        }

        /// <summary>Releases callbacks and pending samples, including after cancellation.</summary>
        public void Dispose()
        {
            if (_handle != IntPtr.Zero)
            {
                Close(_handle);
                _handle = IntPtr.Zero;
            }
        }

        /// <summary>Reports a native bridge or Apple framework error.</summary>
        /// <param name="status">Zero for success, otherwise an OSStatus or bridge error.</param>
        /// <param name="operation">The operation used for diagnostics.</param>
        /// <exception cref="InvalidOperationException">The operation failed.</exception>
        private static void Check(int status, string operation)
        {
            if (status != 0)
            {
                throw new InvalidOperationException($"VideoToolbox failed to {operation} (status {status}).");
            }
        }

        /// <summary>Creates a verified hardware session.</summary>
        /// <param name="width">Even pixel width.</param>
        /// <param name="height">Even pixel height.</param>
        /// <param name="fps">Timestamp scale.</param>
        /// <param name="hevc">One for HEVC, zero for H.264.</param>
        /// <param name="target">Target bits per second.</param>
        /// <param name="maximum">VBR peak bits per second.</param>
        /// <param name="constant">One to request constant bitrate.</param>
        /// <param name="status">Native failure code.</param>
        /// <param name="stage">Borrowed static diagnostic string.</param>
        /// <returns>An owned encoder or zero on failure.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_open", CallingConvention = CallingConvention.Cdecl)]
        private static extern IntPtr Open(int width, int height, int fps, int hevc, int target, int maximum, int constant,
            out int status, out IntPtr stage);

        /// <summary>Submits a CPU frame.</summary>
        /// <param name="encoder">The session.</param>
        /// <param name="y">Luma bytes.</param>
        /// <param name="yStride">Luma pitch.</param>
        /// <param name="uv">Chroma bytes.</param>
        /// <param name="uvStride">Chroma pitch.</param>
        /// <param name="index">Frame timestamp.</param>
        /// <returns>Zero on success.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_send_nv12", CallingConvention = CallingConvention.Cdecl)]
        private static extern int SendNv12(IntPtr encoder, byte* y, int yStride, byte* uv, int uvStride, long index);

        /// <summary>Submits a GPU frame.</summary>
        /// <param name="encoder">The session.</param>
        /// <param name="ticket">The render reservation.</param>
        /// <param name="index">Frame timestamp.</param>
        /// <returns>Zero on success, one for a full surface pool, two while pending, or a native error.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_send_metal", CallingConvention = CallingConvention.Cdecl)]
        private static extern int SendSurface(IntPtr encoder, IntPtr ticket, long index);

        /// <summary>Drains pending output.</summary>
        /// <param name="encoder">The session.</param>
        /// <returns>Zero on success.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_flush", CallingConvention = CallingConvention.Cdecl)]
        private static extern int Complete(IntPtr encoder);

        /// <summary>Inspects the next compressed sample.</summary>
        /// <param name="encoder">The session.</param>
        /// <param name="size">Sample bytes, or zero when empty.</param>
        /// <param name="index">Frame timestamp.</param>
        /// <param name="key">One for a keyframe.</param>
        /// <param name="config">Configuration borrowed until Read.</param>
        /// <param name="length">Configuration size.</param>
        /// <returns>Zero on success.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_peek", CallingConvention = CallingConvention.Cdecl)]
        private static extern int Peek(IntPtr encoder, out int size, out long index, out int key, out byte* config, out int length);

        /// <summary>Consumes the inspected sample.</summary>
        /// <param name="encoder">The session.</param>
        /// <param name="destination">Writable packet data.</param>
        /// <param name="size">Exact sample size.</param>
        /// <returns>Zero on success.</returns>
        [DllImport("__Internal", EntryPoint = "ffu_vt_read", CallingConvention = CallingConvention.Cdecl)]
        private static extern int Read(IntPtr encoder, byte* destination, int size);

        /// <summary>Invalidates the encoder and releases the queue.</summary>
        /// <param name="encoder">Owned session handle.</param>
        [DllImport("__Internal", EntryPoint = "ffu_vt_close", CallingConvention = CallingConvention.Cdecl)]
        private static extern void Close(IntPtr encoder);
    }
}
#endif
