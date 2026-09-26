#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
binary=${1:?binary required}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

python3 - "$tmp/wide.ppm" <<'PY'
import pathlib,sys
path=pathlib.Path(sys.argv[1])
pixels=bytes([255,0,0, 0,255,0, 0,0,255, 255,255,255,
              0,0,0, 64,64,64, 128,128,128, 255,255,0])
path.write_bytes(b'P6\n4 2\n255\n'+pixels)
PY

"$binary" --version | grep -Fx 'synapse-background 0.1.0-alpha.2'
LC_ALL=C "$binary" --help | grep -Fq 'Usage:'
LC_ALL=it_IT.UTF-8 "$binary" --help | grep -Fq 'Usage:'

"$binary" --check "$tmp/wide.ppm" --width 4 --height 4 --format json >"$tmp/check.json"
python3 - "$tmp/check.json" <<'PY'
import json,sys
v=json.load(open(sys.argv[1]))
assert v['schema']=='synapse.background.check/v1'
assert (v['sourceWidth'],v['sourceHeight'])==(4,2)
assert (v['scaledWidth'],v['scaledHeight'])==(8,4)
assert (v['cropX'],v['cropY'])==(2,0)
assert (v['outputWidth'],v['outputHeight'],v['bytes'])==(4,4,64)
PY

ln -s "$tmp/wide.ppm" "$tmp/link.ppm"
"$binary" --check "$tmp/link.ppm" --width 4 --height 4 --format json >"$tmp/link.json"
python3 - "$tmp/link.json" "$tmp/wide.ppm" <<'PY'
import json,os,sys
v=json.load(open(sys.argv[1]));assert v['path']==os.path.realpath(sys.argv[2])
PY

if "$binary" --check "$tmp" >/dev/null 2>&1; then
    echo 'directory unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --check "$tmp/wide.ppm" --width 0 >/dev/null 2>&1; then
    echo 'zero width unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --check "$tmp/wide.ppm" --background '#12345g' >/dev/null 2>&1; then
    echo 'invalid color unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --wallpaper "$tmp/wide.ppm" --check "$tmp/wide.ppm" >/dev/null 2>&1; then
    echo 'conflicting modes unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --wallpaper "$tmp/wide.ppm" --output 'unsafe output' >/dev/null 2>&1; then
    echo 'invalid output name unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --wallpaper "$tmp/wide.ppm" --output HEADLESS-1 --output eDP-1 >/dev/null 2>&1; then
    echo 'duplicate output filter unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --check "$tmp/wide.ppm" --output HEADLESS-1 >/dev/null 2>&1; then
    echo 'output filter unexpectedly accepted in check mode' >&2
    exit 1
fi
if "$binary" --follow-theme --wallpaper "$tmp/wide.ppm" >/dev/null 2>&1; then
    echo 'conflicting followed and fixed wallpaper unexpectedly accepted' >&2
    exit 1
fi
if "$binary" --follow-theme --background '#10151f' >/dev/null 2>&1; then
    echo 'explicit background unexpectedly accepted in followed mode' >&2
    exit 1
fi

mkdir -p "$tmp/state/synapse/current" "$tmp/home/.config/synapse"
ln -s "$tmp/wide.ppm" "$tmp/state/synapse/current/background"
printf 'background=#10151f\n' >"$tmp/home/.config/synapse/theme.conf"
set +e
HOME="$tmp/home" XDG_CONFIG_HOME="$tmp/home/.config" XDG_STATE_HOME="$tmp/state" \
    WAYLAND_DISPLAY=synapse-does-not-exist XDG_RUNTIME_DIR="$tmp" \
    "$binary" --follow-theme >/dev/null 2>"$tmp/follow-no-wayland.err"
follow_rc=$?
set -e
[[ $follow_rc == 1 ]]
grep -Eq 'Cannot connect|Impossibile collegarsi' "$tmp/follow-no-wayland.err"
printf 'background=invalid\n' >"$tmp/home/.config/synapse/theme.conf"
set +e
HOME="$tmp/home" XDG_CONFIG_HOME="$tmp/home/.config" XDG_STATE_HOME="$tmp/state" \
    WAYLAND_DISPLAY=synapse-does-not-exist XDG_RUNTIME_DIR="$tmp" \
    "$binary" --follow-theme >/dev/null 2>"$tmp/follow-invalid.err"
invalid_follow_rc=$?
set -e
[[ $invalid_follow_rc == 2 ]]
grep -Eq 'Theme state rejected|Stato tema rifiutato' "$tmp/follow-invalid.err"

set +e
WAYLAND_DISPLAY=synapse-does-not-exist XDG_RUNTIME_DIR="$tmp" \
    "$binary" --wallpaper "$tmp/wide.ppm" >/dev/null 2>"$tmp/no-wayland.err"
rc=$?
set -e
[[ $rc == 1 ]]
grep -Eq 'Cannot connect|Impossibile collegarsi' "$tmp/no-wayland.err"

echo 'synapse-background tests: PASS'
