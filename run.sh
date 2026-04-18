#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$script_dir"

game="${1:-pong.lua}"

cmake -Bbuild -H.
make -C build
exec ./build/bin/engine "$game"
