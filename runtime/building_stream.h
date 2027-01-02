struct RegionEntry {unsigned sector:24, count:8;};
#include "building_index.h"
#include "building_geometry.h"
#include "building_start_index.h"
struct PageRef {unsigned sector;short ox,oy,oz,x0,y0,x1,y1;unsigned short count;};
#include "ground-view.h"
struct BuildingPage {
    uint32_t geometry[BUILDING_GEOMETRY_WORDS];
    union {
        struct Point proxy[8];
        struct {short bottom,top,span[6][2];} bush;
    };
    struct Mesh lod;
    unsigned char has_bush,bush_far,foliage,leaves_only,has_proxy,full_view;
    unsigned char shoreline,driving_mesh,facade_sort,hotel_detail,facade_only;
    short proxy_bounds[4],bottom,top,cover_height;unsigned short parts,landmark,placement;
    struct PageRef ref;
    unsigned char far_faces[(1000+FACES_PER_GROUP-1)/FACES_PER_GROUP];
    struct Mesh mesh;
    struct MeshBounds bounds[(1000+FACES_PER_GROUP-1)/FACES_PER_GROUP];
    int valid;
};
enum {BUILDING_SLOTS=10};
static struct BuildingPage building_pages[BUILDING_SLOTS];
static uint32_t region_data[REGION_SECTORS*512];
static unsigned building_generation;
static int region_x,region_y,region_valid,requested_x,requested_y;
static int last_page_city_load=-1;
static int read_page,building_available,selection_set;
// Decode starter meshes in the first 12 sectors. Keep the directory and
// compressed starters in the unused tail, separate from live GPU packets.
#define REGION_READ_SECTORS (sizeof(page_input)/2048-12)
_Static_assert(BUILDING_START_READ_SECTORS==REGION_READ_SECTORS,"repack building starters for this city buffer");
_Static_assert(REGION_READ_SECTORS>=REGION_SECTORS,"region directory fits");
static uint32_t *const region_pending=page_input+12*512;
static int inflate_arrival(unsigned char*,unsigned,const unsigned char*,unsigned);
static int publish_region(int rx,int ry,unsigned size){
    region_valid=0;selection_set=0;
    if(size<16 || region_data[1]>size || region_data[1]<16 ||
       region_data[0]>(region_data[1]-16)/72 || region_data[2]>(size-region_data[1])/sizeof(struct PageRef))return 0;
    region_x=rx;region_y=ry;region_valid=1;return 1;
}
static struct PageRef pending_page;
static CdlFILE near_file,far_file;
static void buildings_init(void){
    building_available=CdSearchFile(&near_file,"\\BLDNEAR.BIN;1") && CdSearchFile(&far_file,"\\BLDFAR.BIN;1");
}
static int region_id(int x,int y){
    unsigned i=x-REGION_X,j=y-REGION_Y;
    return i<REGION_W && j<REGION_H?(int)(j*REGION_W+i):-1;
}
static int start_building_read(const CdlFILE *file,unsigned sector,int sectors,uint32_t *dst){
    if((uintptr_t)dst>=(uintptr_t)packets && (uintptr_t)dst<(uintptr_t)(packets+body_cache_end))body_cache_frame=-2;
    CdlLOC pos;CdIntToPos(CdPosToInt((CdlLOC*)&file->pos)+sector,&pos);
    return select_data_location(file->name,&pos) && diag_read(sectors,dst,CdlModeSpeed,1);
}
// Pages without room for verified group bounds retain their original corners.
static void prepare_building_lod(struct BuildingPage *page){
    struct Point *points=(struct Point*)page->mesh.points;
    for(int j=0;j<page->mesh.points_n;j++)points[j].pad=j;
    for(int first=0;first<page->mesh.faces_n;first+=FACES_PER_GROUP){
        int left=page->mesh.faces_n-first;
        page->far_faces[first/FACES_PER_GROUP]=left<FACES_PER_GROUP?left:FACES_PER_GROUP;
    }
}
// Each source face contributes one 16-bit word in the spare bits of its
// three indices. The original ten-bit vertex indices stay independently usable.
enum { DRIVE_COVER=44 };
static unsigned driving_word(const struct Face *face){
    return (face->ids[0]>>10)|((face->ids[1]>>10)<<6)|((face->ids[2]>>10)<<12);
}

static int unpack_driving_mesh(struct BuildingPage *p,const struct Face *encoded){
    int n=p->mesh.points_n,f=p->mesh.faces_n;
    unsigned np=driving_word(encoded+1),nf=driving_word(encoded+2);
    unsigned offset=(8*n+14*f+3)&~3u;
    if(!np || np>512 || np>(unsigned)n || !nf || 2*(np+nf)+3>(unsigned)f ||
       offset+np*sizeof(struct Point)+nf*sizeof(struct Face)>sizeof(p->geometry))return 0;
    struct Point *points=(struct Point*)((char*)p->geometry+offset);
    struct Face *faces=(struct Face*)(points+np);
    const struct Face *src=encoded+3;
    for(unsigned i=0;i<np;i++,src+=2){
        unsigned v=driving_word(src);
        if(v>=(unsigned)n)return 0;
        points[i]=p->mesh.points[v];points[i].pad=driving_word(src+1);
    }
    for(unsigned i=0;i<nf;i++,src+=2){
        uint32_t code=driving_word(src)|(driving_word(src+1)<<16);
        unsigned side=(code>>27)&7;
        if(side>4)return 0;
        faces[i].tex=code&(1u<<30)?DRIVE_COVER:56;faces[i].shade=128;
        for(int k=0;k<3;k++){
            unsigned id=(code>>(9*k))&511;
            if(id>=np)return 0;
            faces[i].ids[k]=id;
            unsigned coords=(uint16_t)points[id].pad;
            faces[i].uv[2*k]=16*(side&1)+((coords>>(side<2?4:0))&15);
            faces[i].uv[2*k+1]=10*(side/2)+((coords>>(side==4?12:8))&15);
        }
    }
    p->lod=(struct Mesh){points,faces,np,nf};
    return 1;
}
static int publish_building_page(int slot){
    struct BuildingPage *p=building_pages+slot;
    const unsigned short *head=(const unsigned short*)page_input;
    unsigned n=head[0],f=head[1];if(n>1024 || f>1000 || 8*n+14*f>sizeof(p->geometry) || 2600+8*n+14*f>p->ref.count*2048u)return 0;
    if(head[3]&0x0800){
        const unsigned char *src=(const unsigned char*)(page_input+522);
        unsigned np=src[0],nf=src[1];
        if(!np || np>96 || !nf || nf>96 || ((8*n+14*f+3)&~3u)+8*np+14*nf>sizeof(p->geometry) || 2+np*2+nf*5>512)return 0;
        src+=2;
        for(unsigned i=0;i<np;i++,src+=2)if((unsigned)(src[0]+256*src[1])>=n)return 0;
        for(unsigned i=0;i<nf;i++,src+=5)
            if((unsigned)(src[0]+256*src[1])>=f || src[2]>=np || src[3]>=np || src[4]>=np)return 0;
    }
    p->leaves_only=(head[3]&0x1000)!=0;
    p->foliage=(head[3]&0x2000)!=0;
    p->has_proxy=(head[3]&0x8000)!=0;
    if(p->has_proxy){
        unsigned offset=2600+8*n+14*f;
        if(offset+sizeof(p->proxy)>p->ref.count*2048u)return 0;
        __builtin_memcpy(p->proxy,(unsigned char*)page_input+offset,sizeof(p->proxy));
        for(int k=0;k<4;k++){
            const struct Point *v=p->proxy+k;
            if(!k || v->x<p->proxy_bounds[0])p->proxy_bounds[0]=v->x;
            if(!k || v->y<p->proxy_bounds[1])p->proxy_bounds[1]=v->y;
            if(!k || v->x>p->proxy_bounds[2])p->proxy_bounds[2]=v->x;
            if(!k || v->y>p->proxy_bounds[3])p->proxy_bounds[3]=v->y;
        }
    }
    // Leaf-only meshes use resident materials. Their private mip can describe
    // six views stored in the otherwise unused private near atlas.
    p->has_bush=p->leaves_only && p->foliage && !p->has_proxy &&
        !(head[3]&0x0800) && page_input[522]==0x31485342; // BSH1
    p->bush_far=0;
    if(p->has_bush){
        memcpy(&p->bush,page_input+523,sizeof(p->bush));
        if(p->bush.bottom>=p->bush.top)p->has_bush=0;
        for(int i=0;i<6;i++)if(p->bush.span[i][0]>=p->bush.span[i][1])p->has_bush=0;
    }
    p->placement=head[2];
    p->parts=head[3]&0x03ff;
    p->landmark=0;
    for(unsigned k=0;k<COUNT(landmarks);k++)if(head[2]==landmarks[k].placement)p->landmark=1u<<k;
    unsigned char *d=(unsigned char*)p->geometry;
    __builtin_memcpy(d,(unsigned char*)page_input+2600,8*n+14*f);
    p->mesh=(struct Mesh){(struct Point*)d,(struct Face*)(d+8*n),n,f};
    const struct Face *encoded=(const struct Face*)((const char*)page_input+2600+8*n);
    int driving=f>=3 && driving_word(encoded)==0x5c31;
    p->driving_mesh=driving;
    p->facade_sort=p->hotel_detail=0;
    p->facade_only=1;
    for(unsigned i=0;i<f;i++){
        const struct Face *face=p->mesh.faces+i;
        if(face->tex!=254)p->facade_only=0;
        if(face->tex==254 || face->tex==50 || face->tex==43){
            if(face->shade&0xb0)p->facade_sort=1;
            if(face->tex==254 && (face->shade&0xc0))p->hotel_detail=1;
            if(p->facade_sort && p->hotel_detail && !p->facade_only)break;
        }
    }
    if(driving){
        struct Face *clean=(struct Face*)(d+8*n);
        unsigned words=3+2*(driving_word(encoded+1)+driving_word(encoded+2));
        if(words>f)return 0;
        for(unsigned i=0;i<words;i++)for(int k=0;k<3;k++)clean[i].ids[k]&=1023;
    }
    // Shore meshes include tall submerged retaining walls. Lower vertices
    // are hidden under opaque water and must not project across the canal.
    int water=SEA_HEIGHT-p->ref.oz*UNIT,min_z=32767,max_z=-32768;
    struct Point *points=(struct Point*)d;
    for(unsigned i=0;i<n;i++){
        if(points[i].z<min_z)min_z=points[i].z;
        if(points[i].z>max_z)max_z=points[i].z;
    }
    p->bottom=p->ref.oz+(min_z>>6);p->top=p->ref.oz+((max_z+63)>>6);
    p->cover_height=32767;
    if(head[3]&0x0400){
        p->cover_height=(p->ref.oz+(points[0].pad>>10)+64*(points[1].pad>>10))*UNIT;
        points[1].pad&=1023;
        points[0].pad&=1023;
    }
    p->shoreline=min_z<water-2*UNIT && max_z>water && max_z<water+8*UNIT;
    if(p->shoreline)for(unsigned i=0;i<n;i++)
        if(points[i].z<water)points[i].z=water;
    RECT pal={512+16*slot,185,16,1},tex={512+32*slot,128,32,32};
    LoadImage(&pal,page_input+2);// Two adjacent 64x32 strips fit the existing 128-pixel-wide allocation.
    tex.w=16;LoadImage(&tex,page_input+10);
    tex.x+=16;LoadImage(&tex,page_input+266);
    RECT mip={960+8*(slot%8),448+32*(slot/8),8,32};
    p->lod=(struct Mesh){0};
    if(head[3]&0x0800){
        const unsigned char *src=(const unsigned char*)(page_input+522);
        unsigned np=src[0],nf=src[1];
        struct Point *lod_points=(struct Point*)(d+((8*n+14*f+3)&~3u));
        struct Face *lod_faces=(struct Face*)(lod_points+np);
        src+=2;
        for(unsigned i=0;i<np;i++,src+=2)lod_points[i]=points[src[0]+256*src[1]];
        for(unsigned i=0;i<nf;i++,src+=5){
            struct Face face=p->mesh.faces[src[0]+256*src[1]];
            for(int j=0;j<3;j++)face.ids[j]=src[2+j];
            lod_faces[i]=face;
        }
        p->lod=(struct Mesh){lod_points,lod_faces,np,nf};
    }else{
        if(driving && !unpack_driving_mesh(p,encoded))return 0;
        if(!p->has_bush)LoadImage(&mip,page_input+522);
    }
    unsigned groups=(f+FACES_PER_GROUP-1)/FACES_PER_GROUP;
    unsigned offset=2600+8*n+14*f+(p->has_proxy?sizeof(p->proxy):0);
    if((head[3]&0x4000) && offset+groups*(sizeof(struct MeshBounds)+1)<=p->ref.count*2048u){
        const unsigned char *src=(const unsigned char*)page_input+offset;
        memcpy(p->bounds,src,groups*sizeof(struct MeshBounds));
        memcpy(p->far_faces,src+groups*sizeof(struct MeshBounds),groups);
    }else{
        prepare_building_lod(p);
        measure_groups(&p->mesh,p->bounds,COUNT(p->bounds),1);
    }
    DrawSync(0);
    p->full_view=0;p->valid=1;building_generation++;return 1;
}
static int page_distance(const struct PageRef*,int,int,int,int);
static int building_eye_z;
enum {BUILDING_STARTERS=2};
static const unsigned char *starter_cursor,*starter_end;
static unsigned starters_left;
static void publish_start_pages(int spread){
    const unsigned char *src=starter_cursor,*end=starter_end;
    building_reading=0;
    int x=(run.on_foot?run.player_x:run.x)>>6,y=(run.on_foot?run.player_y:run.y)>>6;
    int heading=(run.on_foot?run.player_heading:run.heading)+run.orbit_yaw;
    int sn=isin(heading),cs=icos(heading);
    const struct PageRef *refs=(const struct PageRef*)((const char*)region_data+region_data[1]);
    while(starters_left && end-src>=8){
        starters_left--;
        unsigned idx=((const unsigned*)src)[0],bytes=((const unsigned*)src)[1];src+=8;
        if(idx>=region_data[2] || !bytes || bytes>(unsigned)(end-src))return;
        const unsigned char *packed=src;src+=(bytes+3)&~3u;
        const struct PageRef *ref=refs+idx;
        if(!ref->count || ref->count>12)continue;
        int score=page_distance(ref,x,y,sn,cs),slot=-1,worst=score+100+score/4;
        if(score>=128*128)continue;
        for(int j=0;j<BUILDING_SLOTS;j++){
            struct BuildingPage *page=building_pages+j;
            if(page->valid && page->ref.sector==ref->sector){slot=-1;break;}
            if(!page->valid){slot=j;worst=0x7fffffff;continue;}
            int distance=page_distance(&page->ref,x,y,sn,cs);
            if(distance>worst){worst=distance;slot=j;}
        }
        if(slot<0 || !inflate_arrival((unsigned char*)page_input,ref->count*2048u,packed,bytes))continue;
        struct BuildingPage *p=building_pages+slot;
        struct PageRef old=p->ref;p->ref=*ref;
        if(!publish_building_page(slot))p->ref=old;
        else if(spread && starters_left){
            starter_cursor=src;
            building_reading=BUILDING_STARTERS;
            return;
        }
    }
}
static void finish_building_read(int spread){
    if(!building_reading)return;
    if(building_reading==BUILDING_STARTERS){publish_start_pages(spread);return;}
    int left=diag_sync(1,0);if(left>0)return;
    building_reading=0;
    packet_limit=COUNT(packets);
    if(left<0)return;
    if(read_page<0){
        unsigned raw=region_pending[0],compressed=region_pending[1];
        unsigned available=building_starts[region_id(requested_x,requested_y)].count*2048u;
        if(available>REGION_READ_SECTORS*2048)available=REGION_READ_SECTORS*2048;
        if(raw>sizeof(region_data) || raw%4)return;
        const uint32_t *src=region_pending+2;
        if(compressed){
            if(compressed>available-8 || !inflate_arrival((unsigned char*)region_data,raw,(const unsigned char*)src,compressed))return;
        }else{
            if(raw>available-8)return;
            __builtin_memcpy(region_data,src,raw);
        }
        if(publish_region(requested_x,requested_y,raw)){
            unsigned offset=(8+(compressed?compressed:raw)+3)&~3u;
            if(offset+4<=available){
                const uint32_t *start=region_pending+offset/4;
                starters_left=*start;
                starter_cursor=(const unsigned char*)(start+1);
                starter_end=(const unsigned char*)region_pending+available;
                publish_start_pages(spread);
            }
        }
        return;
    }
    struct BuildingPage *page=building_pages+read_page;
    struct PageRef previous=page->ref;
    page->ref=pending_page;
    if(!publish_building_page(read_page))page->ref=previous;
}
static int selection_x,selection_y,selection_heading,selection_height,selection_region;
// Building footprints and page extents are stored in metres.
static inline int footprint_distance(int x,int y,int x0,int y0,int x1,int y1){
    int dx=x-bound(x,x0,x1),dy=y-bound(y,y0,y1);
    return dx*dx+dy*dy;
}
static int page_distance(const struct PageRef *r,int x,int y,int s,int c){
    int dx=x<r->x0?r->x0-x:x>r->x1?r->x1-x:0,dy=y<r->y0?r->y0-y:y>r->y1?r->y1-y:0;
    int dz=r->oz-(building_eye_z);int dist=dx*dx+dy*dy+(dz>8?(dz-8)*(dz-8)/5:0);
    int mx=(r->x0+r->x1)/2-x,my=(r->y0+r->y1)/2-y;
    int ahead=(mx*s+my*c)>>12,side=(mx*c-my*s)>>12;
    int span=(r->x1-r->x0)+(r->y1-r->y0);
    // Keep pages touching the immediate street resident across a camera turn.
    if(dx*dx+dy*dy>24*24 && (abs(side)>ahead+span+12 || ahead< -span-8))dist+=16384;
    return dist;
}
static void request_buildings(int px,int py,int heading,int allow_near,int rx,int ry){
    if(!building_available || roster_reading || building_reading || loading_slot>=0 || run.stream==NORTH_READING)return;
    int id=region_id(rx,ry);
    if(id<0 || !building_starts[id].count)return;
    if(!region_valid || rx!=region_x || ry!=region_y){
        struct RegionEntry e=building_starts[id];
        unsigned sectors=e.count<REGION_READ_SECTORS?e.count:REGION_READ_SECTORS;
        if(start_building_read(&far_file,e.sector,sectors,region_pending)){
            requested_x=rx;requested_y=ry;read_page=-1;building_reading=1;
        }
        return;
    }
    if(!allow_near)return;
    int x=px>>6,y=py>>6,s=isin(heading),c=icos(heading);
    if(!run.on_foot){
        // Prioritize the view about half a second ahead at driving speed.
        x+=(run.speed*isin(run.heading)*12)>>18;
        y+=(run.speed*icos(run.heading)*12)>>18;
    }
    // A settled view keeps its pages while the camera moves within a small area.
    // A pending page read never marks the view settled.
    if(selection_set && selection_region==id && abs(x-selection_x)<4 && abs(y-selection_y)<4 &&
       abs(building_eye_z-selection_height)<3 && (((heading-selection_heading+128)&4095)<256))return;
    selection_set=0;
    const struct PageRef *refs=(const struct PageRef*)((unsigned char*)region_data+region_data[1]),*best=0;
    int best_d=128*128;
    for(unsigned i=0;i<region_data[2];i++){
        const struct PageRef *r=refs+i;
        if(!r->count || r->count>12)continue;
        int d=page_distance(r,x,y,s,c);
        if(d>=best_d)continue;
        int present=0;
        for(int j=0;j<BUILDING_SLOTS;j++)if(building_pages[j].valid && building_pages[j].ref.sector==r->sector){present=1;break;}
        if(!present){best=r;best_d=d;}
    }
    int slot=-1,worst=best_d+100+best_d/4;
    for(int j=0;j<BUILDING_SLOTS;j++){
        struct BuildingPage *p=building_pages+j;
        if(!p->valid){slot=j;break;}
        int d=page_distance(&p->ref,x,y,s,c);
        if(d>worst){worst=d;slot=j;}
    }
    if(!best || slot<0){
        selection_set=1;selection_region=id;selection_x=x;selection_y=y;
        selection_height=building_eye_z;selection_heading=heading;
        return;
    }
    if(best->count<=12 && start_building_read(&near_file,best->sector,best->count,page_input)){
        last_page_city_load=run.city_loads;pending_page=*best;read_page=slot;building_reading=1;
    }
}
