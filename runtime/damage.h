/* Rest-space smoothstep falloff, integer distances, and one depth budget per
 * contact episode. Position units are 1/64 metre, directions are Q12. */
static struct Point body_points[COUNT(car_points)];
static unsigned impact_bursts;
static int peak_depth, last_contact = -100, previous_face;
static int contact_x, contact_y, contact_z, direction_x, direction_y;

static int root_int(unsigned value) {
  unsigned bit = 1u << 30, root = 0;
  while (bit > value)
    bit >>= 2;
  while (bit) {
    if (value >= root + bit) {
      value -= root + bit;
      root = (root >> 1) + bit;
    } else
      root >>= 1;
    bit >>= 2;
  }
  return root;
}

static int displacement(int distance, int depth) {
  int radius = 70 + depth * 2;
  if (distance >= radius || !depth)
    return 0;
  int t = (radius - distance) * 256 / radius;
  return depth * t * t * (768 - 2 * t) / (256 * 256 * 256);
}

// Slots are left rear, left front, right rear and right front.
struct CornerDamage {short x,y,crush;};
struct VehicleDamage {struct CornerDamage corner[4];unsigned lamps,missing; int released[4],origin_x[4],origin_y[4],base_z[4],heading[4];};
static struct VehicleDamage crash_damage[3];
static void crush_corners(int owner,int x,int y,int magnitude){
    if(magnitude<=0)return;
    const struct CarSpec *spec=car_specs+handling_id(owner);
    for(int i=0;i<4;i++){
        int side=i&2?1:-1,end=i&1?1:-1;
        int longitudinal=bound((end*y-spec->length/4)*256/(spec->length/2),0,256);
        int lateral=bound(256+side*x*256/spec->width,0,256);
        int step=magnitude*longitudinal*lateral/65536;
        // A side impact beside an axle can bend the mount as well.
        int side_hit=bound((side*x-spec->width/2)*256/spec->width,0,256);
        int axle=bound(256-abs(y-end*spec->length*2/3)*256/(spec->length/2),0,256);
        int inward=magnitude*side_hit*axle/65536;
        struct CornerDamage *c=&crash_damage[owner].corner[i];
        c->crush=bound(c->crush+step,0,spec->length/3);
        c->y=-end*bound(c->crush/6,0,6);
        c->x=bound(c->x-side*inward,-3,3);
        if(c->crush>=12)crash_damage[owner].lamps|=1u<<i;
    }
}
static int chassis_height;
static void break_wheel(int owner,int lx,int ly,int speed,int x,int y,int z,int heading){
    const struct CarSpec *spec=car_specs+handling_id(owner);
    if(speed<60 || abs(lx)<spec->width/2 || abs(ly)<spec->length/3)return;
    int corner=(lx>0?2:0)+(ly>0);
    struct VehicleDamage *damage=crash_damage+owner;
    // An intact mount survives the first hard corner hit. A violent impact
    // can still tear it off immediately.
    if(speed<80 && damage->corner[corner].crush<24)return;
    if(damage->missing&(1u<<corner))return;
    damage->missing|=1u<<corner;
    damage->released[corner]=run.frames;
    damage->origin_x[corner]=x;damage->origin_y[corner]=y;
    damage->base_z[corner]=z;damage->heading[corner]=heading;
}
// Longitudinal compression increases from the cabin bulkhead to each bumper.
static int zone_shift(int owner,int x,int y){
    const struct CarSpec *spec=car_specs+handling_id(owner);
    int end=y>0,weight=bound((abs(y)-spec->length/3)*256/(spec->length*2/3),0,256);
    int across=bound(128+x*128/spec->width,0,256);
    struct CornerDamage *c=crash_damage[owner].corner;
    int crush=(c[end].crush*(256-across)+c[end+2].crush*across)>>8;
    return (end?-1:1)*crush*weight/256;
}

static void fit_wheel_arch(int owner,int x,int y,int z,int *ox,int *oy);
static int dent_imported(int owner,int cx,int cy,int cz,int dx,int dy,int depth,int previous);
static void dent(int world_x, int world_y, int face,int local_x,int local_y,int local_z) {
  int sine = isin(run.heading), cosine = icos(run.heading);
  int normal_speed =
      abs((run.speed * ((world_x * sine + world_y * cosine) >> 12)) >> 12);
  if (normal_speed < 6)
    return;
  int depth = (normal_speed - 5) * 42 / 47;
  if (depth > 42)
    depth = 42;
  int dx = (world_x * cosine - world_y * sine) >> 12;
  int dy = (world_x * sine + world_y * cosine) >> 12;
  int fresh = face != previous_face || run.frames - last_contact > 5 ||
              ((dx * direction_x + dy * direction_y) >> 12) < 2662;
  last_contact = run.frames;
  previous_face = face;
  if (fresh) {
    peak_depth = 0;
    direction_x = dx;
    direction_y = dy;
    contact_x=local_x;
    contact_y=local_y;
    contact_z=local_z;
  }
  if ((fresh || depth>peak_depth+8) && normal_speed>=8)impact_bursts++;
  if (depth <= peak_depth)
    return;
  if(face>=30){
    break_wheel(run.vehicle_model,contact_x,contact_y,normal_speed,run.x,run.y,chassis_height-40,run.heading);
    crush_corners(run.vehicle_model,contact_x,contact_y,depth-peak_depth);
    int loss=(depth-peak_depth+1)/2;
    int id=roster_ids[run.vehicle_model];
    if(id>=0)loss=(loss*dynamics[id].damage+127)/256;
    int *hp=engine_hp+run.vehicle_model;
    *hp=*hp>loss?*hp-loss:0;
    if(fresh && normal_speed>=35){
      int injury=(normal_speed-28)/2;
      if(!god_mode)run.health=run.health>injury?run.health-injury:0;
    }
  }
  if(roster_ids[run.vehicle_model]>=0){
    run.dented+=dent_imported(run.vehicle_model,contact_x,contact_y,contact_z,direction_x,direction_y,depth,peak_depth);
    peak_depth=depth;
    return;
  }
  if(run.vehicle_model){run.dented+=depth-peak_depth;peak_depth=depth;return;}
  int changed = 0;
  for (unsigned i = 0; i < COUNT(car_points); i++) {
    if (!dentable[i])
      continue;
    const struct Point *rest = car_points + i;
    int x = rest->x - contact_x, y = rest->y - contact_y, z = rest->z-contact_z;
    int squared = x * x + y * y + z * z;
    int radius = 70 + depth * 2;
    int fold=zone_shift(run.vehicle_model,rest->x,rest->y);
    if (squared >= radius * radius && !fold)continue;
    int distance = root_int(squared);
    int move =
        displacement(distance, depth) - displacement(distance, peak_depth);
    if (move <= 0 && !fold)
      continue;
    struct Point *p = body_points + i;
    int ox = p->x - rest->x + direction_x * move / 4096;
    int oy = p->y - rest->y + direction_y * move / 4096;
    if((fold<0 && oy>fold)||(fold>0 && oy<fold))oy=fold;
    fit_wheel_arch(run.vehicle_model,rest->x,rest->y,rest->z,&ox,&oy);
    int len = root_int(ox * ox + oy * oy);
    if (len > dentable[i]) {
      ox = ox * dentable[i] / len;
      oy = oy * dentable[i] / len;
    }
    if (p->x != rest->x + ox || p->y != rest->y + oy)
      changed++;
    p->x = rest->x + ox;
    p->y = rest->y + oy;
  }
  run.dented += changed;
  peak_depth = depth;
}
