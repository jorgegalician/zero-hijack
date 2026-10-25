#!/bin/sh
# Added latency of Zero Hijack vs playing straight into the interface, same buffer in both runs.
# usage: measure.sh [delay_frames] [buffer]
DELAY="${1:-0}"; BUF="${2:-64}"
B="$(cd "$(dirname "$0")/.." && pwd)/build/Release"
T="${TMPDIR:-/tmp}/zh-measure"; mkdir -p "$T"; rm -f "$T"/*
"$B/latency-probe" run --events "$T/direct.txt" --count 20 --buffer "$BUF" >/dev/null 2>&1
open -W -n --stdout "$T/vdev.txt" --stderr "$T/vdev.txt" "$B/vdev-proto.app" --args --buffer "$BUF" --delay "$DELAY" --take-default --log "$T/played.txt" --seconds 19 &
sleep 3
"$B/latency-probe" run --events "$T/zh.txt" --count 20 --buffer "$BUF" >/dev/null 2>&1
wait
tr '\r' '\n' < "$T/vdev.txt" | grep -E "ioRunning 1" | sed -E 's/.*tarde ([0-9]+).*mudas ([0-9]+).*mín (-?[0-9]+) muestras.*/\1 \2 \3/' | tail -n +2 | awk 'BEGIN{m=1e9} {late=$1; mute=$2; if($3<m)m=$3} END{printf "tarde %s, mudas %s, margen mín en régimen %s muestras\n", late, mute, m}'
"$B/latency-probe" pair "$T/zh.txt" "$T/played.txt" 48000 "$T/direct.txt"
