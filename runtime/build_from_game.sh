#!/bin/sh
# Build the playable PS1 port from a classic PC installation on macOS.
set -eu
if [ "$#" -ne 1 ] && { [ "$#" -ne 3 ] || [ "$2" != --ragdoll ]; }; then echo 'Usage: sh runtime/build_from_game.sh "/path/to/Grand Theft Auto Vice City" [--ragdoll "/path/to/mod-folder"]' >&2; exit 2; fi
VC_GAME_DIR=$(cd "$1" && pwd -P)
shift
if [ "$#" -eq 2 ]; then
    animation_source=$(python3 -c 'from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve(strict=True))' "$2")
    set -- --ragdoll "$animation_source"
fi
export VC_GAME_DIR
cd "$(dirname "$0")/.."
blender=${BLENDER:-/Applications/Blender.app/Contents/MacOS/Blender}
for input in models/gta3.img models/gta3.dir models/generic.txd anim/ped.ifp data/gta_vc.dat Audio/sfx.RAW Audio/FLASH.adf; do
    if [ ! -r "$VC_GAME_DIR/$input" ]; then echo "Missing classic PC file: $VC_GAME_DIR/$input" >&2; exit 2; fi
done
for tool in "$blender" uv ffmpeg c++ git cmake; do command -v "$tool" >/dev/null || { echo "Missing build tool: $tool" >&2; exit 2; }; done
LLVM_BIN=${LLVM_BIN:-$(brew --prefix llvm)/bin}
export LLVM_BIN
PATH="$(brew --prefix lld)/bin:$LLVM_BIN:$PATH"
export PATH
sh runtime/setup_tools.sh
mkdir -p build/disc build/world
world=build/world
disc=build/disc
scene="$world/Vice City.blend"
fresh_blender() { "$blender" -b --factory-startup --python-exit-code 1 -P "$@"; }
city_blender() { "$blender" -b "$scene" --python-exit-code 1 "$@"; }
python3 world/import_map.py "$VC_GAME_DIR" "$world/vice-city.db"
uv run --script world/textures.py "$world/vice-city.db" "$world/textures"
fresh_blender world/build_scene.py
city_blender -P world/export_triangles.py -P world/export_street_palms.py --python-expr 'import bpy; from pathlib import Path; s=bpy.context.scene; s.render.resolution_x=s.render.resolution_y=6144; s.render.filepath=str(Path("build/world/streets-top.png").resolve()); bpy.ops.render.render(write_still=True)'
uv run --script world/road_textures.py
opt=.deps/meshoptimizer/src
c++ -std=c++17 -O2 -I"$opt" world/pack_tiles.cpp "$opt/simplifier.cpp" "$opt/allocator.cpp" "$opt/indexgenerator.cpp" "$opt/vcacheoptimizer.cpp" -o "$world/pack-tiles"
"$world/pack-tiles"
uv run --script world/bake_facades.py
city_blender -P world/export_near_buildings.py
uv run --script world/building_view_textures.py
c++ -std=c++17 -O2 world/bake_building_views.cpp -o "$world/bake-building-views"
"$world/bake-building-views"
uv run --script world/pack_buildings.py
uv run --script world/pack_city.py
python3 runtime/import_actors.py "$VC_GAME_DIR" "$disc"
python3 runtime/import_animations.py pack "$VC_GAME_DIR" "$disc"
python3 runtime/prepare_block.py "$VC_GAME_DIR" "$blender"
fresh_blender runtime/export_block.py
city_blender -P runtime/export_north.py
uv run --script runtime/import_fx.py "$VC_GAME_DIR" "$disc"
fresh_blender runtime/import_lights.py -- "$VC_GAME_DIR"
fresh_blender runtime/export_street_actors.py -- "$VC_GAME_DIR" "$@"
fresh_blender runtime/export_player.py -- "$VC_GAME_DIR"
fresh_blender runtime/export_player.py -- "$VC_GAME_DIR" --combat-only
python3 runtime/export_combat.py "$VC_GAME_DIR"
uv run --no-project --with numpy python runtime/export_radio.py "$VC_GAME_DIR"
OPENBLAS_NUM_THREADS=1 uv run --script runtime/story_assets.py "$VC_GAME_DIR"
uv run --no-project --with numpy sh runtime/build.sh
python3 runtime/check_imports.py
echo "Disc ready: $PWD/$disc/ocean.cue"
