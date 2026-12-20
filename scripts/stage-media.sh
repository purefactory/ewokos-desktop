#!/bin/bash
# Optional media staging: copies MP3 tracks and transcodes sample MP4 clips
# into MJPEG + PCM AVI under build/media/ (cached), then stages them into
# <overlay>/usr/media/{audio,video}/.
#
# Set MEDIA_SRC=/path/to/your/media/dir to bundle sample audio/video files.
# If MEDIA_SRC is unset or missing, staging succeeds with 0 bundled samples
# (the Music and Video apps still launch cleanly).
set -euo pipefail

DEST="${1:?usage: stage-media.sh <overlay/usr/media>}"
MEDIA_SRC="${MEDIA_SRC:-}"
CACHE_DIR="$(cd "$(dirname "$0")/.." && pwd)/build/media"

mkdir -p "$CACHE_DIR/audio" "$CACHE_DIR/video" "$DEST/audio" "$DEST/video"

copy_mp3() {
  local src="$1" name="$2"
  if [ -n "$MEDIA_SRC" ] && [ -f "$src" ]; then
    cp -f "$src" "$CACHE_DIR/audio/$name"
  fi
}

convert_vid() {
  local src="$1" name="$2" max_dur="$3" fps="$4" qv="${5:-6}"
  local out="$CACHE_DIR/video/$name"
  if [ -z "$MEDIA_SRC" ] || [ ! -f "$src" ]; then return 0; fi
  if [ -f "$out" ] && [ "$out" -nt "$src" ]; then return 0; fi
  if ! command -v ffmpeg >/dev/null 2>&1; then
    echo "stage-media: warning: ffmpeg not found, skipping $name" >&2
    return 0
  fi
  echo "stage-media: encoding $name (${fps}fps) from $(basename "$src")..."
  ffmpeg -y -v error -i "$src" -t "$max_dur" \
    -vf "scale=640:360:force_original_aspect_ratio=decrease,pad=640:360:(ow-iw)/2:(oh-ih)/2:black" \
    -r "$fps" -c:v mjpeg -q:v "$qv" \
    -c:a pcm_s16le -ar 44100 -ac 2 \
    -f avi "$out"
}

if [ -n "$MEDIA_SRC" ] && [ -d "$MEDIA_SRC" ]; then
  # Optional MP3 tracks (places any *.mp3 found under $MEDIA_SRC/audio or $MEDIA_SRC/mp3)
  for dir in "$MEDIA_SRC/audio" "$MEDIA_SRC/mp3"; do
    if [ -d "$dir" ]; then
      for f in "$dir"/*.mp3; do
        [ -f "$f" ] && copy_mp3 "$f" "$(basename "$f")"
      done
    fi
  done

  # Optional sample videos (transcoded to 640x360 MJPEG+PCM AVI)
  convert_vid "$MEDIA_SRC/remotion-120fps.mp4"  "01-Remotion-120fps.avi"    10 120 7
  convert_vid "$MEDIA_SRC/bbb-1080p-60fps.mp4"  "02-BigBuckBunny-60fps.avi" 12 60  6
fi

cp -f "$CACHE_DIR"/audio/*.mp3 "$DEST/audio/" 2>/dev/null || true
cp -f "$CACHE_DIR"/video/*.avi "$DEST/video/" 2>/dev/null || true

AUDIO_N="$(ls "$DEST/audio" 2>/dev/null | wc -l | tr -d ' ')"
VIDEO_N="$(ls "$DEST/video" 2>/dev/null | wc -l | tr -d ' ')"
echo "stage-media: staged ${AUDIO_N} audio + ${VIDEO_N} video files into $DEST"
