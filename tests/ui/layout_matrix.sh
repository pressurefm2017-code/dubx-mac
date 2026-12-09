#!/bin/bash
# Layout audit of the DUBX main window over looks x display scales x modes x waterfall places.
# For every combination the application is started once with its own profile ("-r <name>"),
# resizes itself through the list of window sizes and writes, per size, an audit report and a
# picture (tests/ui/DubxLayoutAudit.hpp is the code that runs inside the application).
#
#   usage: layout_matrix.sh <build dir> <output dir> [profile] [display]
#   env:   LOOKS="dark light"  SCALES="1 1.25 1.5"  MODES="DUB Q65 FT8"  WATERFALLS="top"
#          SIZES="2560x1440,1920x1080,..."  (logical pixels)
#
# It needs an X display of its own (e.g. `Xvfb :13 -screen 0 3840x2160x24 &`) and kills only
# the processes it started.  The last line of the output is the total of every kind of fault.
set -u
BUILD=${1:?build dir}; OUT=${2:?output dir}; PROFILE=${3:-compact}; DISP=${4:-:13}
LOOKS=${LOOKS:-"dark light"}; SCALES=${SCALES:-"1 1.25 1.5"}; MODES=${MODES:-"DUB Q65 FT8"}
WATERFALLS=${WATERFALLS:-"top"}
SIZES=${SIZES:-"2560x1440,1920x1080,1600x900,1366x768,1280x720,1024x768,1024x600,900x700,820x560"}
INI="$HOME/.config/DUBX - $PROFILE.ini"
mkdir -p "$OUT"
n=$(echo "$SIZES" | tr ',' '\n' | wc -l)
for look in $LOOKS; do for mode in $MODES; do for wf in $WATERFALLS; do for scale in $SCALES; do
  tag="${look}_${mode}_${wf}_$(echo "$scale" | tr -d '.')"
  sed -i -e "s/^DubxLook=.*/DubxLook=$look/" -e "s/^DubxWaterfall=.*/DubxWaterfall=$wf/" -e "s/^Mode=.*/Mode=$mode/" "$INI"
  rm -rf "/tmp/DUBX - $PROFILE.lock" "/tmp/DUBX - $PROFILE.lock.decoder"
  ( cd "$BUILD" && DISPLAY=$DISP QT_SCALE_FACTOR=$scale LD_LIBRARY_PATH=/opt/hamlib/lib \
      DUBX_LAYOUT_AUDIT="$OUT" DUBX_LAYOUT_AUDIT_TAG="$tag" DUBX_LAYOUT_AUDIT_SIZES="$SIZES" \
      exec ./wsjtx -r "$PROFILE" ) > "$OUT/$tag.log" 2>&1 &
  pid=$!
  for i in $(seq 1 $((n * 3 + 60))); do
    grep -q "AUDIT DONE" "$OUT/$tag.log" 2>/dev/null && break
    kill -0 $pid 2>/dev/null || break
    sleep 1
  done
  kill $pid 2>/dev/null; sleep 1; kill -9 $pid 2>/dev/null
  wait $pid 2>/dev/null
  grep "^AUDIT " "$OUT/$tag.log" | grep -v DONE
done; done; done; done | tee "$OUT/summary.txt"
awk '{for (i = 1; i <= NF; ++i) if ($i ~ /^(overlap|outside|clipped|elided|small|scroll)=/) {split ($i, kv, "="); sum[kv[1]] += kv[2]}} END {printf "TOTAL runs=%d", NR; for (k in sum) printf " %s=%d", k, sum[k]; printf "\n"}' "$OUT/summary.txt" | tee -a "$OUT/summary.txt"
