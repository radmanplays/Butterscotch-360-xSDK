#!/usr/bin/env sh
# Transcodes a video to MPEG-1 for the Xbox 360 port's native video backend.
#
#   tools/xbox360/gm_video.sh INPUT [OUTPUT] [extra ffmpeg args...]
#
# The console has no H.264/WMV decoder and xSDK exposes no video codec, so the port plays MPEG-1
# program streams (MPEG-1 video + MPEG-2 Layer II audio) with the vendored pl_mpeg decoder. A title's
# own videos are almost never MPEG-1, so transcode them with this tool and place the resulting .mpg
# beside the .xex, next to data.win. video_open("intro.mp4") then plays "intro.mpg" automatically
# (the port logs when it substitutes the MPEG-1 file).
#
# Requires ffmpeg on PATH. The output is derived from the user's own video and must not be committed
# to the source repository; keep it beside the .xex on the console.
#
# Notes:
#  - MPEG-1 only accepts standard frame sizes (352x240, 352x288, 640x480, 720x480, 720x576, ...), so
#    odd input sizes are scaled. Pass a -vf scale=... argument to control the fit; the default keeps
#    the aspect ratio and pads to 640x480.
#  - Audio is downmixed to stereo 44.1 kHz MP2, which pl_mpeg decodes and the audio system resamples.
set -eu

if [ "$#" -lt 1 ]; then
    echo "usage: gm_video.sh INPUT [OUTPUT] [extra ffmpeg args...]" >&2
    exit 2
fi

input=$1
shift

if [ "$#" -ge 1 ]; then
    case "$1" in
        -*) output="" ;;
        *)  output=$1; shift ;;
    esac
else
    output=""
fi

if [ -z "$output" ]; then
    base=${input%.*}
    output="$base.mpg"
fi

if ! command -v ffmpeg >/dev/null 2>&1; then
    echo "gm_video: ffmpeg not found on PATH" >&2
    exit 1
fi

echo "gm_video: $input -> $output (MPEG-1 program stream)"
ffmpeg -hide_banner -y -i "$input" \
    -vf "scale=640:480:force_original_aspect_ratio=decrease,pad=640:480:(ow-iw)/2:(oh-ih)/2" \
    -c:v mpeg1video -b:v 2000k -bf 0 \
    -c:a mp2 -b:a 128k -ar 44100 -ac 2 \
    -f vob \
    "$@" \
    "$output"

echo "gm_video: wrote $output; put it beside butterscotch.xex"
