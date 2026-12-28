#!/bin/sh
# Build craft for the browser: web/site/craft.js and craft.wasm. Needs Emscripten (emcc).
set -e
cd "$(dirname "$0")/.."
mkdir -p build/web
FLAGS="-std=gnu11 -D_GNU_SOURCE -Oz -DCRAFT_FAULTS -Iweb/shim -sUSE_ZLIB=1"
# 64-bit pack sizes do not fit this 32-bit target; the page only makes small repositories.
WARN="-Wall -Wextra -Wno-shift-count-overflow -Wno-tautological-constant-out-of-range-compare -Wno-sign-compare"
for f in src/*.c; do
  [ "$f" = src/remote.c ] || emcc $FLAGS $WARN $([ "$f" = src/main.c ] && echo -Dmain=craft_main) -c "$f" -o "build/web/$(basename "$f" .c).o" &
done
emcc $FLAGS $WARN -c web/shim/web.c -o build/web/web.o &
wait
emcc -Oz build/web/*.o -o web/site/craft.js -sUSE_ZLIB=1 -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=craft \
  -sENVIRONMENT=web,node -sINVOKE_RUN=0 -sEXIT_RUNTIME=1 -sFORCE_FILESYSTEM=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB \
  -sEXPORTED_RUNTIME_METHODS=FS,callMain,ENV
ls -l web/site/craft.js web/site/craft.wasm
