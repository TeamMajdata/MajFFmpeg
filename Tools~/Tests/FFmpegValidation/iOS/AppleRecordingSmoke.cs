#nullable enable
using System;
using System.Threading;
using System.Threading.Tasks;
using UnityEngine;
using UnityEngine.Rendering;
using Stopwatch = System.Diagnostics.Stopwatch;

namespace MajdataPlay.FFmpeg.Validation
{
    /// <summary>Exercises the real MRP display path with a synthetic moving test pattern and no game assets.</summary>
    public sealed class AppleRecordingSmoke : MonoBehaviour
    {
        /// <summary>Alternating bars add deterministic motion across the two color references.</summary>
        private readonly Transform[] _bars = new Transform[32];
        /// <summary>Captures the main display camera through the game's bridge.</summary>
        private FFmpegCameraCapturer _capture = null!;
        /// <summary>Clock used to drive the test pattern.</summary>
        private readonly Stopwatch _clock = new Stopwatch();
        /// <summary>Unique prefix for this run's exclusive file opens.</summary>
        private string _prefix = "";
        /// <summary>Samples the native decoder texture in the middle of the camera.</summary>
        private Material _background = null!;
        /// <summary>Plays the test pattern during all performance comparisons.</summary>
        private FFmpegVideoPlayer? _player;

        /// <summary>Starts the fixture after Unity creates the empty smoke scene.</summary>
        [RuntimeInitializeOnLoadMethod(RuntimeInitializeLoadType.AfterSceneLoad)]
        private static void Boot()
        {
            new GameObject("Apple camera test").AddComponent<AppleRecordingSmoke>();
        }

        private async void Start()
        {
            var sleep = Screen.sleepTimeout;
            try
            {
                Screen.sleepTimeout = SleepTimeout.NeverSleep;
                Application.targetFrameRate = 120;
                Application.runInBackground = true;
                QualitySettings.vSyncCount = 0;
                SmokeHostServices.Install();
                _prefix = Application.persistentDataPath + "/" + Guid.NewGuid().ToString("N") + "-";
                SmokeLogSink.Instance.Open(_prefix + "diagnostics.log");
                var token = destroyCancellationToken;
                CreatePattern();
                await Task.Delay(1500, token);
                var args = Environment.GetCommandLineArgs();
                var mode = Environment.GetEnvironmentVariable("FFU_SMOKE_MODE");
                var software = mode == "software" || Array.IndexOf(args, "-software") >= 0;
                var suite = mode == "suite" || Array.IndexOf(args, "-suite") >= 0;
                if (!suite)
                {
                    _player = gameObject.AddComponent<FFmpegVideoPlayer>();
                    _player.PreferredDecoderType = VideoDecoderType.Hardware;
                    _player.RequireHardwareDecoding = true;
                    _player.PreferNativeTextures = true;
                    _player.Loop = true;
                    _player.TextureChanged += (_, texture) => _background.mainTexture = texture;
                    await _player.PreloadAsync(Application.streamingAssetsPath + "/pattern.mp4", token);
                    _background.mainTexture = _player.Texture;
                    _player.Play();
                    FFmpegLog.Sink.Log(FFmpegLogLevel.Info, "[AppleSmoke] Background " + _player.TransferMode);
                }

                var seconds = suite ? 6 : mode == "long" ? 155 : 35;
                var format = mode == "hevc" ? VideoEncodingFormat.HEVC : VideoEncodingFormat.H264;
                await RecordAsync(software, format, mode == "cbr", seconds, token);
                if (suite)
                {
                    await RecordAsync(false, VideoEncodingFormat.HEVC, false, 3, token);
                    await RecordAsync(false, VideoEncodingFormat.H264, true, 3, token);
                    if (!software)
                    {
                        await RecordAsync(true, VideoEncodingFormat.H264, false, 3, token);
                    }
                    await ExerciseEmptyCaptureAsync(token);
                    await ExerciseShutdownAsync(token);
                    await Task.Run(() => TestCpuInput(token), token);
                }
                FFmpegLog.Sink.Log(FFmpegLogLevel.Info, "[AppleSmoke] PASS");
            }
            catch (Exception error)
            {
                FFmpegLog.Sink.Log(FFmpegLogLevel.Error, "[AppleSmoke] FAIL " + error);
            }
            finally
            {
                _player?.Close();
                Screen.sleepTimeout = sleep;
                SmokeLogSink.Instance.Flush();
            }
        }

        /// <summary>Creates a red upper half, blue lower half and a field of moving green bars.</summary>
        private void CreatePattern()
        {
            var camera = gameObject.AddComponent<Camera>();
            camera.orthographic = true;
            camera.orthographicSize = 1;
            camera.clearFlags = CameraClearFlags.SolidColor;
            camera.backgroundColor = Color.blue;
            camera.allowHDR = false;
            camera.allowMSAA = false;
            _capture = gameObject.AddComponent<FFmpegCameraCapturer>();
            _capture.TargetCamera = camera;
            _capture.BufferedFrameLimit = 8;
            var mesh = new Mesh
            {
                vertices = new[] { new Vector3(-1, -1), new Vector3(-1, 1), new Vector3(1, 1), new Vector3(1, -1) },
                uv = new[] { Vector2.zero, Vector2.up, Vector2.one, Vector2.right },
                triangles = new[] { 0, 1, 2, 0, 2, 3 }
            };
            var material = Resources.Load<Material>("Pattern");
            var red = new Material(material) { color = Color.red };
            var green = new Material(material) { color = Color.green };
            var panel = Quad(mesh, red);
            panel.localScale = new Vector3(4, 0.5f, 1);
            panel.position = new Vector3(0, 0.5f, 4);
            _background = new Material(material) { color = Color.white };
            var video = Quad(mesh, _background);
            video.localScale = new Vector3(0.7f, 0.62f, 1);
            video.position = new Vector3(0, 0, 3);
            for (var i = 0; i < _bars.Length; i++)
            {
                _bars[i] = Quad(mesh, green);
                _bars[i].localScale = new Vector3(0.045f, 0.012f, 1);
            }
            _clock.Start();
        }

        /// <summary>Creates a visible test rectangle.</summary>
        /// <param name="mesh">Shared quad geometry.</param>
        /// <param name="material">Unlit MRP color.</param>
        /// <returns>The transform used to position the rectangle.</returns>
        private static Transform Quad(Mesh mesh, Material material)
        {
            var quad = new GameObject("Color");
            quad.AddComponent<MeshFilter>().sharedMesh = mesh;
            quad.AddComponent<MeshRenderer>().sharedMaterial = material;
            return quad.transform;
        }

        private void Update()
        {
            var seconds = (float)_clock.Elapsed.TotalSeconds;
            for (var i = 0; i < _bars.Length; i++)
            {
                _bars[i].position = new Vector3(Mathf.Sin(seconds * (3 + i % 5) + i) * 0.39f, i * 0.04f - 0.62f, 2);
            }
        }

        /// <summary>Records the same pattern on each backend and remuxes it with synthetic 48 kHz stereo.</summary>
        /// <param name="software">Forces the software reference path.</param>
        /// <param name="format">The requested output codec.</param>
        /// <param name="constant">Requests constant bitrate instead of the normal variable rate control.</param>
        /// <param name="duration">Measured capture time in seconds.</param>
        /// <param name="token">Cancels recording when the fixture is destroyed.</param>
        /// <returns>Completion after the final MP4 is closed.</returns>
        /// <exception cref="Exception">A backend, timestamp or file assertion failed.</exception>
        private async Task RecordAsync(bool software, VideoEncodingFormat format, bool constant, int duration, CancellationToken token)
        {
            var options = new EncoderOptions
            {
                Width = 1170,
                Height = 2532,
                FrameRate = 120,
                Format = format,
                MaximumSoftwareThreads = 8,
                PreferredEncoderType = software ? VideoEncoderType.Software : VideoEncoderType.Hardware,
                RequireHardwareEncoding = !software,
                BitRate = 4000000,
                MaximumBitRate = 32000000,
                RateControlMode = constant ? VideoRateControlMode.CBR : VideoRateControlMode.VBR
            };
            var name = _prefix + format + "-" + options.RateControlMode + "-" + options.PreferredEncoderType;
            _capture.Options = options;
            await _capture.StartRecordingAsync(name + ".mkv", token);
            if (!_capture.IsRecording || !_capture.UsesMetalInput || _capture.EncoderType != options.PreferredEncoderType)
            {
                throw new Exception("Unexpected camera transport or encoder.");
            }

            _clock.Restart();
            FFmpegLog.Sink.Log(FFmpegLogLevel.Info, $"[AppleSmoke] Begin {format} {options.RateControlMode}, Metal={_capture.UsesMetalInput}");
            var initialFrame = Time.frameCount;
            await Task.Delay(TimeSpan.FromSeconds(duration), token);
            var renders = Time.frameCount - initialFrame;
            var stop = _capture.StopRecordingAsync();
            var seconds = _capture.TimeSeconds;
            await stop;
            FFmpegLog.Sink.Log(FFmpegLogLevel.Info, $"[AppleSmoke] elapsed={seconds:F3} renders={renders} encoded={_capture.EncodedFrames} " +
                $"sourceGaps={_capture.SourceGapFrames} busy={_capture.BufferOverflowFrames} bytes={_capture.BytesWritten}");
            if (_capture.EncodedFrames < 2 || _capture.BytesWritten == 0 || !_capture.CanStartRecording ||
                (_player != null && (_player.LastError != null || _player.DecoderType != VideoDecoderType.Hardware)))
            {
                throw new Exception("No usable camera output or failed drain.");
            }

            await Task.Run(() =>
            {
                using var pcm = new System.IO.MemoryStream(new byte[(int)(seconds * 48000) * 8]);
                using var output = SmokeOutputFileOpener.Instance.OpenWrite(name + ".mp4");
                var audio = FFmpegMediaMuxer.Mux(name + ".mkv", pcm, 48000, 2, output, MediaContainerFormat.MP4, default, token);
                if (audio != "aac")
                {
                    throw new Exception("Expected AAC muxing.");
                }
            }, token);
        }

        /// <summary>Exercises standalone RGBA input with row padding, a timestamp gap, and two hardware-only opens.</summary>
        /// <param name="token">Cancels encoder startup, submission or drain.</param>
        /// <exception cref="InvalidOperationException">Hardware selection or packet output was incorrect.</exception>
        private void TestCpuInput(CancellationToken token)
        {
            var options = new EncoderOptions
            {
                Width = 322,
                Height = 192,
                FrameRate = 30,
                PreferredEncoderType = VideoEncoderType.Hardware,
                RequireHardwareEncoding = true,
                BitRate = 1000000,
                MaximumBitRate = 2000000
            };
            var pixels = new byte[options.Width * options.Height * 4];
            for (var i = 0; i < pixels.Length; i += 4)
            {
                pixels[i + (i < pixels.Length / 2 ? 0 : 2)] = 255;
                pixels[i + 3] = 255;
            }
            foreach (var format in new[] { VideoEncodingFormat.H264, VideoEncodingFormat.HEVC })
            {
                options.Format = format;
                using var encoder = new FFmpegVideoEncoder(options);
                encoder.Open(_prefix + "cpu-" + format + ".mp4", token);
                for (var i = 0; i < 60; i++)
                {
                    encoder.Encode(pixels, i < 30 ? i : i + 3, false);
                }
                encoder.Complete();
                if (encoder.EncodedFrames != 60 || encoder.BytesWritten <= 0 ||
                    encoder.EncoderType != VideoEncoderType.Hardware || encoder.HardwareFallbackReason != null)
                {
                    throw new InvalidOperationException("Standalone hardware input failed.");
                }
            }
        }

        /// <summary>Rejects an opened Metal session whose camera never provides a resolved texture.</summary>
        /// <param name="token">Lifetime of the camera.</param>
        /// <returns>Completion after releasing the empty session and restoring the camera.</returns>
        /// <exception cref="InvalidOperationException">No-input detection or resource release failed.</exception>
        private async Task ExerciseEmptyCaptureAsync(CancellationToken token)
        {
            var camera = _capture.TargetCamera ?? throw new InvalidOperationException("Missing smoke camera.");
            var enabled = camera.enabled;
            camera.enabled = false;
            try
            {
                await _capture.StartRecordingAsync(_prefix + "empty.mkv", token);
                try
                {
                    await _capture.StopRecordingAsync();
                    throw new InvalidOperationException("A Metal recording with no input was accepted.");
                }
                catch (InvalidOperationException error) when (error.Message.StartsWith("No Metal camera frames", StringComparison.Ordinal))
                {
                    if (!_capture.CanStartRecording || _capture.EncodedFrames != 0 || _capture.BytesWritten != 0)
                    {
                        throw new InvalidOperationException("An empty recording retained resources or produced output.");
                    }
                }
            }
            finally
            {
                camera.enabled = enabled;
            }
        }

        /// <summary>Checks pause, cancellation with outstanding rendering and a fresh start.</summary>
        /// <param name="token">Lifetime of the camera.</param>
        /// <returns>Completion after releasing the second session.</returns>
        /// <exception cref="Exception">A stopped session retained its camera resources or did not honor cancellation.</exception>
        private async Task ExerciseShutdownAsync(CancellationToken token)
        {
            using var cancellation = CancellationTokenSource.CreateLinkedTokenSource(token);
            await _capture.StartRecordingAsync(_prefix + "cancel.mkv", cancellation.Token);
            await Task.Delay(250, token);
            _capture.PauseRecording();
            var paused = _capture.TimeSeconds;
            await Task.Delay(150, token);
            if (!_capture.IsPaused || paused != _capture.TimeSeconds)
            {
                throw new Exception("Paused clock advanced.");
            }
            _capture.ResumeRecording();
            await Task.Delay(200, token);
            cancellation.Cancel();
            try
            {
                await _capture.StopRecordingAsync();
                throw new Exception("Expected cancellation.");
            }
            catch (OperationCanceledException) when (!token.IsCancellationRequested)
            {
                await _capture.StartRecordingAsync(_prefix + "restart.mp4", token);
                await Task.Delay(500, token);
                await _capture.StopRecordingAsync();
            }

            if (!_capture.CanStartRecording || _capture.EncodedFrames < 2)
            {
                throw new Exception("Restart did not release the encoder.");
            }
        }
    }
}
