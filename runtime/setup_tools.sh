#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p .deps
checkout() {
    dest=".deps/$1"
    if [ ! -d "$dest/.git" ]; then
        git clone --no-checkout "$2" "$dest"
        git -C "$dest" checkout --detach "$3"
    fi
    if [ "$(git -C "$dest" rev-parse HEAD)" != "$3" ]; then
        echo "Expected $dest at $3. Move the existing checkout aside to fetch this version." >&2
        exit 1
    fi
}
checkout DragonFF https://github.com/Parik27/DragonFF.git d17450e7b694044b3c23232f3d5300f9d5e2732a
checkout meshoptimizer https://github.com/zeux/meshoptimizer.git a225a5772c29aef9fc8c182791dcaba048817cf9
checkout mkpsxiso https://github.com/Lameguy64/mkpsxiso.git a6b11ea86e67c189137ac50a4066044b3fdb0525
if [ ! -x .deps/mkpsxiso/out/mkpsxiso ]; then
    git -C .deps/mkpsxiso submodule update --init --recursive
    cmake -S .deps/mkpsxiso -B .deps/mkpsxiso/out -DCMAKE_BUILD_TYPE=Release
    cmake --build .deps/mkpsxiso/out --target mkpsxiso --parallel 4
fi
if [ ! -f .deps/sdk/PSn00bSDK-0.24-Linux/lib/libpsn00b/release/libpsxgpu_exe_nogprel.a ]; then
    archive=.deps/psn00b.zip
    if [ ! -f "$archive" ]; then
        curl -fL --retry 3 https://github.com/Lameguy64/PSn00bSDK/releases/download/v0.24/PSn00bSDK-0.24-Linux.zip -o "$archive.part"
        mv "$archive.part" "$archive"
    fi
    echo "5ada7c9478d795b22bde96ee23d6869290c14a740bcde3d57c01c342a26ded35  $archive" | shasum -a 256 -c -
    unzip -qo "$archive" -d .deps/sdk
fi
