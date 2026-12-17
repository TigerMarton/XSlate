#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 2 ]; then
  echo "Usage: $0 <app-dir> <output.xapp>" >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "$1" && pwd)"
OUT_XAPP="$2"

SRC=""
if [ -f "$APP_DIR/main.cpp" ]; then
  SRC="$APP_DIR/main.cpp"
elif [ -f "$APP_DIR/main.c" ]; then
  SRC="$APP_DIR/main.c"
else
  echo "Error: no main.c or main.cpp found in $APP_DIR" >&2
  exit 1
fi

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

COMMON_FLAGS=(
  --target=wasm32
  -nostdlib
  -fno-builtin
  -Os
  -I"$SCRIPT_DIR"
  -Wl,--no-entry
  -Wl,--allow-undefined
  -Wl,--export=app_init
  -Wl,--export=app_loop
  -Wl,--export=app_render
  -Wl,--export=app_on_exit
  -Wl,--initial-memory=65536
  -Wl,--max-memory=262144
  -Wl,-z,stack-size=16384
)

if [[ "$SRC" == *.cpp ]]; then
  clang++ "${COMMON_FLAGS[@]}" -std=c++17 -fno-exceptions -fno-rtti "$SRC" -o "$WORK_DIR/app.wasm"
else
  clang "${COMMON_FLAGS[@]}" -std=c11 "$SRC" -o "$WORK_DIR/app.wasm"
fi

cp "$APP_DIR/manifest.json" "$WORK_DIR/manifest.json"
if [ -f "$APP_DIR/icon32.bin" ]; then
  cp "$APP_DIR/icon32.bin" "$WORK_DIR/icon32.bin"
fi

mkdir -p "$(dirname "$OUT_XAPP")"
rm -f "$OUT_XAPP"
(cd "$WORK_DIR" && zip -q -r "$OUT_XAPP" manifest.json app.wasm $([ -f icon32.bin ] && echo icon32.bin))

echo "Built $OUT_XAPP ($(stat -c%s "$WORK_DIR/app.wasm") bytes wasm, $(stat -c%s "$OUT_XAPP") bytes xapp)"
