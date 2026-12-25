using FFmpeg.AutoGen;
using MajdataPlay.FFmpeg.Internal;
using NUnit.Framework;

#nullable enable
namespace MajdataPlay.Tests.Plugins.FFmpeg
{
    /// <summary>Verifies the descriptions of MediaCodec and OHCodec without requiring their native decoders.</summary>
    public class SeparateHardwareDecoderTests
    {
        /// <summary>Gets the backend for a device type and fails the test when it is not a separate decoder.</summary>
        /// <param name="device">The hardware device type.</param>
        /// <returns>The backend description.</returns>
        private static SeparateHardwareDecoder Require(AVHWDeviceType device)
        {
            var decoder = SeparateHardwareDecoder.Find(device);
            Assert.That(decoder, Is.Not.Null);
            return decoder!;
        }

        /// <summary>Checks that each backend maps a codec to FFmpeg's decoder name.</summary>
        /// <param name="device">The hardware device type.</param>
        /// <param name="codec">The video codec to decode.</param>
        /// <param name="codecName">FFmpeg's codec name.</param>
        /// <param name="expected">The expected decoder name.</param>
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_MEDIACODEC, AVCodecID.AV_CODEC_ID_H264, "h264", "h264_mediacodec")]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_MEDIACODEC, AVCodecID.AV_CODEC_ID_VP8, "vp8", "vp8_mediacodec")]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_MEDIACODEC, AVCodecID.AV_CODEC_ID_MPEG2VIDEO, "mpeg2video", "mpeg2_mediacodec")]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_OHCODEC, AVCodecID.AV_CODEC_ID_H264, "h264", "h264_ohcodec")]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_OHCODEC, AVCodecID.AV_CODEC_ID_HEVC, "hevc", "hevc_ohcodec")]
        public void DecoderName_MatchesFFmpegWrapper(AVHWDeviceType device, AVCodecID codec, string codecName, string expected)
        {
            Assert.That(Require(device).GetDecoderName(codec, codecName), Is.EqualTo(expected));
        }

        /// <summary>Checks that a backend is found by the opaque pixel format of its surface frames.</summary>
        /// <param name="device">The hardware device type.</param>
        /// <param name="format">The surface pixel format.</param>
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_MEDIACODEC, AVPixelFormat.AV_PIX_FMT_MEDIACODEC)]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_OHCODEC, AVPixelFormat.AV_PIX_FMT_OHCODEC)]
        public void SurfaceFormat_FindsSameBackend(AVHWDeviceType device, AVPixelFormat format)
        {
            var decoder = Require(device);

            Assert.That(decoder.SurfacePixelFormat, Is.EqualTo(format));
            Assert.That(SeparateHardwareDecoder.Find(format), Is.SameAs(decoder));
        }

        /// <summary>Checks that hardware acceleration of regular decoders and software decoding are not treated as separate decoders.</summary>
        /// <param name="device">The requested device type.</param>
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_NONE)]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_D3D11VA)]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_VAAPI)]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_VIDEOTOOLBOX)]
        [TestCase(AVHWDeviceType.AV_HWDEVICE_TYPE_VULKAN)]
        public void Find_HardwareAccelerationOrSoftware_ReturnsNull(AVHWDeviceType device)
        {
            Assert.That(SeparateHardwareDecoder.Find(device), Is.Null);
        }

        /// <summary>Checks that formats with CPU pixels or a hardware frames context are not treated as opaque surface frames.</summary>
        /// <param name="format">The decoded pixel format.</param>
        [TestCase(AVPixelFormat.AV_PIX_FMT_NONE)]
        [TestCase(AVPixelFormat.AV_PIX_FMT_NV12)]
        [TestCase(AVPixelFormat.AV_PIX_FMT_YUV420P)]
        [TestCase(AVPixelFormat.AV_PIX_FMT_VULKAN)]
        public void Find_OtherPixelFormats_ReturnsNull(AVPixelFormat format)
        {
            Assert.That(SeparateHardwareDecoder.Find(format), Is.Null);
        }

        /// <summary>Checks the private option that keeps each backend from selecting a software codec.</summary>
        [Test]
        public void HardwareOnlyOption_IsBackendSpecific()
        {
            Assert.That(SeparateHardwareDecoder.MediaCodec.HardwareOnlyOption, Is.EqualTo("ndk_codec"));
            Assert.That(SeparateHardwareDecoder.OHCodec.HardwareOnlyOption, Is.EqualTo("allow_sw"));
        }

        /// <summary>Checks that only OHCodec limits waiting images and replaces missing packet timestamps.</summary>
        [Test]
        public void Limits_ApplyOnlyToOHCodec()
        {
            Assert.That(SeparateHardwareDecoder.MediaCodec.MaximumBufferedSurfaceFrames, Is.EqualTo(int.MaxValue));
            Assert.That(SeparateHardwareDecoder.MediaCodec.SupportsMissingTimestamps, Is.True);
            Assert.That(SeparateHardwareDecoder.OHCodec.MaximumBufferedSurfaceFrames, Is.EqualTo(3));
            Assert.That(SeparateHardwareDecoder.OHCodec.SupportsMissingTimestamps, Is.False);
        }
    }
}
