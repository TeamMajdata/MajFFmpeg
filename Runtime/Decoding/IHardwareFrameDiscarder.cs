#nullable enable
using System;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Drops decoded hardware frames that a surface decoding session must not render.</summary>
    /// <remarks>
    /// A session implements this interface next to <see cref="IHardwareDecodeSession"/> when releasing a decoder output renders
    /// it to the session's surface by default, as OpenHarmony's OHCodec does. Sessions whose unrendered outputs are dropped on
    /// release, such as Android's MediaCodec, do not need it. <see cref="IHardwareDecodeSession.CaptureFrame"/> of an implementing
    /// session consumes the decoder output: it leaves the frame's <c>data[3]</c> null, also when capture fails.
    /// </remarks>
    internal interface IHardwareFrameDiscarder
    {
        /// <summary>Marks a decoded frame so that its release returns the output to the decoder without presenting it.</summary>
        /// <param name="frame">
        /// A borrowed FFmpeg <c>AVFrame</c> that was not passed to <see cref="IHardwareDecodeSession.CaptureFrame"/>.
        /// The decoder unreferences it immediately after this call, on the same worker.
        /// </param>
        /// <remarks>The frame must never appear as the result of a later capture. Implementations report failures without throwing.</remarks>
        void DiscardFrame(IntPtr frame);
    }
}
