#!/bin/sh
# Record the physics2d demo without a display, then encode it with ffmpeg.
#
#   examples/physics2d/record.sh [output.mp4] [seconds] [fps]
#
# The demo renders PNG frames into a temporary directory; ffmpeg turns them
# into an H.264 MP4.  This is useful for CI and for sharing results when the
# desktop compositor cannot be captured directly.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
output=${1:-physics2d.mp4}
seconds=${2:-10}
fps=${3:-60}
frames=$((seconds * fps))
frames_dir=$(mktemp -d "${TMPDIR:-/tmp}/physics2d-frames.XXXXXX")
cleanup() {
    rm -rf -- "$frames_dir"
}
trap cleanup EXIT HUP INT TERM

GAME_FRAMES="$frames" GAME_RECORD_DIR="$frames_dir" GAME_SHOWCASE=1 SDL_VIDEODRIVER=dummy \
    "$root/examples/physics2d/run.sh"

ffmpeg -y -hide_banner -loglevel warning -framerate "$fps" \
    -i "$frames_dir/frame_%05d.png" \
    -c:v libx264 -preset veryfast -pix_fmt yuv420p "$output"
printf '%s\n' "Wrote $output"
