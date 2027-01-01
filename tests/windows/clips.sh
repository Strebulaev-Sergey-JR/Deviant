#!/bin/sh
# Makes the videos that video.c plays, in the formats that games carry. Needs ffmpeg and curl.
set -e
out="${1:?output folder}"
mkdir -p "$out"
picture='-f lavfi -i testsrc=size=320x240:rate=30:duration=1 -f lavfi -i sine=duration=1'
ffmpeg -v error -y $picture -c:v wmv1 -c:a wmav2 "$out/wmv1.wmv"
ffmpeg -v error -y $picture -c:v wmv2 -c:a wmav2 "$out/wmv2.wmv"
ffmpeg -v error -y $picture -c:v libx264 -pix_fmt yuv420p -c:a aac "$out/h264.mp4"
# FFmpeg cannot write WMV9 or VC-1: samples of its own tests are put into the container games use.
# The VC-1 one is packed a frame at a time, as in a video file. A bare stream of it (.vc1) is not, and
# what comes of putting that into the container no decoder of GStreamer takes, on a PC neither.
work=$(mktemp -d)
(cd "$work" && curl -fsSL --retry 5 --retry-all-errors --remote-name-all \
    https://fate-suite.ffmpeg.org/vc1/SMM0005.rcv https://fate-suite.ffmpeg.org/isom/vc1-wmapro.ism &&
    sha256sum -c - <<'SUMS'
2de6e6efe960bb0d93b0bfc0229e0b3b1fcdca72eb4b3e290de5f24fafa456f9  SMM0005.rcv
2e3b095a96514b1ea5d8df91120e72040423b05d59ebe945b90a4e043bbd93b9  vc1-wmapro.ism
SUMS
)
ffmpeg -v error -y -i "$work/SMM0005.rcv" -c copy "$out/wmv9.wmv"
ffmpeg -v error -y -i "$work/vc1-wmapro.ism" -an -c copy "$out/vc1.wmv"
rm -r "$work"
