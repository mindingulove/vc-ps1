static MATRIX building_view(int x,int y,int z){
    MATRIX m=world_view;
    // Subtract camera coordinates before rotation so distant districts retain
    // precision and all products fit signed 32-bit fixed point.
    int dx=x-cam_x,dy=y-cam_y,dz=z-eye_height;
    for(int j=0;j<3;j++)m.t[j]=(m.m[j][0]*dx+m.m[j][1]*dy+m.m[j][2]*dz)>>12;
    return m;
}
static int visible_bounds(int x0,int y0,int x1,int y1,int far){
    int x=(x0+x1)/2-cam_x,y=(y0+y1)/2-cam_y;
    int hx=(x1-x0+1)/2,hy=(y1-y0+1)/2;
    int depth=(x*cam_s+y*cam_c)>>12,side=(x*cam_c-y*cam_s)>>12;
    int radius=(hx*abs(cam_s)+hy*abs(cam_c))>>12;
    int left=(hx*abs(cam_c+cam_s)+hy*abs(cam_c-cam_s))>>12;
    int right=(hx*abs(cam_c-cam_s)+hy*abs(cam_s+cam_c))>>12;
    return depth+radius> -256 && depth-radius<far && side-depth<right+256 && -side-depth<left+256;
}
// Box faces have already passed winding and near-plane checks. Reuse their
// material and leave only oversize triangles to the viewport clipper.
static __attribute__((noinline)) void box_triangle(const struct Screen *a,const struct Screen *b,
        const struct Screen *c,struct Face *f,struct RigidStyle style){
    int z=(a->depth+b->depth+c->depth)/12;
    if(z>=BUCKETS/2 || used>=packet_limit ||
       (a->x<0 && b->x<0 && c->x<0) || (a->x>=320 && b->x>=320 && c->x>=320) ||
       (a->y<0 && b->y<0 && c->y<0) || (a->y>=240 && b->y>=240 && c->y>=240))return;
    if((unsigned)(a->x|a->y|b->x|b->y|c->x|c->y)>511 &&
       (abs(a->x-b->x)>1023 || abs(a->x-c->x)>1023 || abs(b->x-c->x)>1023 ||
        abs(a->y-b->y)>511 || abs(a->y-c->y)>511 || abs(b->y-c->y)>511 ||
        abs(a->x)>=1023 || abs(b->x)>=1023 || abs(c->x)>=1023 ||
        abs(a->y)>=1023 || abs(b->y)>=1023 || abs(c->y)>=1023)){
        clip_large(a,b,c,f->uv,f,0,0);return;
    }
    if(f->tex>=120 && f->tex<124)z=BUCKETS-181+bound(z>>6,0,95);
    textured_face(packets+used++,z,a,b,c,f,style,street_shade,0,0);
}
// Vertex order matches the five orthographic views from bake_building_views.cpp.
static void draw_box_view(const struct Point *box,const MATRIX *view,int tex){
    static const unsigned char quad[5][4]={{4,6,0,2},{5,7,1,3},{4,5,0,1},{6,7,2,3},{6,7,4,5}};
    struct Screen v[8];configure_view(view);project(box,v,8);
    int width=16,height=10;
    struct RigidStyle style=rigid_styles[tex];
    if(tex==56){
        int x=960+8*(active_building_slot%8),y=448+32*(active_building_slot/8);
        style=indexed_style(x,y,512+16*active_building_slot,185,(RECT){(x&63)/2,(y&255)/8,28,28});
    }
    for(int side=0;side<5;side++){
        const unsigned char *ids=quad[side];
        const struct Screen *a=v+ids[0],*b=v+ids[1],*c=v+ids[2],*d=v+ids[3];
        int u=(side%2)*width,w=(side/2)*height,right=u+width-1,bottom=w+height-1;
        struct Face f={{0},{u,w,right,w,u,bottom},tex,128};
        int positive=side==1 || side==2 || side==4;
        if(a->depth<NEAR_PLANE || b->depth<NEAR_PLANE || c->depth<NEAR_PLANE || d->depth<NEAR_PLANE){
            struct Corner corners[4]={{*a,u,w},{*b,right,w},{*d,right,bottom},{*c,u,bottom}},clipped[5];
            int n=0;
            for(int j=0;j<4;j++){
                struct Corner prev=corners[(j+3)&3],next=corners[j];
                if((prev.point.depth>=NEAR_PLANE)!=(next.point.depth>=NEAR_PLANE))
                    clipped[n++]=edge_crossing(prev,next);
                if(next.point.depth>=NEAR_PLANE)clipped[n++]=next;
            }
            for(int j=2;j<n;j++){
                const struct Corner *x=clipped,*y=clipped+j-1,*z=clipped+j;
                int area=(y->point.x-x->point.x)*(z->point.y-x->point.y)-(y->point.y-x->point.y)*(z->point.x-x->point.x);
                if(positive?area<=0:area>=0)continue;
                unsigned char uv[]={x->u,x->v,y->u,y->v,z->u,z->v};
                memcpy(f.uv,uv,sizeof(uv));box_triangle(&x->point,&y->point,&z->point,&f,style);
            }
            continue;
        }
        int area=(b->x-a->x)*(c->y-a->y)-(b->y-a->y)*(c->x-a->x);
        if(positive?area<=0:area>=0)continue;
        box_triangle(a,b,c,&f,style);
        unsigned char uv[]={right,w,right,bottom,u,bottom};
        memcpy(f.uv,uv,sizeof(uv));box_triangle(b,d,c,&f,style);
    }
}
struct SkylineBuilding {
    short x,y,z;unsigned short sprite;
    unsigned char width,depth;unsigned short height:9,owner_low:7;unsigned char angle,owner_high,corner_clearance;
};
#include "skyline.h"
static void draw_ocean_hotel(void){
    const typeof(landmarks[0]) *hotel=landmarks+4;
    if(!visible_bounds(hotel->x0,hotel->y0,hotel->x1,hotel->y1,384*UNIT))return;
    int distance=footprint_distance(cam_x>>6,cam_y>>6,hotel->x0>>6,hotel->y0>>6,hotel->x1>>6,hotel->y1>>6);
    if(distance>384*384)return;
    MATRIX view=building_view(hotel->ox,hotel->oy,hotel->oz);
    configure_view(&view);
    project(hotel->mesh.points,screen,hotel->mesh.points_n);
    draw_mesh_faces(&hotel->mesh,0,0,0,hotel->mesh.faces_n,0);
}
static int north_frontages_visible(int focus_y){
    return run.stream==NORTH_READY && focus_y>20*UNIT && focus_y<150*UNIT && abs(cam_x)<115*UNIT;
}

// Normally draw the skyline before detail. If a visible page later runs out
// of packets, submit only that placement's skyline pieces behind its detail.
enum {BUILDING_FALLBACK_PACKETS=128};
static unsigned suppressed_skyline_pages;
enum { VIS_TURN=256 };
static unsigned short skyline_candidates[SKYLINE_CAPACITY];
static unsigned skyline_count;
_Static_assert(COUNT(skyline)<=65535,"skyline indices fit");

// Keep a conservative set for every eye in this cell and a small camera turn.
// The original per-building test still decides what to draw each frame.
static void select_skyline_candidates(int x,int y){
    static int valid,cell_x,cell_y,sine,cosine;
    if(valid && (x&-VIS_CELL)==cell_x && (y&-VIS_CELL)==cell_y &&
       abs(cam_s-sine)<=VIS_TURN && abs(cam_c-cosine)<=VIS_TURN)return;
    valid=1;cell_x=x&-VIS_CELL;cell_y=y&-VIS_CELL;sine=cam_s;cosine=cam_c;
    int cx=cell_x+VIS_CELL/2,cy=cell_y+VIS_CELL/2;
    skyline_count=0;
    unsigned lo=0,hi=COUNT(skyline);
    while(lo<hi){
        unsigned mid=(lo+hi)/2;
        if(skyline[mid].y<cy-SKYLINE_RANGE-VIS_CELL/2)lo=mid+1;else hi=mid;
    }
    for(unsigned i=lo;i<COUNT(skyline);i++){
        const struct SkylineBuilding *b=skyline+i;
        int dx=b->x-cx,dy=b->y-cy;
        if(dy>SKYLINE_RANGE+VIS_CELL/2)break;
        if(abs(dx)>SKYLINE_RANGE+VIS_CELL/2)continue;
        int ahead=(dx*sine+dy*cosine)>>12,side=(dx*cosine-dy*sine)>>12;
        int radius=b->width+b->depth;
        // Bound the change of either dot product from camera translation,
        // Q12 sine/cosine changes, and fixed-point rounding. The side plane
        // compares two dot products, so it needs twice that allowance.
        int slack=VIS_CELL+2+((abs(dx)+abs(dy))*VIS_TURN>>12);
        if(ahead+radius+slack<1 || ahead-slack>SKYLINE_RANGE ||
           abs(side)>ahead+2*(radius+slack))continue;
        skyline_candidates[skyline_count++]=i;
    }
}
static int building_detail_distance(int x0,int y0,int x1,int y1);
static unsigned skyline_detail_replaced;
static unsigned char previous_driving_lod[COUNT(driving_lods)];

static void select_driving_lods(unsigned *slots){
    if(run.on_foot ? !lower_detail : abs(run.speed)<8)return;
    for(int i=0;i<BUILDING_SLOTS;i++){
        const struct BuildingPage *p=building_pages+i;
        if(!p->valid || p->placement>=COUNT(driving_lod_index))continue;
        unsigned id=driving_lod_index[p->placement];
        if(!id || p->shoreline || p->foliage || p->cover_height!=32767)continue;
        const typeof(driving_lods[0]) *h=driving_lods+id;
        // The skyline has walls only. Keep the original mesh from high views.
        if(eye_height>(h->base+10)*UNIT || eye_height>=(h->roof-2)*UNIT)continue;
        int radius=previous_driving_lod[id]?9:13;
        if(building_detail_distance(h->x0,h->y0,h->x1,h->y1)>=radius*radius)
            slots[id]|=1u<<i;
    }
}

static void draw_skyline(unsigned missing){
    unsigned driving_slots[COUNT(driving_lods)]={0};
    if(!missing){
        select_driving_lods(driving_slots);
        memset(previous_driving_lod,0,sizeof(previous_driving_lod));
        skyline_detail_replaced=suppressed_skyline_pages=0;
    }
    if(!missing && visible_bounds(-153*UNIT,838*UNIT,-11*UNIT,981*UNIT,320*UNIT)){
        MATRIX view=building_view(-100*UNIT,904*UNIT,0);
        configure_view(&view);
        project(site_lod.points,screen,site_lod.points_n);
        draw_mesh_faces(&site_lod,0,0,0,site_lod.faces_n,0);
    }
    if(!missing)draw_ocean_hotel();
    for(unsigned i=0;!missing && i<COUNT(ocean_hotels);i++){
        const struct Point *box=ocean_hotels[i];
        if(abs(cam_x-box->x)>200*UNIT || abs(cam_y-box->y)>200*UNIT)continue;
        draw_box_view(box,&world_view,120+i);
    }
    unsigned resident=0;
    if(north_frontages_visible(run.on_foot?run.player_y:run.y)){
        for(unsigned k=1;k<=3;k++){
            const typeof(landmarks[0]) *l=landmarks+k;
            if(visible_bounds(l->x0,l->y0,l->x1,l->y1,128*UNIT))resident|=1u<<k;
        }
    }
    enum { RANGE=SKYLINE_RANGE, FIRST_BUCKET=BUCKETS-180 };
    // Four distant depth buckets share an OT entry. Each batch of quads
    // needs one texture-window reset before its first command executes.
    static DR_TWIN reset[RANGE/16+1];
    unsigned occupied=0;
    _Static_assert(sizeof(POLY_FT4)<=sizeof(*packets),"skyline quad packet");
    int x=cam_x>>6,y=cam_y>>6;
    select_skyline_candidates(x,y);
    // Project vertices relative to the camera to fit the GTE short inputs.
    MATRIX m=world_view;m.t[0]=m.t[1]=m.t[2]=0;
    configure_view(&m);
    int saved_limit=packet_limit;
    if(missing)packet_limit-=COUNT(reset);
    int limit=missing?packet_limit:packet_limit-650;
    for(unsigned j=0;j<skyline_count && used+2<limit;j++){
        unsigned i=skyline_candidates[j];
        const struct SkylineBuilding *b=skyline+i;
        int dx=b->x-x,dy=b->y-y;
        if(abs(dy)>RANGE || abs(dx)>RANGE)continue;
        unsigned owner=b->owner_low+((unsigned)b->owner_high<<7);
        if(missing){
            unsigned slots=missing;
            while(slots && building_pages[__builtin_ctz(slots)].placement!=owner)slots&=slots-1;
            if(!slots)continue;
        }
        int ahead=(dx*cam_s+dy*cam_c)>>12,side=(dx*cam_c-dy*cam_s)>>12;
        int radius=b->width+b->depth;
        if(ahead+radius<1 || ahead>RANGE || abs(side)>ahead+2*radius)continue;
        int s=skyline_sine[b->angle],c=skyline_sine[(b->angle+64)&255];
        int ux=(c*b->width)>>6,uy=(s*b->width)>>6;
        int vx=(-s*b->depth)>>6,vy=(c*b->depth)>>6;
        int cx=b->x*UNIT-cam_x,cy=b->y*UNIT-cam_y;
        int z=b->z*UNIT-eye_height,top=z+b->height*UNIT;
        int across=dx*c+dy*s,along=-dx*s+dy*c;
        int u=across>0?-1:1,v=along>0?-1:1;
        // Only the walls facing the camera are visible. A wide building
        // beside the road can still show one wall as its centre passes us.
        // An eight-texel skyline face can span a whole block. Switch to
        // the streamed frontage before its bounding box reaches the street.
        // The coarse box can project outside a recessed resident facade.
        if(((resident&2) && owner==(unsigned)landmarks[1].placement) ||
           ((resident&4) && owner==(unsigned)landmarks[2].placement) ||
           ((resident&8) && owner==(unsigned)landmarks[3].placement))continue;
        int recessed=b->corner_clearance &&
            abs(across)<=(b->width+b->corner_clearance)*4096 &&
            abs(along)<=(b->depth+b->corner_clearance)*4096;
        int close=abs(across)<=(b->width+32)*4096 && abs(along)<=(b->depth+32)*4096;
        if(recessed && close)continue;
        if(missing && !close)continue;
        unsigned hotel=owner<COUNT(driving_lod_index)?driving_lod_index[owner]:0;
        if((close || recessed) && !driving_slots[hotel]){
            unsigned loaded=0,parts=0,slots=0;
            if(close && owner==0x7fff)continue;
            // An elevation on the edge of a bounding box can stand several metres
            // out in the street. Inside that margin only placed geometry is reliable.
            if(abs(across)<=(b->width+8)*4096 && abs(along)<=(b->depth+8)*4096)continue;
            for(unsigned slot=0;slot<BUILDING_SLOTS;slot++){
                const struct BuildingPage *page=building_pages+slot;
                if(page->valid && page->placement==owner){loaded++;parts=page->parts;slots|=1u<<slot;}
            }
            // Outside the immediate block keep the skyline until a real
            // frontage has arrived, even if the placement spans several pages.
            if(recessed && loaded)continue;
            int complete=parts && loaded==parts;
            if(!missing && complete)suppressed_skyline_pages|=slots;
            if(complete != (missing!=0))continue;
        }
        int ax=cx+u*ux+v*vx,ay=cy+u*uy+v*vy;
        int bx=ax-2*v*vx,by=ay-2*v*vy,ex=ax-2*u*ux,ey=ay-2*u*uy;
        if(abs(ax)>32767 || abs(ay)>32767 || abs(bx)>32767 || abs(by)>32767 ||
           abs(ex)>32767 || abs(ey)>32767)continue;
        struct Point corners[6]={{bx,by,top,0},{ax,ay,top,0},{ex,ey,top,0},
                                 {bx,by,z,0},{ax,ay,z,0},{ex,ey,z,0}};
        struct Screen points[6];project_batch(corners,points,6);
        unsigned sprite=b->sprite&0x7fff;
        const unsigned char *crop=NULL;
        if(sprite&0x4000){
            const typeof(skyline_regions[0]) *region=skyline_regions+(sprite&0x3fff);
            sprite=region->sprite;crop=region->uv;
        }
        const struct TextureTile *tile=skyline_tiles+(sprite>>5);
        int row=(sprite>>2)&7;
        unsigned clut=skyline_cluts[sprite>>5][row];
        int bucket=FIRST_BUCKET+bound(ahead,0,RANGE)/4;
        int before=used;
        for(int j=0;j<2;j++){
            if(j?abs(along)<=b->depth*4096:abs(across)<=b->width*4096)continue;
            const struct Screen *a=points+j,*b1=a+1,*d=a+3,*e=d+1;
            int exceptional=a->depth<NEAR_PLANE || b1->depth<NEAR_PLANE || d->depth<NEAR_PLANE || e->depth<NEAR_PLANE ||
                abs(a->y-d->y)>510 || abs(b1->y-e->y)>510 || abs(a->x-b1->x)>1022;
            int tx=tile->u+(sprite%4)*16+8*(j^(b->sprite>>15)),ty=tile->v+row*8;
            if(!exceptional && ((a->x<0 && b1->x<0 && d->x<0 && e->x<0) ||
               (a->x>=320 && b1->x>=320 && d->x>=320 && e->x>=320) ||
               (a->y<0 && b1->y<0 && d->y<0 && e->y<0) ||
               (a->y>=240 && b1->y>=240 && d->y>=240 && e->y>=240)))continue;
            int reverse=j?u>0:v<0;
            int lo=crop?crop[2*j]:0,hi=crop?crop[2*j+1]:7;
            int left=tx+(reverse?hi:lo),right=tx+(reverse?lo:hi);
            int upper=ty+(crop?crop[4]:0),lower=ty+(crop?crop[5]:7);
            if(exceptional){
                if(a->depth<NEAR_PLANE && b1->depth<NEAR_PLANE && d->depth<NEAR_PLANE && e->depth<NEAR_PLANE)continue;
                struct Face faces[]={{{0,1,3},{left,upper,right,upper,left,lower},SKYLINE_CLIP,128},
                                     {{1,4,3},{right,upper,right,lower,left,lower},SKYLINE_CLIP,128}};
                struct Mesh wall={corners+j,faces,5,2};
                clipped_sky_bucket=bucket;
                clipped_sky_style=(struct RigidStyle){0xe2000000u,tile->page,clut};
                project(wall.points,screen,5);
                draw_mesh_faces(&wall,0,0,0,2,0);
                continue;
            }
            POLY_FT4 *q=(POLY_FT4*)(packets+used++);
            setPolyFT4(q);setRGB0(q,street_shade,street_shade,street_shade);
            __builtin_memcpy(&q->x0,a,4);__builtin_memcpy(&q->x1,b1,4);
            __builtin_memcpy(&q->x2,d,4);__builtin_memcpy(&q->x3,e,4);
            setUV4(q,left,upper,right,upper,left,lower,right,lower);
            q->tpage=tile->page;q->clut=clut;
            addPrim(depth_tag(bucket),q);
            occupied|=1u<<((bucket-FIRST_BUCKET)/4);
        }
        if(driving_slots[hotel] && used>before){
            skyline_detail_replaced|=driving_slots[hotel];
            previous_driving_lod[hotel]=1;
        }
    }
    // A truncated pass might have emitted only one wing of a hotel.
    if(!missing && used+2>=limit){
        skyline_detail_replaced=0;
        memset(previous_driving_lod,0,sizeof(previous_driving_lod));
    }
    packet_limit=saved_limit;
    for(unsigned j=0;occupied;j++,occupied>>=1){
        if(!(occupied&1))continue;
        // Separate packet for a second reset in the same bucket: an OT node
        // may only be linked once during a frame.
        DR_TWIN *cmd=missing?(DR_TWIN *)(packets+used++):reset+j;
        setlen(cmd,1);cmd->code[0]=0xe2000000;
        addPrim(depth_tag(FIRST_BUCKET+4*j),cmd);
    }
}
static int building_detail_distance(int x0,int y0,int x1,int y1){
    int camera=footprint_distance(cam_x>>6,cam_y>>6,x0,y0,x1,y1);
    int x=(run.on_foot?run.player_x:run.x)>>6,y=(run.on_foot?run.player_y:run.y)>>6;
    int player=footprint_distance(x,y,x0,y0,x1,y1);
    return camera<player?camera:player;
}
static int building_detail_range(int width,int depth){
    if(run.on_foot)return 48;
    return bound((width+depth)/3,32,48);
}
static unsigned resident_landmarks,full_landmarks;
static int draw_landmark(unsigned k){
    const typeof(landmarks[0]) *l=landmarks+k;
    resident_landmarks|=1u<<k;
    if(!visible_bounds(l->x0,l->y0,l->x1,l->y1,128*UNIT))return 0;
    int range=building_detail_range((l->x1-l->x0)>>6,(l->y1-l->y0)>>6);
    if(!run.on_foot && abs(run.speed)>=8)range=20;
    if(full_landmarks&(1u<<k))range+=4;
    if(building_detail_distance(l->x0>>6,l->y0>>6,l->x1>>6,l->y1>>6)<=range*range){
        full_landmarks|=1u<<k;return 0;
    }
    full_landmarks&=~(1u<<k);
    configure_view(&world_view);
    project_batch(l->mesh.points,screen,l->mesh.points_n);
    if(projected_depth_safe(screen,l->mesh.points_n,NEAR_PLANE))
        draw_rigid_faces(&l->mesh,0,l->mesh.faces_n,1,0,0);
    else{
        project(l->mesh.points,screen,l->mesh.points_n);
        draw_mesh_faces(&l->mesh,0,0,0,l->mesh.faces_n,0);
    }
    return 1;
}

static void draw_bridge_rails(void){
    if(!visible_bounds(RAIL_X,RAIL_Y,RAIL_X+RAIL_W,RAIL_Y+RAIL_H,96*UNIT))return;
    MATRIX m=building_view(RAIL_X,RAIL_Y,0);
    configure_view(&m);
    // Give the bridge a continuous slab below its road and pavement seams.
    // Its background order leaves the retail surface and kerbs visible.
    const struct Face deck[]={{{0,1,2},{98,92,86},253,127},{{1,3,2},{98,92,86},253,127}};
    for(unsigned i=1;i<COUNT(bridge_sections);i++){
        const short *a=bridge_sections[i-1],*b=bridge_sections[i];
        if(RAIL_Y+b[0]<cam_y-96*UNIT || RAIL_Y+a[0]>cam_y+96*UNIT)continue;
        if(eye_height<a[2] && eye_height<a[4] && eye_height<b[2] && eye_height<b[4])continue;
        struct Point strip[]={{a[1],a[0],a[2],0},{a[3],a[0],a[4],0},
                              {b[1],b[0],b[2],0},{b[3],b[0],b[4],0}};
        struct Mesh slab={strip,deck,4,2};
        project(strip,screen,4);draw_mesh_faces(&slab,0,0,0,2,0);
    }
    const struct Face faces[]={{{0,1,2},{130,112,93},253,0},{{1,3,2},{130,112,93},253,0}};
    for(unsigned i=0;i<COUNT(bridge_rails);i++){
        const short *r=bridge_rails[i];
        if(abs(RAIL_X+r[0]-cam_x)>56*UNIT || abs(RAIL_Y+r[1]-cam_y)>56*UNIT)continue;
        struct Point points[]={{r[0],r[1],r[2],0},{r[4],r[5],r[6],0},
                               {r[0],r[1],r[3],0},{r[4],r[5],r[7],0}};
        struct Mesh mesh={points,faces,4,2};
        project(points,screen,4);draw_mesh_faces(&mesh,0,0,0,2,0);
    }
}
#include "shop_bounds.h"
static int interior_bias(unsigned placement){
    for(unsigned i=0;i<COUNT(shop_bounds);i++){
        const typeof(shop_bounds[0]) *b=shop_bounds+i;
        if(b->placement!=placement)continue;
        if(footprint_distance(cam_x>>6,cam_y>>6,b->x0,b->y0,b->x1,b->y1))
            return (abs(cam_s)*(b->x1-b->x0)+abs(cam_c)*(b->y1-b->y0))>>9;
    }
    return 0;
}
// The projected bounds guarantee that all three corners fit a GPU primitive.
static void draw_driving_shell(const struct Mesh *mesh){
    struct RigidStyle style=shell_style[active_building_slot];
    for(int i=0;i<mesh->faces_n && used<packet_limit;i++){
        const struct Face *face=mesh->faces+i;
        int ia=face->ids[0],ib=face->ids[1],ic=face->ids[2];
        const struct Screen *a=screen+ia,*b=screen+ib,*c=screen+ic;
        if(outside_view(a,b,c))continue;
        int z=face_bucket(a->depth+b->depth+c->depth);
        if(face->tex==DRIVE_COVER && building_above_cover)z=BUCKETS-8;
        if(z<vehicle_floor_bucket && below_car(mesh->points+ia,mesh->points+ib,mesh->points+ic))z=vehicle_floor_bucket;
        textured_uv(packets+used++,z,a,b,c,face->uv,style,street_shade,0,0);
    }
}
// Match the six orthographic bake directions. Rotate the quad continuously
// toward the eye, retaining the footprint and height of the selected view.
static int draw_bush_sprite(struct BuildingPage *p,const MATRIX *matrix,int slot){
    static const short forward[6][2]={{0,128},{111,64},{111,-64},{0,-128},{-111,-64},{-111,64}};
    int dx=p->ref.ox-(cam_x>>6),dy=p->ref.oy-(cam_y>>6);
    int distance=root_int(dx*dx+dy*dy);
    int height=abs((eye_height>>6)-p->ref.oz);
    if(!distance || height*3>distance || used+2>packet_limit)return 0;
    int view=0,best=dy*128;
    for(int i=1;i<6;i++){
        int score=dx*forward[i][0]+dy*forward[i][1];
        if(score>best){view=i;best=score;}
    }
    int right_x=dy*4096/distance,right_y=-dx*4096/distance;
    int left=p->bush.span[view][0],right=p->bush.span[view][1];
    struct Point corners[4]={
        {left*right_x>>12,left*right_y>>12,p->bush.top,0},
        {right*right_x>>12,right*right_y>>12,p->bush.top,0},
        {left*right_x>>12,left*right_y>>12,p->bush.bottom,0},
        {right*right_x>>12,right*right_y>>12,p->bush.bottom,0}
    };
    configure_view(matrix);
    project(corners,screen,4);
    if(!projected_depth_safe(screen,4,NEAR_PLANE))return 0;
    if(projection_invisible(screen,4))return 1;
    // The two 64x32 atlas strips occupy adjacent VRAM rectangles.
    int strip=slot*2+view/3;
    int u=(strip%4)*64+(view%3)*21,v=128;
    struct FxSprite *packet=(struct FxSprite*)(packets+used);
    used+=2;
    POLY_FT4 *q=&packet->quad;
    setPolyFT4(q);setRGB0(q,street_shade,street_shade,street_shade);
    setXY4(q,screen[0].x,screen[0].y,screen[1].x,screen[1].y,
             screen[2].x,screen[2].y,screen[3].x,screen[3].y);
    setUV4(q,u,v,u+20,v,u,v+31,u+20,v+31);
    q->tpage=getTPage(0,0,512+64*(strip/4),128);
    q->clut=getClut(512+16*slot,185);
    int bucket=face_bucket(screen[0].depth+screen[1].depth+screen[2].depth);
    if(bucket<BUCKETS/2){
        submit_sprite(packet,bucket);
        run.bush_views|=1u<<view;
    }
    return 1;
}
static void draw_buildings(void){
    run.building_pages=run.backdrop=run.bush_views=0;
    unsigned draw_mask[2]={0,0},coarse_mask=0,box_mask=0;
    int detail_cost[BUILDING_SLOTS]={0},dense_faces=0,dense_pages=0;
    int driving=run.on_foot?lower_detail:abs(run.speed)>=8;
    for(int i=0;i<BUILDING_SLOTS;i++){
        struct BuildingPage *p=building_pages+i;
        if(!p->valid || (skyline_detail_replaced&(1u<<i)) || (resident_landmarks&p->landmark))continue;
        const struct PageRef *r=&p->ref;
        if(!visible_bounds(r->x0*64,r->y0*64,r->x1*64,r->y1*64,128*64))continue;
        int distance=building_detail_distance(r->x0,r->y0,r->x1,r->y1);
        int eye=eye_height>>6,focus=(run.on_foot?foot_height:chassis_height)>>6;
        int eye_gap=eye-bound(eye,p->bottom,p->top),focus_gap=focus-bound(focus,p->bottom,p->top);
        int vertical=abs(eye_gap)<abs(focus_gap)?eye_gap:focus_gap;
        if(p->has_bush){
            int switch_range=p->bush_far?42:50;
            p->bush_far=distance>switch_range*switch_range;
        }
        distance+=vertical*vertical;
        // A district-sized page may surround several streets. Its outer box
        // can contain the player while every visible facade is far away.
        if(p->lod.faces_n && (r->x1-r->x0>64 || r->y1-r->y0>64)){
            // Nearby group bounds change LOD only after several metres of travel.
            // Reuse the distance while the camera and player occupy the same bins.
            struct DistanceKey {int cx,cy,cz,px,py,pz;unsigned sector;};
            static struct DistanceKey keys[BUILDING_SLOTS];
            static int cached[BUILDING_SLOTS];
            struct DistanceKey key={cam_x>>8,cam_y>>8,eye>>2,
                (run.on_foot?run.player_x:run.x)>>8,(run.on_foot?run.player_y:run.y)>>8,focus>>2,r->sector+1};
            if(!memcmp(keys+i,&key,sizeof(key)))distance=cached[i];
            else{
                int nearest=0x7fffffff,groups=(p->mesh.faces_n+FACES_PER_GROUP-1)/FACES_PER_GROUP;
                for(int g=0;g<groups;g++){
                    const struct MeshBounds *b=p->bounds+g;
                    int d=building_detail_distance(r->ox+(b->axis[0][0]>>6),r->oy+(b->axis[1][0]>>6),
                                                   r->ox+(b->axis[0][1]>>6),r->oy+(b->axis[1][1]>>6));
                    int bottom=r->oz+(b->axis[2][0]>>6),top=r->oz+(b->axis[2][1]>>6);
                    int dz=abs(eye-bound(eye,bottom,top)),df=abs(focus-bound(focus,bottom,top));
                    if(df<dz)dz=df;
                    d+=dz*dz;if(d<nearest)nearest=d;
                    if(nearest<9*9)break;
                }
                distance=nearest;
                cached[i]=distance;keys[i]=key;
            }
        }
        int range=building_detail_range(r->x1-r->x0,r->y1-r->y0);
        if(driving && p->has_proxy && !p->lod.faces_n &&
           !p->shoreline && !p->foliage && p->cover_height==32767)range=24;
        // Keep a loaded facade for a few extra metres on departure.
        if(driving && p->driving_mesh)range=8;
        else if(driving && p->lod.faces_n && !p->shoreline && !p->foliage && p->cover_height==32767)range=14;
        if(p->full_view)range+=4;
        int far=distance>range*range;
        if(far && p->has_proxy && !p->lod.faces_n){
            // Keep a protruding proxy off the camera even when the original
            // page bounds put the visible triangles in the distant pass.
            int u=cam_x-r->ox*UNIT,v=cam_y-r->oy*UNIT;
            if(u>p->proxy_bounds[0]-UNIT && u<p->proxy_bounds[2]+UNIT &&
               v>p->proxy_bounds[1]-UNIT && v<p->proxy_bounds[3]+UNIT)far=0;
        }
        if(!far && (!run.on_foot || lower_detail) && p->lod.faces_n && p->mesh.faces_n>96){
            // Compare squared metre distances with a four-metre retention margin.
            detail_cost[i]=1+distance+(p->full_view?0:8*root_int(distance)+16);
            dense_faces+=p->mesh.faces_n;dense_pages++;
        }
        p->full_view=!far;
        draw_mask[far]|=1u<<i;
        // Keep setbacks, wings and roof geometry while the building spans
        // much of the view. Reserve the flat bake for small distant pages.
        int span=bound((r->x1-r->x0)+(r->y1-r->y0)+(p->top-p->bottom),32,120);
        if(far && p->has_proxy && !p->shoreline && distance>span*span)box_mask|=1u<<i;
        if(!p->foliage && !p->shoreline && far)
            coarse_mask|=1u<<i;
    }
    // Several district-sized pages can share a street. Spend the full-detail
    // budget on the nearest ones and draw the indexed models for the rest.
    // While driving through a dense block, keep the closest facade detailed
    // and use the other buildings' own indexed LODs while moving.
    int face_budget=driving?700:1600;
    int protected_pages=driving?1:3;
    while(dense_faces>face_budget && dense_pages>protected_pages){
        int farthest=-1;
        for(int i=0;i<BUILDING_SLOTS;i++)
            if(detail_cost[i] && (farthest<0 || detail_cost[i]>detail_cost[farthest]))farthest=i;
        if(farthest<0)break;
        struct BuildingPage *p=building_pages+farthest;
        draw_mask[0]&=~(1u<<farthest);draw_mask[1]|=1u<<farthest;
        p->full_view=0;dense_faces-=p->mesh.faces_n;dense_pages--;detail_cost[farthest]=0;
    }
    // The host can sample between the skyline and detail passes. Publish
    // the selection from this pass together with its actual overlap.
    run.skyline_slots=skyline_detail_replaced;
    run.duplicate_building_slots=skyline_detail_replaced&(draw_mask[0]|draw_mask[1]);
    run.near_building_slots=draw_mask[0];
    run.far_building_slots=draw_mask[1];
    unsigned missing=0;
    int full_limit=packet_limit;
    for(int pass=0;pass<2;pass++){
        // Charge distant buildings for the triangles actually submitted.
        // Most faces of a large page can be outside this camera view.
        // Reserve space for complete silhouettes when a detailed page is cut short.
        packet_limit=full_limit-(pass?650:(suppressed_skyline_pages?BUILDING_FALLBACK_PACKETS:0));
        for(int i=0;i<BUILDING_SLOTS;i++){
            if(!(draw_mask[pass]&(1u<<i)))continue;
            if(used>=packet_limit){missing|=1u<<i;continue;}
            struct BuildingPage *p=building_pages+i;
            const struct PageRef *r=&p->ref;
            int model=pass && p->lod.faces_n;
            int proxy=!model && p->cover_height==32767 && ((box_mask>>i)&1);
            MATRIX m=building_view(r->ox*64,r->oy*64,r->oz*64);
            shop_depth_bias=interior_bias(p->placement);
            building_above_cover=eye_height>=p->cover_height;
            active_building_slot=i;far_building_texture=0;
            building_floor_z=support_ceiling-r->oz*UNIT;
            if(p->has_bush && p->bush_far && draw_bush_sprite(p,&m,i)){
                building_floor_z=-32768;
                if(pass)run.backdrop++;else run.building_pages++;
                continue;
            }
            if(p->has_bush)run.bush_views|=1u<<6;
            if(model){
                configure_view(&m);
                if(p->driving_mesh)project_batch(p->lod.points,screen,p->lod.points_n);
                else project(p->lod.points,screen,p->lod.points_n);
                if(projected_depth_safe(screen,p->lod.points_n,NEAR_PLANE)){
                    if(p->driving_mesh)draw_driving_shell(&p->lod);
                    else{
                        classify_world_points(0,p->lod.points_n);
                        draw_far_world(&p->lod,0,p->lod.faces_n,0,0);
                    }
                }else{
                    if(p->driving_mesh)project(p->lod.points,screen,p->lod.points_n);
                    draw_mesh_faces(&p->lod,0,0,0,p->lod.faces_n,0);
                }
            }else if(proxy)draw_box_view(p->proxy,&m,56);
            else if(p->leaves_only && p->mesh.faces_n<=128){
                configure_view(&m);rigid_actor=1;render_mesh(&p->mesh,0);rigid_actor=0;
            }else render_world_mesh(&p->mesh,&m,p->bounds,COUNT(p->bounds),0,p,
                                    coarse_mask&(1u<<i));
            building_floor_z=-32768;
            if(used>=packet_limit)missing|=1u<<i;
            if(pass)run.backdrop++;else run.building_pages++;
        }
    }
    packet_limit=full_limit;
    missing&=suppressed_skyline_pages;
    if(missing)draw_skyline(missing);
    far_building_texture=0;
}
