#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=build/disc
cc -I.deps runtime/test_disc.c .deps/pcsx_rearmed_libretro.dylib -o "$out/test_disc"
symbols=$(/opt/homebrew/opt/llvm/bin/llvm-nm "$out/ocean.elf")
state=$(echo "$symbols" | awk '$3=="run"{print $1}')
end=$(echo "$symbols" | awk '$3=="_end"{print $1}')
symbol() { echo "$symbols" | awk -v name="$1" '$3==name {print $1}'; }
count=$(/opt/homebrew/opt/llvm/bin/llvm-nm -S "$out/ocean.elf" | awk '$4=="dentable"{print $2}')
replay() {
    DYLD_LIBRARY_PATH="$PWD/.deps" "$out/test_disc" "$PWD/$out/ocean.cue" "$out/drive.ppm" "$state" "$end" "$(symbol body_points)" "$(symbol car_points)" "$(symbol dentable)" "$count"
}
export VC_RACE_POINT=$(symbol race_point) VC_RACE_INDEX=$(symbol race_index) VC_RACE_GATES=$(symbol race_points)
export VC_MOVIE_QUEUE=$(symbol movie_queue)
export VC_ENGINE=$(symbol engine_hp)
export VC_MOTOR_VOICES=$(symbol motor_voice.playing)
export VC_IMPACT=$(symbol impacted_cars) VC_PED_BODY=$(symbol ped_bodies) VC_TRAFFIC_HULL=$(symbol traffic_hulls)
export VC_AMBIENT_REQUEST=$(symbol ambient_request)
export VC_CRASH_DAMAGE=$(symbol crash_damage) VC_ROSTER_REQUEST=$(symbol roster_requested) VC_ROSTER_IDS=$(symbol roster_ids) VC_SIREN=$(symbol player_siren)
replay > "$out/drive.log" 2>&1
export VC_PULLED_DRIVER=$(symbol pulled_drivers) VC_FOOT_HEIGHT=$(symbol foot_height)
export VC_CAR_VIEW=$(symbol car_view) VC_CHASSIS=$(symbol chassis_height) VC_SUSPENSION_READY=$(symbol suspension_ready)
export VC_SETTLED_X=$(symbol settled_x) VC_SETTLED_Y=$(symbol settled_y)
export VC_NOPOLICE=$(symbol police_disabled)
export VC_ARRIVAL_BUFFERED=$(symbol arrival_buffered) VC_COMMAND_ARENA=$(symbol command_arena)
for approach in drive1086 pool-ramp769 lake-ramp1157 alley-jump736 median-traffic155 median-traffic284 alley382 alley356 alley-599 median-255 lane-294 grass-tyres grass-release grass-release-damaged grass887 bridge684 bridge-return club-approach ramp-drive hotel-wall-release highway-drive highway2363 north-stream-drive north2234 north2302 blue1956 stream2014 lod2559 bank2573 ramp2141 side1492 hotel1650 wall1664 club1184 alley1246 court1270 walk1304 canal994 canal999 sand-drive median-cross median306-ne median306-sw palm42-hit palm42-pass palm42-view packer-jump packer-moving walking-detail pull-driver pull-ped bridge-foot815 bridge-drive817 hospital-stairs station-stairs station-east-stairs station-wall-jump bumper-entry convertible-driver bridge-rail river573 river629 run-jump foliage-view arrival-fallback traffic-close starlite-curb starlite-approach bridge920 facade294 facade430 median242 median100 dock929 dock1040 wall1823 handbrake-wheels j-turn-left j-turn-right reverse-lock radar-compass gunshot-flee gunshot-death chase-orbit oncoming-contact wash435 street983 bridge636 low-turn moderate-turn tall-turn mule-turn-left pony-turn moonbeam-turn rumpo-turn burrito-turn grass-turn371 mall-sign374 mall-sidewalk374 washington-turn mule-speed infernus-speed police-audio ambulance-audio wheel-loss wheel-scrape roster-dent aim-target weapon-aim street-583 sidewalk-311 dense-cell cell-return xa-drive-fx radio-road-boundary corner702 corner702-views radio-arrival xa-radio traffic-controls analog-skid power-corner-fwd power-corner-rwd power-corner-infernus power-corner-awd wheel-view ocean-sidewalk sidewalk-431 sidewalk-342 sidewalk-308 right left slow camera hotel north-palm south-palm palm-camera south-camera map stream north-wall player animation library night-drive city-drive city-curb beach storefront macalpin taxi title-idle mission-card movie-inspection campaign-brawl campaign-lawyer campaign-cortez street-races safehouse street-contact ped-light ped-heavy ped-hood combat bridge bridge-crossing ped-clearance reverse-lamps damage-effects road726 traffic-signal dakota districts site832 street33 median305 median308 sand119 shore319 tower697 airportbridge star831 star807 star800 star794 lot299 lot335 ocean442 store426 girdbridge golfwood roosevelt dockspan golfnorth golfped golfisle northspan beachlink washapproach street-downtown street-airport street-vicepoint street-havana street-starfish street-viceport street-washington; do
    VC_CURB_TEST="$approach" replay > "$out/curb-$approach.log" 2>&1
    tail -1 "$out/curb-$approach.log"
done
python3 runtime/check_radio_audio.py
for scene in city-street district-downtown district-little-havana district-airport city-pavement night street-actors clip-a tyre-smoke sparks; do
    magick "$out/$scene.ppm" -filter point -resize 200% "$out/$scene.png"
done
magick "$out/tommy.ppm" -filter point -resize 200% "$out/tommy.png"
python3 - "$out" <<'PYTHON'
from pathlib import Path
import sys,wave
out=Path(sys.argv[1])
# At the grass collision point the bark must remain visible directly above the bonnet.
palm=(out/'palm42-view.ppm').read_bytes().split(b'\n',3)[3]
patch=[palm[i:i+3] for y in range(77,111) for x in range(151,160) for i in [3*(320*y+x)]]
assert sum(r>g+12 and g>b+5 for r,g,b in patch)>200, 'Missing trunk at Ocean Drive grass contact'
# At the fixed jab replay position, the pavement used to cut through the jeans.
pixels=(out/'combat-standing.ppm').read_bytes().split(b'\n',3)[3]
for y in range(127,137):
    row=[pixels[(320*y+x)*3:(320*y+x)*3+3] for x in range(146,171)]
    assert sum(b>r+2 and max(r,g,b)<110 for r,g,b in row)>=10, f'pavement across shins at row {y}'
# At the Ocean Beach median, stretched faces used to cover both the near
# lane and the curb at the far end of the divider.
divider=(out/'median100.ppm').read_bytes().split(b'\n',3)[3]
for x,y,w,h,minimum in ((78,182,12,8,78),(98,91,5,9,22)):
    patch=[divider[k:k+3] for j in range(y,y+h) for i in range(x,x+w) for k in [3*(320*j+i)]]
    pavement=sum(r>100 and abs(r-g)<30 and abs(g-b)<25 for r,g,b in patch)
    assert pavement>=minimum, f'Median polygon crosses pavement at ({x},{y}): {pavement} pixels'
# A long diagonal deck seam used to expose blue below the downtown highway.
deck=(out/'highway2363.ppm').read_bytes().split(b'\n',3)[3]
exposed=sum(deck[k+1]-deck[k]>20 for y in range(97,114) for x in range(30,75)
            for k in [3*(320*y+x)])
assert exposed<=6, f'Downtown highway seam exposes {exposed} pixels'
# Wildstyle playing as the car reaches the four-cell intersection.
pixels=(out/'corner702.ppm').read_bytes().split(b'\n',3)[3]
water=sum(g>r+25 and b>r+25 for y in range(125,208) for x in range(200,308)
          for k in [3*(320*y+x)] for r,g,b in [pixels[k:k+3]])
assert water<20, f'Water showing through the road at corner 702: {water} pixels'
# The foreground roadway stays opaque when viewed toward either end of the span.
for view in ("bridge684","bridge-crossing","bridge-return"):
    pixels=(out/f"{view}.ppm").read_bytes().split(b'\n',3)[3]
    water=sum(g>r+20 and b>r+20 for y in range(150,240) for x in range(84,320)
              for i in [3*(320*y+x)] for r,g,b in [pixels[i:i+3]])
    assert water==0, f'{view}: {water} water pixels on bridge deck'
# These fixed street-level cameras see only land beneath the horizon.
for district in ('district-downtown','district-little-havana'):
    header,dims,maximum,pixels=(out/(district+'.ppm')).read_bytes().split(b'\n',3)
    assert (header,dims,maximum)==(b'P6',b'320 240',b'255')
    # Buildings may cover the previous fixed sample. Match the dominant blue
    # clear color above the horizon, then check every pixel below it.
    from collections import Counter
    upper=Counter(pixels[i:i+3] for i in range(0,80*320*3,3) if pixels[i+2]>pixels[i]+80)
    sky,count=upper.most_common(1)[0]
    assert count>100
    # Both road-facing views have buildings behind the far intersection.
    exposed=sum(pixels[i:i+3]==sky for y in range(26,96) for x in range(105,217)
                for i in [3*(320*y+x)])
    assert exposed < (2100 if district=="district-downtown" else 3950), (district,exposed)
    if any(pixels[i:i+3]==sky for i in range(86*320*3,len(pixels),3)):
        raise ValueError(f'Sky exposed below street horizon in {district}')
# Beach-facing Ocean Drive camera. The grass bank used to cut across
# the diagonal edge of the promenade in this strip.
ocean=(out/'ocean-sidewalk.ppm').read_bytes().split(b'\n',3)[3]
strip=[ocean[k:k+3] for y in range(80,90) for x in range(80) for k in [3*(320*y+x)]]
paved=sum(r>g and r>b and g-b<32 for r,g,b in strip)
grass=sum(g>=r and g>b+16 for r,g,b in strip)
if paved<360 or grass<280:
    raise ValueError(f'Ocean Drive sidewalk edge: {paved} paving, {grass} grass pixels')
# Park-side pavement was covered by the grass carried in a building page.
park=(out/'park431-side.ppm').read_bytes().split(b'\n',3)[3]
paved=sum(park[k]>park[k+1] and park[k]>park[k+2] for y in range(125,131)
          for x in range(12,26) for k in [3*(320*y+x)])
if paved<65:raise ValueError(f'Park grass covers pavement ({paved}/84 pavement pixels)')
# The Dakota neon backing used to cover 669 or more pixels here at each heading.
for view in range(3):
    frame=(out/f'dakota-{view}.ppm').read_bytes().split(b'\n',3)[3]
    dark=sum(max(frame[3*(320*y+x):3*(320*y+x)+3])<16 for y in range(30,54) for x in range(75,140))
    if dark>25:raise ValueError(f'Dakota black balcony band returned at view {view}: {dark} pixels')
    print(f'Dakota balcony, view {view}: {dark} near-black pixels')
# The plants01 proxy stretched across the sky at this fixed Ocean Drive pose.
bush=(out/'ocean-bushes.ppm').read_bytes().split(b'\n',3)[3]
sky=lambda i: bush[i+2]>bush[i]+80
clear=sum(sky(3*(320*y+x)) for y in range(7) for x in range(132,166))
leaves=sum(bush[i+1]>bush[i+2]+18 for y in range(43,80) for x in range(170,250)
           for i in [3*(320*y+x)])
assert clear>224 and leaves>1000, f'Ocean Drive foliage: {clear} clear sky pixels, {leaves} leaf pixels'
# The middle Macalpin window filled with a white diagonal when its dark material was unresolved.
shop=(out/'macalpin-front.ppm').read_bytes().split(b'\n',3)[3]
white=0
for y in range(81,105):
    for x in range(142,177):
        i=(320*y+x)*3
        pixel=shop[i:i+3]
        white+=min(pixel)>175 and max(pixel)-min(pixel)<27
if white>=20:raise ValueError(f'Macalpin white diagonal returned ({white} bright pixels)')
print(f'Macalpin window: {white} bright pixels')
# This fixed palm used to render its frond card as a solid white spike.
palm=(out/'arrival-washington.ppm').read_bytes().split(b'\n',3)[3]
pale=0
for y in range(12,48):
    for x in range(237,258):
        i=3*(320*y+x)
        rgb=palm[i:i+3]
        pale+=min(rgb)>150 and max(rgb)-min(rgb)<22
if pale>=30:raise ValueError(f'White palm polygon reappeared in Washington Beach ({pale} pixels)')
print(f'Washington Beach palm regression: {pale} pale pixels')
with wave.open(str(out/"gameplay.wav"),"wb") as f:
    f.setparams((2,2,44100,0,"NONE",""))
    f.writeframes((out/"gameplay.pcm").read_bytes())
PYTHON
magick "$out/next-block.ppm" -filter point -resize 200% "$out/next-block.png"
magick "$out/city-overview.ppm" -filter point -resize 200% "$out/city-overview.png"
magick "$out/camera-wall.ppm" "$out/camera-wall.png"
magick "$out/start.ppm" -filter point -resize 300% "$out/ocean-drive.png"
magick "$out/complete.ppm" "$out/route-complete.png"
magick "$out/dent-before.ppm" "$out/dent-after.ppm" +append -filter point -resize 200% "$out/dent-comparison.png"
tail -10 "$out/drive.log"
