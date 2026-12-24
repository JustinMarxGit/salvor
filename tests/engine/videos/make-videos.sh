#!/bin/sh
# Makes the small videos tests/engine/test_fixvideo.py fixes: each a whole recording, and a
# shorter one with the same settings to lend its index, as a working video from the same
# camera would. Synthetic pictures and tones from ffmpeg's lavfi, nothing recorded.
#
#   sh tests/engine/videos/make-videos.sh
#
# The files are kept in the repository, so the tests don't need ffmpeg and get the same
# bytes every time (encoders change between versions). Made with ffmpeg 9.1 (libx264,
# libx265, libopus, its own AAC encoder).
set -eu
cd "$(dirname "$0")"

ff() { ffmpeg -nostdin -v error -y "$@"; }
pictures() { echo "testsrc2=size=160x120:rate=$1"; }
others() { echo "testsrc=size=160x120:rate=$1"; }
tone() { echo "sine=frequency=$1:sample_rate=$2"; }

# H.264 with B-frames and AAC: what phones and most cameras record.
ff -f lavfi -i "$(pictures 30)" -f lavfi -i "$(tone 330 48000)" -t 8 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a aac -ac 1 -b:a 64k h264-aac.mp4
ff -f lavfi -i "$(others 30)" -f lavfi -i "$(tone 550 48000)" -t 3 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a aac -ac 1 -b:a 64k h264-aac-working.mp4

# The same settings at another frame rate, as a phone set to 25 frames a second records.
ff -f lavfi -i "$(others 25)" -f lavfi -i "$(tone 550 48000)" -t 3 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a aac -ac 1 -b:a 64k h264-aac-25fps.mp4

# HEVC (hvc1, as iPhones write it) and AAC; x265's key frames after the first are CRA
# pictures, so the picture order counts run on through the whole video.
ff -f lavfi -i "$(pictures 25)" -f lavfi -i "$(tone 330 48000)" -t 8 \
  -c:v libx265 -x265-params keyint=50:log-level=error -tag:v hvc1 -pix_fmt yuv420p \
  -c:a aac -ac 1 -b:a 64k hevc-aac.mp4
ff -f lavfi -i "$(others 25)" -f lavfi -i "$(tone 550 48000)" -t 3 \
  -c:v libx265 -x265-params keyint=50:log-level=error -tag:v hvc1 -pix_fmt yuv420p \
  -c:a aac -ac 1 -b:a 64k hevc-aac-working.mp4

# QuickTime: H.264, PCM sound (as cameras that record uncompressed sound write it) and a
# timecode track, which Salvor leaves out.
ff -f lavfi -i "$(pictures 30)" -f lavfi -i "$(tone 330 16000)" -t 8 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a pcm_s16le -ac 1 -timecode 01:00:00:00 h264-pcm.mov
ff -f lavfi -i "$(others 30)" -f lavfi -i "$(tone 550 16000)" -t 3 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a pcm_s16le -ac 1 -timecode 02:00:00:00 h264-pcm-working.mov

# H.264 and Opus sound, which Salvor can't read: each video frame has a sound packet
# after it, which the copy leaves out, as it leaves out a phone's metadata between frames.
ff -f lavfi -i "$(pictures 30)" -f lavfi -i "$(tone 330 48000)" -t 8 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a libopus -ac 1 -b:a 32k h264-opus.mp4
ff -f lavfi -i "$(others 30)" -f lavfi -i "$(tone 550 48000)" -t 3 \
  -c:v libx264 -bf 2 -g 60 -pix_fmt yuv420p -c:a libopus -ac 1 -b:a 32k h264-opus-working.mp4

# Sound alone, as a voice recorder app writes it.
ff -f lavfi -i "$(tone 440 44100)" -t 8 -c:a aac -b:a 64k aac.m4a
ff -f lavfi -i "$(tone 220 44100)" -t 3 -c:a aac -b:a 64k aac-working.m4a

# MPEG-4 Part 2 video, which Salvor can't find frames of yet.
ff -f lavfi -i "$(pictures 25)" -t 2 -c:v mpeg4 -q:v 12 mpeg4.mp4

ls -l -- *.mp4 *.mov *.m4a
