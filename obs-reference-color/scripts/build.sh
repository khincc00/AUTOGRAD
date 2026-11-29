#!/bin/bash
# Configures and builds the plugin bundle into build/.
# Universal by default (arm64 + x86_64). Override with: ARCHS="arm64" ./scripts/build.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
ARCHS="${ARCHS:-arm64;x86_64}"

cmake -S "$HERE" -B "$HERE/build" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="$ARCHS" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0
cmake --build "$HERE/build" --config Release
