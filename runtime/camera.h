struct CameraGrid {
  const unsigned char *cells;
  int x, y, w, h, kind;
};
#include "camera_packed.h"

enum { CAMERA_HOTEL = 1, CAMERA_GROUND = 2 };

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

static int camera_obstacle(int x,int y,int z){
    struct GroundSample ground=surface_at(x,y);
    if(ground.kind && z<ground.height+16)return CAMERA_GROUND;
    return camera_grid_obstacle(x,y,z);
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
  eye_height += lift;
  int pitch = 135 + run.orbit_pitch + (distance - boom) / 2 + lift;
  pitch_s = isin(pitch);
  pitch_c = icos(pitch);
  resolved_distance = boom;
  resolved_obstacle = reason;
}
