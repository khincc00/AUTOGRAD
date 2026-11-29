#!/bin/bash
# Configures and builds the plugin bundle into build/.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
cmake -S "$HERE" -B "$HERE/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build "$HERE/build" --config Release
