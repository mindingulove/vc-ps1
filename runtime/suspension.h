/* World coordinates use 1/64 metre. Chassis corner dynamics use eight
 * additional fractional bits. The retail DFF supplies each wheel anchor. */
struct Surface {
  signed char height;
  unsigned char kind;
};
struct Wheel {
  int x, y, z, first, count;
};
#include "compact_contact.h"
#include "roster_parts.h"
enum { ASPHALT = 1, SIDEWALK = 2, GRASS = 4, SAND = 5, RAMP = 6, STUNT_RAMP = 7, RADIUS = 24, BUMP = 16, DROOP = 11 };
// Keep the lip around the tire on the same displaced mount. Blend back
// into normal panel damage outside the opening.
static void fit_wheel_arch(int owner,int x,int y,int z,int *ox,int *oy){
    int id=roster_ids[owner];
    const struct Wheel *layout=id>=0?roster_wheels[id]:wheels;
    if(!layout[0].count)return;
    for(int i=0;i<4;i++){
        const struct Wheel *w=layout+i;
        if((w->x>0)!=(x>0) || (w->y>0)!=(y>0))continue;
        int distance=abs(y-w->y);
        if(abs(z-w->z)>distance)distance=abs(z-w->z);
        if(abs(x-w->x)>distance)distance=abs(x-w->x);
        int weight=bound(2*RADIUS-distance,0,16);
        const struct CornerDamage *c=crash_damage[owner].corner+(x>0?2:0)+(y>0);
        *ox+= (c->x-*ox)*weight/16;
        *oy+= (c->y-*oy)*weight/16;
        return;
    }
}
struct GroundSample {int height,kind;};
struct Support {
  int height_q8, velocity_q8, travel;
  struct GroundSample surface;
};
static struct Support supports[4];
static int chassis_height, roll_q12, pitch_q12;
static int suspension_ready;

static int grass_skid_wheels(void){
    int grass=0,contact=0;
    for(int i=0;i<4;i++){
        if(!(run.wheel_mask&~crash_damage[run.vehicle_model].missing&(1<<i)))continue;
        contact++;
        grass+=supports[i].surface.kind==GRASS;
    }
    return contact?4*grass/contact:0;
}

// Fixed-point vertical segment against placed retail COL triangles, following
// reVC CCollision::ProcessVerticalLineTriangle. Keep the highest hit in reach.
static struct GroundSample road_contact(const struct CityCell *cell,int x,int y,int ref,int coast_only){
    int u=(x&4095)>>3,v=(y&4095)>>3,row=(v>>6)*8+(u>>6);
    int best=-32768,kind=0,deck=-32768,deck_kind=0;
    const unsigned short *rows=cell->road_rows,*indices=rows+129;
    for(int i=rows[coast_only>0?65+row:row];i<rows[row+1];i++){
        const struct RoadTri *t=cell->road+indices[i];
        if((t->material==254)!=(coast_only<0))continue;
        const short *a=t->v[0],*b=t->v[1],*c=t->v[2];
        if((u<a[0] && u<b[0] && u<c[0]) || (u>a[0] && u>b[0] && u>c[0]))continue;
        int bx=b[0]-a[0],by=b[1]-a[1],cx=c[0]-a[0],cy=c[1]-a[1];
        int px=u-a[0],py=v-a[1],det=bx*cy-by*cx,n=px*cy-py*cx,m=bx*py-by*px;
        if(det<0){det=-det;n=-n;m=-m;}
        if(!det || n<0 || m<0 || n+m>det)continue;
        int h=a[2]+(n*(b[2]-a[2])+m*(c[2]-a[2]))/det;
        if(coast_only<0){
            if(h<=ref+96 && h>=ref-2*UNIT && h>best){best=h;kind=SIDEWALK;}
            continue;
        }
        if(t->material>=260){
            // Overlapping curb base and cap form one support surface.
            int same_level=abs(h-deck)<=32;
            if(deck==-32768 || (same_level?h>deck:abs(ref-h)<abs(ref-deck))){deck=h;deck_kind=t->material==264?STUNT_RAMP:t->material==263?GRASS:t->material==262?RAMP:t->material==260?ASPHALT:SIDEWALK;}
            continue;
        }
        if(t->material>=258 && (kind || cell->floor[(v>>4)*32+(u>>4)].low!=-32768))continue;
        if(h>best && h<=ref+(t->material>=256?100:32) && h>=ref-100){best=h;kind=t->material==258?ASPHALT:t->material==259?SIDEWALK:t->material>=256?4+t->material-256:t->material==5?SIDEWALK:t->material==2?GRASS:ASPHALT;}
    }
    // Recover the deck when a streaming transition supplied no ground height.
    // At stacked roads a reachable physical surface still owns its level.
    const struct CityFloor *floor=cell->floor+(v>>4)*32+(u>>4);
    int reachable_floor=abs(floor->low-ref)<=100 || abs(floor->high-ref)<=100;
    if(deck_kind && (abs(deck-ref)<=(deck_kind>=RAMP?128:100) || (kind && abs(best-deck)<32) || (!kind && !reachable_floor)))
        return (struct GroundSample){deck,deck_kind};
    return (struct GroundSample){best,kind};
}

static struct GroundSample ground_query(int x, int y,int exact,int ref) {
  if(detailed(x,y)){
    int row=(y-GRID_Y)>>4,col=(x-GRID_X)>>4;
    struct Surface val={0,0};
    if(run.stream==NORTH_READY && y>=45*UNIT){
        unsigned i=(unsigned)(x-12*UNIT)>>5,j=(unsigned)(y-45*UNIT)>>5;
        if(i<144 && j<180){
            const unsigned short *patches=(const unsigned short*)(north_buffer+1);
            int patch=patches[(j>>2)*36+(i>>2)];
            val=((const struct Surface*)(patches+36*45))[patch*16+(j&3)*4+(i&3)];
        }
    }else if((unsigned)col<GRID_W && (unsigned)row<GRID_H)val=contact_samples[contact_patch[(row>>2)*(GRID_W/4)+(col>>2)]][(row&3)*4+(col&3)];
    if(val.kind){
        if(exact && val.kind!=3){
            const struct CityCell *cell=cell_at(x>>12,y>>12);
            if(cell){
                struct GroundSample surface=road_contact(cell,x,y,val.height,0);
                if(surface.kind==GRASS && abs(surface.height-val.height)<=16)val.kind=GRASS;
            }
        }
        return (struct GroundSample){val.height,val.kind};
    }
  }
  struct CityCell *cell=cell_at(x>>12,y>>12);
  if(!cell)return (struct GroundSample){0,0};
  const struct CityFloor *g=cell->floor+((y>>7)&31)*32+((x>>7)&31);
  struct GroundSample road=(exact || cell->coastal)?road_contact(cell,x,y,ref,!exact):(struct GroundSample){0,0};
  // Grass beneath a bridge can share the same XY sample as its deck.
  // Keep the reachable upper COL surface as the wheel climbs the ramp.
  if(road.kind>=4 && g->high>g->low && g->high>road.height+24 &&
     g->high<=ref+32 && g->high>=ref-32)
      road=(struct GroundSample){g->high,ASPHALT};
  if(exact && road.kind)return road;
  if(g->low==-32768)return road;
  int support=ref,upper=abs(g->high-support)<abs(g->low-support);
  int h=upper?g->high:g->low,sub=((x>>6)&1)+2*((y>>6)&1);
  unsigned bit=1u<<(4*upper+sub);
  if((g->pad & bit) && abs(h-support)<64 && (!road.kind || abs(h-road.height)<=24)){
    unsigned prev=g->pad&(bit-1);
    prev=prev-((prev>>1)&0x55);
    prev=(prev&0x33)+((prev>>2)&0x33);
    unsigned tile=(unsigned)(g-cell->floor);
    unsigned index=cell->wall_rows[tile>>4]+g->blocked+((prev+(prev>>4))&15);
    unsigned fine=((x>>4)&3)+4*((y>>4)&3);
    if(cell->wall_rows[65+index]&(1u<<fine))return (struct GroundSample){h,3};
  }
  return road.kind?road:(struct GroundSample){h,ASPHALT};
}

// A resting wheel repeatedly samples the same point while the spring settles.
// Cache only static terrain. Moving vehicles are tested after this lookup.
static struct GroundSample wheel_ground(int wheel,int x,int y,int ref){
    static struct WheelGroundCache {
        int x,y,ref,loads,evictions,stream,valid;
        struct GroundSample ground;
    } cache[4];
    struct WheelGroundCache *c=cache+wheel;
    if(c->valid && c->x==x && c->y==y && c->ref==ref && c->loads==run.city_loads &&
       c->evictions==run.city_evictions && c->stream==run.stream)return c->ground;
    struct GroundSample ground=ground_query(x,y,1,ref);
    *c=(struct WheelGroundCache){x,y,ref,run.city_loads,run.city_evictions,run.stream,1,ground};
    return ground;
}

static struct GroundSample surface_at(int x,int y){return ground_query(x,y,0,chassis_height-40);}

// Collision sweeps only need the wall flag. Most exterior floor tiles have
// no wall at either height, so they need no deck or coastal triangle query.
static int wall_at(int x,int y,int ref){
    if(!detailed(x,y)){
        const struct CityCell *cell=cell_at(x>>12,y>>12);
        if(!cell)return 0;
        const struct CityFloor *floor=cell->floor+((y>>7)&31)*32+((x>>7)&31);
        // At a building edge the grid can contain only the roof. Its wall
        // mask was sliced above that roof, out of reach of a street-level car.
        // An exact road below it still provides clearance under a bridge.
        if(floor->low>chassis_height-40+64 && floor->low>ref+64){
            struct GroundSample road=road_contact(cell,x,y,ref,0);
            if(road.kind>=RAMP && abs(road.height-ref)<=128)return 0;
            if(!road.kind || road.height>ref+64)return 1;
        }
        int sub=((x>>6)&1)+2*((y>>6)&1);
        if(!(floor->pad&(0x11u<<sub)))return 0;
    }
    return surface_at(x,y).kind==3;
}

static int bound(int value, int lo, int hi) {
  return value < lo ? lo : value > hi ? hi : value;
}

// Estimate the local inward normal from the classified road edge, averaging
// several cells so a diagonal curb doesn't become a staircase of axis normals.
static void curb_normal(int x, int y, int *nx, int *ny) {
  int gx = 0, gy = 0;
  for (int j = -3; j <= 3; j++)
    for (int i = -3; i <= 3; i++)
      if (surface_at(x + i * 16, y + j * 16).kind == ASPHALT) {
        gx += i;
        gy += j;
      }
  int length = root_int(gx * gx + gy * gy);
  *nx = length ? gx * 4096 / length : 0;
  *ny = length ? gy * 4096 / length : 0;
}

// Spring solver uses a common chassis datum 40 units above level ground.
static struct Wheel contact_wheels[4];
static void set_contact_wheels(void){
    memcpy(contact_wheels,wheels,sizeof(contact_wheels));
    int id=roster_ids[run.vehicle_model];
    if(id>=0 && roster_wheels[id][0].count)for(int i=0;i<4;i++){
        const struct Wheel *w=roster_wheels[id]+i;
        int slot=(w->x>0?2:0)+(w->y>0);
        contact_wheels[slot]=*w;
        contact_wheels[slot].z=RADIUS-40;
    }
    for(int i=0;i<4;i++){
        contact_wheels[i].x+=crash_damage[run.vehicle_model].corner[i].x;
        contact_wheels[i].y+=crash_damage[run.vehicle_model].corner[i].y;
    }
}
static int wheel_reference(int i){
    return suspension_ready?(supports[i].height_q8>>8)-RADIUS+contact_wheels[i].z:chassis_height-40;
}

static int suspension(int x, int y, int detect,const struct GroundSample *samples) {
  if(!samples)set_contact_wheels();
  int id=roster_ids[run.vehicle_model];
  struct Dynamics tune=dynamics[handling_id(run.vehicle_model)];
  int sine = isin(run.heading), cosine = icos(run.heading), height_sum = 0;
  int left_sum = 0, right_sum = 0, front_sum = 0, back_sum = 0;
  int impact = 0, strongest = 0, hit_x = 0, hit_y = 0, hit_wheel = 0, rise = 0;
  int grounded = 0;
  run.wheel_mask=0;
  struct GroundSample terrain[4];
  int reachable=0;
  for(int i=0;i<4;i++){
    const struct Wheel *w=contact_wheels+i;
    int wx=x+((w->x*cosine+w->y*sine)>>12);
    int wy=y+((w->y*cosine-w->x*sine)>>12);
    terrain[i]=samples?samples[i]:ground_query(wx,wy,1,wheel_reference(i));
    if(terrain[i].kind && abs(terrain[i].height-wheel_reference(i))<=64)reachable++;
  }
  for (int i = 0; i < 4; i++) {
    const struct Wheel *w = contact_wheels + i;
    struct Support *s = supports + i;
    int wx = x + ((w->x * cosine + w->y * sine) >> 12);
    int wy = y + ((w->y * cosine - w->x * sine) >> 12);
    struct GroundSample sample = terrain[i];
    // A coarse floor tile can contain only a roof while adjacent tyres
    // still stand in the alley. The roof cannot push that corner upward.
    if(suspension_ready && reachable && sample.kind && sample.kind!=STUNT_RAMP && sample.height>wheel_reference(i)+64)
        sample=(struct GroundSample){wheel_reference(i),0};
    // A wheel across a CD cell boundary can wait several frames for its
    // surface. Keep its last support until the neighbouring cell is ready.
    if(!sample.kind && suspension_ready && !detailed(wx,wy) && !cell_at(wx>>12,wy>>12)){
        int id=city_id(wx>>12,wy>>12);
        if(id>=0 && city_index[id].count)sample=s->surface;
    }
    int target = (sample.height + RADIUS - w->z) * 256;
    if (!suspension_ready)
      s->height_q8 = target;
    if (detect && s->surface.kind == ASPHALT && sample.kind == SIDEWALK &&
        sample.height - s->surface.height >= 3) {
      run.curb_crossings++;
      int nx, ny;
      curb_normal(wx, wy, &nx, &ny);
      int approach = -(run.speed * ((nx * sine + ny * cosine) >> 12)) >> 12;
      if (approach > strongest) {
        strongest = approach;
        impact = i + 1;
        hit_x = nx;
        hit_y = ny;
        hit_wheel = i;
        rise = sample.height - s->surface.height;
      }
    }
    // Damp compression relative to the wheel contact moving along the slope.
    int ramp_contact=sample.kind==STUNT_RAMP;
    int road_velocity=0;
    if(suspension_ready && s->surface.kind==sample.kind && (ramp_contact || sample.kind==ASPHALT)){
      int limit=ramp_contact?96:6;
      road_velocity=bound(sample.height-s->surface.height,-limit,limit)*256;
    }
    s->surface = sample;
    // Semi-implicit vertical spring and damper. The spring stops pushing
    // once the wheel reaches full droop. Gravity still acts in free flight.
    int offset = target - s->height_q8;
    if (sample.kind && offset >= -tune.droop * 256 &&
        !(ramp_contact && offset<=0 && s->velocity_q8>road_velocity+178)) {
      int error = bound(offset, -tune.droop * 256, tune.bump * 256);
      int spring=error*tune.spring*(id<0?128:(w->y>0?tune.bias:256-tune.bias))/128;
      // Strong dampers settle within one tick. Integrate those implicitly
      // so the correction cannot overshoot and throw the opposite axle up.
      int divisor=tune.damping>256?256+tune.damping:256;
      s->velocity_q8+=(spring+(road_velocity-s->velocity_q8)*tune.damping)/divisor;
      if(ramp_contact && offset>0 && s->velocity_q8<road_velocity)s->velocity_q8=road_velocity;
      grounded++;
      run.wheel_mask|=1<<i;
    } else {
      s->velocity_q8 -= 178; // 9.8 m/s² at the 30 Hz physics step.
    }
    s->height_q8 += s->velocity_q8;
    if (sample.kind && s->height_q8 < target - tune.bump * 256) {
      s->height_q8 = target - tune.bump * 256;
      if (s->velocity_q8 < 0)
        s->velocity_q8 = 0;
    }
    int h = s->height_q8 / 256;
    height_sum += h;
    if (w->x < 0)
      left_sum += h;
    else
      right_sum += h;
    if (w->y < 0)
      back_sum += h;
    else
      front_sum += h;
  }
  // A wheel hanging over the rail can reach full droop, but cannot keep
  // accelerating down independently while the other axle supports the body.
  if(grounded>=2 && grounded<4){
    int lowest=0x7fffffff;
    for(int i=0;i<4;i++)if((run.wheel_mask&(1<<i)) && supports[i].height_q8<lowest)
      lowest=supports[i].height_q8;
    int limit=lowest-tune.droop*256;
    for(int i=0;i<4;i++){
      struct Support *s=supports+i;
      if((run.wheel_mask&(1<<i)) || s->height_q8>=limit)continue;
      // Let the axle follow a continuous grade across the wheelbase.
      // A distant lower deck can also be sampled through a bridge railing.
      int wheelbase=abs(contact_wheels[1].y-contact_wheels[0].y);
      int target=(s->surface.height+RADIUS-contact_wheels[i].z)*256;
      if(s->surface.kind && target>=limit-wheelbase*128)continue;
      int delta=limit/256-s->height_q8/256;
      s->height_q8=limit;s->velocity_q8=0;height_sum+=delta;
      if(contact_wheels[i].x<0)left_sum+=delta;else right_sum+=delta;
      if(contact_wheels[i].y<0)back_sum+=delta;else front_sum+=delta;
    }
  }
  // Enforce a rigid chassis: eliminate the diagonal twist from heights and
  // velocities. An unsupported wheel can droop without pulling one chassis
  // corner away from the plane carrying the other three.
  int twist_h = 0, twist_v = 0;
  for (int i = 0; i < 4; i++) {
    int sign = (contact_wheels[i].x < 0) == (contact_wheels[i].y < 0) ? 1 : -1;
    twist_h += sign * supports[i].height_q8;
    twist_v += sign * supports[i].velocity_q8;
  }
  for (int i = 0; i < 4; i++) {
    int sign = (contact_wheels[i].x < 0) == (contact_wheels[i].y < 0) ? 1 : -1;
    supports[i].height_q8 -= sign * twist_h / 4;
    supports[i].velocity_q8 -= sign * twist_v / 4;
  }
  chassis_height = height_sum / 4;
  run.vehicle_height = chassis_height;
  roll_q12 = (right_sum - left_sum) * 2048 / (contact_wheels[2].x - contact_wheels[0].x);
  pitch_q12 = (front_sum - back_sum) * 2048 / (contact_wheels[1].y - contact_wheels[0].y);
  run.grounded = grounded;
  for (int i = 0; i < 4; i++) {
    const struct Wheel *w = contact_wheels + i;
    int z = chassis_height + ((roll_q12 * w->x + pitch_q12 * w->y) >> 12);
    int offset = supports[i].surface.height + RADIUS - w->z - z;
    supports[i].travel =
        supports[i].surface.kind ? bound(offset, -tune.droop, tune.bump) : -tune.droop;
    run.travel[i] = supports[i].travel;
  }
  suspension_ready = 1;
  if (impact && strongest >= 12) {
    run.hit_wheel = hit_wheel + 1;
    run.curb_rise = rise;
    dent(hit_x, hit_y, 10 + hit_wheel, contact_wheels[hit_wheel].x, contact_wheels[hit_wheel].y,
         contact_wheels[hit_wheel].z + supports[hit_wheel].travel - RADIUS);
    return 1+strongest/8;
  }
  return 0;
}
