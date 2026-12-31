/* Static triangles and dynamic hull probes are quantized to 1/64 metre. */
struct Trunk {
  short center[3], axis[3][3], half[3], kind;
};
struct HullProbe {
  short x, y, z, r;
};
struct SolidFace {
  short v[3][3], n[3], lo[3], hi[3];
  unsigned char axis, kind;
};
struct Bin {
  unsigned short first, count;
};
#include "world_col_data.h"
struct Hit {
  int kind, nx, ny, lx, ly, lz;
};

#include "sphere_box.h"

static int sphere_face(const struct SolidFace *f, const int p[3], int radius,
                       int normal[3]) {
  int distance = 0;
  if (!test_sphere_box(p, radius, f->lo, f->hi))
    return 0;
  for (int k = 0; k < 3; k++)
    distance += (p[k] - f->v[0][k]) * f->n[k];
  distance >>= 12;
  if (abs(distance) > radius)
    return 0;
  int u = (f->axis + 1) % 3, v = (u + 1) % 3, pos = 0, neg = 0;
  int pu = p[u] - (f->n[u] * distance >> 12),
      pv = p[v] - (f->n[v] * distance >> 12);
  for (int i = 0; i < 3; i++) {
    const short *a = f->v[i], *b = f->v[(i + 1) % 3];
    int side = (b[u] - a[u]) * (pv - a[v]) - (b[v] - a[v]) * (pu - a[u]);
    pos |= side > 0;
    neg |= side < 0;
  }
  if (!pos || !neg) {
    for (int k = 0; k < 3; k++)
      normal[k] = distance < 0 ? -f->n[k] : f->n[k];
    return 1;
  }
  for (int i = 0; i < 3; i++) {
    const short *a = f->v[i], *b = f->v[(i + 1) % 3];
    int e[3], dot = 0, len = 0;
    for (int k = 0; k < 3; k++) {
      e[k] = b[k] - a[k];
      dot += (p[k] - a[k]) * e[k];
      len += e[k] * e[k];
    }
    int t = 0;
    if (len > 0 && dot > 0) {
      if (dot >= len)
        t = 1024;
      else {
        while (len > (1 << 20)) {
          len >>= 1;
          dot >>= 1;
        }
        t = dot * 1024 / len;
      }
    }
    int delta[3], sq = 0;
    for (int k = 0; k < 3; k++) {
      delta[k] = p[k] - a[k] - (e[k] * t >> 10);
      sq += delta[k] * delta[k];
    }
    if (sq <= radius * radius) {
      int d = root_int(sq);
      for (int k = 0; k < 3; k++)
        normal[k] = d ? delta[k] * 4096 / d : f->n[k];
      return 1;
    }
  }
  return 0;
}

static const struct Bin *collision_bin(int x, int y) {
  int bx = (x >> 7) - BIN_X, by = (y >> 7) - BIN_Y;
  return (unsigned)bx < BIN_W && (unsigned)by < BIN_H ? &bins[by * BIN_W + bx]
                                                      : 0;
}

// Parked cars sit on the east side of the northern road, parallel to its curb.
static const int park_x[]={54*UNIT,60*UNIT},park_y[]={63*UNIT,100*UNIT};


static int vehicle_half(int owner,int longitudinal){
    int id=roster_ids[owner];
    if(id<0)return longitudinal?145:62;
    return longitudinal?car_specs[id].length:car_specs[id].width;
}
static struct HullProbe vehicle_probe(unsigned i){
    struct HullProbe p=hull[i];
    if(roster_ids[run.vehicle_model]>=0){
        p.x=p.x*vehicle_half(run.vehicle_model,0)/82;
        p.y=p.y*vehicle_half(run.vehicle_model,1)/190;
    }
    return p;
}
struct TrafficHull {int active,x,y,z,s,c;};
static struct TrafficHull traffic_hulls[4];
// Packer's two loading rails rise from the rear lip to the roof over the cab.
enum { PACKER_MODEL=39, PACKER_TAIL=-644, PACKER_CREST=243 };
static int packer_height(int along){return (along-PACKER_TAIL)*240/(PACKER_CREST-PACKER_TAIL);}
static void packer_wheel_contact(int x,int y,int ref,struct GroundSample *ground){
    for(int i=0;i<2;i++){
        const struct TrafficHull *h=traffic_hulls+i;
        if(!h->active || roster_ids[traffic_models[i]]!=PACKER_MODEL)continue;
        int dx=x-h->x,dy=y-h->y;
        if(abs(dx)>720 || abs(dy)>720)continue;
        int across=abs((dx*h->c-dy*h->s)>>12),along=(dx*h->s+dy*h->c)>>12;
        // The tyre tread can overlap a rail with its centre just outside it.
        const int half_tread=9;
        if(across+half_tread<19 || across-half_tread>93 ||
           along<PACKER_TAIL || along>PACKER_CREST)continue;
        int z=h->z+packer_height(along);
        if(z<=ref+32 && (!ground->kind || z>ground->height))
            *ground=(struct GroundSample){z,ASPHALT};
    }
}
static int foot_height;
static __attribute__((noinline)) int vehicle_boxes_overlap(int dx,int dy,int w,int l,int h,int pw,int pl,int ph){
    int span=w+l+pw+pl;
    if(abs(dx)>span || abs(dy)>span)return 0;
    int sn=isin(h),cs=icos(h),ps=isin(ph),pc=icos(ph);
    int rc=abs(icos(h-ph)),rs=abs(isin(h-ph));
    return abs((dx*cs-dy*sn)>>12)<w+((pw*rc+pl*rs)>>12) &&
           abs((dx*sn+dy*cs)>>12)<l+((pl*rc+pw*rs)>>12) &&
           abs((dx*pc-dy*ps)>>12)<pw+((w*rc+l*rs)>>12) &&
           abs((dx*ps+dy*pc)>>12)<pl+((l*rc+w*rs)>>12);
}
static int hull_overlaps_player(int w,int l,int x,int y,int z,int h){
    int sn=isin(h),cs=icos(h);
    if(run.on_foot && abs(foot_height-z)<80){
        int dx=run.player_x-x,dy=run.player_y-y;
        if(abs(dx)<w+l+32 && abs(dy)<w+l+32 &&
           abs((dx*cs-dy*sn)>>12)<w+32 && abs((dx*sn+dy*cs)>>12)<l+32)return 1;
    }
    return abs(z-(chassis_height-40))<=95 &&
           vehicle_boxes_overlap(run.x-x,run.y-y,w,l,h,vehicle_half(run.vehicle_model,0),
                                 vehicle_half(run.vehicle_model,1),run.heading);
}
static int traffic_overlaps_player(int owner,int x,int y,int z,int h){
    return hull_overlaps_player(vehicle_half(owner,0),vehicle_half(owner,1),x,y,z,h);
}
static int patrol_vx,patrol_vy;
static int traffic_at(int x,int y,int margin){
    for(int i=0;i<4;i++){
        struct TrafficHull *h=traffic_hulls+i;
        if(!h->active || abs(h->z-(run.on_foot?foot_height:chassis_height-40))>80)continue;
        int dx=x-h->x,dy=y-h->y;
        int w=i<2?vehicle_half(traffic_models[i],0):car_specs[i==2?25:15].width;
        int l=i<2?vehicle_half(traffic_models[i],1):car_specs[i==2?25:15].length;
        if(abs(dx)>l+w+margin || abs(dy)>l+w+margin)continue;
        if(abs((dx*h->c-dy*h->s)>>12)<w+margin && abs((dy*h->c+dx*h->s)>>12)<l+margin)return i+1;
    }
    return 0;
}
struct TrafficImpact {
    int active,x,y,z,angle,vx,vy,depth,side,along,version,empty;
};
static struct TrafficImpact impacted_cars[2];
static void push_traffic(int index,const struct Hit *hit){
    struct TrafficImpact *p=impacted_cars+index;
    const struct TrafficHull *other=traffic_hulls+index;
    int closing=-(run.speed*((isin(run.heading)*hit->nx+icos(run.heading)*hit->ny)>>12)>>12);
    if(closing<=0)return;
    p->active=1;p->x=other->x;p->y=other->y;p->z=other->z;
    int impulse=bound(closing*3/4,3,42);
    p->vx=bound(p->vx-(hit->nx*impulse>>12),-52,52);
    p->vy=bound(p->vy-(hit->ny*impulse>>12),-52,52);
    if(closing>=8){
        int model=traffic_models[index];
        engine_hp[model]=bound(engine_hp[model]-closing/3,0,100);
        p->side=bound((hit->nx*other->c-hit->ny*other->s)>>12,-4096,4096);
        p->along=(hit->nx*other->s+hit->ny*other->c)>>12;
        int hit_x=run.x+((hit->lx*icos(run.heading)+hit->ly*isin(run.heading))>>12)-other->x;
        int hit_y=run.y+((hit->ly*icos(run.heading)-hit->lx*isin(run.heading))>>12)-other->y;
        break_wheel(model,(hit_x*other->c-hit_y*other->s)>>12,(hit_x*other->s+hit_y*other->c)>>12,closing,other->x,other->y,other->z,p->angle);
        int old_depth=p->depth;
        p->depth=bound(p->depth+closing/2,0,42);
        crush_corners(model,p->side*vehicle_half(model,0)/4096,p->along*vehicle_half(model,1)/4096,p->depth-old_depth);
        dent_imported(model,p->side*vehicle_half(model,0)/4096,p->along*vehicle_half(model,1)/4096,0,
                      -p->side,-p->along,p->depth,old_depth);
        static unsigned revision;
        p->version=++revision;
    }
}
#include "sidewalk_palms.h"
static int palm_contact(int x,int y,int s,int c,struct Hit *hit){
    static int last_x=-1000000,last_y,near_count;
    static unsigned char nearby[COUNT(sidewalk_palms)];
    if(abs(x-last_x)>128 || abs(y-last_y)>128){
        last_x=x;last_y=y;near_count=0;
        for(unsigned i=0;i<COUNT(sidewalk_palms);i++){
            const struct PalmBox *b=sidewalk_palms+i;
            if(abs(x-b->x)<448 && abs(y-b->y)<448)nearby[near_count++]=i;
        }
    }
    for(int i=0;i<near_count;i++){
        const struct PalmBox *b=sidewalk_palms+nearby[i];
        for(unsigned k=0;k<COUNT(hull);k++){
            struct HullProbe probe=vehicle_probe(k);const struct HullProbe *h=&probe;
            int dx=x-b->x+((h->x*c+h->y*s)>>12),dy=y-b->y+((h->y*c-h->x*s)>>12);
            int u=(dx*b->c+dy*b->s)>>12,v=(dy*b->c-dx*b->s)>>12;
            int z=chassis_height+h->z+((roll_q12*h->x+pitch_q12*h->y)>>12)-b->z;
            int du=u-bound(u,-b->hx,b->hx),dv=v-bound(v,-b->hy,b->hy),dz=z-bound(z,-b->hz,b->hz);
            int dist=du*du+dv*dv+dz*dz;if(dist>h->r*h->r)continue;
            int len=root_int(dist);
            *hit=(struct Hit){11,len?(du*b->c-dv*b->s)/len:-s,len?(du*b->s+dv*b->c)/len:-c,h->x,h->y,h->z};
            return 1;
        }
    }
    return 0;
}

#include "bridge_rails.h"
static int bridge_rail_contact(int x,int y,int s,int c,struct Hit *hit){
    int u=x-RAIL_X,v=y-RAIL_Y;
    int length=vehicle_half(run.vehicle_model,1),width=vehicle_half(run.vehicle_model,0);
    int reach=length+width+16;
    if(u< -reach || v< -reach || u>RAIL_W+reach || v>RAIL_H+reach)return 0;
    for(unsigned i=0;i<COUNT(bridge_rails);i++){
        const short *r=bridge_rails[i];
        int dx=r[4]-r[0],dy=r[5]-r[1],px=u-r[0],py=v-r[1];
        if(abs(2*px-dx)>abs(dx)+2*reach || abs(2*py-dy)>abs(dy)+2*reach)continue;
        int norm=root_int(dx*dx+dy*dy);
        int along=(px*dx+py*dy)/norm;
        if(along< -reach || along>norm+reach)continue;
        int z=r[2]+(r[6]-r[2])*bound(along,0,norm)/norm;
        if(abs(chassis_height-40-z)>80)continue;
        int nx=dy*4096/norm,ny=-dx*4096/norm;
        int side=(px*nx+py*ny)>>12;
        int across=(nx*c-ny*s)>>12,forward=(nx*s+ny*c)>>12;
        int radius=(abs(across)*width+abs(forward)*length)>>12;
        int tangent=(abs(forward)*width+abs(across)*length)>>12;
        if(abs(side)>radius+5 || along< -tangent || along>norm+tangent)continue;
        if(side<0){nx=-nx;ny=-ny;across=-across;forward=-forward;}
        *hit=(struct Hit){5,nx,ny,across>0?-width:width,forward>0?-length:length,0};
        return 1;
    }
    return 0;
}
#include "street_contacts.h"

static int car_contact(int x, int y, int heading, int dx, int dy, int previous_heading, struct Hit *hit) {
  int s = isin(heading), c = icos(heading);
  int local=detailed(x,y);
  for(int i=0;i<4;i++){
    const struct TrafficHull *h=traffic_hulls+i;
    int dx=x-h->x,dy=y-h->y;
    int w=i<2?vehicle_half(traffic_models[i],0):car_specs[i==2?25:15].width;
        int l=i<2?vehicle_half(traffic_models[i],1):car_specs[i==2?25:15].length;
    int pw=vehicle_half(run.vehicle_model,0),pl=vehicle_half(run.vehicle_model,1);
    if(!h->active || abs(dx)>l+w+pl+pw || abs(dy)>l+w+pl+pw || abs(h->z-(chassis_height-40))>95)continue;
    int rc=abs((c*h->c+s*h->s)>>12),rs=abs((s*h->c-c*h->s)>>12);
    int side=(dx*c-dy*s)>>12,along=(dx*s+dy*c)>>12;
    if(abs(side)>=pw+((w*rc+l*rs)>>12) || abs(along)>=pl+((l*rc+w*rs)>>12) ||
       abs((dx*h->c-dy*h->s)>>12)>=w+((pw*rc+pl*rs)>>12) ||
       abs((dx*h->s+dy*h->c)>>12)>=l+((pl*rc+pw*rs)>>12))continue;
    if(i<2 && roster_ids[traffic_models[i]]==PACKER_MODEL){
        int forward=(dx*h->s+dy*h->c)>>12,across=(dx*h->c-dy*h->s)>>12;
        if(abs(across)<w && chassis_height-40>=h->z+packer_height(forward)-40)continue;
    }
    int len=root_int(dx*dx+dy*dy);
    *hit=(struct Hit){i<2?(local?6:9)+i:12+i,len?dx*4096/len:-s,len?dy*4096/len:-c,bound(-side,-pw,pw),bound(-along,-pl,pl),0};
    return 1;
  }
  if(!local && bridge_rail_contact(x,y,s,c,hit))return 1;
  if(!local && palm_contact(x,y,s,c,hit))return 1;
  if(!local || (y>=42*UNIT && run.stream==NORTH_READY)){
    for(int i=0;i<6;i++){
      int lx=(i&1)?65:-65, ly=160*(i/2-1);
      int wx=x+((lx*c+ly*s)>>12),wy=y+((ly*c-lx*s)>>12);
      // Each bumper follows the chassis plane on a banked or sloping deck.
      int ref=chassis_height-40+((lx*roll_q12+ly*pitch_q12)>>12);
      if(wall_at(wx,wy,ref)){
        // A streamed wall mask marks the shell, so both sides of a thin
        // contact can read as empty. Let an already touching bumper withdraw
        // toward the car centre. Still check the other probes for new hits.
        if(dx || dy){
            int old_wx=wx-dx,old_wy=wy-dy;
            if(previous_heading!=heading){
                int old_s=isin(previous_heading),old_c=icos(previous_heading);
                old_wx=x-dx+((lx*old_c+ly*old_s)>>12);
                old_wy=y-dy+((ly*old_c-lx*old_s)>>12);
            }
            if((wx-old_wx)*(x-wx)+(wy-old_wy)*(y-wy)>0 && wall_at(old_wx,old_wy,ref))continue;
        }
        int gx=wall_at(wx-32,wy,ref)-wall_at(wx+32,wy,ref);
        int gy=wall_at(wx,wy-32,ref)-wall_at(wx,wy+32,ref);
        if(!gx && !gy){
            // A deeply embedded probe has blocked neighbours on both sides.
            // Search farther out before falling back toward the vehicle centre.
            for(int radius=64;!gx && !gy && radius<=128;radius*=2){
                gx=wall_at(wx-radius,wy,ref)-wall_at(wx+radius,wy,ref);
                gy=wall_at(wx,wy-radius,ref)-wall_at(wx,wy+radius,ref);
            }
            if(!gx && !gy){
                gx=x-wx;gy=y-wy;
                int distance=root_int(gx*gx+gy*gy);
                *hit=(struct Hit){5,gx*4096/distance,gy*4096/distance,lx,ly,0};
                return 1;
            }
        }
        int length=root_int((gx*gx+gy*gy)*4096);
        *hit=(struct Hit){5,length?gx*262144/length:-s,length?gy*262144/length:-c,lx,ly,0};
        return 1;
      }
    }
  }
  for (unsigned t = 0; t < COUNT(trunks); t++) {
    const struct Trunk *box = trunks + t;
    if (abs(x - box->center[0]) > 226 || abs(y - box->center[1]) > 226)
      continue;
    for (unsigned i = 0; i < COUNT(hull); i++) {
      struct HullProbe probe=vehicle_probe(i);const struct HullProbe *h=&probe;
      int delta[] = {x + ((h->x * c + h->y * s) >> 12) - box->center[0],
                     y + ((h->y * c - h->x * s) >> 12) - box->center[1],
                     chassis_height + h->z +
                         ((roll_q12 * h->x + pitch_q12 * h->y) >> 12) -
                         box->center[2]};
      int local[3];
      short lo[3];
      if (abs(delta[0]) > h->r + 50 || abs(delta[1]) > h->r + 50)
        continue;
      for (int k = 0; k < 3; k++) {
        local[k] = (delta[0] * box->axis[k][0] + delta[1] * box->axis[k][1] +
                    delta[2] * box->axis[k][2]) >> 12;
        lo[k] = -box->half[k];
      }
      int min_sq = 0x7fffffff;
      struct SphereBoxContact contact;
      if (!process_sphere_box(local, h->r, lo, box->half, &contact, &min_sq))
        continue;
      /* This solver blocks immediately on a contact. A broad-phase corner
       * candidate with negative penetration must still allow travel. */
      if (min_sq != 0x7fffffff && min_sq > h->r * h->r)
        continue;
      int n[3], offset[3];
      for (int k = 0; k < 3; k++) {
        n[k] = (contact.normal[0] * box->axis[0][k] +
                contact.normal[1] * box->axis[1][k] +
                contact.normal[2] * box->axis[2][k]) >> 12;
        offset[k] = ((contact.point[0] - local[0]) * box->axis[0][k] +
                     (contact.point[1] - local[1]) * box->axis[1][k] +
                     (contact.point[2] - local[2]) * box->axis[2][k]) >> 12;
      }
      hit->kind = box->kind;
      hit->nx = n[0];
      hit->ny = n[1];
      hit->lx = h->x + ((offset[0] * c - offset[1] * s) >> 12);
      hit->ly = h->y + ((offset[0] * s + offset[1] * c) >> 12);
      hit->lz = h->z + offset[2];
      return 1;
    }
  }
  const struct Bin *bin = collision_bin(x, y);
  if (!bin || !bin->count)
    return 0;
  int w=roster_ids[run.vehicle_model]<0?85:vehicle_half(run.vehicle_model,0)+36;
  int l=roster_ids[run.vehicle_model]<0?193:vehicle_half(run.vehicle_model,1)+36;
  int ex = (abs(c) * w + abs(s) * l) >> 12,
      ey = (abs(s) * w + abs(c) * l) >> 12;
  int z = chassis_height;
  // Rotated hull offsets fit in 16 bits. World coordinates need 32 bits.
  _Static_assert(COUNT(hull)<=COUNT(projection_work.collision_offsets),"Hull projection capacity");
  unsigned prepared = 0;
  for (int j = 0; j < bin->count; j++) {
    const struct SolidFace *f = &solids[bin_ids[bin->first + j]];
    if (x + ex < f->lo[0] || x - ex > f->hi[0] || y + ey < f->lo[1] ||
        y - ey > f->hi[1] || z + 80 < f->lo[2] || z - 65 > f->hi[2])
      continue;
    for (unsigned i = 0; i < COUNT(hull); i++) {
      struct HullProbe probe=vehicle_probe(i);const struct HullProbe *h=&probe;
      short *offset = projection_work.collision_offsets[i];
      if (i >= prepared) {
        offset[0] = (h->x * c + h->y * s) >> 12;
        offset[1] = (h->y * c - h->x * s) >> 12;
        offset[2] = h->z + ((roll_q12 * h->x + pitch_q12 * h->y) >> 12);
        prepared++;
      }
      int n[3];
      int p[3]={x+offset[0],y+offset[1],z+offset[2]};
      if (!sphere_face(f, p, h->r, n))
        continue;
      hit->kind = f->kind;
      hit->nx = n[0];
      hit->ny = n[1];
      hit->lx = h->x - (((n[0] * c - n[1] * s) >> 12) * h->r >> 12);
      hit->ly = h->y - (((n[0] * s + n[1] * c) >> 12) * h->r >> 12);
      hit->lz = h->z - (n[2] * h->r >> 12);
      return 1;
    }
  }
  return 0;
}

static void sweep_car(int *nx, int *ny, int start_heading, int turn) {
  int dx = *nx - run.x, dy = *ny - run.y;
  if (!dx && !dy && !turn)
    return;
  // Bound both translation and arc swept by a bumper during steering.
  int travel = abs(dx) + abs(dy) + (abs(turn) * 193 >> 9);
  int steps = 1 + travel / 16, px = run.x, py = run.y, angle = start_heading;
  for (int i = 1; i <= steps; i++) {
    int x = run.x + dx * i / steps, y = run.y + dy * i / steps;
    int h = (start_heading + turn * i / steps) & 4095;
    struct Hit hit;
    if (car_contact(x,y,h,x-px,y-py,angle,&hit)) {
      // A moving car or a newly published cell can overlap a stationary probe.
      // Allow outward motion, including reverse, from that existing contact.
      struct Hit previous;
      int outward=dx*hit.nx+dy*hit.ny;
      if(car_contact(px,py,angle,0,0,angle,&previous) && previous.kind==hit.kind &&
         (outward>0 || (!turn && !outward && hit.kind==5 &&
          previous.nx==hit.nx && previous.ny==hit.ny &&
          previous.lx==hit.lx && previous.ly==hit.ly))){
        px=x;py=y;angle=h;continue;
      }
      // Resolve the final partial step against rigid scenery. Keeping the
      // entire rejected step as a gap makes a second approach creep forward.
      if (hit.kind>=1 && hit.kind<=4 && !turn) {
        int low=0, high=16, sx=px, sy=py;
        while (high-low>1) {
          int mid=(low+high)/2;
          int mx=sx+(x-sx)*mid/16, my=sy+(y-sy)*mid/16;
          struct Hit probe;
          if (car_contact(mx,my,h,mx-px,my-py,h,&probe)) high=mid;
          else { low=mid; px=mx; py=my; }
        }
      }
      *nx = px;
      *ny = py;
      run.heading = angle;
      dent(hit.nx, hit.ny, 30 + hit.kind, hit.lx, hit.ly, hit.lz);
      run.solid_kind = hit.kind;
      run.solid_hits++;
      run.hits++;
      if((hit.kind>=6 && hit.kind<=7) || (hit.kind>=9 && hit.kind<=10)){
        push_traffic(hit.kind>=9?hit.kind-9:hit.kind-6,&hit);
        run.speed=run.speed/2;
      }else if(hit.kind==14){
        int closing=-(run.speed*((isin(run.heading)*hit.nx+icos(run.heading)*hit.ny)>>12)>>12);
        if(closing>0){
            int impulse=bound(closing*3/4,3,42);
            patrol_vx=bound(patrol_vx-hit.nx*impulse/4096,-52,52);
            patrol_vy=bound(patrol_vy-hit.ny*impulse/4096,-52,52);
            run.speed/=2;
        }
      }else run.speed = -run.speed / 3;
      return;
    }
    movable_contacts(x,y,h);
    px = x;
    py = y;
    angle = h;
  }
}
