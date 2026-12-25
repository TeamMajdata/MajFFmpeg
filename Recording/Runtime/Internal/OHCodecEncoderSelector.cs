#nullable enable
using System;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Maps recording formats to FFmpeg's OpenHarmony OHCodec encoder wrappers.</summary>
    /// <remarks>
    /// The mapping is pure so that it can be tested without an OpenHarmony device. FFmpeg's wrapper itself selects the system's
    /// hardware component and rejects software components, so no capability query is needed here.
    /// </remarks>
    internal static class OHCodecEncoderSelector
    {
        /// <summary>The suffix shared by the names of all OHCodec encoder wrappers.</summary>
        private const string EncoderSuffix = "_ohcodec";

        /// <summary>Gets FFmpeg's OHCodec encoder wrapper name for a recording format.</summary>
        /// <param name="format">The requested compressed format.</param>
        /// <returns>The wrapper name, or null when OHCodec has no wrapper for the format.</returns>
        public static string? GetEncoderName(VideoEncodingFormat format)
        {
            return format switch
            {
                VideoEncodingFormat.H264 => "h264" + EncoderSuffix,
                VideoEncodingFormat.HEVC => "hevc" + EncoderSuffix,
                _ => null
            };
        }

        /// <summary>Checks whether an FFmpeg encoder is an OHCodec wrapper.</summary>
        /// <param name="encoderName">The exact FFmpeg encoder name, or null when no encoder is selected.</param>
        /// <returns>True for an OHCodec wrapper; otherwise false.</returns>
        public static bool IsWrapper(string? encoderName)
        {
            return encoderName != null && encoderName.EndsWith(EncoderSuffix, StringComparison.Ordinal);
        }
    }
}
