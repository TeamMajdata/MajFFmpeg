#nullable enable
using System.Runtime.CompilerServices;

// Unity Test Framework assemblies that test the internal members of this assembly: this repository's Tests/ and,
// for MajdataPlay.Tests.Game*, the game's integration tests in MajdataPlay (names only; no reference to the game).
[assembly: InternalsVisibleTo("MajdataPlay.Tests.FFmpeg")]
[assembly: InternalsVisibleTo("MajdataPlay.Tests.FFmpeg.PlayMode")]
[assembly: InternalsVisibleTo("MajdataPlay.Tests.Game")]
