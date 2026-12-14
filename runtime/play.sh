#!/bin/sh
set -eu
CDPATH= cd -P "$(dirname "$0")/.."

# Keep each player's executable and disc private while other launches or builds run.
play_dir=$(mktemp -d "${TMPDIR:-/tmp}/vc-ps1-play.XXXXXX")
trap 'rm -f "$play_dir/boot-pending" "$play_dir/vice-city-controls" "$play_dir/ocean.bin" "$play_dir/ocean.cue"; rmdir "$play_dir"' EXIT

printf '%s\n' 'Preparing Vice City PS1...' >&2
cc -I.deps $(sdl2-config --cflags) runtime/play.m .deps/pcsx_rearmed_libretro.dylib $(sdl2-config --libs) -framework Cocoa -o "$play_dir/vice-city-controls"
export DYLD_LIBRARY_PATH="$PWD/.deps${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
export VC_STATE_ADDRESS=$(/opt/homebrew/opt/llvm/bin/llvm-nm build/disc/ocean.elf | awk '$3=="run"{print $1}')
cp -c build/disc/ocean.bin "$play_dir/ocean.bin" || cp build/disc/ocean.bin "$play_dir/ocean.bin"
cp build/disc/ocean.cue "$play_dir/ocean.cue"

export VC_BOOT_PENDING="$play_dir/boot-pending"
touch "$VC_BOOT_PENDING"
status=0
"$play_dir/vice-city-controls" "$play_dir/ocean.cue" || status=$?
if [ "$status" -eq 156 ] && [ -f "$VC_BOOT_PENDING" ]; then
    printf '%s\n' 'Player stopped before first frame (exit 156). Retrying once...' >&2
    status=0
    "$play_dir/vice-city-controls" "$play_dir/ocean.cue" || status=$?
fi
if [ "$status" -eq 0 ]; then
    printf '%s\n' 'Vice City player closed.' >&2
else
    case $status in
        1) reason='SDL initialization failed' ;;
        2) reason='SDL could not open the game window' ;;
        3) reason='SDL could not create a renderer' ;;
        4) reason='Emulator could not load the disc' ;;
        *) reason='Player exited unexpectedly' ;;
    esac
    printf '%s (exit %s).\n' "$reason" "$status" >&2
    exit "$status"
fi
