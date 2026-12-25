using MajdataPlay.FFmpeg;
using MajdataPlay.FFmpeg.Internal;
using NUnit.Framework;

#nullable enable
namespace MajdataPlay.Tests.Plugins.FFmpeg
{
    /// <summary>Verifies OpenHarmony OHCodec encoder selection without requiring a device.</summary>
    public class OHCodecEncoderSelectorTests
    {
        /// <summary>Checks that each OHCodec-backed format maps to the matching FFmpeg wrapper.</summary>
        /// <param name="format">The requested compressed format.</param>
        /// <param name="encoder">The expected FFmpeg wrapper name.</param>
        [TestCase(VideoEncodingFormat.H264, "h264_ohcodec")]
        [TestCase(VideoEncodingFormat.HEVC, "hevc_ohcodec")]
        public void FormatMapping_UsesMatchingWrapper(VideoEncodingFormat format, string encoder)
        {
            Assert.That(OHCodecEncoderSelector.GetEncoderName(format), Is.EqualTo(encoder));
            Assert.That(OHCodecEncoderSelector.IsWrapper(encoder), Is.True);
        }

        /// <summary>Checks that formats without an OHCodec wrapper keep using FFmpeg's software encoders.</summary>
        /// <param name="format">The requested compressed format.</param>
        [TestCase(VideoEncodingFormat.VP9)]
        [TestCase(VideoEncodingFormat.AV1)]
        [TestCase(VideoEncodingFormat.MPEG4)]
        public void FormatMapping_OtherFormats_HaveNoWrapper(VideoEncodingFormat format)
        {
            Assert.That(OHCodecEncoderSelector.GetEncoderName(format), Is.Null);
        }

        /// <summary>Checks that other encoders do not receive OHCodec packet handling.</summary>
        /// <param name="encoder">The selected FFmpeg encoder name, or null before selection.</param>
        [TestCase(null)]
        [TestCase("libx264")]
        [TestCase("h264_mediacodec")]
        [TestCase("h264_videotoolbox")]
        public void IsWrapper_OtherEncoders_ReturnsFalse(string? encoder)
        {
            Assert.That(OHCodecEncoderSelector.IsWrapper(encoder), Is.False);
        }
    }
}
