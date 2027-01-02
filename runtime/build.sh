#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
sdk=.deps/sdk/PSn00bSDK-0.24-Linux
out=build/disc
llvm=${LLVM_BIN:-/opt/homebrew/opt/llvm/bin}
mkdir -p "$out/libs"
python3 runtime/campaign.py
python3 runtime/import_mission_routes.py
python3 runtime/pack_radio.py
python3 runtime/vehicle_catalog.py
python3 runtime/pack_vehicle_audio.py
c++ -std=c++17 -O2 -shared -fPIC .deps/meshoptimizer/src/allocator.cpp .deps/meshoptimizer/src/simplifier.cpp -o "$out/meshopt.dylib"
python3 runtime/pack_car_bank.py
python3 runtime/pack_lights.py
uv run --script runtime/rear_view.py
python3 runtime/pack_contact.py
python3 runtime/pack_bridge_rails.py
python3 runtime/pack_drivers.py
uv run --script runtime/pack_drive_lod.py
uv run --script world/compress_city.py
uv run --script world/pack_overview.py
uv run --script runtime/pack_water.py
uv run --script runtime/pack_player_poses.py
uv run --script world/pack_ground_view.py
uv run --script world/pack_skyline.py
python3 runtime/pack_pixels.py
c++ -std=c++17 -O2 world/pack_page_views.cpp -o "$out/pack_page_views"
"$out/pack_page_views"
uv run --script world/pack_surface_cover.py
uv run --script world/pack_driving_pages.py
uv run --script world/pack_bush_views.py
uv run --script world/pack_building_starts.py building-drive.bin
uv run --script world/pack_arrivals.py building-drive.bin
for lib in psxpress psxgpu psxgte psxcd psxspu psxetc psxapi c; do
    file="lib${lib}_exe_nogprel.a"
    "$llvm/llvm-objcopy" --strip-debug "$sdk/lib/libpsn00b/release/$file" "$out/libs/$file"
done
# SDK startup sets $gp for short loads of small globals. Keep useful branch
# delay slots while guarding MIPS-I loads on every outgoing edge. Schedule
# instructions before and after register allocation to reduce pipeline stalls.
compile_runtime() {
    "$llvm/clang" --target=mipsel-none-elf -march=mips1 -mabi=32 -mno-abicalls -fno-pic -msoft-float -mno-check-zero-division -G128 -ffunction-sections -fdata-sections -ffreestanding -Os -fno-unroll-loops -mllvm -inline-threshold=12 -mllvm -enable-misched -mllvm -enable-post-misched -I"$sdk/include/libpsn00b" -I"$out" "$@"
}
compile_runtime -S runtime/main.c -o "$out/main.s"
if python3 runtime/guard_load_delays.py "$out/main.s" "$out/main-safe.s"; then
    "$llvm/clang" --target=mipsel-none-elf -march=mips1 -msoft-float -mno-abicalls -c "$out/main-safe.s" -o "$out/main.o"
else
    compile_runtime -mllvm -disable-mips-delay-filler -c runtime/main.c -o "$out/main.o"
fi
"$llvm/clang" --target=mipsel-none-elf -march=mips1 -msoft-float -mno-abicalls -c runtime/project.S -o "$out/project.o"
ld.lld --wrap=memcpy --gc-sections -m elf32ltsmip -T "$sdk/lib/libpsn00b/ldscripts/exe.ld" -u _start -Map="$out/ocean.map" "$out/main.o" "$out/project.o" -L"$out/libs" --start-group -lpsxpress_exe_nogprel -lpsxgpu_exe_nogprel -lpsxgte_exe_nogprel -lpsxcd_exe_nogprel -lpsxspu_exe_nogprel -lpsxetc_exe_nogprel -lpsxapi_exe_nogprel -lc_exe_nogprel --end-group -o "$out/ocean.elf"
"$llvm/llvm-objcopy" -O binary "$out/ocean.elf" "$out/ocean.raw"
python3 runtime/package.py "$out"
sh runtime/package_disc.sh "$out"
python3 runtime/export_iso.py "$out"
