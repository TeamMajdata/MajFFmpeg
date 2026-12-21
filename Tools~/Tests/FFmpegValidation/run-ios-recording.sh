#!/bin/bash
# Export an isolated Unity Player with the production MRP bridge and synthetic video.
# No chart, character, voice, game data, signing key or account is copied.
set -euo pipefail
test_dir="$(cd "$(dirname "$0")" && pwd)"
plugin="$(cd "$test_dir/../../.." && pwd)"
host="${MAJDATAPLAY_ROOT:-$(cd "$plugin/../../../.." && pwd)}"
version=6000.3.17f1
unity="${UNITY_EDITOR:-/Applications/Unity/Hub/Editor/$version/Unity.app/Contents/MacOS/Unity}"
if ! grep -qx "m_EditorVersion: $version" "$host/ProjectSettings/ProjectVersion.txt" || [[ ! -x "$unity" ]]; then
    echo "Set MAJDATAPLAY_ROOT and UNITY_EDITOR to the matching MajdataPlay checkout and Unity $version." >&2
    exit 1
fi
command -v ffmpeg >/dev/null
for archive in "$plugin"/Native/iOS/*.a; do
    if ! file "$archive" | grep -q 'ar archive'; then
        echo "Missing iOS static archive: $archive. Run git lfs pull -I 'Native/iOS/**' in MajFFmpeg." >&2
        exit 1
    fi
done

mkdir -p "$test_dir/.work"
work="$(mktemp -d "$test_dir/.work/ios-recording.XXXXXXXX")"
echo "Validation directory: $work"
project="$work/Project"
assets="$project/Assets"
plugins="$assets/Plugins/MajdataPlay"
mkdir -p "$plugins/FFmpeg/Native" "$plugins/Rendering" "$assets/Editor" "$assets/Resources" \
    "$assets/StreamingAssets" "$project/ProjectSettings" "$project/Packages"
cp "$host/ProjectSettings/ProjectVersion.txt" "$project/ProjectSettings/"
cat > "$project/Packages/manifest.json" <<'JSON'
{
  "dependencies": {
    "com.unity.burst": "1.8.29",
    "com.unity.collections": "2.6.6",
    "com.unity.mathematics": "1.3.3",
    "com.unity.render-pipelines.core": "17.3.0",
    "com.unity.modules.imageconversion": "1.0.0",
    "com.unity.modules.androidjni": "1.0.0",
    "com.unity.modules.audio": "1.0.0",
    "com.unity.modules.unitywebrequest": "1.0.0",
    "com.unity.modules.jsonserialize": "1.0.0",
    "com.unity.test-framework": "1.6.0"
  }
}
JSON
cp -R "$plugin"/{Runtime,Editor,AutoGen,Recording} "$plugins/FFmpeg/"
cp -R "$plugin"/Native/{iOS,macOS} "$plugins/FFmpeg/Native/"
cp -R "$host/Assets/Plugins/MajdataPlay/Rendering"/{RenderPipelines,MajdataPlay.Rendering.asmdef,MajdataPlay.Rendering.asmdef.meta,AssemblyInfo.cs} "$plugins/Rendering/"
cp "$host"/Assets/Rendering/RenderPipelines/MajRenderPipeline/Presets/MRP_Low.asset* "$assets/Resources/"
cp "$host/Assets/Scripts/Misc/Recording/MajRenderPipelineFFmpegCaptureBridge.cs" "$assets/"
cp "$test_dir/SmokeHostServices.cs" "$test_dir/iOS/AppleRecordingSmoke.cs" "$assets/"
cp "$test_dir/iOS/AppleRecordingBuild.cs" "$assets/Editor/"
ffmpeg -hide_banner -v error -f lavfi -i 'testsrc2=size=1280x720:rate=30:duration=40' \
    -pix_fmt yuv420p -c:v libx264 -preset veryfast -b:v 3000k -an -movflags faststart -n "$assets/StreamingAssets/pattern.mp4"
export VT_EXPORT="$work/Export"
"$unity" -batchmode -nographics -projectPath "$project" -buildTarget iOS \
    -executeMethod MajdataPlay.FFmpeg.Validation.AppleRecordingBuild.Export -quit -logFile "$work/unity.log"
echo "Exported $VT_EXPORT/Unity-iPhone.xcodeproj"
