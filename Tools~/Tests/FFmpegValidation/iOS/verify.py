"""Check the MP4s from the isolated iOS recording suite with ffprobe and ffmpeg."""
import argparse
import json
import subprocess
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def probe(path, *options):
    return json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", *options, "-of", "json", str(path)]))


def verify(path):
    standalone = "-cpu-" in path.name
    restart = "-restart" in path.name
    streams = probe(path, "-show_streams", "-count_packets")["streams"]
    video = streams[0]
    expected = "hevc" if "HEVC" in path.name else "h264"
    require(video["codec_name"] == expected, "unexpected video codec")
    dimensions = (322, 192) if standalone else (1170, 2532)
    require((video["width"], video["height"]) == dimensions, "wrong dimensions")
    require(video["color_space"] == "bt709" and video["color_range"] == "tv",
            "expected limited range BT.709")
    packets = probe(path, "-select_streams", "v:0", "-show_entries",
                    "packet=pts_time,dts_time,flags", "-show_packets")["packets"]
    pts = [float(packet["pts_time"]) for packet in packets]
    require(len(pts) > 1 and len(pts) == int(video["nb_read_packets"]), "missing packets")
    require("K" in packets[0]["flags"], "first sample is not a keyframe")
    require(all(packet["pts_time"] == packet["dts_time"] for packet in packets), "reordered samples")
    intervals = [b - a for a, b in zip(pts, pts[1:])]
    require(min(intervals) > 0, "non-increasing timestamps")
    if standalone:
        require(len(pts) == 60 and abs(intervals[29] - 4 / 30) < 0.001, "lost PTS gap")
    elif not restart:
        require(len(streams) == 2 and streams[1]["codec_name"] == "aac", "missing AAC track")
        require(int(streams[1]["sample_rate"]) == 48000 and streams[1]["channels"] == 2,
                "expected 48 kHz stereo")
        require(abs(float(video["duration"]) - float(streams[1]["duration"])) < 0.1, "A/V duration mismatch")

    # Decode every packet, then check two RGB thumbnails per second. The top
    # and bottom bands stay outside both the video layer and the moving bars.
    pixels = subprocess.check_output([
        "ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-vf", "fps=2,scale=16:32:flags=area",
        "-pix_fmt", "rgb24", "-f", "rawvideo", "-"])
    stride = 16 * 32 * 3
    require(len(pixels) >= stride and len(pixels) % stride == 0, "no decoded images")
    for offset in range(0, len(pixels), stride):
        for row, channel in ((2, 0), (29, 2)):
            begin = offset + (16 * row + 7) * 3
            rgb = pixels[begin:begin + 3]
            require(rgb[channel] > 200 and rgb[1] < 25 and rgb[2 - channel] < 25,
                    f"wrong color or orientation at row {row}, sample {offset // stride}")
    print(f"PASS {path.name}: {expected}, {len(pts)} frames, {len(pts) / float(video['duration']):.2f} fps, "
          f"max interval {1000 * max(intervals):.2f} ms")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("movies", nargs="+", type=Path)
    for movie in parser.parse_args().movies:
        verify(movie)
