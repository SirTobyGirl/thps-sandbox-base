#!/usr/bin/env bash
# Launch or verify THPS-Paint against a user-built .thpkg package.
# Usage:
#   ./engine/src/experiments/paint/run_paint.sh                         # build if needed & play Warehouse with paint
#   ./engine/src/experiments/paint/run_paint.sh --verify                # run verify_slice.sh + real-package & paint smoke tests
#   ./engine/src/experiments/paint/run_paint.sh --level school          # pass extra viewer flags through
#   THPS_PKG=/path/to/game.thpkg ./engine/src/experiments/paint/run_paint.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../../../.." && pwd)"
cd "$REPO_ROOT"

PKG="${THPS_PKG:-${THPS_TEST_PKG:-${XDG_DATA_HOME:-$HOME/.local/share}/thps-sandbox/thps1.thpkg}}"
BUILD_DIR="${BUILD_DIR:-build}"

if [[ "${1:-}" == "--verify" ]]; then
  shift
  BUILD_DIR="$BUILD_DIR" ./scripts/verify_slice.sh
  if [[ ! -f "$PKG" ]]; then
    echo "note: package not found at '$PKG'; skipped real-package checks (set THPS_PKG=/path/to/thps1.thpkg)" >&2
    exit 0
  fi
  echo "=== real-package checks ($PKG) ==="
  for t in phys_warehouse vert_warehouse_headless session_headless; do
    echo "- $t"
    "$BUILD_DIR/engine/$t" "$PKG"
  done
  echo "- paint headless screenshot smoke check (/tmp/thps_paint_smoke.png)"
  SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-offscreen}" "$BUILD_DIR/engine/thps_viewer" "$PKG" \
    --skate --experiment paint --ticks 200 --hold up --screenshot /tmp/thps_paint_smoke.png
  exit 0
fi

if [[ $# -gt 0 && "$1" == *.thpkg ]]; then
  PKG="$1"
  shift
fi

if [[ ! -f "$PKG" ]]; then
  echo "error: package not found at '$PKG'" >&2
  echo "Build one with thps-launcher or thps-extract, or set THPS_PKG=/path/to/thps1.thpkg" >&2
  exit 1
fi

# Ensure thps_viewer is built with the latest experiment code.
if [[ ! -d "$BUILD_DIR" ]]; then
  GEN=(); command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)
  RUSTARGS=()
  if command -v rustup >/dev/null 2>&1; then
    RUSTARGS=(-DRust_COMPILER="$(rustup which rustc)" -DRust_CARGO="$(rustup which cargo)")
  fi
  cmake -S . -B "$BUILD_DIR" "${GEN[@]}" "${RUSTARGS[@]}" -DCMAKE_BUILD_TYPE=Release
fi
cmake --build "$BUILD_DIR" --target thps_viewer --parallel

exec "$BUILD_DIR/engine/thps_viewer" "$PKG" --skate --experiment paint "$@"
