#!/usr/bin/env bash
# Synthetic frames only. Output is counted in memory, no user media is read.
set -euo pipefail
v=${FFMPEG:-ffmpeg}
dev=${VA_DEVICE:-/dev/dri/renderD128}
common=(-nostdin -v error -hide_banner -xerror -threads 1 -filter_threads 1)
echo "FIT_START $(date +%s%N)"
"$v" "${common[@]}" -vaapi_device "$dev" -f lavfi -i 'testsrc2=size=1280x720:rate=24' \
  -vf 'format=nv12,hwupload' -c:v hevc_vaapi -g 24 -bf 0 -qp 25 -frames:v 144 -an -f hevc - | \
"$v" "${common[@]}" -hwaccel vaapi -hwaccel_device "$dev" -hwaccel_output_format vaapi \
  -f hevc -i - -vf 'scale_vaapi=w=640:h=360:format=nv12' -c:v h264_vaapi -g 24 -bf 0 -b:v 1000k -an -f h264 - | \
"$v" "${common[@]}" -err_detect explode -f h264 -i - -pix_fmt nv12 -threads 1 -c:v rawvideo -f rawvideo - | \
wc -c | awk '{print "FIT_NV12_BYTES", $1; exit !($1==49766400)}'
echo "FIT_END $(date +%s%N)"
