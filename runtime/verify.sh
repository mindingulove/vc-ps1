#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=build/disc
core=${VC_TEST_CORE:-"$PWD/.deps/pcsx_rearmed_libretro.dylib"}
cc -I.deps runtime/test_disc.c "$core" -o "$out/test_disc"
symbols=$(/opt/homebrew/opt/llvm/bin/llvm-nm "$out/ocean.elf")
state=$(echo "$symbols" | awk '$3=="run"{print $1}')
end=$(echo "$symbols" | awk '$3=="_end"{print $1}')
symbol() { echo "$symbols" | awk -v name="$1" '$3==name {print $1}'; }
count=$(/opt/homebrew/opt/llvm/bin/llvm-nm -S "$out/ocean.elf" | awk '$4=="dentable"{print $2}')
replay() {
    DYLD_LIBRARY_PATH="$(dirname "$core"):$PWD/.deps" "$out/test_disc" "$PWD/$out/ocean.cue" "$out/drive.ppm" "$state" "$end" "$(symbol body_points)" "$(symbol car_points)" "$(symbol dentable)" "$count"
}
export VC_RACE_POINT=$(symbol race_point) VC_RACE_INDEX=$(symbol race_index) VC_RACE_GATES=$(symbol race_points)
export VC_CLOCK=$(symbol minute_of_day) VC_PACKET_LIMIT=$(symbol packet_limit)
export VC_MOVIE_QUEUE=$(symbol movie_queue)
export VC_ENGINE=$(symbol engine_hp)
export VC_MOTOR_VOICES=$(symbol motor_voice.playing)
export VC_WALKERS=$(symbol walkers)
export VC_IMPACT=$(symbol impacted_cars) VC_PED_BODY=$(symbol ped_bodies) VC_TRAFFIC_HULL=$(symbol traffic_hulls)
export VC_TRAFFIC_SPRITES=$(symbol traffic_sprite_mask)
export VC_AMBIENT_REQUEST=$(symbol ambient_request)
export VC_CRASH_DAMAGE=$(symbol crash_damage) VC_ROSTER_REQUEST=$(symbol roster_requested) VC_ROSTER_IDS=$(symbol roster_ids) VC_SIREN=$(symbol player_siren)
if [ "${1:-}" = console-replay ]; then
    export VC_NOPOLICE=$(symbol police_disabled)
    export VC_PRESENTATION_TICK=$(symbol presentation_tick)
    export VC_MAP_STATS=$(symbol map_frame_stats) VC_MAP_PHASE=$(symbol map_phase_stats)
    for scene in mission-movie aim-strafe-pad aim-strafe-stick city-drive north-stream-drive cell-revisit traffic-close library slow-map-report; do
        echo "Replaying $scene"
        VC_CURB_TEST="$scene" replay
    done
    exit
fi
if [ "${1:-}" = slow-map-report ]; then
    export VC_PRESENTATION_TICK=$(symbol presentation_tick)
    export VC_MAP_STATS=$(symbol map_frame_stats) VC_MAP_PHASE=$(symbol map_phase_stats)
    VC_CURB_TEST=slow-map-report replay
    exit
fi
if [ "${1:-}" = bush-lod ]; then
    VC_CURB_TEST=bush-lod replay
    exit
fi
if [ "${1:-}" = aim-strafe ]; then
    export VC_NOPOLICE=$(symbol police_disabled)
    VC_CURB_TEST=aim-strafe-pad replay
    VC_CURB_TEST=aim-strafe-stick replay
    exit
fi
if [ "${1:-}" = mission-movie ]; then
    VC_CURB_TEST=mission-movie replay
    exit
fi
if [ "${1:-}" = moving-20 ]; then
    VC_CURB_TEST=city-drive VC_CHECK_MOVING_FPS=20 replay
    VC_CURB_TEST=north-stream-drive VC_CHECK_MOVING_FPS=20 replay
    exit
fi
if [ "${1:-}" = moving-fps ]; then
    VC_CURB_TEST=city-drive VC_CHECK_MOVING_FPS=1 replay
    exit
fi
replay > "$out/drive.log" 2>&1
export VC_PULLED_DRIVER=$(symbol pulled_drivers) VC_FOOT_HEIGHT=$(symbol foot_height)
VC_PED_SPRITES=$(symbol ped_sprite_mask) VC_CURB_TEST=ped-sprites replay > "$out/curb-ped-sprites.log" 2>&1
export VC_CAR_VIEW=$(symbol car_view) VC_CHASSIS=$(symbol chassis_height) VC_SUSPENSION_READY=$(symbol suspension_ready)
export VC_SETTLED_X=$(symbol settled_x) VC_SETTLED_Y=$(symbol settled_y)
export VC_NOPOLICE=$(symbol police_disabled)
export VC_ARRIVAL_BUFFERED=$(symbol arrival_buffered) VC_COMMAND_ARENA=$(symbol command_arena)
for approach in bridge-bank883 hill-far2565 hill-near2562 hotel-wall2141 patrol-pass patrol-ocean153 ambulance-ocean153 street-casualties start-road-rear northstar281 northstar281-turn grass-median158 grass-median134 grass-median-drive northstar292 deco-west328 deco-west332 deco-north534 deco-north542 shop-orbit445 frontage-orbit749 ocean-grass94 ocean-lines15 ocean-lines83 ocean-lines83-reverse tides-approach42 pillar724 brown332 brown328 hospital-east hospital-west green166 green166-side quay988 jetty916 bridge775 pier938 skyline907 road-edge351 road-edge355 road-edge355-side verge475 truck-queue sidewalk344 alley-sidewall drive1086 pool-ramp769 lake-ramp1157 alley-jump736 median-traffic155 median-traffic284 alley382 alley356 alley-599 median-255 lane-294 grass-tyres grass-release grass-release-damaged grass887 bridge684 bridge-return club-approach ramp-drive hotel-wall-release highway-drive highway2363 north-stream-drive north2234 north2302 blue1956 stream2014 lod2559 bank2573 ramp2141 side1492 hotel1650 wall1664 club1184 alley1246 court1270 walk1304 canal994 canal999 sand-drive median-cross median306-ne median306-sw palm42-hit palm42-pass palm42-view packer-jump packer-moving walking-detail pull-driver pull-ped bridge-foot815 bridge-drive817 hospital-stairs station-stairs station-east-stairs station-wall-jump bumper-entry convertible-driver bridge-rail river573 river629 run-jump foliage-view arrival-fallback traffic-close starlite-curb starlite-approach bridge920 facade294 facade430 median242 median100 dock929 dock1040 wall1823 handbrake-wheels j-turn-left j-turn-right reverse-lock radar-compass gunshot-flee gunshot-death chase-orbit oncoming-contact wash435 street983 bridge636 low-turn moderate-turn tall-turn mule-turn-left pony-turn moonbeam-turn rumpo-turn burrito-turn grass-turn371 mall-sign374 mall-sidewalk374 washington-turn mule-speed infernus-speed patrol-view patrol-response patrol-contact ambulance-view ambulance-approach police-audio ambulance-audio wheel-loss wheel-scrape roster-dent aim-target weapon-aim street-583 sidewalk-311 dense-cell cell-return xa-drive-fx radio-road-boundary corner702 corner702-views radio-arrival xa-radio traffic-controls analog-skid power-corner-fwd power-corner-rwd power-corner-infernus power-corner-awd wheel-view ocean-sidewalk sidewalk-431 sidewalk-342 sidewalk-308 right left slow camera hotel north-palm south-palm palm-camera south-camera map stream north-wall player animation library night-drive city-drive city-curb beach storefront macalpin taxi title-idle mission-card movie-inspection campaign-brawl campaign-lawyer campaign-cortez street-races safehouse street-contact ped-light ped-heavy ped-hood combat bridge bridge-crossing ped-clearance reverse-lamps damage-effects road726 traffic-signal dakota districts site832 street33 median305 median308 sand119 shore319 tower697 airportbridge neon-ocean-day neon-ocean-night star-mid-west star-mid-east docks-mid roosevelt-mid star831 star807 star800 star794 lot299 lot335 ocean442 store426 girdbridge golfwood roosevelt dockspan golfnorth golfped golfisle northspan beachlink washapproach street-downtown street-airport street-vicepoint street-havana street-starfish street-viceport street-washington; do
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
# The same open street must remain visible on both sides of the LOD transition.
def pixels(scene):
    return (out/(scene+'.ppm')).read_bytes().split(b'\n',3)[3]

# The adjoining road crosses the southern boundary of the resident road mesh.
for scene in ('start-road-boot','start-road-rear'):
    image=pixels(scene)
    yellow_rows=sum(any(r>135 and r-b>43 and g-b>28 for x in range(169,196)
                        for k in [3*(320*y+x)] for r,g,b in [image[k:k+3]]) for y in range(70,105))
    assert yellow_rows>=30, f'{scene}: street missing behind car ({yellow_rows}/35 centerline rows)'

# The bank stays visible between the bridge abutment and the car, and
# beneath the northern boulevard skyline throughout the westbound approach.
for scene, x0, x1, y0, y1, minimum in (
    ('bridge-bank883',90,132,123,157,1250),
    ('hill-far2565',143,157,69,77,80),
    ('hill-near2562',119,145,63,74,230),
):
    image=pixels(scene)
    grass=sum(g>r-5 and g>b+20 for y in range(y0,y1) for x in range(x0,x1)
              for k in [3*(320*y+x)] for r,g,b in [image[k:k+3]])
    assert grass>=minimum, f'{scene}: only {grass} grass pixels'

image=pixels('hotel-wall2141')
sky=sum(b>r+65 and b>g+15 for y in range(50,69) for x in range(156,198)
        for k in [3*(320*y+x)] for r,g,b in [image[k:k+3]])
assert sky>=230, f'hotel-wall2141: terrace blocks the skyline ({sky} sky pixels)'

# The Northstar bounding rectangle used to cover this entire sightline.
image=pixels('northstar292')
clear=sum(b>r+60 and g>r+35 for y in range(54,74) for x in range(56,150)
          for r,g,b in [image[3*(320*y+x):3*(320*y+x)+3]])
assert clear>=1600, f'Northstar proxy covers the open street ({clear}/1880 sky pixels)'

# Northstar also protruded from the eastern approach during a camera turn.
for scene, left, right, minimum in [('northstar281',119,151,520),('northstar281-turn',180,205,400)]:
    image=pixels(scene)
    sky=sum(b>r+60 and g>r+35 for y in range(51,69) for x in range(left,right)
            for r,g,b in [image[3*(320*y+x):3*(320*y+x)+3]])
    assert sky>=minimum, f'{scene}: false wall beside frontage ({sky} sky pixels)'

# Sample the rear glass and deck, then the grass strip behind the bumper.
for scene in ('grass-median158','grass-median134','grass-median-drive'):
    image=pixels(scene)
    def grass(top,bottom):
        return sum(g-b>13 and g>=r-5 for y in range(top,bottom) for x in range(146,180)
                   for r,g,b in [image[3*(320*y+x):3*(320*y+x)+3]])
    assert grass(127,148)<=3, f'{scene}: grass painted over car'
    assert grass(177,195)>400, f'{scene}: median missing beneath car'

# Both approaches look down a street between separate building wings.
for scene in ('deco-west328','deco-west332','deco-north534','deco-north542'):
    image=pixels(scene)
    sky=sum(b>r+60 and g>r+35 for y in range(25,55) for x in range(110,160)
            for k in [3*(320*y+x)] for r,g,b in [image[k:k+3]])
    assert sky>=750, f'{scene}: skyline box blocks open street ({sky}/1500 sky pixels)'

# Looking back from the shop awning used to fill the frame with its underside.
# The light roof and body must stay visible throughout both passes.
for turn in range(2):
    image=pixels(f'shop445-{turn}-3584')
    body=sum(min(r,g,b)>90 and max(r,g,b)-min(r,g,b)<25
             for y in range(85,137) for x in range(115,202)
             for r,g,b in [image[3*(320*y+x):3*(320*y+x)+3]])
    assert body>=1400, f'Shop awning obscured car on turn {turn+1}'

# During both camera turns the hotel fills this strip below the HUD.
for turn in range(2):
    for heading in (2944,3200,3584):
        image=pixels(f'orbit749-{turn}-{heading}')
        exposed=sum(b>r+18 and b>g+23 for y in range(59,73) for x in range(223,277)
                    for k in [3*(320*y+x)] for r,g,b in [image[k:k+3]])
        assert exposed<50, f'Facade disappeared on camera turn {turn+1} at heading {heading}: {exposed} sky pixels'

# The next shoreline placement starts inside the resident corridor.
lawn=pixels('ocean-grass94')
def lawn_patch(x0,x1,y0,y1):
    return (lawn[k:k+3] for y in range(y0,y1) for x in range(x0,x1)
            for k in [3*(320*y+x)])
assert len(set(lawn_patch(55,184,74,100)))>=18, 'Ocean Drive lawn fell back to the flat overview'
assert not any(b>r+70 for r,g,b in lawn_patch(55,186,62,75)), 'Sky exposed through Ocean Drive lawn'

# Both parking stripes project as straight lines. The thin yellow center
# marking must survive texture conversion between the HUD and the car.
rgb=pixels('ocean-lines83')
def road_pixel(x,y):
    k=3*(320*y+x)
    return rgb[k:k+3]
for x0,slope in ((94,-0.73),(244,1.12)):
    aligned=0
    for y in range(95,151):
        x=round(x0+(y-100)*slope)
        aligned+=any(min(road_pixel(xx,y))>178 for xx in range(x-2,x+3))
    assert aligned>=50, f'Ocean Drive parking stripe deviates on {56-aligned} scanlines'
center=sum(any(r-b>40 and g-b>27 and r>135 for x in range(158,177)
               for r,g,b in [road_pixel(x,y)]) for y in range(78,112))
assert center>=24, f'Ocean Drive centerline visible on only {center} scanlines'
rgb=pixels('ocean-lines15')
# Follow the left edge through the near field. Check the painted center above
# the car, including the seam into the next streamed section near the horizon.
for y in range(110,161):
    x=round(98-(y-100)*.90)
    assert any(min(road_pixel(xx,y))>177 for xx in range(x-3,x+4)), f'Starting block stripe bends at row {y}'
center=sum(any(r-b>45 and g-b>28 for x in range(140,170) for r,g,b in [road_pixel(x,y)])
           for y in range(60,105))
assert center>=38, f'Starting block centerline visible on only {center} scanlines'
rgb=pixels('tides-approach42')
# Count adjacent dark pixels. One-pixel vertical trim can shift with the
# subpixel camera position. The broken LOD covers the entrance in a dark slab.
dark_pairs=sum(max(rgb[k:k+6])<55 for y in range(82,95) for x in range(135,156)
               for k in [3*(320*y+x)])
assert dark_pairs<24, f'Tides entrance trim projects across the facade ({dark_pairs} dark pixel pairs)'

# The masonry shaft occupies this rectangle. The adjacent retaining wall
# used to paint a bright diagonal wedge across the lower right of the pier.
rgb=pixels('pillar724')
leaks=sum(min(r,g,b)>175 or g>r+8 for y in range(85,98) for x in range(183,194)
          for r,g,b in [rgb[3*(320*y+x):3*(320*y+x)+3]])
assert leaks<10, f'pillar724: {leaks} wall or grass pixels inside the shaft'

for scene in ('brown332','brown328'):
    rgb=pixels(scene)
    sky=sum(b>r+60 and g>r+35 for y in range(27,69) for x in range(155,179)
            for r,g,b in [rgb[3*(320*y+x):3*(320*y+x)+3]])
    assert sky>700, f'{scene}: false frontage across intersection ({sky} sky pixels)'

for scene in ('green166','green166-side'):
    rgb=pixels(scene)
    facade=sum(g>r+12 and g>b for y in range(67,88) for x in range(32,230)
               for r,g,b in [rgb[3*(320*y+x):3*(320*y+x)+3]])
    assert facade>3000, f'{scene}: missing green facade ({facade} pixels)'

for scene in ('hospital-east','hospital-west'):
    rgb=pixels(scene)
    column=[rgb[3*(y*320+144)] for y in range(74,103)]
    edges=sum(a>150 and b<110 for a,b in zip(column,column[1:]))
    assert edges>=3, f'{scene}: only {edges} distinct step edges'

# At the steep quay angle, a duplicate retaining wall used to cover this grass.
quay=(out/'quay988.ppm').read_bytes().split(b'\n',3)[3]
green=sum(g>b+24 and r<120 for y in range(73,82) for x in range(292,318)
          for r,g,b in [quay[3*(320*y+x):3*(320*y+x)+3]])
assert green>=210, f'Seawall covers the grass at the quay: {green}/234 grass pixels'
# A long pier wall previously cut a dark band across this near lane.
bridge=(out/'bridge775.ppm').read_bytes().split(b'\n',3)[3]
dark=sum(max(bridge[3*(320*y+x):3*(320*y+x)+3])<90 for y in range(168,186) for x in range(85,118))
assert dark<40, f'Pier wall crosses the bridge deck: {dark} dark pixels'
# The parking stripe follows a straight projected edge between these unobstructed rows.
edge=(out/'road-edge355.ppm').read_bytes().split(b'\n',3)[3]
for y in range(107,172):
    predicted=66+(y-107)*0.62
    band=range(round(predicted)-3,round(predicted)+4)
    assert any(sum(edge[3*(320*y+x):3*(320*y+x)+3])>=475 for x in band), f'Parking stripe bends at row {y}'
# The near sidewalk between the lamp and the right edge must remain paved.
verge=(out/'verge475.ppm').read_bytes().split(b'\n',3)[3]
green=sum(g>b+32 and r<100 for y in range(136,142) for x in range(260,311)
          for r,g,b in [verge[3*(320*y+x):3*(320*y+x)+3]])
assert green<8, f'Lawn covers {green} sidewalk pixels'
# A long street triangle used to paint over the traffic car's sill and tyres.
traffic=(out/'traffic-road.ppm').read_bytes().split(b'\n',3)[3]
body=sum(max(traffic[k:k+3])<60 for y in range(102,106) for x in range(122,175) for k in [3*(320*y+x)])
assert body>=48, f'Street clips foreground traffic: only {body} dark lower-body pixels'
# Sample the plaster above the alley wall cap. The coarse page reduces this
# patch to a single dithered color even with the camera beside the hotel.
wall=(out/'alley-sidewall.ppm').read_bytes().split(b'\n',3)[3]
shades={wall[k:k+3] for y in range(62,73) for x in range(80,244) for k in [3*(320*y+x)]}
assert len(shades)>=10, f'Alley side wall lost its surface detail: {len(shades)} colors'
# Same Ocean Drive facade at noon and midnight. Check the neon arch
# between HUD elements to keep street lamps and headlights out of the sample.
arch=[]
for time in ('day','night'):
    image=(out/f'neon-ocean-{time}.ppm').read_bytes().split(b'\n',3)[3]
    arch.append(sum(min(image[i:i+3])>190 for y in range(17,54) for x in range(140,202)
                    for i in [3*(320*y+x)]))
assert arch[1]-arch[0]>150, f'Ocean Drive neon arch failed to light: {arch}'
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
