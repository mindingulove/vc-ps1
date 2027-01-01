struct CameraGrid {
  const unsigned char *cells;
  int x, y, w, h, kind;
};
#include "camera_packed.h"

static int camera_grid_obstacle(int x, int y, int z) {
  unsigned layer = (unsigned)(z >> 4);
  if (layer < 32)
    for (unsigned i = 0; i < COUNT(camera_grids); i++) {
      const struct CameraGrid *g = camera_grids + i;
      unsigned col = (x - g->x) >> 5, row = (y - g->y) >> 5;
      if (col < (unsigned)g->w && row < (unsigned)g->h &&
          (camera_masks[g->cells[row * g->w + col]] & (1u << layer)))
        return g->kind;
    }
  return 0;
}

static int camera_obstacle_on_surface(int x,int y,int z,struct GroundSample ground){
    if(ground.kind && z<ground.height+16)return CAMERA_GROUND;
    return camera_grid_obstacle(x,y,z);
}

static int camera_obstacle(int x,int y,int z){
    return camera_obstacle_on_surface(x,y,z,surface_at(x,y));
}

// Skip the fine ray march only when the entire segment clears both the
// terrain height bounds and every occupied camera grid's horizontal extent.
static int camera_ray_clear(int x,int y,int z,int ex,int ey,int ez){
    int x0=x<ex?x:ex,x1=x<ex?ex:x,y0=y<ey?y:ey,y1=y<ey?ey:y;
    int low=z<ez?z:ez;
    for(unsigned i=0;i<COUNT(camera_grids);i++){
        const struct CameraGrid *g=camera_grids+i;
        if(x1>=g->x && x0<g->x+32*g->w && y1>=g->y && y0<g->y+32*g->h)return 0;
    }
    if(low<127+16 && x1>=8*UNIT && x0<=84*UNIT && y1>=-38*UNIT && y0<=130*UNIT)return 0;
    for(int by=y0>>9;by<=y1>>9;by++)for(int bx=x0>>9;bx<=x1>>9;bx++){
        const struct CityCell *c=cell_at(bx>>3,by>>3);
        if(c && low<c->ground_top[(by&7)*8+(bx&7)]+16)return 0;
    }
    return 1;
}
// Intersect a short camera segment with a two-sided triangle. Work in
// eighth-metres and use 64-bit triple products for long facade edges.
struct CameraVector {int x,y,z;};
static struct CameraVector camera_cross(struct CameraVector a,struct CameraVector b){
    return (struct CameraVector){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static int64_t camera_dot(struct CameraVector a,struct CameraVector b){
    return (int64_t)a.x*b.x+(int64_t)a.y*b.y+(int64_t)a.z*b.z;
}
static int camera_hit(const struct Point *a,const struct Point *b,const struct Point *c,
                      const int *origin,struct CameraVector ray,int distance){
    struct CameraVector ab={(b->x-a->x)>>3,(b->y-a->y)>>3,(b->z-a->z)>>3};
    struct CameraVector ac={(c->x-a->x)>>3,(c->y-a->y)>>3,(c->z-a->z)>>3};
    struct CameraVector p=camera_cross(ray,ac);
    int64_t det=camera_dot(ab,p);
    if(!det)return distance;
    struct CameraVector rel={(origin[0]-a->x)>>3,(origin[1]-a->y)>>3,(origin[2]-a->z)>>3};
    int64_t u=camera_dot(rel,p);
    if(det>0?(u<0 || u>det):(u>0 || u<det))return distance;
    struct CameraVector q=camera_cross(rel,ab);
    int64_t v=camera_dot(ray,q);
    if(det>0?(v<0 || v>det-u):(v>0 || v<det-u))return distance;
    int64_t t=camera_dot(ac,q);
    if(det>0?(t<0 || t>det):(t>0 || t<det))return distance;
    if(det<0){det=-det;t=-t;}
    while(det>(1<<20)){det>>=1;t>>=1;}
    return bound((int)t*distance/(int)det-48,0,distance);
}
static int facade_boom(int x,int y,int z,int ex,int ey,int ez,int distance){
    if(!distance)return 0;
    static int last[8],last_safe;
    int key[]={x,y,z,ex,ey,ez,distance,(int)building_generation};
    if(!memcmp(last,key,sizeof(key)))return last_safe;
    int lo[]={x<ex?x:ex,y<ey?y:ey,z<ez?z:ez};
    int hi[]={x>ex?x:ex,y>ey?y:ey,z>ez?z:ez};
    struct CameraVector ray={(ex-x)>>3,(ey-y)>>3,(ez-z)>>3};
    // Keep the nearby groups for several metres of motion. Most road
    // segments clear every building, including all the groups of wide pages.
    enum { GROUPS=COUNT(building_pages[0].bounds) };
    static unsigned char pages[BUILDING_SLOTS*GROUPS],groups[BUILDING_SLOTS*GROUPS];
    static int lower[3],upper[3],count;
    static unsigned generation=~0u;
    if(generation!=building_generation || lo[0]<lower[0] || hi[0]>upper[0] ||
       lo[1]<lower[1] || hi[1]>upper[1] || lo[2]<lower[2] || hi[2]>upper[2]){
        for(int k=0;k<3;k++){
            int margin=k==2?UNIT:4*UNIT;
            lower[k]=lo[k]-margin;upper[k]=hi[k]+margin;
        }
        generation=building_generation;count=0;
        for(int i=0;i<BUILDING_SLOTS;i++){
            const struct BuildingPage *p=building_pages+i;
            const struct PageRef *r=&p->ref;
            if(!p->valid || p->foliage || upper[0]<(r->x0-1)*UNIT || lower[0]>(r->x1+1)*UNIT ||
               upper[1]<(r->y0-1)*UNIT || lower[1]>(r->y1+1)*UNIT ||
               upper[2]<p->bottom*UNIT || lower[2]>p->top*UNIT)continue;
            int offset[]={r->ox*UNIT,r->oy*UNIT,r->oz*UNIT};
            for(int g=0;g*FACES_PER_GROUP<p->mesh.faces_n;g++){
                int k=0;
                for(;k<3;k++)if(upper[k]-offset[k]<p->bounds[g].axis[k][0] ||
                                 lower[k]-offset[k]>p->bounds[g].axis[k][1])break;
                if(k==3){pages[count]=i;groups[count++]=g;}
            }
        }
    }
    int safe=distance;
    for(int i=0;i<count;i++){
        const struct BuildingPage *p=building_pages+pages[i];
        int g=groups[i],first=g*FACES_PER_GROUP;
        const struct MeshBounds *b=p->bounds+g;
        int offset[]={p->ref.ox*UNIT,p->ref.oy*UNIT,p->ref.oz*UNIT};
        int axis=0;
        for(;axis<3;axis++)
            if(hi[axis]-offset[axis]<b->axis[axis][0] || lo[axis]-offset[axis]>b->axis[axis][1])break;
        if(axis<3)continue;
        int origin[]={x-offset[0],y-offset[1],z-offset[2]};
        int end=first+FACES_PER_GROUP;
        if(end>p->mesh.faces_n)end=p->mesh.faces_n;
        for(int j=first;j<end;j++){
            const struct Face *f=p->mesh.faces+j;
            if(f->tex!=254 && f->tex!=50 && f->tex!=253)continue;
            if(f->tex==253?f->shade>=122:(f->shade&16))continue;
            const struct Point *v=p->mesh.points;
            int d=camera_hit(v+f->ids[0],v+f->ids[1],v+f->ids[2],origin,ray,distance);
            if(d<safe)safe=d;
        }
    }
    memcpy(last,key,sizeof(last));last_safe=safe;
    return safe;
}
static int resolved_distance,resolved_obstacle;
static void place_camera(int distance, int desired_height,int focus_x,int focus_y,int focus_height) {
  int pivot = focus_height + 38;
  int safe = distance, reason = 0;
  // Walk the target-to-eye segment at 1/8 m spacing including its endpoint.
  if(!camera_ray_clear(focus_x,focus_y,pivot,focus_x-(cam_s*distance>>12),
                       focus_y-(cam_c*distance>>12),desired_height))
  for (int d = 0;; d += 8) {
    if (d > distance)
      d = distance;
    int x = focus_x - (cam_s * d >> 12), y = focus_y - (cam_c * d >> 12);
    int z = pivot + (desired_height - pivot) * d / distance;
    reason = camera_obstacle(x, y, z);
    if (reason) {
      safe = d > 16 ? d - 16 : 0;
      break;
    }
    if (d == distance)
      break;
  }
  int frontage=facade_boom(focus_x,focus_y,pivot,focus_x-(cam_s*safe>>12),
                           focus_y-(cam_c*safe>>12),safe==distance?desired_height:pivot+(desired_height-pivot)*safe/distance,safe);
  if(frontage<safe){safe=frontage;reason=CAMERA_FACADE;}
  static int boom = 480;
  if (boom > safe)
    boom = safe;
  else if (boom < safe)
    boom += bound(safe - boom, 1, 16);
  cam_x = focus_x - (cam_s * boom >> 12);
  cam_y = focus_y - (cam_c * boom >> 12);
  eye_height = pivot + (desired_height - pivot) * boom / distance;
  // A short boom can put the bumper across the projection near plane.
  // Lift the eye in small validated steps and look down at the body.
  int rise = bound((distance - boom) / 2, 0, 96);
  int lift = 0;
  while (lift + 8 <= rise &&
         !camera_obstacle(cam_x, cam_y, eye_height + lift + 8))
    lift += 8;
  // An awning between the pivot and a raised eye can block this new ray.
  if (lift && boom > 0) {
    for (int d = 8; d < boom; d += 8) {
      int z = pivot + (eye_height + lift - pivot) * d / boom;
      if (camera_obstacle(focus_x - (cam_s * d >> 12), focus_y - (cam_c * d >> 12),
                          z)) {
        lift = 0;
        break;
      }
    }
  }
  if(lift && facade_boom(focus_x,focus_y,pivot,cam_x,cam_y,eye_height+lift,boom)<boom)lift=0;
  eye_height += lift;
  int pitch = 135 + run.orbit_pitch + (distance - boom) / 2 + lift;
  pitch_s = isin(pitch);
  pitch_c = icos(pitch);
  resolved_distance = boom;
  resolved_obstacle = reason;
}
