# FFmpeg Video Player

> 本仓库 **MajFFmpeg**（工作名，来自 TeamMajdata/MajdataPlay issue #385）是从 MajdataPlay 拆出的 FFmpeg 插件，可作为 Git 子模块放在 Unity 工程的 `Assets/` 下，也可作为 UPM git 包使用；目录、依赖和使用方式见下文「仓库结构与使用方式」，从 MajdataPlay 内置目录迁移的步骤见 [MIGRATION.md](MIGRATION.md)。下文中「MajdataPlay 的 …」路径都指 MajdataPlay 仓库，不在本仓库内。

将 **FFmpeg Video Player** 挂在 GameObject 上，填写 Source，在 Play Mode Inspector 中可以预载、播放、暂停、停止和拖动时间轴。组件只播放视频；音轨由 MajdataPlay 现有音频系统处理。

插件分为播放和可选的录制两部分（见下文「程序集与目录」），都不引用任何 MajdataPlay 程序集。日志、录制文件的创建、自定义渲染管线的相机捕获和 Android MediaCodec 组件查询由宿主安装（见下文「宿主服务」）；MRP 与插件互不引用，由游戏把两者连接起来。本项目绑定的原生 ABI 是 FFmpeg **9.0.1**；请使用 [Tools~/FFmpeg](Tools~/FFmpeg) 的构建脚本，不能混用其他主版本的库。Mono / IL2CPP 使用同一套直接 P/Invoke 和带 `MonoPInvokeCallback` 的静态回调。

支持的全部软件解码格式、平台硬件解码矩阵及实际 Player 限制见 [当前 FFmpeg 解码格式支持](Tools~/FFmpeg/CODEC-SUPPORT.md)。

## 程序集与目录

| 目录 | 程序集 | 引用 | 内容 |
| --- | --- | --- | --- |
| `Runtime/` | `MajdataPlay.FFmpeg` | `FFmpeg.AutoGen`、`Unity.Burst`、`Unity.Mathematics` | 播放（`FFmpegVideoPlayer`、`FFmpegVideoDecoder`、解码会话、帧转换、硬件互操作、`FFmpegVideoPlanes` 着色器），以及录制也使用的共享部分：日志（`FFmpegLog`）、Profiler 作用域、像素内核与行带线程、码率统计、显卡目录与 CUDA 查询、`HardwareFallbackRoute` |
| `Editor/` | `MajdataPlay.FFmpeg.Editor` | `MajdataPlay.FFmpeg` | 播放器 Inspector、iOS 导出后处理 |
| `Recording/Runtime/` | `MajdataPlay.FFmpeg.Recording` | `MajdataPlay.FFmpeg`、`FFmpeg.AutoGen`、`Unity.Burst`、`Unity.Mathematics`、`Unity.RenderPipelines.Core.Runtime` | 录制：`FFmpegCameraCapturer`、`FFmpegVideoEncoder`、`FFmpegMediaMuxer`、`EncoderOptions`、捕获桥（`FFmpegCaptureBridges`）、输出文件 opener（`FFmpegOutputFiles`）、MediaCodec 查询（`FFmpegMediaCodec`）、捕获转换与编码会话、`FFmpegCaptureNv12` 着色器 |
| `Recording/Editor/` | `MajdataPlay.FFmpeg.Recording.Editor` | `MajdataPlay.FFmpeg.Recording` | capturer Inspector |
| `AutoGen/Runtime/` | `FFmpeg.AutoGen` | — | FFmpeg C 接口的 C# 绑定（MIT，来自 `TeamMajdata/FFmpeg.AutoGen` 的 Unity 包，生成代码） |
| `Native/` | — | — | 原生库与桥接（播放和录制共用） |

录制依赖播放，播放不依赖录制：只需要播放的项目可以不包含整个 `Recording/` 目录（作为子模块使用时用 sparse-checkout 排除，见下文「仓库结构与使用方式」），不必再逐个删除编码、捕获文件和着色器。两部分的命名空间相同（`MajdataPlay.FFmpeg`、`MajdataPlay.FFmpeg.Internal`、`MajdataPlay.FFmpeg.Editor`），类型名、脚本 GUID 与序列化数据不随目录变化；使用录制 API 的程序集需要在 asmdef 中额外引用 `MajdataPlay.FFmpeg.Recording`。播放程序集只通过 `InternalsVisibleTo("MajdataPlay.FFmpeg.Recording")` 向录制程序集开放共享的内部成员，不为此公开 API。原生库仍包含编码器；只用播放并不会缩小 `Native/` 的体积。

## 仓库结构与使用方式

| 路径 | Unity 是否导入 | 内容 |
| --- | --- | --- |
| `Runtime/`、`Editor/`、`Recording/`、`AutoGen/`、`Native/` | 是 | 上表的插件程序集、绑定与原生库 |
| `Tests/EditMode`、`Tests/PlayMode` | 是，但只在定义 `UNITY_INCLUDE_TESTS` 时编译 | Unity Test Framework 测试（`MajdataPlay.Tests.FFmpeg`、`MajdataPlay.Tests.FFmpeg.PlayMode`） |
| `Tools~/FFmpeg` | 否（以 `~` 结尾的目录不导入） | 原生库与 `FFmpegUnityBridge` 的构建脚本、锁文件、补丁和审计记录 |
| `Tools~/Tests/FFmpegValidation`、`FFmpegArtifactValidation`、`FFmpegBuildValidation` | 否 | .NET 9 验证程序、Python 回归测试、隔离 Unity 工程脚本 |
| `ThirdParty~/FFmpeg.AutoGen` | 否 | Git 子模块 `TeamMajdata/FFmpeg.AutoGen`，固定在与 `Native/` 同 ABI（FFmpeg 9.0.1）的提交；构建脚本用其中的公开头文件，`AutoGen/` 是从它的 `Unity/` 目录原样拷贝的（`Tools~/FFmpeg/sync-autogen.py` 同步，`--check` 校验一致） |
| `package.json` | 否（只在作为 UPM 包时生效） | UPM 清单 `net.majdata.majffmpeg` |

所有会被 Unity 导入的文件（包括 `package.json`、`LICENSE`、`MIGRATION.md`）都带 `.meta`，放进其他工程时不会生成新文件，GUID 与 MajdataPlay 内置目录时相同。

依赖：Unity 6000.3.17f1（OpenHarmony Player 使用团结引擎，见下文「OpenHarmony」）；`com.unity.burst`、`com.unity.mathematics`；录制另需 `com.unity.render-pipelines.core`；测试需 `com.unity.test-framework`。

### 作为 Git 子模块（MajdataPlay 的方式）

```bash
git submodule add https://github.com/TeamMajdata/MajFFmpeg.git Assets/Plugins/MajdataPlay/FFmpeg
git submodule update --init --recursive
```

目录位置不影响 GUID，可以放在 `Assets/` 下任意位置。`FFmpeg.AutoGen` 绑定已包含在 `AutoGen/` 中，宿主工程不需要、也不能再把 `net.majdata.ffmpeg-autogen` 登记为包（同名程序集会冲突）。只使用插件时不必初始化嵌套子模块 `ThirdParty~/FFmpeg.AutoGen`，它只供构建工具使用。

不需要的部分用子模块的 sparse-checkout 排除（只影响工作区，不改本仓库，也不会让子模块显示为已修改）：

```bash
cd Assets/Plugins/MajdataPlay/FFmpeg
# 只播放：去掉录制；测试程序集也引用录制，需要一起去掉
git sparse-checkout set --no-cone '/*' '!/Recording/' '!/Recording.meta' '!/Tests/' '!/Tests.meta'
# 不发布的平台，例如 iOS 与 Linux（保留 Editor 所在平台的库，否则 Editor 内无法播放）
git sparse-checkout add '!/Native/iOS/' '!/Native/iOS.meta' '!/Native/Linux/' '!/Native/Linux.meta'
```

原生库存放在 GitHub 的 Git LFS（下载匿名），克隆前需要安装 git-lfs。sparse-checkout 只影响工作区；要少下载平台，再设置 `git config lfs.fetchexclude "Native/iOS/**,Native/Linux/**"`（见 [MIGRATION.md](MIGRATION.md)「原生库体积」）。

### 作为 UPM git 包

```json
"net.majdata.majffmpeg": "https://github.com/TeamMajdata/MajFFmpeg.git#<tag>"
```

`FFmpeg.AutoGen` 绑定随包提供，不需要另外登记。这种方式总是包含录制和全部平台的原生库；测试只在工程清单的 `testables` 列出本包时编译。

### 在本仓库运行验证

- 托管检查：`dotnet run --project Tools~/Tests/FFmpegValidation/FFmpegValidation.csproj`（单独克隆时加 `-p:UnityScriptAssemblies=<已导入的工程>/Library/ScriptAssemblies`，详见该目录 README）。
- 构建与原生审计：`python3 -B -m unittest discover -s Tools~/Tests/FFmpegArtifactValidation`、`python3 -B Tools~/Tests/FFmpegBuildValidation/test_*.py`、`python3 -B Tools~/FFmpeg/verify-artifacts.py`。
- Unity 测试需要一个宿主工程：在包含本仓库的工程的 Test Runner 中运行上述两个测试程序集；MajdataPlay 中可用其 `Tools/Tests/Run-UnityTests.ps1 -AssemblyNames "MajdataPlay.Tests.FFmpeg;MajdataPlay.Tests.FFmpeg.PlayMode"`。

## 使用

```csharp
using MajdataPlay.FFmpeg;
using UnityEngine;
using UnityEngine.UI;

public sealed class VideoExample : MonoBehaviour
{
    [SerializeField] FFmpegVideoPlayer _player;
    [SerializeField] RawImage _image;

    async void Start()
    {
        // 分辨率变化和硬件回退时纹理可能更换，所以应持续监听。
        _player.TextureChanged += (_, texture) => _image.texture = texture;
        // 播放器已通过 FFmpegLog 记录错误；ErrorReceived 可用于更新自己的 UI。
        _player.PreferredDecoderType = VideoDecoderType.Hardware;
        _player.PreferNativeTextures = true;
        await _player.PreloadAsync(System.IO.Path.Combine(Application.persistentDataPath, "movie.mp4"));
        _player.PlaybackRate = 1.25f;
        await _player.SeekAsync(3.5); // seconds，精确解码到目标所在帧
        _player.Play();
    }
}
```

可以在 Inspector 指定 Target Renderer（默认材质属性 `_MainTex`），或 Target Texture（已有 RenderTexture）。不指定输出对象时，直接使用 `Texture` / `TextureChanged`；`RawImage` 的 UV 不需要额外上下翻转。URP 材质可把 Texture Property 改为 `_BaseMap`。保持播放器组件启用，异步准备、显示与事件依赖 `Update`。

如果播放器已发布纹理，关闭或重建解码器时会发送一次 `TextureChanged(null)`，并保留调用方提供的 RenderTexture。若 Target Renderer 仍显示播放器写入的纹理，则只还原对应纹理属性。优先使用先前的覆盖值，然后依次检查 SpriteRenderer 的 `_MainTex` 和共享材质纹理。都不可用时使用黑色纹理。这样会保留属性块中其他属性的最新值，也不会覆盖其他组件已替换的视频纹理。

| API | 语义 |
| --- | --- |
| `Url`, `Preload(path)`, `PreloadAsync(path, token)` | 本地路径、已授权 Android SAF `content://` URI 或受支持 URL；打开、读取信息并显示首帧，时间不推进 |
| `Prepare()`, `PrepareAsync(token)` | 使用已设置的 Url；异步完成意味着首帧已显示 |
| `Play()`, `Play(path)`, `Pause()`, `SetPause(bool)` | 基本控制；预载中调用 Play 会在准备后播放 |
| `Stop()` | 暂停并异步回到开头，保留已准备资源；不可 seek 的输入则关闭 |
| `Close()` | 取消工作、关闭媒体和释放显示资源；主线程不等待阻塞 I/O |
| `Time`, `Length` | 与 VLC 一致，毫秒；Time 可写 |
| `TimeSeconds`, `LengthSeconds`, `SeekAsync(double)` | 秒；SeekAsync 完成意味着目标帧已显示或到达输入结尾 |
| `SeekTo(TimeSpan)`, `Position` | 时间跳转；Position 是 0–1 的归一化位置 |
| `PlaybackRate` | 1/16–16 倍速；不支持倒放；倍速变化保持时间连续 |
| `Loop`, `NextFrame()` | 循环；暂停并向前显示一帧 |
| `State`, `IsPrepared`, `IsPlaying`, `IsBuffering`, `IsSeekable` | 状态；准备、暂停和显式 seek 期间时间不推进，播放缺帧仅报告缓冲，时钟继续推进供解码器追赶 |
| `Texture`, `Width`, `Height`, `FrameRate`, `CodecName` | 当前输出与媒体信息；CodecName 是视频编码，如 h264 |
| `CurrentBitRate`, `BitRate` | 当前画面附近约 1 秒的视频压缩码率估计、视频流平均码率，均为 bit/s；未知为 0，Inspector 自动换算单位 |
| `DecoderType`, `DecoderName`, `DecoderDevice` | 当前会话的实际解码后端类型、AVCodec 名称与设备描述；需在准备后读取 |
| `TransferMode`, `HardwareFallbackReason`, `LastError` | 实际纹理传输模式和诊断 |
| `PreferredDecoderType` | Software 使用 FFmpeg 软件解码；Hardware 优先硬件后端，依次尝试 GPU 共享、硬件解码加 CPU 上传、软件解码 |
| `PreferNativeTextures` | 默认 true；false 可直接选择硬件解码加 CPU 上传，便于兼容性排查 |
| `RequireHardwareDecoding` | 保留已有严格 GPU 模式语义，覆盖上述偏好；硬件共享不支持或运行中失败时报告错误，禁止 CPU 上传及软件回退 |
| `HardwareFallbackRoute` | Unity 渲染用显卡无法硬解时的回退路线：默认 `OtherGpus` 依次尝试其余显卡（硬解 + CPU 上传），全部失败再软解；`SoftwareCodec` 直接软解。下次打开媒体时生效，严格 GPU 模式只使用 Unity 显卡 |
| `Prepared`, `Started`, `Paused`, `Stopped`, `EndReached`, `SeekCompleted` | 主线程事件 |
| `TextureChanged`, `FrameReady`, `TimeChanged`, `ErrorReceived` | 输出变化、帧序号、毫秒位置、错误信息 |

所有组件 API 在 Unity 主线程调用。控制时间使用单调时钟，不受 `Time.timeScale` 影响。连续 seek 只保留最后一次请求，旧 `SeekAsync` 被取消。更换 Url / Close / 销毁对象会取消尚未完成的任务；后台线程退出后关闭 FFmpeg。音轨数据包被跳过。预载不是将整个文件读入内存，帧队列默认仅 3 帧，Inspector 可调整到 1–8 帧。

Player 和解码线程共用解码会话持有的唯一单调播放时钟，时间读取、倍速和播放状态修改都在会话锁内完成，无需每帧同步两套时钟。播放期间，解码线程在新帧已经到期时淘汰它替代的旧帧，保留最新到期帧和未来帧。满队列时最多额外持有一张待入队候选帧，并按候选帧到期时间等待；不需要增大缓存才能跳过已过期画面。暂停和显式 seek 时停止淘汰，准备首帧与逐帧播放仍按顺序取帧。主线程在同一队列锁内选择最新到期帧，避免与后台替换竞态。

倍速超过解码吞吐时，解码线程在硬件下载、RGBA 转换或原生映射之前丢弃过期输出，落后期间跳过非参考帧（`AVDISCARD_NONREF`），恢复按时解码后再启用完整输出。落后超过约 0.1 秒实际时间时，可 seek 输入跳到已到期、且严格晚于解码位置的最近关键帧；没有新的到期关键帧就继续顺序解码。避免跳到尚未到期的整段 GOP 后等待。最后一张未转换源帧保留到 EOF，以便显示真正的终点画面。暂停、显式 seek、准备首帧与逐帧播放仍保持精确帧语义。

主线程呈现频率不超过视频标称帧率（限制在 24–120 FPS），不会随倍速线性增长。解码线程对高倍速过期输出限制转换频率，将吞吐留给参考帧解码；保持真实 PTS，由有界队列保留最新到期帧。播放缺帧仅通过 `IsBuffering` 报告，播放时钟继续推进。长 GOP、参考帧密集的输入仍可能低于请求的画面采样率，高倍速通过跳帧追赶时间轴，不要求每个源帧都被呈现。

Windows 三种渲染 API 优先使用与 Unity 同适配器的独立 D3D11VA 设备。工作线程完成 NV12 到 RGBA 的 GPU 转换及完成等待，再发布呈现设备上的共享纹理。24 槽有界池保留纹理直到最后一个 AVFrame 引用和 GPU 呈现包释放；没有新视频输出时也提交非阻塞回收事件，避免池满后停止回收。Unity render thread 仅复制已完成的 RGBA 表面，不进入解码器 immediate context。工作线程的完成标记同时覆盖前序 decode 工作，staged 路径最多每 16 个 packet 同步一次，旧路径保持 4；drain/seek 强制同步。D3D12 共享复制复用纹理、句柄和命令资源，避免逐帧创建。

独立 D3D11VA 不支持该编码或共享资源时，D3D12/Vulkan 可尝试原生视频后端。原生帧完成等待由解码线程执行，带取消与超时；提交时再次查询，仍未完成就跳过。Vulkan 原生帧池在初始化前安装公共同步回调，呈现使用非阻塞锁；解码器持有帧池时保留上一张纹理。此修复需要更新 FFmpegUnityBridge 并重启已加载旧库的 Unity/Player。正常 GPU 复制仍有成本，实际游戏帧时间须以目标 GPU、渲染 API 和场景的 Player 测试为准。

公开 API 遵循 [Microsoft .NET 命名约定](https://learn.microsoft.com/en-us/dotnet/standard/design-guidelines/capitalization-conventions)：类型和成员使用 PascalCase，参数使用 camelCase。播放器、解码器、选项、帧对象及硬件会话接口均提供英文 XML 文档。旧的小驼峰成员已移除：`time` 改为 `TimeSeconds`，`texture`、`isPrepared`、`isPlaying`、`playbackSpeed` 分别使用 `Texture`、`IsPrepared`、`IsPlaying`、`PlaybackRate`。此调整需要更新调用代码，不影响已有场景的序列化字段。

解码与纹理偏好在下一次打开媒体时应用，修改设置不会重标记或中断当前会话。Inspector 的 Preferred Decoder Type 提供 Software/Hardware 选择，旧场景序列化的硬件偏好保持兼容。

AV1 软件解码使用构建时静态链接的 `libdav1d`（也兼容包含 `libaom-av1` 的同 ABI 构建）；硬件路径单独选择 FFmpeg 的 `av1` 或 Android 的 `av1_mediacodec`；OpenHarmony 没有对应的硬件解码器，AV1 始终使用软件解码。FFmpeg 内置 `av1` 本身不能执行软件解码，不能把成功打开它视为软件回退成功。旧原生库未包含这些软件解码器时，会明确提示重建；仅更新 C# 代码无法补齐 AV1 解码能力。按 `Tools~/FFmpeg` 重建对应平台库后，重启已加载旧库的 Unity Editor / Player。

项目原生库的 AV1 8-bit / 10-bit 软件路径覆盖 Windows x86/x64、Linux x64、Android ARMv7/ARM64、macOS x64/ARM64 和 iOS ARM64；构建脚本也支持 iOS 模拟器 ARM64/x64。10-bit 解码后仍通过现有 RGBA32 软件上传路径显示，不代表 HDR 输出或完整保留 10-bit 显示精度。各目标的实际运行范围见 [验证记录](Tools~/Tests/FFmpegValidation/RESULTS.md)。

## 日志与性能记录

日志统一通过插件自己的 `FFmpegLog` 输出，message 以 `[Player]`、`[Decoder]`、`[Session]` 或 `[Interop]` 标识组件。Debug 记录控制、seek 与资源生命周期；Info 记录视频编码、实际解码器、硬件 API/设备描述及纹理传输路径；Warning 记录回退及原因；Error 记录打开或播放失败。不会为每帧输出日志。

插件不依赖项目的日志程序集。日志级别是 `FFmpegLogLevel`（`Debug`、`Info`、`Warning`、`Error`），宿主实现 `IFFmpegLogSink.Log(FFmpegLogLevel level, string message)` 并赋给 `FFmpegLog.Sink` 来接收日志；该属性可在任意线程读写，赋值 `null` 恢复默认 sink。默认 sink 写入 Unity logger（tag `FFmpeg`；`Debug`/`Info` 为 `LogType.Log`），因此单独使用插件时无需任何设置。sink 会在主线程及解码、编码、混流工作线程上被调用，必须线程安全、尽快返回且不抛异常。

MajdataPlay 在其仓库的 `Assets/Scripts/Misc/Diagnostics/MajDebugFFmpegLogSink.cs` 中安装自己的 sink（`SubsystemRegistration` 时及每次 Editor 域重载后），把日志按相同级别以 tag `FFmpeg` 写入 `MajDebug`；日志落盘与过滤沿用项目的 `MajDebug.SetLogWriter` / `MinLogLevel` 配置。

设备描述区分 Unity 渲染 GPU 和解码设备：共享路径会注明是否匹配 Unity，独立硬件解码设备标为 FFmpeg/系统默认设备，不能将渲染 GPU 型号当成已查询到的独立解码设备型号。Android 的 `h264_mediacodec`、OpenHarmony 的 `h264_ohcodec` 等名称是 FFmpeg 包装器名称；厂商组件名未通过其公共 API 暴露。`DecoderType=Hardware` 表示正在使用平台硬件解码后端；VideoToolbox 对 HEVC/ProRes 等编码允许系统内部选择实现，不能仅据后端类型断言所有编码都在物理硬件上执行。

启用 Unity Profiler 时，插件内部的 `FFmpegProfilerScope` 记录 `FFmpeg.Player.Update`、`Present`、`CpuUpload`，以及解码打开、读帧、seek、硬件帧下载、RGBA 转换和原生图像导入等作用域。调用处不再添加外围宏，由 `FFmpegProfilerScope` 与 Unity Profiler API 自身的 `Conditional` 控制采样调用。工作线程按 [Unity 的线程采样接口](https://docs.unity3d.com/6000.3/Documentation/ScriptReference/Profiling.Profiler.BeginThreadProfiling.html) 注册为 `FFmpeg / Decoder`，并在退出时注销；其记录可在 Profiler Timeline 查看。这些计时覆盖 CPU 调用，不代表 GPU 命令执行时长。

录制同样无需 Deep Profile（与其他采样一样需要 Development Build 或 Editor）：主线程记录 `FFmpeg.Capturer.Capture`（槽位预留与录制命令）、`FFmpeg.Capturer.CompleteReadback` 及其中的 `FFmpeg.Capturer.CopyReadback`（回读数据拷贝）；编码线程注册为 `FFmpeg / Encoder`，记录 `FFmpeg.Encoder.Open`、`Encode`、`ConvertRGBA`（CPU 转换回退）或 `CopyNV12`（GPU 转换）、`UploadHardwareFrame`（VAAPI）、`Hardware.SendFrame` / `Software.SendFrame`、`Hardware.ReceivePacket` / `Software.ReceivePacket`、`WritePacket` 和 `Complete`；`FFmpegRecorder` 的音频写盘线程注册为 `FFmpeg / Recorder Audio` 并记录 `FFmpegRecorder.WriteAvailableAudio`，停止后的混流与转移记录为 `FFmpegRecorder.Mux`（线程池线程）和 `FFmpegRecorder.MoveToOutputDirectory`。GPU 缩放、转换与回读拷贝由 Unity 自带的渲染线程采样（如 `Gfx.RequestAsyncReadbackData`、`Gfx.UpdateAsyncReadbackData`）反映；CPU 转换回退的行带线程不调用 Profiler，其耗时包含在 `ConvertRGBA` 中。

播放器会话按队列容量加 2 预分配呈现帧容器，供工作线程、队列和主线程流转；帧释放原生资源后归还本会话。稳定解码、RGBA 转换和呈现使用复用容器，`EAGAIN` 比较不装箱，Android 图像释放委托只在建立硬件会话时创建。这里的无分配指预热后的托管 GC 分配；FFmpeg 原生帧引用、像素缓冲区及驱动内部仍按各自生命周期分配和释放。

CPU RGBA 上传路径按 `DecoderOptions.ConversionThreadCount`（默认在逻辑处理器不超过 4 个时为 1，否则为 `clamp(处理器数 - 2, 1, 4)`）让 libswscale 按 slice 多线程转换，并把垂直翻转或旋转复制分成 16 行对齐的行带交给按需创建的后台线程；这些线程不调用 Unity API，预热后不产生托管分配。翻转/旋转复制是 Burst 编译的 `VideoPixelKernels.CopyRgbaLines`（180° 按 4 像素向量反转，90°/270° 在 32×32 块内按 4×4 向量转置）；Burst 未启用或 Editor 尚在异步编译时运行同一份托管代码，结果逐像素相同。验证方法见 [多线程 RGBA 转换](Tools~/Tests/FFmpegValidation/README.md#多线程-rgba-转换)。

公开 `FFmpegVideoDecoder` 构造器与 `DecodedVideoFrame.CopyToSoftware()` 保留独立帧对象的所有权语义，返回对象仍会分配。内部复用帧不通过播放器事件暴露，避免已释放的外部旧引用影响后来租用的帧。打开、seek 日志、回退、纹理重建及调用方事件处理器不在稳定逐帧零 GC 范围内。

## 图形后端与纹理传输

五种请求的图形后端均有 Unity 纹理上传通用路径。硬件路径在运行时探测；`TransferMode` 反映实际路径。需要保证显示帧不经过 CPU 像素回读/上传时，请在 Preload/Prepare 前设置 `player.RequireHardwareDecoding = true`：这时驱动、格式或插件不满足条件会直接报错，不会自动上传 CPU 像素。FFmpeg 打开输入时仍可能为获取元数据执行软件探测解码，这些探测帧不用于显示。

| 后端 | 通用播放 | 可选原生路径 |
| --- | --- | --- |
| D3D11 | RGBA 上传 | 同适配器独立 D3D11VA 解码，工作线程在 GPU 上转为已完成 RGBA，渲染线程只复制；无 CPU 回读 |
| D3D12 | RGBA 上传 | Windows：优先独立 D3D11VA 工作线程转换与共享复制；不支持时尝试 Unity D3D12 device 上的 D3D12VA；均无 CPU 回读 |
| OpenGL / OpenGL ES | RGBA 上传 | Windows OpenGL Core：WGL_NV_DX_interop2 共享 D3D11VA 转换后的 RGBA 纹理；Linux/Android/OpenHarmony 可使用 VAAPI/MediaCodec/OHCodec 硬件解码后 CPU 上传 |
| Vulkan | RGBA 上传 | Windows：优先独立 D3D11VA 工作线程转换与共享复制，再尝试 Vulkan Video。Linux/Android：优先 Vulkan Video，再尝试 VAAPI DMA-BUF/MediaCodec AHardwareBuffer。OpenHarmony：OHCodec native window。均无 CPU 像素回读 |
| Metal | RGBA 上传 | VideoToolbox 的 NV12 CVPixelBuffer 通过 CVMetalTextureCache 零拷贝映射平面；着色器再在 GPU 转为 RGBA |

Metal 的平面映射和 Windows OpenGL 的纹理映射不复制像素，但最终 RGBA 显示包含 GPU 转换。Windows 四条硬件路径都避免 CPU 像素回读/上传；D3D12、Vulkan 仍有 GPU copy，不能将其称为严格的端到端零拷贝。外部纹理必须保留帧引用直到 GPU 完成；原生桥接承担此生命周期，不应自行释放返回的 Texture。

非严格模式下，共享不可用时仍先保留硬件解码：D3D11VA/VAAPI/VideoToolbox 在工作线程下载原始硬件帧并转为 RGBA；Android 重开无 Surface 的 MediaCodec 硬件 ByteBuffer 输出，OpenHarmony 重开无 native window 的 OHCodec 硬件 NV12 输出。Unity 主线程只上传已准备的 RGBA。该路径报告 `Hardware decode + CPU RGBA upload`，确实包含 CPU 像素传输；它失败后才改用 `Software RGBA upload`。恢复会保留播放/暂停状态与可 seek 输入的时间位置，输入打开及 I/O 仍在工作线程执行。

多显卡回退：Windows 通过 DXGI 枚举硬件适配器（排除 Microsoft Basic Render Driver 等软件适配器，序号即 FFmpeg D3D11VA 设备字符串），Linux 通过 `/sys/class/drm/renderD*` 枚举 DRM render node（跳过 `vgem`）。Unity 渲染用显卡按 `SystemInfo` 的 PCI vendor/device ID 识别并排在首位；识别不到时以系统默认（第一个）适配器代替。PCI ID 与名称完全相同的显卡只保留第一个：相同型号的编解码能力一致，虚拟显示适配器（如 MuMu、GameViewer）也会重复列出其渲染显卡。`HardwareFallbackRoute = OtherGpus` 时，Unity 显卡上的全部硬件路径（共享纹理、原生后端、硬解 + CPU 上传）创建设备、打开解码器失败或在 `get_format` 拒绝硬件格式后，解码器在同一工作线程上于下一块显卡创建独立 D3D11VA/VAAPI 设备，把尚未释放的同一 packet 重新送入，继续硬解并经 CPU 上传；其他显卡的纹理无法与 Unity 共享，因此这条路径必然包含 CPU 像素传输。所有显卡都失败后才打开多线程软件解码器。为保证拒绝发生在 packet 仍待发送时，还有后续显卡可试的硬件 codec 使用单线程。`SoftwareCodec` 或 `RequireHardwareDecoding` 时不尝试其他显卡。`DecoderDevice` 会注明设备序号/路径、PCI ID 及“Unity renderer GPU”/“other GPU”，`HardwareFallbackReason` 记录各显卡的失败原因。macOS/iOS 的 VideoToolbox、Android MediaCodec 与 OpenHarmony OHCodec 由系统选择硬件，两种路线行为相同。

Windows/Linux/Android/OpenHarmony 的 Vulkan 桥接必须保持 PluginImporter 的 **Preload** 开启，以便在 Unity 创建设备前协商视频队列、扩展和功能；Apple 桥接使用显式注册。替换原生库或更改该设置后重启 Editor。Windows/Linux/Android/OpenHarmony 桥接 ABI 为 **4**，Apple 保持 **2**。D3D12 需要 Unity D3D12 V8 插件接口，原生解码要求设备支持相应视频解码与视频处理格式；OpenGL 需要 WGL_NV_DX_interop2；Windows Vulkan 的 D3D11VA 共享回退需要 Win32 外部内存与 keyed mutex。

Vulkan Video 路径要求 Vulkan 1.3、timeline semaphore、synchronization2、YCbCr 采样、对应编码的 video decode 扩展，以及可供 FFmpeg 独立使用的队列。插件保留 Unity 原有功能链，为 FFmpeg 分配独立队列，并用解码帧的 timeline semaphore 同步显示与帧复用。若驱动不接受扩展后的设备创建请求，会恢复 Unity 原本的设备请求，日志报告原因并尝试平台后端。当前原生 GPU 转换支持单图像 NV12/P010/P016 SDR 帧；不支持的布局、格式或 HDR 会触发明确的回退/错误。

原生解码器与图形 API 分开检测。只有 FFmpeg 编译支持、编码配置、GPU 与驱动同时满足条件才会使用 D3D12VA 或 Vulkan Video，不能由 Unity 使用 D3D12/Vulkan 推断硬解一定可用。根据平台选择独立或原生后端，初始化失败时尝试兼容后端；非严格模式再允许硬解加 CPU 上传、最后软件解码。`RequireHardwareDecoding` 允许在无 CPU 像素传输的硬件后端之间回退。`DecoderDevice`、`TransferMode` 和日志会报告实际选中的路径；新路径分别报告 `D3D12VA native decode + GPU conversion (no CPU readback)` 和 `Vulkan Video native decode + GPU conversion (no CPU readback)`。VP8 等没有对应 FFmpeg 硬件配置的编码仍会按既定策略回退。

Linux 路径按 Vulkan 物理设备的 DRM render node 创建 VAAPI 解码设备，使用 `AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_DIRECT` 导出 DMA-BUF；解码完成同步在工作线程等待，不映射视频像素。需要系统提供对应显卡的 VAAPI 驱动、DRM render node 访问权限，以及 Vulkan DMA-BUF、DRM modifier、foreign queue 扩展。播放器随库打包 libva/libdrm，不打包显卡驱动。目前硬件转换支持 8-bit NV12 SDR BT.601/709；不支持的 P010/HDR 等格式明确失败，严格模式下不回读。

Android GPU 路径需要 API 26+、Vulkan 1.1 与 AHardwareBuffer/外部同步/YCbCr 采样能力。通过 JNI MediaCodec 的硬件 codec 选择器输出到 PRIVATE AImageReader，导入 AHardwareBuffer 和 acquire fence；帧被 GPU 使用完后才归还 reader。API 23–25 仍可加载 FFmpeg，并可尝试 MediaCodec ByteBuffer 加 CPU 上传，但不能开启 AHardwareBuffer 共享。首版 GPU 转换支持 SDR BT.601/709，HDR 不做隐式错误转换。APK 内输入文件需先提取；这只复制编码后的文件，不是解码像素回读。

原生互操作代码在 [Tools~/FFmpeg/Native](Tools~/FFmpeg/Native)，附有 Unity `PluginAPI` 和 Vulkan 头文件及许可。平台编译与实际设备验证范围见下方测试结果；尤其 Android/Linux Vulkan 的设备兼容性不能由交叉编译结果代替。另见 [Unity 外部纹理文档](https://docs.unity3d.com/6000.3/Documentation/ScriptReference/Texture2D.CreateExternalTexture.html) 和 [FFmpeg 硬件帧接口](https://ffmpeg.org/doxygen/trunk/hwcontext_8h.html)。

## 平台与输入边界

- Windows x86 / x64、Linux x64、Android ARMv7 / ARM64、OpenHarmony ARM64、macOS x64 / ARM64、iOS ARM64；使用各目标的原生库及正确 PluginImporter 设置。当前 Apple 产物最低 macOS 11 / iOS 15，构建需要 macOS 与 Xcode SDK。
- Android APK/JAR 中的 StreamingAssets 不是普通文件：先通过 UnityWebRequest 复制到 `persistentDataPath` 再打开。普通本地路径、`file://` 和 FFmpeg 构建启用的 URL 协议可以使用；HTTPS 能力取决于构建的 TLS 后端。
- 默认 I/O 超时 15 秒，探测大小、分析时长和图像大小均有上限。销毁对象通过 AVIO interrupt 中断阻塞 I/O；第三方协议若不检查该回调，工作线程仍需等它返回。
- 软件路径处理 BT.601 / BT.709 / BT.2020 矩阵和 full/limited range，输出 RGBA8；支持常见 90° 倍数旋转。没有 HDR 色调映射、字幕、DRM 或音轨输出。
- `BGManager` 使用此组件预载和播放谱面背景视频，通过 `TextureChanged` 更新 UI 纹理；保留原有音频同步方式。

### Android SAF 原生 content 输入

已获读取授权的 SAF `content://` URI 可以直接传给 `Url`、`PreloadAsync` 或 `Play(path)`。播放器和解码器把它作为 **opaque 输入** 原样交给 FFmpeg 的原生 `content` 协议：不对 document ID 的 `%2F` / `%3A` 做 unescape，不用 `Uri.LocalPath` 转成文件路径，也不改写 authority 大小写、query 或 URI 自身的引号。请直接使用授权流程返回的 URI，不自行拼接路径或添加命令行包装引号。

此输入路径不经过宿主的存储层（例如游戏的文件存储 facade），也不完整复制到本地文件缓存。可打开的内容和 seek 能力取决于原生库、provider 及编码容器：provider 可能仅提供不可 seek 的流；需要随机访问的 MP4 探测、精确 seek、回零或循环可能无法完成。不要仅因 URI 以 `content://` 开头就假定 `IsSeekable` 为 true，也不要将不可 seek 输入失败误记为已实现缓存兜底。

Android Player 在主线程的 Prepare 和重新创建回退会话时初始化 native content 所需的 JNI/应用上下文。**软件解码同样必须执行该初始化**，不能依赖之前成功配置 MediaCodec、GPU 共享或其他硬件解码路径。输入协议初始化不代表已选用硬件解码；实际后端仍由解码偏好和运行时能力决定。

调用方负责先取得并保持有效的 SAF 读取授权；播放器不发起 picker、不获取新权限，也不绕过 provider 权限或 DRM。加载的 FFmpeg 必须启用 `android_content`（对应 `CONFIG_ANDROID_CONTENT_PROTOCOL`，运行时协议名为 `content`）；未包含该协议时解码器在打开前明确抛出 `NotSupportedException`。Android 构建的能力不能外推到 Windows 或其他平台。provider/JNI 若阻塞且不检查 AVIO interrupt，取消或 I/O 超时仍需等待原生操作返回，不能保证立即终止第三方调用。

**APK/JAR StreamingAssets 的边界不变**：`jar:file://...!/assets/...` 不是 SAF URI，也不是普通本地路径，仍需先通过 UnityWebRequest 提取编码文件再打开。托管归一化、Editor 初始化 guard 与 Windows 协议检查不调用 Android JNI；Android 两 ABI 的配置/二进制静态证据也不能替代设备验收。

2026-10-12 已在 **Mi MIX 2S / Android 15 API 35 / Unity 6000.3.17f1 / IL2CPP ARM64 / ARMv7** 的隔离 Player 中验证真实 SAF/native content：**两个 ABI 各 39 assertions PASS**，包含未经硬件 warm-up 的软件 `h264`、硬件 `h264_mediacodec` + CPU RGBA 上传、播放/暂停、前后 seek、近 EOF loop、Stop/Close，以及持久化读取授权的进程重启复用。运行时 `avio_enum_protocols(input)` 实测包含 `content`；实际输入可 seek。这项结果不代表主游戏场景、所有 provider、不可 seek/云端输入、授权撤销、阻塞取消或 GPU 原生纹理共享均已通过；完整实机结果与复现命令另记于 `Tools~/Tests/FFmpegValidation/RESULTS.md` 和相邻 README。

### OpenHarmony

> 实机验证（2026-12-25，Mate 60 Pro+、HarmonyOS API 26、Maleoon 910、团结引擎 1.11.4、IL2CPP、MajdataPlay 主游戏场景）：
>
> - VP8 使用软件解码打开；H.264 854×480 和 640×640 使用 `h264_ohcodec`，画面经 OH_NativeBuffer 导入 Vulkan，没有 CPU 拷贝。整首歌没有解码错误，图形内存保持不变。
> - 录制 1260×2720、60 fps，使用 `h264_ohcodec` 和 AAC：123 秒共 7378 帧，没有时间戳倒退，声音与原曲的相关系数不低于 0.998，音画偏差稳定。
>
> 尚未在实机验证：HEVC 解码与编码、seek、CPU 上传回退、播放或录制时切到后台、软件编码器，以及其他设备和系统版本。

| 项目 | 要求或范围 |
| --- | --- |
| 引擎 | 团结引擎 1.11（2022.3 API），IL2CPP |
| 系统与架构 | OpenHarmony / HarmonyOS 5.0.1（API 13）或更高，仅 ARM64 |
| 原生库 | `Native/OpenHarmony/arm64-v8a/` |
| 硬件解码 | H.264、HEVC（`h264_ohcodec`、`hevc_ohcodec`） |
| 软件解码 | 与其他平台相同；VP8、VP9、AV1、MPEG-4 等没有 OHCodec 解码器的编码始终使用软件解码 |
| 硬件编码 | H.264、HEVC（`h264_ohcodec`、`hevc_ohcodec`） |

Unity 6 不接受 `.asmdef` 和 `.meta` 中的 OpenHarmony 平台名，所以本仓库中的程序集定义不列出该平台，OpenHarmony 原生库的 `.meta` 也对所有平台禁用。用团结引擎构建前，需在工程副本中为程序集加入 `OpenHarmony`，并为该平台启用这些库，其中 `libFFmpegUnityBridge.so` 必须保持 Preload 开启；MajdataPlay 由其仓库的 `Tools/Tuanjie/convert_project.py` 完成。

解码依次尝试以下路径，每次回退都会在日志和 `HardwareFallbackReason` 中注明原因：

1. OHCodec 输出到 native window，图像导入 Unity 的 Vulkan 设备，不经过 CPU 像素传输。需要 Vulkan 图形后端、`VK_OHOS_external_memory` 与 YCbCr 转换，且桥接库须在引擎创建 Vulkan 设备之前加载；只支持 SDR 的 BT.601 / BT.709，HDR 与 BT.2020 会改用下一路径。解码器的输出缓冲数量有限，因此最多有 3 帧排队等待显示。
2. 同一硬件解码器不使用 native window，输出 NV12，转为 RGBA 后由 CPU 上传。
3. 软件解码。`RequireHardwareDecoding = true` 时只允许第 1 种路径，否则报错。

编码没有对应的 OHCodec 解码器时不会尝试前两种路径，只记录一条 Info 日志。前两种路径都禁止 OHCodec 选用系统的软件 codec。

录制经 Unity 回读取得画面，再交给 OHCodec 或软件编码器：

- OHCodec 只接受目标码率和 CBR/VBR 模式，FFmpeg 的包装器没有最大码率设置；`MaximumBitRate` 不受约束，`IsMaximumBitRateEnforced` 为 false。
- 包装器不把色彩信息交给 OHCodec，BT.709 limited-range 只写入容器。
- 编码器在首个关键帧才给出参数集，文件头推迟到那时写入；没有产生关键帧的录制会在结束时报错。
- 打开失败时使用同格式软件编码器，`RequireHardwareEncoding = true` 时报错。

输入必须是应用可以直接打开的路径，例如沙箱中的 `persistentDataPath`，或 FFmpeg 构建启用的 URL 协议。安装包 rawfile 中的 StreamingAssets 需先提取到沙箱。文件选择器返回的 `file://docs/...` URI 不是沙箱路径，插件不转换，由宿主先复制文件。

## Camera 录制

本节与下文「音视频合成」的类型都在可选的 `MajdataPlay.FFmpeg.Recording` 程序集（`Recording/` 目录）。

`FFmpegCameraCapturer` 录制指定 Camera 的视频画面，无音频。SRP 的显示输出通过捕获桥取得：先用宿主经 `FFmpegCaptureBridges.Register` 注册、且 `Supports` 接受当前管线资产的第一个 `IFFmpegCaptureBridge`，没有时使用 Core RP 的 `CameraCaptureBridge`（URP、HDRP）；同一相机同时只在一个桥上注册，动作总是从添加它的那个桥上移除，即使录制期间注册发生变化。MajdataPlay 的 MRP 不执行 Core RP 捕获动作，由游戏注册的桥（见下文「宿主服务」）转发到 MRP，取得已 Resolve 的相机颜色。显式 RenderTexture 输出在整个 SRP rendering context 结束后复制，Built-in Render Pipeline 使用 Camera 的 post-render 回调；这些路径不改变 Camera 的 `targetTexture` 或 `rect`。切换管线或相机目标时重新选择捕获路径，暂停、停止或销毁相机时解除注册。

在 MajdataPlay 中，MRP 仅在存在录制回调时，将符合条件的独立主屏 Game 相机改为中间颜色 RT 输出，按「场景绘制 → Resolve → 录制回调 → FinalCopy」执行；未录制时保留原有直接输出与省带宽路径。共享颜色、Depth / Nothing 清除、非主屏或立体相机不强行重定向，跳过捕获并告警。除 iOS Metal 路径外，录制还会使用一张缩放用 RGBA8 RT 和固定数量的回读 RT（默认 R8 NV12，回退时 RGBA8），并进行编码所需的 CPU 像素回读。其他 SRP 的显示输出需要执行 Core RP 捕获动作或注册自己的捕获桥；显式 RenderTexture 输出需要触发 SRP end-camera 和 end-context 回调。URP Camera Stack 捕获 Base Camera 对应的最终合成画面。Screen Space Overlay Canvas 不属于 Camera 输出；需要录入 UI 时使用 Screen Space Camera 或 World Space Canvas。MRP 不因此新增 Camera Stack 支持，且游戏设置中的录制模式仍只控制 OBS，尚未接入自动 FFmpeg 录制。

```csharp
using MajdataPlay.FFmpeg;

var capturer = camera.gameObject.AddComponent<FFmpegCameraCapturer>();
capturer.TargetCamera = camera;
capturer.Options = new EncoderOptions
{
    Width = 1920,
    Height = 1080,
    FrameRate = 60,
    PreferredEncoderType = VideoEncoderType.Software,
    MaximumSoftwareThreads = 4,
    Format = VideoEncodingFormat.MPEG4,
    BitRate = 8_000_000,
    MaximumBitRate = 16_000_000,
    RateControlMode = VideoRateControlMode.VBR
};
await capturer.StartRecordingAsync(outputPath, cancellationToken);
// Pause keeps the encoder open and excludes the paused interval from the video.
capturer.PauseRecording();
capturer.ResumeRecording();
// Later, await finalization before reading or moving the file.
await capturer.StopRecordingAsync();
```

所有组件控制 API 在 Unity 主线程调用。编码与封装在一个后台线程执行，GPU 回读和编码共用 1–8 个固定槽位，默认 6 个；容量包含正在回读、排队和正在编码的帧。GPU 回读通常晚 2–3 帧才完成，3 个槽位在 60 FPS 下容易被占满，场景中序列化的 `BufferedFrameLimit` 应不少于 4（推荐 6）。所有槽位被占用时丢弃该次渲染并计入 `BufferOverflowFrames`；游戏渲染慢于 `FrameRate` 而缺少画面的帧率间隔计入 `SourceGapFrames`；`DroppedFrames` 为两者之和，停止时日志输出这两项与槽位峰值。PTS 保留实际单调时钟间隔，不压缩录制时间；不通过重复帧补齐 CFR。

每次渲染按其所在 Unity 帧开始时（capturer 的 `Update`，执行顺序最先）的录制时钟计时，与游戏计算该帧画面所用时刻一致，也排除了渲染前脚本与剔除耗时的抖动；每个 Unity 帧最多采集一次。时间戳不再逐帧独立向下取整：渲染与下一帧时刻相差不超过 0.75 帧时记为下一帧，晚于此才跳帧并对齐到最近的帧，因此渲染与录制帧率相同时，帧边界附近的计时抖动不会再产生“重复帧被丢弃、下一帧又跳过”的成对丢帧，时间戳与时钟偏差不超过 0.75 帧。渲染快于录制帧率时保留最接近各帧时刻的渲染。录制尺寸固定且必须为偶数，支持缩放 Camera 输出。除 Metal 直连外需要异步 GPU 回读支持；捕获是 SDR sRGB RGBA8，转换为 limited-range YUV，矩阵/原色为 BT.709，transfer metadata 为 sRGB，没有 HDR tone mapping。默认（`PreferGpuColorConversion = true`）在 GPU 上完成 RGBA→NV12：缩放 Blit 之后，`Recording/Runtime/Resources/FFmpegCaptureNv12.shader` 把缩放后的 RGBA 转为 `宽 × 高 × 1.5` 的 R8 回读 RT（上方为 Y 平面，下方为交错的 Cb/Cr 行，已是 top-first），回读量从每像素 4 字节降为 1.5 字节；编码线程只把平面复制进 AVFrame（YUV420P 编码器再拆分色度），不创建 CPU 转换线程，`ConverterThreadCount` 为 0、`UsesGpuColorConversion` 为 true。着色器对同样的 8 位 sRGB 码值使用 `VideoPixelKernels` 的定点系数（由 C# 传入）和整数运算，输出与 CPU 转换逐样本相同；行寻址只用 `Load` 与 `SV_Position` 的显存行号，与 AsyncGPUReadback 的行序一致，不依赖图形 API 的翻转约定。设备不支持该着色器（需 shader model 3.5 整数运算）、R8 渲染或 R8 回读，或 NV12 高度超过最大纹理尺寸时，日志说明原因并回退到 CPU 转换；设置 `PreferGpuColorConversion = false` 可直接使用 CPU 路径。CPU 路径的 RGBA→YUV420P/NV12 由 Burst 编译的 `CaptureFrameConverter` 在编码线程完成：直接按 bottom-first 行序读取回读缓冲区（不再先复制到 RGBA staging，也不再经过 libswscale），色度取 2×2 像素均值，灰色精确映射为中性色度；高度每满 32 行可多用一个线程（不超过 `MaximumSoftwareThreads`），按行对分带交给按需创建的后台线程，`ConverterThreadCount` 报告实际线程数。

`FrameRate` 是采样上限和时间戳的时间基准。游戏 120 FPS、录制 30 FPS 时，约每四次 Camera 渲染采一帧；游戏 30 FPS、录制 60 FPS 时，只能获得约 30 个真实画面/秒，相邻 PTS 跨两个目标时间槽，视频保持实际经过时间。低帧率、渲染卡顿或缓冲池满会降低流畅度；CBR/VBR 是编码器采用的控制模式，缺帧和画面复杂度仍可能使实际码率偏离目标，应观察 `CurrentBitRate`。

`PauseRecording()` 停止新采集并冻结录制时钟，保留同一个输出文件、编码器和已提交缓冲区。暂停前的 GPU 回读与编码仍可排空，因此刚暂停时统计可能继续变化；恢复不把暂停时长计入视频 PTS 或丢帧计数。录制时钟不受 `Time.timeScale` 影响。Unity Editor 工具栏的 Pause 不会自动调用录制暂停，会留下真实时间间隔；需要排除这段时间时先使用 capturer Inspector 的 Pause。

`FFmpegCameraCapturerEditor` 在单选场景组件的 Play Mode Inspector 中提供 Start Recording、Pause/Resume 和 Stop Recording。开始时选择新文件路径，停止时异步等待排空和文件尾写入。面板显示实际编码器、软件/硬件、格式、CBR/VBR、当前/目标/最大码率、软件线程数、尺寸、提交帧数、丢帧、时长、输出路径及错误/回退原因；配置修改在下次录制生效。帧率分别显示下一次配置、当前会话时间基准、成功提交帧率和游戏帧率，后两者使用约 0.5 秒窗口估算；队列追赶时提交速率可能短暂高于目标。当前码率按最近约 1 秒媒体时间计算，暂停保留读数，不表示暂停期间仍持续产生该墙钟吞吐量。多选仅编辑配置，Prefab 资产不提供录制控制。

`Options` 在开始时复制。修改选项、Camera、缓冲容量或 `ReadbackOrientation` 在下次录制应用；当前编码器身份与模式不会随偏好变化。`ReadbackOrientation.Automatic` 按 Unity Blit 捕获纹理的 bottom-first 行序解释；自定义渲染管线输出方向不同时可以明确选择 `TopFirst` / `BottomFirst`。

| API | 语义 |
| --- | --- |
| `StartRecordingAsync(path, token)` | 经 `FFmpegOutputFiles.Opener` 创建新的本地文件（选定编码器后才创建），扩展名选择容器；已有文件不覆盖；未安装 opener 时以 `InvalidOperationException` 失败；完成时已打开编码器并开始捕获 |
| `PauseRecording()`, `ResumeRecording()` | 暂停/恢复当前会话；暂停时长不进入视频；不在对应状态时不做操作，失效或取消的会话不会恢复 |
| `StopRecording()` | 停止接收新帧，异步排空，不阻塞 Unity 主线程 |
| `StopRecordingAsync()` | 等待 GPU 请求、编码延迟包、文件尾和资源释放；编码/写入失败会抛出异常 |
| `State`, `IsRecording`, `IsPaused`, `CanStartRecording`, `OutputPath`, `LastError` | 生命周期和诊断；CanStartRecording 表示组件启用且旧会话/GPU 资源已关闭，不验证设置和路径 |
| `EncoderName`, `EncoderType`, `RateControlMode` | 实际编码器、实际软件/硬件后端、实际 CBR/VBR；初始化前为 null |
| `EncoderDevice` | 实际编码设备：软件为 `Software`，硬件注明所用显卡及其是否为 Unity 渲染显卡；初始化前为 null |
| `EncodingFormat`, `Width`, `Height`, `FrameRate` | 当前或最近会话的固定录制格式/尺寸/时间基准 |
| `BitRate`, `MaximumBitRate`, `SoftwareThreadCount` | 会话目标、有效最大码率（bit/s）、实际 FFmpeg 软件 codec worker 数；硬件为 0 |
| `UsesMetalInput` | 当前或最近一次会话是否使用 Metal 直连 VideoToolbox，无原始像素 CPU 回读 |
| `PreferGpuColorConversion`, `UsesGpuColorConversion`, `ConverterThreadCount` | 下次录制是否优先 GPU NV12 转换；当前或最近会话是否实际使用 GPU 转换；CPU 转换线程数（GPU 转换或开始前为 0） |
| `CurrentBitRate`, `BytesWritten`, `EncodedFrames` | 最近约 1 秒媒体时间的视频压缩码率、压缩字节数、成功提交帧数；不包含容器开销 |
| `HardwareFallbackReason`, `DroppedFrames`, `TimeSeconds` | 硬件偏好回退原因、丢帧计数、捕获持续时间（排除初始化、录制暂停和停止排空） |
| `SourceGapFrames`, `BufferOverflowFrames` | 丢帧的两种原因：游戏渲染慢于录制帧率而缺少画面的帧率间隔；采集槽位或 IOSurface 池已满时丢弃的渲染（稳定渲染时非零说明槽位过少或编码过慢） |
| `Started`, `Stopped`, `ErrorReceived` | 主线程事件；Stopped 表示资源关闭，错误状态需同时检查 LastError |

CBR 设置目标码率以及相同的 min/max；VBR 使用独立目标和最大码率。VBV 后端通过约 1 秒缓冲限制，单帧和短时窗口仍会波动；libvpx/libaom 的 CBR 和单遍 VBR 均使用原生码率预算，复杂画面可能超出预算，也不保证低复杂度画面填满目标码率，`MaximumBitRate` 不表示每帧或瞬时负载硬上限。软件线程数限制 FFmpeg codec worker，不包含应用采集线程和驱动的辅助线程。默认情况下，硬件偏好仅回退到**同格式**的软件实现，不会偷偷改换编码格式；不支持请求的模式/码率约束时明确失败。

要禁止打开软件视频编码器，请同时设置 `PreferredEncoderType = VideoEncoderType.Hardware` 和 `RequireHardwareEncoding = true`。找不到合适的硬件、驱动打开失败或无法确认硬件能力时，`Open` 会在查找软件编码器前抛出 `NotSupportedException`，不会更换编码格式。该选项默认关闭，以保留已有录制行为。它只控制视频编码，不改变音频、解码或 GPU 回读方式。

`EncoderOptions.HardwareFallbackRoute` 决定 Unity 渲染用显卡没有可用硬件编码器时的路线（显卡枚举与识别同上文解码部分）：默认 `OtherGpus` 按系统顺序尝试其余显卡，全部失败再使用同格式软件编码；`SoftwareCodec` 直接使用软件编码。Windows 上 NVIDIA 显卡使用 NVENC：按 DXGI 适配器 LUID 匹配 CUDA 设备序号（`cuDeviceGetLuid`，需要驱动自带的 `nvcuda.dll`）并设置 NVENC 的 `gpu` 选项（在本机 NVIDIA 驱动上，交给 NVENC 一个 D3D11 设备虽能打开会话，但提交 CPU 帧会返回 EINVAL，因此不采用该方式）；AMD 显卡使用 AMF，把该适配器上创建的 D3D11 设备交给编码器派生 AMF 上下文；Intel 显卡使用 QSV（`h264_qsv`、`hevc_qsv`、`av1_qsv`、`vp9_qsv`），由该适配器上的 D3D11 设备派生 QSV 设备，会话因此运行在这块显卡上；CPU 帧均由编码器自行上传。其他厂商没有经过检查的 Windows 硬件编码器，直接跳到下一块显卡。Linux 上 NVIDIA 显卡使用 NVENC（按 PCI 位置匹配 CUDA 设备序号，需要 `libcuda.so.1`），Intel 显卡先在其 render node 上尝试 VAAPI、再尝试由同一 render node 派生的 QSV，其他显卡使用 VAAPI。QSV 依赖原生库中带 `MajdataPlay-QSV-RC-v1-…` 标记的码率控制检查补丁（Intel runtime 修正码率模式、目标/峰值码率或 VBV 缓冲时打开失败），缺少标记的旧库会拒绝 QSV 并按同格式回退；QSV 只能用目标码率等于最大码率表达 CBR，因此峰值等于目标的 VBR 请求不选用 QSV。QSV 运行时由 Intel 显卡驱动提供，录制器只链接静态 Intel VPL dispatcher。显卡列表不可用时沿用 FFmpeg 默认设备。成功切换到其他显卡时 `HardwareFallbackReason` 记录 Unity 显卡的失败原因，`EncoderDevice` 报告实际显卡。

Android API 29+ 的 MediaCodec 硬件录制会通过宿主安装的 `FFmpegMediaCodec.EncoderQuery` 查询请求的 CBR/VBR 模式、尺寸、帧率、码率范围和 CPU 输入格式，并以实际硬件组件名打开。未安装查询时与没有可用组件一样处理。允许软件回退时会使用同格式软件编码，`HardwareFallbackReason` 与警告日志注明缺少该查询。CBR 选择驱动的恒定码率算法，不要求编码器插入 filler 填满目标；两种模式均不保证最大码率或 VBV 上限，`IsMaximumBitRateEnforced` 为 false。设备不支持所请求的模式时，回退至同格式软件编码并记录具体原因。

OpenHarmony 的 H.264/HEVC 硬件录制使用 `h264_ohcodec` / `hevc_ohcodec`，不需要宿主安装查询；其他格式直接使用软件编码。限制见「OpenHarmony」。

各平台构建配置包含 `libx264`（H.264）、`libx265`（HEVC/H.265）、`libvpx-vp9`（VP9）、`libaom-av1`（AV1）和 MPEG-4 Part 2 软件编码，以及录制 muxer；均支持选择 CBR/VBR。H.264 CBR 可以写入 MP4，x265 打开时检查参数是否被接受。构建配置、依赖许可及 NVENC/AMF/VAAPI/VideoToolbox 条件见 [Tools~/FFmpeg](Tools~/FFmpeg/README.md)。启用 x264/x265 后，FFmpeg 产物使用 GPLv3 或后续版本许可。历史播放专用或仅 MPEG4 的原生库仍需要替换，并重启已加载旧库的 Editor/Player。AMF 必须包含构建脚本应用的码率检查补丁，x265 必须包含参数检查补丁：原生配置中的能力标记必须匹配当前补丁；旧未检查的实现会明确拒绝。

### iOS VideoToolbox 与 Metal

iOS Player 的 H.264 和 HEVC 硬编由 `Recording/Runtime/iOS/MajVideoToolbox.mm` 直接创建 `VTCompressionSession`，与 FFmpeg 头文件或私有结构无关。iOS 17.4 起要求硬件编码并检查 `UsingHardwareAcceleratedVideoEncoder`。较早的系统只尝试系统明确列为硬件的编码器 ID，并回读会话实际 ID。VBR 设置平均码率及一秒峰值上限，CBR 使用系统的恒定码率属性（需要 iOS 16 或更高）。硬件或请求的设置不可用时沿用同格式软件回退及 `RequireHardwareEncoding` 策略。macOS 后端不变。

使用默认的 `PreferGpuColorConversion` 时，单采样 2D RenderTexture 或实现 `IFFmpegTextureCaptureBridge` 的管线（包括 MajdataPlay 的 MRP）可提供解析后的相机颜色。原生渲染回调在 Unity 的 Metal 命令缓冲中缩放并转换为 BT.709 limited-range NV12，直接写入同一个 IOSurface 的 R8 和 RG8 平面。GPU 完成后由工作线程提交该 CVPixelBuffer，原始画面不经过 CPU。渲染源的原生分配改变时，桥必须提供新 RenderTexture 实例。只提供 RenderTargetIdentifier 的管线、禁用 GPU 转换或无法建立 Metal 映射时仍可用回读输入进行硬编。

软件编码（包括硬编不可用时的回退）使用同一条 Metal 转换路径，支持全部软件格式。编码工作线程等待 GPU 完成后只读映射 IOSurface，把 Y 和 CbCr 平面复制到编码器输入帧，因此不发起 Unity 异步回读，也不在主线程复制像素。软件编码本身仍占用大量 CPU，对帧率稳定要求高时应优先使用硬编。独立的 `FFmpegVideoEncoder.Encode` 接受 CPU RGBA。

渲染事件只携带唯一的预约编号，取消后迟到的事件会被忽略，已提交的 GPU 工作独立保留资源至完成。VideoToolbox 回调只暂存有限数量的压缩样本，工作线程取得首个关键帧的 avcC/hvcC 后写入容器头，再按原时间戳写入 FFmpeg 的自定义输出流。未产生关键帧的录制会在结束时明确报错。零拷贝只指相机颜色转为编码器输入的过程，压缩包仍需要封装和写盘。

取消 token 作用于整个录制会话；取消或 I/O 错误可能留下未完成文件。正常停止、禁用和销毁会停止新捕获，并保留已提交 GPU 请求所需纹理直到回读结束，再释放后台资源。旧 GPU 请求尚未释放时会拒绝重启，以免连续取消累积多份缓冲池；先等待 `StopRecordingAsync()`，取消时也需等待该 Task 结束并处理取消异常。需要确保文件可播放时显式等待正常的 `StopRecordingAsync()`，不要在主线程同步等待 Task。需要确认相机画面经 Metal 转换、没有使用 Unity 回读时检查 `UsesMetalInput`，再用 `EncoderType` 区分 VideoToolbox 与软件编码。其他硬编路径也可能使用 CPU 传输。

可独立使用 `FFmpegVideoEncoder` 编码 sRGB RGBA8 缓冲，但其 `Open` / `Encode` / `Complete` / `Dispose` 必须在同一个 owner 线程运行，调用 `Complete()` 后才有完整的输出文件。`Open(path, token)` 经 `FFmpegOutputFiles.Opener` 创建文件，`Open(path, opener, token)` 使用指定的 opener；两者都在选定编码器之后、写文件头之前于 owner 线程调用 opener，返回的流必须可写且可 seek，由编码器持有并在 `Dispose` 时释放（打开失败时也释放）。Mono/IL2CPP 均通过静态 AOT 回调写入该流，原生库不按路径打开文件，避免 Unicode 路径和覆盖已有文件的问题。

### 宿主服务

插件不知道宿主的存储层、渲染管线或 Android Java 包装器；宿主在使用插件前安装以下服务，与 `FFmpegLog.Sink` 一样，适合在 `RuntimeInitializeLoadType.SubsystemRegistration` 的 `[RuntimeInitializeOnLoadMethod]`（Editor 下再加 `[InitializeOnLoadMethod]`）中安装。

| 服务 | 未安装时 | MajdataPlay 的实现（MajdataPlay 仓库的 `Assets/Scripts/Misc/Recording`） |
| --- | --- | --- |
| `FFmpegOutputFiles.Opener`（`IFFmpegOutputFileOpener.OpenWrite(path)`）：创建新文件，不得覆盖已有文件，返回可写、可 seek、交给编码器持有的流；在编码线程调用，必须线程安全 | 按路径录制的 `FFmpegVideoEncoder.Open(path, token)` 和 `FFmpegCameraCapturer.StartRecordingAsync` 以 `InvalidOperationException` 失败；插件不会退回自己打开文件。可改用 `Open(path, opener, token)` 按次传入 | `FileSystemFFmpegOutputFileOpener`，经 `MajdataPlay.IO.Storage` 的 `File.OpenWrite` 创建文件 |
| `FFmpegCaptureBridges.Register(IFFmpegCaptureBridge)`：`Supports(pipeline)` 决定是否负责当前 SRP，`AddCaptureAction` / `RemoveCaptureAction` 在主线程调用，移除须接受已销毁相机的原引用 | URP/HDRP 等 SRP 使用 Core RP 的 `CameraCaptureBridge`；Built-in 使用 post-render 回调 | `MajRenderPipelineFFmpegCaptureBridge`，`MajRenderPipelineAsset` 激活时转发到 MRP 的 `MajCameraCaptureBridge` |
| `FFmpegMediaCodec.EncoderQuery`（`IFFmpegMediaCodecEncoderQuery.GetCandidates`）：列出声明某 MIME 类型的 `MediaCodecEncoderCandidate`；在编码线程调用，需自行附加 JVM 线程；API 低于 `FFmpegMediaCodec.MinimumHardwareClassificationApiLevel` 时抛出 `NotSupportedException` | Android 硬件偏好回退至同格式软件编码并说明原因；其他平台不使用 | `AndroidMediaCodecEncoderQuery`，用生成的 Android Java 包装器读取 `MediaCodecList`，只在 Android 构建目标下自动安装 |

单独使用插件时最少只需安装 opener，例如：

```csharp
using System.IO;
using MajdataPlay.FFmpeg;
using UnityEngine;

sealed class FileStreamOutputOpener : IFFmpegOutputFileOpener
{
    public Stream OpenWrite(string path) => new FileStream(path, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.Read);

    [RuntimeInitializeOnLoadMethod(RuntimeInitializeLoadType.SubsystemRegistration)]
    static void Install() => FFmpegOutputFiles.Opener = new FileStreamOutputOpener();
}
```

### 音视频合成

`FFmpegCameraCapturer` 只录视频。需要音轨时使用 `FFmpegMediaMuxer.Mux(videoPath, pcm, sampleRate, channels, output, container, audioDelay, token)`：它把已完成的视频文件（如 capturer 写出的 `.mkv`）的首个视频流按包复制（不重新编码），并把交错 32-bit float PCM 作为音轨，按时间戳交错写入 `MediaContainerFormat.MP4` 或 `Matroska`。音轨时间原点与视频原点一致；`audioDelay`（0 至 60 秒，默认 0）表示 PCM 首帧在视频时间轴上的播放时刻，以音轨开头的静音实现，因此不依赖播放器是否遵守音轨 edit list。PCM 为空时输出纯视频。输出流由调用方持有，必须可写且可 seek。

在原有参数之后传入 `audioGain` 可以为整段录音设置统一的线性增益。取值必须为非负有限数，省略时为 1，0 表示静音。增益在 AAC 编码或 PCM16 转换前应用，不改动输入文件或播放音量。

音频编码优先使用 FFmpeg 内置 `aac` encoder（目标码率 160 kbit/s × 声道数，立体声 320 kbit/s，截止频率由编码器自动选择）；加载的原生库没有 AAC encoder 时回退为未压缩 `pcm_s16le`，容器不接受 PCM 时抛出 `NotSupportedException`。2026-10-05 的原生库未启用任何音频 encoder，需按 [Tools~/FFmpeg](Tools~/FFmpeg/README.md) 的当前配置重建后才有 AAC。`MajdataPlay.Recording.FFmpegRecorder` 组合 capturer 与 `AudioManager.CreateAudioRecorder()` 返回的 BASS 混音录音器。录音 DSP 在设备播放之前取得混音，因此 `IAudioRecorder.PlaybackDelay` 记录首个采集块相对 `Start` 的等待与实测输出延迟（BassSimple 用同设备的静音无缓冲流比较渲染/播放位置，WASAPI 读取 BASSWASAPI 已缓冲数据，ASIO 使用驱动报告的输出延迟），`FFmpegRecorder` 混流时按该值延后音轨，使录像中的声音与玩家实际听到的时刻一致。

`FFmpegRecorder` 的 PCM drain 使用单层后台任务，读写失败会被观察，并触发音视频一起停止、等待各自收尾。只有成功输出后才删除临时视频和 PCM；混流、转移或收尾失败时，保留尚未成功转移的源文件，并在日志中记录恢复路径。托管收尾回归可在 MajdataPlay 仓库运行 `dotnet run --project Tools/Tests/Modules/RecorderLifecycleValidation/RecorderLifecycleValidation.csproj -c Release`；这不代替实际音视频录制验证。

录制程序集引用已在项目内使用的 `Unity.RenderPipelines.Core.Runtime`，用于 URP 正确的最终 Camera 颜色捕获通道；播放程序集不引用它。没有新增或升级 Package Manager 包。

## 验证

[Tools~/Tests/FFmpegValidation](Tools~/Tests/FFmpegValidation) 包含真实 FFmpeg 解码/seek/EOF/取消/有界队列测试，以及隔离 Unity Player 验证脚本；它只编译插件、FFmpeg.AutoGen 和 Unity，自己安装日志 sink 与输出文件 opener。游戏的适配器（MajDebug sink、存储层 opener、MRP 捕获桥、Android MediaCodec 查询）在 MajdataPlay 仓库的 `Tools/Tests/Modules/FFmpegGameValidation` 验证。

Unity Test Framework 测试位于 `Tests/EditMode`（`MajdataPlay.Tests.FFmpeg`）和 `Tests/PlayMode`（`MajdataPlay.Tests.FFmpeg.PlayMode`），只引用插件的四个程序集、`FFmpeg.AutoGen`、`Unity.Burst`、Unity Test Framework 与 NUnit。它们不依赖同一 Editor 中的宿主：需要按路径创建文件或记录日志的测试在 SetUp 中通过 `FFmpegTestHost` 安装自己的 opener（`FileStream`，不覆盖已有文件）和可选的日志 sink，在 TearDown 恢复之前的值；对象跟踪、临时目录和私有成员反射也使用测试程序集自带的 `FFmpegTestObjects`、`FFmpegTestDirectory`、`FFmpegTestReflection`。播放测试用录制 API 生成测试媒体，因此这两个测试程序集需要录制程序集；只用播放的项目不包含它们。游戏与插件的集成（MajDebug 转发、`FileSystem` opener、MRP 捕获桥与 MRP 主屏录制、Android 查询）由 MajdataPlay 仓库的 `Assets/Tests/EditMode/Game` 与 `Assets/Tests/PlayMode/Game` 测试。构建成功、Player 启动成功、纹理互操作通过是不同验收项；实际结果见 [RESULTS.md](Tools~/Tests/FFmpegValidation/RESULTS.md)。其他 OS 和移动设备的图形/驱动行为需要在目标设备复验。
