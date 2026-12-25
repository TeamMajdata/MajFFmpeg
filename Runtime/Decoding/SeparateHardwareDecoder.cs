#nullable enable
using FFmpeg.AutoGen;

namespace MajdataPlay.FFmpeg.Internal
{
    /// <summary>Describes a hardware backend that FFmpeg exposes as separate decoders instead of hardware acceleration of a regular decoder.</summary>
    /// <remarks>
    /// Such a decoder is selected by name, for example <c>h264_mediacodec</c> or <c>h264_ohcodec</c>. With a hardware device it
    /// renders opaque frames to a native surface; without one it still decodes in hardware but returns CPU pixels.
    /// </remarks>
    internal sealed class SeparateHardwareDecoder
    {
        /// <summary>Describes Android's MediaCodec decoders.</summary>
        /// <remarks>The JNI path explicitly filters software codecs. NDK create-by-MIME may silently select a software decoder when no hardware codec exists.</remarks>
        internal static readonly SeparateHardwareDecoder MediaCodec = new SeparateHardwareDecoder("MediaCodec", "Android",
            AVPixelFormat.AV_PIX_FMT_MEDIACODEC, "_mediacodec", "ndk_codec", true, int.MaxValue);
        /// <summary>Describes OpenHarmony's OHCodec decoders.</summary>
        /// <remarks>Rejecting the system's software codecs keeps FFmpeg's multi-threaded software decoder as the only software route.</remarks>
        internal static readonly SeparateHardwareDecoder OHCodec = new SeparateHardwareDecoder("OHCodec", "OpenHarmony",
            AVPixelFormat.AV_PIX_FMT_OHCODEC, "_ohcodec", "allow_sw", false, 3);

        /// <summary>Stores the suffix that follows the codec name in this backend's decoder names.</summary>
        private readonly string _decoderSuffix;

        /// <summary>Gets the backend's display name.</summary>
        internal string Name { get; }
        /// <summary>Gets the display name of the platform that provides this backend.</summary>
        internal string PlatformName { get; }
        /// <summary>Gets the pixel format of opaque surface frames, which hold a decoder output in <c>data[3]</c> and have no hardware frames context.</summary>
        internal AVPixelFormat SurfacePixelFormat { get; }
        /// <summary>Gets the private decoder option whose value 0 restricts this backend to hardware codecs.</summary>
        internal string HardwareOnlyOption { get; }
        /// <summary>Gets whether packets without a presentation timestamp produce usable frame timestamps.</summary>
        /// <remarks>FFmpeg's OHCodec wrapper converts the missing value to microseconds as if it were a time, which yields arbitrary timestamps.</remarks>
        internal bool SupportsMissingTimestamps { get; }
        /// <summary>Gets the maximum number of captured images that may wait for presentation.</summary>
        /// <remarks>OHCodec images hold a decoder output buffer until the GPU has sampled them, so a deep queue could stall the decoder.</remarks>
        internal int MaximumBufferedSurfaceFrames { get; }

        /// <summary>Initializes a backend description.</summary>
        /// <param name="name">The backend's display name.</param>
        /// <param name="platformName">The display name of the platform that provides the backend.</param>
        /// <param name="surfacePixelFormat">The pixel format of opaque surface frames.</param>
        /// <param name="decoderSuffix">The suffix that follows the codec name in decoder names.</param>
        /// <param name="hardwareOnlyOption">The private decoder option whose value 0 restricts the backend to hardware codecs.</param>
        /// <param name="supportsMissingTimestamps">Whether packets without a presentation timestamp produce usable frame timestamps.</param>
        /// <param name="maximumBufferedSurfaceFrames">The maximum number of captured images that may wait for presentation.</param>
        private SeparateHardwareDecoder(string name, string platformName, AVPixelFormat surfacePixelFormat, string decoderSuffix,
            string hardwareOnlyOption, bool supportsMissingTimestamps, int maximumBufferedSurfaceFrames)
        {
            Name = name;
            PlatformName = platformName;
            SurfacePixelFormat = surfacePixelFormat;
            _decoderSuffix = decoderSuffix;
            HardwareOnlyOption = hardwareOnlyOption;
            SupportsMissingTimestamps = supportsMissingTimestamps;
            MaximumBufferedSurfaceFrames = maximumBufferedSurfaceFrames;
        }

        /// <summary>Finds the backend that uses a hardware device type.</summary>
        /// <param name="deviceType">The requested FFmpeg hardware device type.</param>
        /// <returns>The matching backend, or null when the device type accelerates regular decoders or requests software decoding.</returns>
        internal static SeparateHardwareDecoder? Find(AVHWDeviceType deviceType)
        {
            switch (deviceType)
            {
                case AVHWDeviceType.AV_HWDEVICE_TYPE_MEDIACODEC:
                    return MediaCodec;
                case AVHWDeviceType.AV_HWDEVICE_TYPE_OHCODEC:
                    return OHCodec;
                default:
                    return null;
            }
        }

        /// <summary>Finds the backend that produces opaque surface frames of a pixel format.</summary>
        /// <param name="pixelFormat">The pixel format of a decoded frame.</param>
        /// <returns>The matching backend, or null when the format is not an opaque surface format.</returns>
        internal static SeparateHardwareDecoder? Find(AVPixelFormat pixelFormat)
        {
            switch (pixelFormat)
            {
                case AVPixelFormat.AV_PIX_FMT_MEDIACODEC:
                    return MediaCodec;
                case AVPixelFormat.AV_PIX_FMT_OHCODEC:
                    return OHCodec;
                default:
                    return null;
            }
        }

        /// <summary>Gets the name of this backend's decoder for a video codec.</summary>
        /// <param name="codecId">The video codec to decode.</param>
        /// <param name="codecName">FFmpeg's name of the codec, as returned by <c>avcodec_get_name</c>.</param>
        /// <returns>The decoder name. The loaded FFmpeg build may not contain a decoder with this name.</returns>
        internal string GetDecoderName(AVCodecID codecId, string codecName)
        {
            // FFmpeg names the codec mpeg2video but its wrapper decoders mpeg2.
            var prefix = codecId == AVCodecID.AV_CODEC_ID_MPEG2VIDEO ? "mpeg2" : codecName;
            return prefix + _decoderSuffix;
        }
    }
}
