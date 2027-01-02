#!/bin/bash
# build.sh <beetle-saturn folder> <emsdk/upstream/emscripten> <output folder>
# T=1 threads (VDP2 picture and disc reading in their own threads), OPT="-O3", LTO=1. Object files: <output>/obj.
set -e; export PATH="/c/tmp/toolster.net/psp-probe-2026-12-29/build/make/usr/bin:$PATH"
HERE="$(cygpath -m "$(cd "$(dirname "$0")" && pwd)")"; M="$(cygpath -m "$(cd "$1" && pwd)")"; EM="$(cygpath -m "$2")"; mkdir -p "$3/obj"; OUT="$(cygpath -m "$(cd "$3" && pwd)")"
OPT="${OPT:--O3}"; T="${T:-0}"; J="${J:-12}"
# The list of files comes from the project's own makefile.
# M68K_SPLIT_SWITCH must stay 1: one switch with 65536 cases compiles to a sound CPU that takes an exception on EVERY instruction
# (no sound driver, black screen in SGL games). Both halves carry the same helpers, hence --allow-multiple-definition below.
cat > "$OUT/list.mk" <<MK
CORE_DIR := .
NEED_CD = 1
NEED_BPP = 32
NEED_TREMOR = 1
NEED_DEINTERLACER = 1
HAVE_CHD = 1
M68K_SPLIT_SWITCH = 1
NEED_THREADING = $T
include Makefile.common
all: ; @echo \$(INCFLAGS) \$(FLAGS) > "$OUT/flags.txt"; echo \$(sort \$(SOURCES_C)) | tr ' ' '\n' > "$OUT/list.txt"
MK
X=.bat; [ -f "$EM/emcc.exe" ] && X=.exe; export EM OUT X
cd "$M"
make -s -f "$OUT/list.mk" all
THR=""; [ "$T" = 1 ] && THR="-pthread"
LT=""; [ "${LTO:-0}" = 1 ] && LT="-flto"
FL="$OPT $LT $THR -DNDEBUG -fwrapv -fno-strict-aliasing -msimd128 -sSUPPORT_LONGJMP=wasm -w -DSTDC_HEADERS -D__STDC_LIMIT_MACROS -D__LIBRETRO__ -D_LOW_ACCURACY_ -D__STDC_CONSTANT_MACROS $DEFS $(cat "$OUT/flags.txt")"
CC="$EM/../bin/clang.exe"; export CC
CF="$(MSYS2_ARG_CONV_EXCL="*" "$EM/emcc$X" $OPT $THR -msimd128 -sSUPPORT_LONGJMP=wasm --cflags)"
FL="$CF $(echo "$FL" | sed "s/-sSUPPORT_LONGJMP=wasm//")"
echo "$FL" | tr ' ' '\n' | sed 's/\\/\//g' > "$OUT/cc.rsp"

one() { o="$OUT/obj/$(echo "$1" | sed 's/^\.\///;s/\//_/g').o"; [ "$o" -nt "$1" ] && [ "$o" -nt "$OUT/cc.rsp.old" ] && [ -z "$FORCE" ] && exit 0; s0=$(date +%s); "$CC" @"$OUT/cc.rsp" -c "$1" -o "$o" || { echo "FAIL $1"; exit 255; }; echo "$(( $(date +%s)-s0 )) $1" >> "$OUT/time.txt"; }
export -f one
cmp -s "$OUT/cc.rsp" "$OUT/cc.rsp.old" || { cp "$OUT/cc.rsp" "$OUT/cc.rsp.old"; export FORCE=1; }
xargs -a "$OUT/list.txt" -P "$J" -I{} bash -c 'one {}'
[ -n "$FORCE" ] && touch "$OUT"/obj/*.o
"$CC" @"$OUT/cc.rsp" -I"$M/libretro-common/include" -c "$HERE/emu_wrap.c" -o "$OUT/obj/wrap.o"
ls "$OUT"/obj/*.o > "$OUT/objs.rsp"
EXTRA="-sINITIAL_MEMORY=134217728 -sALLOW_MEMORY_GROWTH"; [ "$T" = 1 ] && EXTRA="-sINITIAL_MEMORY=268435456 -sPTHREAD_POOL_SIZE=4"
"$EM/emcc$X" ${LOPT:-$OPT} $LT $THR -sSUPPORT_LONGJMP=wasm @"$OUT/objs.rsp" -o "$OUT/emu.js" $LINK \
  -sMODULARIZE -sEXPORT_NAME=EmuEngine -sENVIRONMENT=worker,node $EXTRA -sSTACK_SIZE=1048576 \
  -Wl,--allow-multiple-definition -sFORCE_FILESYSTEM -lworkerfs.js -lnodefs.js -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,UTF8ToString,stringToNewUTF8,FS,WORKERFS,NODEFS -sINCOMING_MODULE_JS_API=wasmBinary,locateFile
ls -la "$OUT"/emu.*
