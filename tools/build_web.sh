#!/usr/bin/env bash
# Build the desktop simulator for the browser (Emscripten + SDL2), for theme work.
#
#   tools/build_web.sh [outdir]          # default: build/web/ (gitignored)
#
# Writes orb.js + orb.wasm (+ orb.data when ORB_WEB_SDCARD is set) and the page shell
# (tools/web/index.html) into outdir. Serve that directory on loopback and open it:
#
#   python3 -m http.server 8765 --bind 127.0.0.1 --directory build/web
#   open http://127.0.0.1:8765/
#
# Same sources and the same -D/-I/-std flags as `pio run -e native`: both are read out of
# platformio.ini's [env:native] here rather than copied, so the two builds cannot drift.
# Libraries come from .pio/libdeps/native (fetched with `pio pkg install -e native` if absent).
# Everything browser-specific in the sources is behind __EMSCRIPTEN__; see sim_main.cpp's
# "browser build" block, touch_input.cpp and net_fetch.cpp (no network in the browser).
#
# Environment:
#   ORB_WEB_SDCARD=dir   a folder to preload as the card (/sim/sdcard), e.g. a sim/sdcard
#                        with road tiles or themes already on it. Default: none; themes are
#                        loaded from the page instead.
#   ORB_WEB_DEBUG=1      -O1 -g with assertions, for chasing a crash.
#   ORB_WEB_CACHE=dir    object cache, outside the checkout so it survives a clean worktree
#                        (default ~/.cache/orb-os-web). Each checkout gets its own directory
#                        under it, and a lock stops two builds sharing one at the same time.
#   JOBS=n               parallel compiles (default: CPU count).
#   EMSDK=dir            where emsdk lives when emcc is not on PATH (default ~/emsdk).
#
# Ported from Doug Greenhough's orb-screens branch; no Asyncify here because the browser
# build has no network to wait on.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/build/web}"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
JOBS="${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}"

if ! command -v emcc >/dev/null; then
    EMSDK_DIR="${EMSDK:-$HOME/emsdk}"
    if [ -f "$EMSDK_DIR/emsdk_env.sh" ]; then
        # shellcheck disable=SC1091
        source "$EMSDK_DIR/emsdk_env.sh" >/dev/null 2>&1
    fi
fi
command -v emcc >/dev/null || {
    echo "emcc not found. Install emsdk:" >&2
    echo "  git clone https://github.com/emscripten-core/emsdk ~/emsdk && ~/emsdk/emsdk install latest && ~/emsdk/emsdk activate latest" >&2
    exit 1
}

LIBDEPS="$ROOT/.pio/libdeps/native"
if [ ! -d "$LIBDEPS/lvgl" ] || [ ! -d "$LIBDEPS/ArduinoJson" ] || [ ! -d "$LIBDEPS/PNGdec" ]; then
    PIO="${PIO:-$(command -v pio || echo ~/.platformio/penv/bin/pio)}"
    echo "[web] fetching libraries ($PIO pkg install -e native)"
    (cd "$ROOT" && "$PIO" pkg install -e native < /dev/null >/dev/null)
fi

# ---- read [env:native] out of platformio.ini --------------------------------------------
read_native() {   # $1 = key; prints its value (continuation lines joined, comments dropped)
    python3 -I - "$ROOT/platformio.ini" "$1" <<'PY'
import sys, re
path, key = sys.argv[1], sys.argv[2]
sec, cur, out = None, None, []
for raw in open(path):
    line = raw.rstrip('\n')
    m = re.match(r'^\[(.+)\]\s*$', line)
    if m: sec, cur = m.group(1), None; continue
    if sec != 'env:native': continue
    if re.match(r'^\s*;', line): continue
    stripped = re.sub(r'\s;.*$', '', line)          # inline comment
    if not stripped.strip(): continue
    m = re.match(r'^([A-Za-z_]+)\s*=\s*(.*)$', stripped)
    if m: cur = m.group(1); v = m.group(2)
    elif line[:1].isspace() and cur: v = stripped.strip()
    else: continue
    if cur == key and v: out.append(v)
print('\n'.join(out))
PY
}
SOURCES=$(read_native build_src_filter | grep -o '+<[^>]*>' | sed 's/^+<//; s/>$//')
[ -n "$SOURCES" ] || { echo "no build_src_filter found in [env:native]" >&2; exit 1; }
# The -D/-I/-std flags only: the rest of that list is libcurl and SDL for the desktop.
FLAGS=$(read_native build_flags | grep -E '^-(D|I|std)' | sed "s|\${PROJECT_DIR}|$ROOT|g; s|\"||g")
CXXSTD=$(echo "$FLAGS" | grep '^-std' || true)
DEFS=$(echo "$FLAGS" | grep -v '^-std' || true)

if [ "${ORB_WEB_DEBUG:-0}" = 1 ]; then OPT="-O1 -g"; LINKDBG="-sASSERTIONS=2"; FLAVOUR=debug
else OPT="-O2"; LINKDBG=""; FLAVOUR=release; fi

# ---- object cache: outside the checkout, one directory per checkout, locked ---------------
CACHE="${ORB_WEB_CACHE:-$HOME/.cache/orb-os-web}"
KEY=$(printf '%s' "$ROOT" | shasum | cut -c1-12)
OBJ="$CACHE/$(basename "$ROOT")-$KEY/$FLAVOUR"
mkdir -p "$OBJ"
LOCK="$OBJ.lock"
if ! mkdir "$LOCK" 2>/dev/null; then
    echo "[web] another build holds $LOCK (remove it if no build is running)" >&2
    exit 1
fi
trap 'rmdir "$LOCK" 2>/dev/null || true' EXIT

# shellcheck disable=SC2206
COMMON=(
    $OPT -sUSE_SDL=2
    $DEFS
    -I"$ROOT/src" -I"$ROOT/include"
    -I"$LIBDEPS/lvgl" -I"$LIBDEPS/ArduinoJson/src" -I"$LIBDEPS/PNGdec/src"
    -Wno-unused-function -Wno-unused-variable -Wno-deprecated-declarations
)

# A change of flags invalidates every object.
FLAGFILE="$OBJ/flags.txt"
printf '%s\n' "${COMMON[@]}" "$CXXSTD" "$(emcc --version | head -1)" > "$FLAGFILE.new"
if ! cmp -s "$FLAGFILE.new" "$FLAGFILE"; then
    find "$OBJ" -name '*.o' -delete; find "$OBJ" -name '*.d' -delete
    mv "$FLAGFILE.new" "$FLAGFILE"
else
    rm "$FLAGFILE.new"
fi

# ---- compile (in parallel, only what changed) ---------------------------------------------
LIST="$OBJ/sources.txt"
: > "$LIST"
for f in $SOURCES; do echo "$ROOT/src/$f" >> "$LIST"; done
find "$LIBDEPS/lvgl/src" -name '*.c' | sort >> "$LIST"
ls "$LIBDEPS/PNGdec/src/"*.c "$LIBDEPS/PNGdec/src/PNGdec.cpp" >> "$LIST"

export OBJ ROOT LIBDEPS CXXSTD
export COMMON_FLAGS="${COMMON[*]}"
compile_one() {
    src="$1"
    rel="${src#"$ROOT"/}"; rel="${rel#"$LIBDEPS"/}"
    o="$OBJ/$(echo "$rel" | tr '/' '_').o"
    d="${o%.o}.d"
    # Up to date when the object is newer than every file its last compile read (-MMD).
    if [ -f "$o" ] && [ -f "$d" ]; then
        stale=0
        for dep in $(sed -e 's/\\$//' -e 's/^[^:]*://' "$d"); do
            if [ ! -e "$dep" ] || [ "$dep" -nt "$o" ]; then stale=1; break; fi
        done
        [ "$stale" = 0 ] && exit 0
    fi
    case "$src" in
        *.c)   emcc $COMMON_FLAGS -MMD -MF "$d" -c "$src" -o "$o" ;;
        *)     em++ $COMMON_FLAGS $CXXSTD -MMD -MF "$d" -c "$src" -o "$o" ;;
    esac || { echo "FAILED: $src" >&2; exit 255; }
}
export -f compile_one
echo "[web] compiling $(wc -l < "$LIST" | tr -d ' ') files with $JOBS jobs (objects in $OBJ)"
tr '\n' '\0' < "$LIST" | xargs -0 -n1 -P "$JOBS" bash -c 'compile_one "$0"'

OBJS=()
while IFS= read -r src; do
    rel="${src#"$ROOT"/}"; rel="${rel#"$LIBDEPS"/}"
    OBJS+=("$OBJ/$(echo "$rel" | tr '/' '_').o")
done < "$LIST"

# ---- the SD card (optional) ---------------------------------------------------------------
PRELOAD=()
rm -f "$OUT/orb.data"
SD="${ORB_WEB_SDCARD:-}"
if [ -n "$SD" ]; then
    [ -d "$SD" ] || { echo "ORB_WEB_SDCARD=$SD is not a directory" >&2; exit 1; }
    PRELOAD=(--preload-file "$(cd "$SD" && pwd)@/sim/sdcard")
    echo "[web] preloading $SD as /sim/sdcard"
fi

# ---- link ---------------------------------------------------------------------------------
# MODULARIZE: the page creates a fresh instance for every restart (a theme switch reboots
# the Orb, and the simulator reboots the same way), reusing the compiled wasm.
EXPORTS=_main,_orb_turn,_orb_button,_orb_rock,_orb_pointer,_orb_restart,_orb_app_count,_orb_app_name,_orb_app_hidden,_orb_app_current,_orb_select_app,_orb_theme_slug,_orb_shutdown
echo "[web] linking"
# shellcheck disable=SC2086
em++ "${OBJS[@]}" -o "$OUT/orb.js" \
    $OPT $LINKDBG -sUSE_SDL=2 \
    -sMODULARIZE=1 -sEXPORT_NAME=createOrb \
    -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=64MB -sSTACK_SIZE=1MB \
    -sENVIRONMENT=web -sFORCE_FILESYSTEM=1 \
    -sEXPORTED_FUNCTIONS="$EXPORTS" \
    -sEXPORTED_RUNTIME_METHODS=FS,ENV,UTF8ToString \
    ${PRELOAD[@]+"${PRELOAD[@]}"}

cp "$ROOT/tools/web/index.html" "$OUT/index.html"
for f in "$OUT"/orb.* "$OUT/index.html"; do
    printf '[web] %-12s %9.1f KB\n' "$(basename "$f")" "$(echo "$(wc -c < "$f") / 1024" | bc -l)"
done
echo "[web] serve with: python3 -m http.server 8765 --bind 127.0.0.1 --directory $OUT"
