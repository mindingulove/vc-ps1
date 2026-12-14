#!/bin/sh
# Keep the current disc readable by launchers until the replacement is complete.
set -eu
cd "$1"
staging=$(mktemp -d .disc-build.XXXXXX)
trap 'rm -f "$staging/ocean.bin" "$staging/ocean.cue"; rmdir "$staging"' EXIT
../../.deps/mkpsxiso/out/mkpsxiso -y -o "$staging/ocean.bin" -c "$staging/ocean.cue" disc.xml
mv -f "$staging/ocean.bin" ocean.bin
mv -f "$staging/ocean.cue" ocean.cue
