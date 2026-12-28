#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p local/cache local/tmp
export TMPDIR="$PWD/local/tmp" XDG_CACHE_HOME="$PWD/local/cache"
if [ ! -x build/minkraft ] || ! grep -Fqx "CMAKE_HOME_DIRECTORY:INTERNAL=$PWD" build/CMakeCache.txt; then
    cmake --fresh -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMINKRAFT_NATIVE=ON
    cmake --build build --parallel 4
fi
exec ./build/minkraft "$@"
