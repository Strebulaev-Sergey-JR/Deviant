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
work=$(mktemp -d)
(cd "$work" && curl -fsSL --retry 5 --retry-all-errors --remote-name-all \
    https://fate-suite.ffmpeg.org/vc1/SMM0005.rcv https://fate-suite.ffmpeg.org/vc1/SA00040.vc1 &&
    sha256sum -c - <<'SUMS'
2de6e6efe960bb0d93b0bfc0229e0b3b1fcdca72eb4b3e290de5f24fafa456f9  SMM0005.rcv
898035e63cfe0ddb1cc2c8749d7dafdfcc1b12fe5dac7e5b65941e6c4e41c860  SA00040.vc1
SUMS
)
ffmpeg -v error -y -i "$work/SMM0005.rcv" -c copy "$out/wmv9.wmv"
ffmpeg -v error -y -fflags +genpts -i "$work/SA00040.vc1" -c copy "$out/vc1.wmv"
rm -r "$work"
