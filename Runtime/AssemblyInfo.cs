#nullable enable
using System.Runtime.CompilerServices;

// The optional recording assembly next to this one (Recording/Runtime), which builds on the shared decode, conversion,
// pixel-kernel, GPU-selection, logging and profiling internals of this assembly. Playback never references it.
[assembly: InternalsVisibleTo("MajdataPlay.FFmpeg.Recording")]
// Unity Test Framework assemblies that test the internal members of this assembly: this repository's Tests/ and,
// for MajdataPlay.Tests.Game*, the game's integration tests in MajdataPlay (names only; no reference to the game).
[assembly: InternalsVisibleTo("MajdataPlay.Tests.FFmpeg")]
[assembly: InternalsVisibleTo("MajdataPlay.Tests.FFmpeg.PlayMode")]
[assembly: InternalsVisibleTo("MajdataPlay.Tests.Game")]
[assembly: InternalsVisibleTo("MajdataPlay.Tests.Game.PlayMode")]
