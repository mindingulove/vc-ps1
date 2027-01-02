# Vice City on PlayStation 1

Build a playable PS1 port from your own installation of **classic Vice City for Windows**. The conversion runs locally. The source repository contains the runtime, conversion tools, and gameplay screenshots. The game files, converted assets, optional animation mod, and finished disc stay on your machine.

## Build from the PC game on macOS

Install Xcode Command Line Tools, Homebrew, and Blender (tested with Blender 5.2). Install the build tools once:

```sh
brew install uv ffmpeg cmake llvm lld
```

From the repository root, run the [build script](runtime/build_from_game.sh). Replace the example path with your classic Windows game folder. It should contain `models/gta3.img`, `models/gta3.dir`, `data`, `anim`, and `Audio`.

```sh
sh runtime/build_from_game.sh "/path/to/Grand Theft Auto Vice City"
```

**The default build imports the whole Vice City map.** Free Roam starts on Ocean Drive, and exterior streets stream from disc as you drive across districts. The [map importer](world/import_map.py) reads every placement file listed in `data/default.dat` and `data/gta_vc.dat`. You can inspect all placements, including interior, night, and distance-model collections, in `build/world/Vice City.blend`.

The first build needs internet access for pinned DragonFF, Meshoptimizer, mkpsxiso, PSn00bSDK and Python dependencies. Allow several GB for local build files. Set `BLENDER` if Blender lives outside `/Applications/Blender.app`. The command imports the PC game, generates the Blender scenes, builds the PS1 executable, packs the disc, and checks the packaged files. Output is under `build/disc/`.

Open **`build/disc/ocean.cue`** in a PS1 emulator, keeping `ocean.bin` alongside it. The default build targets emulator boot. For the optional regional disc data, see [PS1 disc setup and DMA](#ps1-disc-setup-and-dma). For a developer checkout with SDL2 and the PCSX-ReARMed libretro core installed under `.deps/`, `sh runtime/play.sh` starts the bundled Mac frontend. ![Vice City PS1 main menu](docs/screenshots/title-menu.png)

The title screen opens before city assets load. Use Up/Down and Cross (arrow keys and Enter on Mac).

- **New Game** plays the opening cinematics. Press Cross or Start to skip the current scene. Follow the pink marker through Ocean View Hotel and The Party. At Rafael’s, Tommy changes into his suit. At the marina, stop near Mercedes in a car with a passenger seat. Take her to Pole Position and stop to earn $100.
- **Free Roam** starts on Ocean Drive with the original checkpoint loop.
- **Load Game** restores the last manual save from memory card slot 1. Open the map and press Circle (Backspace on Mac) to save your position, travel mode, vehicle model, health, money, weapons, clock, story objective, outfit, and passenger state. The Mac frontend stores its card in `~/Library/Application Support/Vice City PS1/slot1.mcd`.

Eleven cutscenes use the PC camera tracks, animated models, and dialogue. Dialogue shots follow the actors’ head positions for tighter framing. The converter renders 256×160 frames at eight frames per second with 256×256 actor texture tiles. The PlayStation motion decoder plays the movies in 15-bit color.

After The Party, meet Kent at the Malibu, defeat the chef, collect his phone, and drive Lance to Ammu-Nation and Ocean View Hotel for $200. Return to Ken for Jury Fury. Damage the Admiral and Sentinel while keeping the jurors alive to earn $400. In Riot, collect the work clothes, start the factory fight, then destroy the three Spand Express vans for $1,000. The PS1 adaptations use fewer simultaneous actors and vehicles. The hammer sequence, rival-chef ambush, and shop tutorial are omitted. After Riot, meet Cortez at the yacht for Treacherous Swine ($250) and Mall Shootout ($500). Pursue Gonzalez outside the penthouse and lose the police or stop a car at Pay ’n’ Spray. Intercept the fleeing mall courier, collect the chips on foot, and bring them back to the yacht. These two adaptations use street-level encounters and omit the penthouse interior, French agents, motorcycle chase, and cinematics. The current playable story route ends at Mall Shootout.

Sunshine Autos offers checkpoint time trials for all six retail street-race courses. At the garage board on foot in Free Roam or after Mall Shootout, press R3 to choose a course and L3 to pay the entry fee. Stop your car at the marked start, then follow the radar gates before the clock expires. Leaving the car during the run forfeits the entry. Courses use retail gate positions, fees and prizes. The PS1 time trials use a course timer in place of the retail three-car field.

Seven safehouses use the original map coordinates and prices. Green dots on the full map indicate houses for sale. Walk to the entrance and press L3 (H on Mac) to buy. A cyan dot marks an owned house. Press L3 there to save to memory card.

![Tyre sparks while climbing the Ocean Drive curb](docs/screenshots/curb-sparks.png)

![Returning to Ocean View in Lance’s car during Back Alley Brawl](docs/screenshots/back-alley-brawl.png)

![Opening cutscene running in the PS1 emulator](docs/screenshots/opening-story.png)

## PS1 disc setup and DMA

DMA transfers move graphics commands, disc data, and audio samples between PS1 memory and hardware. The build installs PSn00bSDK 0.24 and links its hardware libraries into `OCEAN.EXE`. The current build has no DMA asset to import from *Driver*.

The optional PlayStation-specific input is the regional **disc system area**. If you saved `license.dat` (or `license_data.dat` from `dumpsxiso`) during your Driver import, copy that file before building. Use data you are authorized to use for the target region. Run these commands from the repository root:

```sh
mkdir -p build/disc
cp "/path/to/license_data.dat" build/disc/license.dat
sh runtime/build_from_game.sh "/path/to/Grand Theft Auto Vice City"
```

If you only have an authorized raw PS1 disc dump, use its **MODE2/2352 data-track BIN**, as identified in its CUE. From the repository root, this reads the first 12 sectors, strips the 16-byte sector headers, and saves the 28,032 bytes the packager expects:

```sh
python3 - "/path/to/data-track.bin" <<'PY'
import sys
from pathlib import Path

with Path(sys.argv[1]).open("rb") as track:
    sectors = [track.read(2352) for _ in range(12)]
sync = b"\x00" + b"\xff" * 10 + b"\x00"
if any(len(s) != 2352 or s[:12] != sync or s[15] != 2 for s in sectors):
    sys.exit("Expected a raw MODE2/2352 data track starting at sector zero")
out = Path("build/disc/license.dat")
out.parent.mkdir(parents=True, exist_ok=True)
out.write_bytes(b"".join(s[16:] for s in sectors))
PY
```

Run the same build command after extraction. The packager picks up `build/disc/license.dat` automatically. Check for `<license file="license.dat"/>` in `build/disc/disc.xml`. The verified boot target is PCSX-ReARMed with HLE BIOS and 2 MiB RAM. Boot on a physical PS1 with its retail BIOS remains unverified.

### Low-poly palms and lamp posts

The normal build imports both from classic Vice City for Windows. It reads the models from `models/gta3.img` using `models/gta3.dir`, and takes their position, rotation, and scale from the map placements. No separate *Driver* import is needed for these props.

- **Palms.** For supported palm models, the exporter replaces each four-point ring of the trunk with a three-point ring. It keeps the height and center of each ring, so a leaning trunk keeps its shape. The original fronds go into the streamed scenery. Nearby `veg_palm04` instances also draw a shared solid trunk because simplifying a whole map cell can erase thin trunks. [Trunk conversion](world/palm_trunks.py) · [Street palm export](world/export_street_palms.py)
- **Lamp posts and traffic signals.** The exporter uses the detailed model for each of six fixture types. The three ordinary lamp posts keep their source triangles. On `mlamppost` and the two traffic signals, long narrow shafts become three-sided tubes, and the housings are simplified by material. Bulb positions and colors come from the map's `2dfx` light records, so the renderer can draw the glow separately from the pole. [Fixture conversion](runtime/pack_lights.py) · [Light placement](runtime/import_lights.py)

## Gameplay

While driving, the HUD shows `GEAR 1 / FPS: 25`, for example. The counter measures rendered game frames over approximately one second. It displays `--` until the first sample is ready.

| Ocean Drive | Bridge approach | Tommy on foot |
| --- | --- | --- |
| ![Driving north on Ocean Drive](docs/screenshots/ocean-facades.png) | ![Driving onto the bridge](docs/screenshots/bridge-deck.png) | ![Tommy beside a car](docs/screenshots/tommy.png) |

## Controls

| Action | PlayStation pad | Mac emulator |
| --- | --- | --- |
| Accelerate, brake or reverse | Cross, Square | W, S |
| Steer or walk | Left stick | A/D to steer, WASD to walk |
| Orbit camera | Right stick | Move mouse, F7 releases or captures it |
| J-turn | Build reverse speed, release Square and steer hard, then accelerate | Back up with S, release S and hold A or D, then W to drive out |
| Handbrake, horn | R1, L3 | Space, H |
| Enter or exit a car, pull its driver out, or throw a nearby pedestrian | Triangle | F |
| Change station | D-pad up/down | Mouse wheel |
| Aim on foot | Hold R1 to lock on, L2/R2 switch targets | Hold left mouse to aim and fire repeatedly, or hold right mouse or Z to aim only. Move mouse to turn and WASD to move |
| Strafe and shoot on foot | Equip a gun with R1 released. Hold R1 and Circle, then move left or right with the D-pad or left stick | Hold left mouse and move with A/D |
| Attack, cycle weapon | Circle, L2/R2 | Left click, Q/E or wheel |
| Run on foot | Hold Cross while moving | Hold Left Shift while moving |
| Jump on foot | Square | Space |
| Map | Start | M or Escape |
| Open or close trainer during gameplay (close map or animation browser first) | Hold L1, tap Start | Hold Left Option, tap M or Escape |
| Move through trainer options or cars | D-pad up/down | Up/Down arrows |
| Select option or spawn highlighted car | Cross | Return |
| Previous or next page in Spawn Car | D-pad left/right | Left/Right arrows |
| Back one menu, or close trainer from its main screen | Circle | Backspace (Delete on Mac) |

Walking past a pedestrian nudges them aside. Sprinting into one plays a knockdown animation. Both contacts leave the wanted level unchanged. A faster front-bumper hit lifts a pedestrian onto the hood. The fall animation continues as the body moves with the car and slides off the fender. To use custom fall and ejection animations, append `--ragdoll "/path/to/mod-folder"` to the build command. The exporter accepts the Inventor LS PAK or a classic ped.ifp.

The radio cycles through nine Vice City stations and off. The station name and a temporary 24-pixel logo appear in the top center of the HUD. All nine broadcasts stream from disc as 18.9 kHz mono ADPCM. During packaging, the XA sound units are rearranged into SPU blocks with their original sample codes. A 64 KiB loop in SPU RAM plays through map reads. The runtime refills it asynchronously, eight sectors at a time, through a 16 KiB main-RAM buffer. The engine, horn and tyre effects have separate SPU voices.

## Tommy and sound

Tommy uses the installed game's player DFF and a 64×64 version of its skin. The 460-triangle mesh uses 57 baked poses from seven retail clips for idle, walking, running, walking backward, jump launch, glide and landing. Ground movement follows the elapsed game time and the root distance in ped.ifp. The run covers 6.44 m/s. Jump timing and momentum follow the player branch of CPed::FinishLaunchCB. [reVC pedestrian code](https://github.com/mrxenginner/reVC/blob/miami/src/peds/Ped.cpp) Engine, horn, door open and close, two concrete footsteps and tyre bump come from the retail sound bank. The Cobra idle, acceleration, cruise and throttle-release clips follow the Infernus bank assignment and gear changes. Ten samples occupy 50,752 bytes of PS1 sound RAM, encoded as SPU ADPCM. Sample names follow the [Vice City audio sample enumeration](https://github.com/mrxenginner/reVC/blob/miami/src/audio/AudioSamples.h).

## Animation library, effects and street population

The disc contains the 105 original IFP packages from the loose animation file and both retail IMG archives. The catalog preserves all 781 clip entries and 5,480,945 source keys, indexed by package, clip and track. To extract one standalone IFP, pass its zero-based clip index to `python3 runtime/import_animations.py extract build/disc INDEX output.ifp`.

On foot, press Select for the animation catalog. Left or Right selects a clip, Up or Down changes packages, Cross loads the selected Tommy preview from CD, and Select closes the catalog. The 342 compatible previews use up to 16 baked poses per clip. The original animation data retains full temporal resolution. Cutscene rigs and props require their corresponding scene players.

The clock advances one game minute per real second. Hold Select and tap L2 to advance six hours (keyboard: hold V and tap Q). Hold Select and tap L1 to cycle the seven imported timecycle tables (keyboard: hold V and tap Left Alt or Option). Sky and ambient shading interpolate between hourly entries. The renderer selects nearby exterior lights from the citywide retail placements. Traffic signals cycle at intersections, and cars use the headlight and taillight positions in their original models. Braking at speed produces tyre smoke, and a fresh dent emits impact sparks. The complete particle configuration and texture dictionary are on disc. Smoke, skid marks, explosions and blood pools use untextured primitives. Only the corona sprite is needed from the particle dictionary for lights.

The actor bank contains the registered vehicle and pedestrian assets, shared wheels and additional character/cutscene assets. The northern block displays a parked Taxi and Sentinel and two pedestrians walking short sidewalk routes. The parked cars use rectangular contact bounds. Elsewhere on exterior streets, cars and pedestrians follow the retail route graph. The opening mission routes use imported script data. The build imports the original main.scm and indexes all 97 mission blocks, including vehicle jobs and races. Later missions still need executable PS1 gameplay logic.

## Whole city

To check map coverage after a build, run this query from the repository root. The verified classic PC import contained **9,114 object placements across 29 placement files with objects**.

```sh
sqlite3 -header -column -readonly build/world/vice-city.db \
  'SELECT district, COUNT(*) AS placements FROM placements GROUP BY district ORDER BY district;'
```

The authoring scene is `build/world/Vice City.blend`. District collections contain the original placements, shared model meshes and packed preview textures up to 128 pixels per edge. Daytime exteriors are visible on open. Enable the interior, night and distance-model collections to inspect those placements. The source database retains the original texture dictionaries and collision records.

To regenerate the city from an installed copy of classic Vice City, run these commands from this directory with `GAME_DIR` pointing to the game folder containing `data` and `models`.

```sh
python3 world/import_map.py "$GAME_DIR" build/world/vice-city.db
uv run --script world/textures.py build/world/vice-city.db build/world/textures
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python-exit-code 1 -P world/build_scene.py
```

The disc build packs the rendered city overview into indexed tiles. Press Select to open it, Cross to zoom, the D-pad to pan while zoomed, and Select to resume driving. The citywide disc streams 3D exterior geometry, surface heights, textures, car routes, and pedestrian routes from 64 m cells. Nine reusable slots hold a 3×3 neighborhood. Crossing a cell boundary retires outlying cells and queues missing cells asynchronously, prioritizing the current cell and the direction of travel, including reverse. The hotel and northern block use the detailed meshes and collision grids, while the rest of the city uses reduced geometry, coarse facade textures and retail road and pavement collision triangles. The wheels test vertical segments against these triangles with a fixed-point adaptation of reVC’s CCollision::ProcessVerticalLineTriangle. Other terrain uses two-metre height samples and one-metre wall occupancy. Thin props, facades, overpasses and cell seams can differ from the retail scene. Interiors remain in the authoring scene.

Nearby traffic uses the planar Taxi and Sentinel with their four retail wheel anchors. Their original low-detail models take over beyond 24 m from the camera. The resident hotel and three northern storefronts retain planar geometry. Elsewhere, BLDNEAR.BIN holds complete planar building faces in spatial pages. Eligible buildings switch to five baked exterior views beyond 48 m. Other pages use an 8×8 material tile beyond 32 m. Selecting a map destination starts a contiguous CD read for its streets, nearby detail and regional views.

Road and sidewalk geometry retains source material IDs and DFF UVs. The CD carries repeating 64×64 road and pavement textures in the shared PIXELS.BIN archive. The per-cell material pages retain the alpha cutouts from foliage TXDs.

On the map press R1 to select a district and Square to travel. Downtown, the airport, Vice Point, Little Havana, Starfish Island, Viceport and Washington Beach have tested road starts. Continuous driving also crosses the original Ocean Drive limit. Ambient cars and pedestrians follow connected path nodes, choosing another available link at intersections. Outside the detailed district, up to two cars and two pedestrians are active.

Regenerate the city bank from the imported scene with the following commands. The C++ exporter uses Meshoptimizer from `.deps/meshoptimizer`.

```sh
/Applications/Blender.app/Contents/MacOS/Blender -b 'build/world/Vice City.blend' --python-exit-code 1 -P world/export_triangles.py
/Applications/Blender.app/Contents/MacOS/Blender -b 'build/world/Vice City.blend' --python-exit-code 1 --python-expr "import bpy; s=bpy.context.scene; s.render.resolution_x=s.render.resolution_y=6144; s.render.filepath='$PWD/build/world/streets-top.png'; bpy.ops.render.render(write_still=True)"
uv run --script world/road_textures.py
c++ -std=c++17 -O2 -I.deps/meshoptimizer/src world/pack_tiles.cpp .deps/meshoptimizer/src/{simplifier,allocator,indexgenerator,vcacheoptimizer}.cpp -o build/world/pack-tiles
build/world/pack-tiles
uv run --script world/bake_facades.py
/Applications/Blender.app/Contents/MacOS/Blender -b 'build/world/Vice City.blend' --python-exit-code 1 -P world/export_near_buildings.py
uv run --script world/building_view_textures.py
c++ -std=c++17 -O2 world/bake_building_views.cpp -o build/world/bake-building-views
build/world/bake-building-views
uv run --script world/pack_buildings.py
uv run --script world/pack_city.py
uv run --script world/pack_arrivals.py
```

## Current disc

Free Roam starts in the resident Ocean Drive block with the approved planar hotel and the assembled Infernus. Each tyre samples a quarter-metre height and surface grid baked from the placed retail road COL and low hotel support surfaces. Four damped supports drive chassis height, pitch and roll, and move each wheel through its suspension travel. The suspension lifts each wheel over raised sidewalks. Fast curb crossings emit sparks at the tyre contact point. Vehicle damage comes from solid impacts such as striking a wall. Continue north past the checkpoint to enter the streamed block. The original return checkpoint still works. Each wheel retains its original mesh. The PS1 implementation uses LocalDentIII's rest-space smoothstep and contact-episode approach with integer math. Panel splitting, hinge failures and detached parts remain future work.

From this checkout, regenerate the packed level, build the disc and replay the controller test with:

```sh
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python-exit-code 1 -P runtime/export_block.py
/Applications/Blender.app/Contents/MacOS/Blender -b 'build/world/Vice City.blend' --python-exit-code 1 -P runtime/export_north.py
python3 runtime/import_animations.py pack "$GAME_DIR" build/disc
uv run --script runtime/import_fx.py "$GAME_DIR" build/disc
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python-exit-code 1 -P runtime/import_lights.py -- "$GAME_DIR"
python3 runtime/import_actors.py "$GAME_DIR" build/disc
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python-exit-code 1 -P runtime/export_street_actors.py -- "$GAME_DIR"
/Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python-exit-code 1 -P runtime/export_player.py -- "$GAME_DIR"
OPENBLAS_NUM_THREADS=1 uv run --script runtime/story_assets.py "$GAME_DIR"
sh runtime/build.sh
sh runtime/verify.sh
python3 runtime/check_imports.py
uv run --script runtime/check_transmission.py
```

With existing imported assets, run `uv run --script world/pack_city.py` before `sh runtime/build.sh` to rebuild the grass medians and sidewalk junctions. The city packer preserves the textured lawn and wheel-contact surfaces, and uses flat shading for the sloped grass edges.

Run `sh runtime/verify.sh mission-movie` to select New Game and play the complete opening without pressing skip. The replay checks the decoded picture, dialogue level, and transition to the second cutscene. To repeat this test with Beetle PSX, set `VC_TEST_CORE` to the absolute path of its libretro library.

To test a rebuilt disc before burning, set `VC_TEST_CORE` to your Beetle PSX libretro library and run `sh runtime/verify.sh console-replay`. It boots the local CUE with native 2× CD timing, plays the opening, then tests digital and analog strafing, driving, traffic model loading, animation selection, and the map report. The boundary-return replay moves the car across a cell boundary and back and checks that the game restores resident street data and keeps all four wheels grounded. The driving and strafing replays measure gameplay as it runs. Only the map-report replay forces a slowdown to check the readout.

For the on-foot slowdown, run `VC_MIN_STRAFE_FPS=11 sh runtime/verify.sh aim-strafe` with the same Beetle PSX core. Each controller test fires while strafing in both directions and measures 80 game frames against emulated VBlanks. Set the minimum to your target FPS to check a future build.

Run `sh runtime/verify.sh moving-20` to check a 20 FPS average on both the hotel drive and the northern streaming route. The northern replay also checks that the street stays visible and the car stays grounded. Both tests count game frames against emulated VBlanks. Individual frames can take longer than 50 ms.

The city packer marks distant road, verge and wall groups that can use the same short draw loop. It also marks groups whose distant triangles keep all their original vertex indices. These flags skip material checks and vertex lookups during gameplay. Earlier cell files still use the general renderer.

Each building region starts with its directory and compressed facades in one consecutive CD read. The packer limits the record to the console’s staging buffer and skips oversized candidates so smaller nearby pages can still fit. While driving, the renderer normally unpacks one bundled facade per frame. An approaching road can reclaim the shared buffer immediately after pending facades finish. The current city build reads at most 17 sectors per region entry. Fast-travel bundles fit the 72-sector command arena. The destination directory and ground load first. Nearby facades that fit arrive in the same read, and the normal stream supplies the rest.

While driving, eligible buildings switch to simplified 3D meshes with textures baked from four side views and one roof view. The mesh keeps the building’s orientation as the camera turns. At greater distances selected buildings use textured skyline walls. The packer checks each proposed driving mesh against the source silhouette from five directions.

The common `new_bushtest` bush keeps its 32-triangle mesh up close and from steep camera angles. Beyond 50 m from both the camera and the player, one upright quad shows the nearest of six baked views. The mesh returns within 42 m. The build packs the cutouts into each bush page’s existing 64×64 atlas and uses its resident leaf texture for the close mesh. Run `sh runtime/verify.sh bush-lod` to check all six bearings and the return to the mesh.

Run `sh runtime/verify.sh moving-fps` to hold throttle through the hotel route. It measures rendered frames from local Y 140 m to 320 m, reports frame times with and without a city cell load completion, and fails below 23 FPS (43.5 ms per frame). A CD read may still be in progress across several frames.

While the car is moving at driving speed, the renderer can show a coarser skyline facade for selected Ocean Drive hotels and film studio buildings once both the car and the camera are at least 13 m from its footprint. The detailed facade returns within 9 m. The importer excludes footprints crossed by roads, and high camera views keep the detailed mesh so roofs remain visible. The starting car keeps its original body panels, glass and lamps at speed. The renderer reuses their draw commands while the camera pose and lighting stay stable. The wheels animate separately and use a lighter mesh in the moving rear view.

The retail PS1 has 2 MiB of main RAM, 1 KiB of CPU scratchpad and 1 MiB of VRAM. The renderer keeps temporary visibility masks in scratchpad and GPU command packets in DMA-accessible main RAM. The skyline packer sizes the candidate list from the densest square of placements in the imported map. [PS1 memory map](https://psx-spx.consoledev.net/memorymap/)

### PS1 hardware reports

When a frame stops advancing, leave the console on for 20 seconds. Photograph the entire report before pressing Reset. If gameplay still accepts input, hold Start + Select + L1 + R1 for about two seconds to request a report. Requesting a report stops the game until reset. If the report never appears, photograph the last visible label and note whether sound continues.

For low FPS, press Start during the slowdown to open the map. The bottom panel shows the last gameplay FPS reading, recorded CD error count, and most sampled gameplay phase. These values stay frozen until you leave the map. Photograph the panel, then press Start to resume. For the full hardware report, hold the four-button shortcut during the slowdown. The line above “TAKE A PHOTO THEN RESET” names the most frequently sampled gameplay phase. Its two hexadecimal numbers give samples in that phase and total samples across the latest 128 gameplay VBlanks (about two seconds at 60 Hz). A sample includes time spent waiting inside that phase.

The report identifies the build, last operation, frame, recent checkpoints, GPU and DMA state, and most recent disc request. Numeric fields are hexadecimal. The low byte of TRACE holds the newest checkpoint. CD LBA is the absolute sector of the most recent request. RESULT is the most recently observed read status, and ERRORS counts observed failures. PC and CAUSE identify the exception on a CPU exception report. On a watchdog report PC samples the interrupted execution context. On a controller report those registers can reflect an earlier exception or interrupt. BADADDR is meaningful only for applicable address faults. Use the matching build's ELF or map when resolving addresses.

The main replay boots the CUE in PCSX-ReARMed with HLE BIOS and 2 MiB system RAM. It exercises throttle, braking, shifts, steering, the outbound checkpoint, return, collision and reverse. Dedicated controller replays check curb impacts, a low-speed curb climb, vehicle blocking and reverse clearance at the hotel and both palms, and camera recovery at those three objects. The verification log records game-frame VBlank intervals, allocated VRAM and application RAM. The stack estimate includes its unpainted safety margin. BIOS-reserved memory is outside the application count. For the damage comparison, the harness captures the damaged car, restores the original vertices in emulator memory and captures the same stationary camera pose. The game keeps its dent during normal play. Physical hardware and retail BIOS boot remain unverified.

## Northern Ocean Drive

At local Y +8 m the engine requests `NORTH.BIN` from CD and polls the read while driving. It uploads one texture page per game frame and enables the northern road once the whole chunk is ready. If the read fails, the car stays inside the loaded road and the engine retries. The chunk stays resident for the return crossing. Beyond it, the city cell streamer loads and replaces adjacent terrain and street geometry.

The chunk carries two clipped road meshes, the News Cafe, Starlite and Tides buildings, the adjoining alley paving and beach grass, seven texture pages and a half-metre floor and facade collision grid baked from retail COL. It opens the road up to local Y +130 m. Small props and distant scenery are omitted. The wider city uses its own sector directory and bounded nine-cell cache.

## Retail collision inputs

The exporter reads `oceandrv.col` from the retail IMG/DIR pair. Keep the retail `models/coll/generic.col` and `models/coll/vehicles.col` beside them under `build/retail/App_Executables/models/coll/`. The one-command build reads all three from the supplied game folder.

The Infernus uses the 17 original body spheres and extra probes sampled from its ten collision faces. Movement and steering are swept together. Nearby hotel faces and boxes are tested as triangles, and the two palm trunks keep their placed, oriented collision boxes. Impact direction and location feed the existing dent system. The quarter-metre road grid and padded camera grids are PS1 approximations of the retail geometry. The resident block uses these detailed collision shapes. The northern extension uses the coarser contact grid described below.

## reVC routine conversion

The matching Windows x64 GL3 PDB identifies 244 object modules under the reVC build directory. The transmission reference executable has SHA-256 `28d8fed4a3211e359e57b09412ba2d26f66a5d0a1e0d6519613258b2dd17d4ab`. The PS1 test compares fixed-point gear thresholds and gear decisions against the archived machine code for `InitGearRatios` (RVA 0x23c0d0) and `CalculateGearForSimpleCar` (0x23c090). The Infernus uses an adapted forward-throttle branch and prototype speed scale. The PS1 Infernus uses rear-wheel drive. Other vehicles use their imported drive layout. Front-drive cars spend more front tyre grip on acceleration and run wide. Rear-drive cars can slide the rear under throttle. Four-wheel drive shares the engine force across both axles. The PS1 handling tune is an approximation.

The wheel-line setup follows the four model-frame lookups in reVC at RVA 0x218630. The Infernus uses a 0.37 m tyre radius and +0.25 / -0.17 m suspension limits, rounded to 1/64 m. Vertical forces use a PS1-specific fixed-point spring and damper. Full desktop solver parity, airborne handling and other cars remain unverified.

The chase camera probes between the car and its desired eye position. The exporter bakes separate camera clearance grids for the daytime hotel and each placed palm trunk from the retail COL faces and boxes. The road height map handles pavement. When blocked, the camera retracts immediately, checks clearance for a higher view, and extends by at most 0.25 m per game frame. The camera replay seeds a stationary car beside the hotel and then accelerates away using controller input. Controller replays also verify obstruction and recovery at both palm trunks.

Traffic, path following and mission script commands remain future work. City streaming and audio need PS1-specific CD scheduling and bounded asset pools.

## Asset tools

Run commands from this directory. The local checkout already has DragonFF under .deps. To reproduce the setup in a fresh checkout, install Blender and uv, then run:

```sh
git clone https://github.com/Parik27/DragonFF.git .deps/DragonFF
git -C .deps/DragonFF checkout d17450e7b694044b3c23232f3d5300f9d5e2732a
```

Convert a PC texture dictionary. The size cap applies to its longest side. Smaller textures keep their size and rectangular textures keep their proportions. Each run needs a fresh output path.

```sh
uv run --script textures.py "/path/to/generic.txd" build/textures --size 64
```

Convert one extracted PC DFF into an editable Blender model. The ratio applies individually to each rigid render mesh. Small pieces keep a minimum target, and pieces below eight triangles pass through. Give each vehicle or building its own ratio and inspect the result. Use a folder of matching PNGs with original texture names to embed materials.

```sh
/Applications/Blender.app/Contents/MacOS/Blender -b --python-exit-code 1 \
  -P models.py -- "/path/to/car.dff" build/car.blend --ratio 0.4 \
  --textures build/textures
```

The retail PC game supplies city and vehicle models, map placement, collision, and shared texture dictionaries. Extract the relevant DFFs and TXDs from its models/gta3.img using the matching gta3.dir index. Use the map IDE definitions to match model and dictionary names and IPL placements to reconstruct the street.

## Playable milestones

1. **Reconstruct one block.** Import the road, hotel frontage, palms and one rigid vehicle. Compare the reduced assets from the driving camera. Inspect wheel pivots, road seams, signage and foliage cutouts. Keep collision separate. Give road surfaces enough subdivisions to control affine texture distortion.
2. **Drive on PS1.** Build a small PS1 runtime with controller input, chase camera, car handling and simple collision. Pack triangle data, UVs and transforms for the runtime. Convert PNGs to 4-bit or 8-bit indexed textures with palettes, then pack texture pages around the framebuffers. Log actual RAM, VRAM occupancy and worst frame time.
3. **Stream a short route.** Split several adjoining blocks into sectors. Prefetch from CD in driving order. Test full-speed runs, immediate U-turns and repeated boundary crossings on hardware. Initial target is 20 fps, a 50 ms frame budget. Use measurements to set geometry, texture and traffic limits.
4. **Add the Vice City gameplay loop.** Add Tommy walking, car entry and exit, light traffic and a timed pickup/drop-off. Characters need separate rigging and animation work. Expand district by district after the timed route fits memory and streams reliably.

The runtime streams geometry from CD. PIXELS.BIN shares identical pixel patterns and palettes across packed assets. Tiles use 4-bit or 8-bit indices where possible and retain 16-bit color where needed.
