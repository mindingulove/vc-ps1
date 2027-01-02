/* Nine independent sector-aligned cells surround the current street position. */
struct CityFloor {short low,high;unsigned char blocked,pad;};
struct RouteNode {short x,y,z;unsigned char type,count;unsigned links[CITY_LINKS];};
struct RoadTri {short v[3][3];unsigned short material;};
struct CityCell {
    const struct RoadTri *road;
    const unsigned short *road_rows,*wall_rows;
    uint32_t *storage;
    struct Mesh mesh;
    struct MeshBounds *bounds;
    unsigned char *far_count;
    unsigned group_capacity;
    short ground_top[64];
    const struct CityFloor *floor;
    const struct RouteNode *nodes;
    int count,x,y,valid,coastal,retired,has_deck,has_lod,neon_start;
};
static struct CityCell city_cells[9];
static struct MeshBounds city_bounds[CITY_GROUP_STORAGE];
static unsigned char city_far_count[CITY_GROUP_STORAGE];
static int settled_x=0x7fff,settled_y=0x7fff;
/* City cells and buildings serialize CD reads. Upload pixels from this
 * shared buffer, then retain only the geometry and collision records. */
static uint32_t page_input[(CITY_SECTORS > 16 ? CITY_SECTORS : 16)*512];
static uint32_t city_pool[CITY_RESIDENT_BYTES/4];
struct Destination {const char *name;int x,y,heading,height;};
#include "destinations.h"
static int destination,travel_pending;
static CdlFILE city_file;
static int city_available,loading_x,loading_y,city_tex_slot;
static int city_id(int x,int y){
    unsigned col=x-CITY_XMIN,row=y-CITY_YMIN;
    return col<CITY_W && row<CITY_H?(int)(row*CITY_W+col):-1;
}
static int slot_at(int x,int y){
    unsigned row=y-CITY_YMIN;
    if(row>=CITY_H)return 0;
    int col=x%3;
    return city_row_slots[row][col<0?col+3:col];
}
static struct CityCell *cell_at(int x,int y){
    static struct CityCell *recent=city_cells;
    // The slot can be republished after travel, so validate its current coordinates.
    if(recent->valid && recent->x==x && recent->y==y)return recent;
    struct CityCell *c=city_cells+slot_at(x,y);
    if(!c->valid || c->x!=x || c->y!=y)return 0;
    recent=c;return c;
}
static int detailed(int x,int y){
    if(y< -38*UNIT || y>130*UNIT)return 0;
    if(y<45*UNIT)return x>=8*UNIT && x<60*UNIT;
    return run.stream==NORTH_READY && x>=12*UNIT && x<84*UNIT;
}
static int missing_ground_cell(int x,int y){
    if(detailed(x,y) || cell_at(x>>12,y>>12))return -1;
    int id=city_id(x>>12,y>>12);
    return id>=0 && city_index[id].count?id:-1;
}

// Sample the tyre footprint along the approach, including both sides of
// diagonal cell crossings. Request the first missing section in travel order.
static int next_ground_cell(int x,int y,int heading,int lead,int margin){
    int sn=isin(heading),cs=icos(heading);
    for(int step=0;;step+=8*UNIT){
        int travel=step<abs(lead)?step:abs(lead);
        if(lead<0)travel=-travel;
        int px=x+((travel*sn)>>12),py=y+((travel*cs)>>12);
        int id=missing_ground_cell(px,py);
        if(id>=0)return id;
        if(((px-margin)>>12)!=((px+margin)>>12) || ((py-margin)>>12)!=((py+margin)>>12)){
            for(int i=0;i<4;i++){
                id=missing_ground_cell(px+(i&1?margin:-margin),py+(i&2?margin:-margin));
                if(id>=0)return id;
            }
        }
        if(step>=abs(lead))return -1;
    }
}

static void city_init(void){
    for(int i=0;i<9;i++){
        struct CityCell *cell=city_cells+i;
        cell->storage=city_pool+city_storage_offset[i]/4;
        cell->bounds=city_bounds+city_group_offsets[i];
        cell->far_count=city_far_count+city_group_offsets[i];
        cell->group_capacity=city_group_offsets[i+1]-city_group_offsets[i];
    }
    city_available=CdSearchFile(&city_file,"\\CITY.BIN;1")!=0;
}
// Upper bounds for the camera ray. Include elevated decks and sloping coastal
// triangles that can supersede the sampled floor.
static void measure_ground_top(struct CityCell *cell){
    const unsigned short *rows=cell->road_rows,*indices=rows+129;
    for(int bin=0;bin<64;bin++){
        int top=-32768;
        int tile=(bin/8)*128+(bin%8)*4;
        for(int y=0;y<4;y++)for(int x=0;x<4;x++){
            const struct CityFloor *g=cell->floor+tile+32*y+x;
            if(g->high>top)top=g->high;
            if(g->low>top)top=g->low;
        }
        if(cell->coastal)for(int j=rows[65+bin];j<rows[bin+1];j++){
            const struct RoadTri *t=cell->road+indices[j];
            for(int k=0;k<3;k++)if(t->v[k][2]>top)top=t->v[k][2];
        }
        cell->ground_top[bin]=top;
    }
}
static int publish_cell(int slot,int x,int y){
    struct CityCell *c=city_cells+slot;
        unsigned baked=page_input[0]>>31,np=page_input[0]&0x7fffffffu,nf=page_input[1],nn=page_input[2];
        int id=city_id(x,y);
        if(id<0 || (page_input[3]&65535)!=(unsigned)id || (page_input[3]>>16)>nf)return 0;
        int neon_start=(int)(page_input[3]>>16)-1;
        unsigned valid_bytes=city_index[id].count*2048u;
        if(valid_bytes>sizeof(page_input) || np>COUNT(screen) || nf>valid_bytes/sizeof(struct Face) || nn>255)return 0;
        unsigned points=16+32+2048+6144,faces=points+8*np,nodes=(faces+sizeof(struct Face)*nf+3)&~3u;
        if(nodes+nn*sizeof(struct RouteNode)+2080>valid_bytes)return 0;
        unsigned char *d=(unsigned char*)page_input;
        RECT palette={512+16*slot,190,16,1},page={320+16*slot,192,16,64};
        uint32_t *wall=(uint32_t*)(d+nodes+nn*sizeof(struct RouteNode));
        unsigned road_offset=(unsigned)((unsigned char*)wall-d)+2080;
        if(road_offset+4>valid_bytes)return 0;
        unsigned count=*(uint32_t*)(d+road_offset);
        if(count>(valid_bytes-road_offset-4)/sizeof(struct RoadTri))return 0;
        unsigned rows=road_offset+4+count*sizeof(struct RoadTri);
        if(rows+258>valid_bytes)return 0;
        const unsigned short *row_index=(const unsigned short*)(d+rows);
        unsigned walls=rows+2u*(129+row_index[64]);
        if(walls+130>valid_bytes)return 0;
        const unsigned short *wall_index=(const unsigned short*)(d+walls);
        unsigned end=walls+2u*(65+wall_index[64]);
        if(end>valid_bytes || end-16-2*2080>city_storage_offset[slot+1]-city_storage_offset[slot])return 0;
        RECT wall_clut={512+16*slot,189,16,1},wall_page={832+16*slot,128,16,64};
        LoadImage(&palette,page_input+4);LoadImage(&page,page_input+12);
        LoadImage(&wall_clut,wall);LoadImage(&wall_page,wall+8);
        unsigned char *dst=(unsigned char*)c->storage;
        unsigned floor_start=16+2080;
        unsigned first_size=road_offset-2080-floor_start;
        __builtin_memcpy(dst,d+floor_start,first_size);
        __builtin_memcpy(dst+first_size,d+road_offset,end-road_offset);
        c->floor=(const struct CityFloor*)dst;
        c->mesh=(struct Mesh){(const struct Point*)(dst+points-floor_start),
                              (const struct Face*)(dst+faces-floor_start),np,nf};
        c->nodes=(const struct RouteNode*)(dst+nodes-floor_start);c->count=nn;
        c->road=(const struct RoadTri*)(dst+first_size+4);
        c->neon_start=neon_start;
        c->has_deck=0;
        for(unsigned i=0;i<count;i++)if(c->road[i].material>=260){c->has_deck=1;break;}
        c->coastal=count && c->road[count-1].material>=256;
        c->road_rows=(const unsigned short*)(dst+first_size+(rows-road_offset));
        c->wall_rows=(const unsigned short*)(dst+first_size+(walls-road_offset));
        unsigned groups=(nf+FACES_PER_GROUP-1)/FACES_PER_GROUP;
        unsigned metadata=groups*(sizeof(struct MeshBounds)+1)+sizeof(c->ground_top);
        c->has_lod=baked && groups<=c->group_capacity && metadata<=valid_bytes-end;
        if(c->has_lod){
            const unsigned char *src=d+valid_bytes-metadata;
            memcpy(c->bounds,src,groups*sizeof(struct MeshBounds));
            src+=groups*sizeof(struct MeshBounds);
            memcpy(c->far_count,src,groups);
            memcpy(c->ground_top,src+groups,sizeof(c->ground_top));
        }else{
            measure_groups(&c->mesh,c->bounds,c->group_capacity,0);
            measure_ground_top(c);
        }
        DrawSync(0); // page_input may be reused by the next CD request.
        c->retired=0;
        c->x=x;c->y=y;c->valid=1;run.city_loads++;return 1;
}
static int inflate_arrival(unsigned char*,unsigned,const unsigned char*,unsigned);
static uint32_t *city_compressed;
static void city_tick(int pause_requests,int px,int py,int heading,int preview,int ground_id){
    if(!city_available || run.stream==NORTH_READING)return;
    if(loading_slot>=0){
        int left=diag_sync(1,0);if(left>0)return;
        int slot=loading_slot;
        packet_limit=COUNT(packets);
        if(left<0){loading_slot=-1;return;}
        if(city_compressed){
            struct CityEntry e=city_index[city_id(loading_x,loading_y)];
            unsigned size=*city_compressed;
            if(size>e.stored*2048u-4){loading_slot=-1;return;}
            const unsigned char *source=(const unsigned char*)(city_compressed+1);
            if(city_compressed==page_input){
                // The CD read finishes in staging RAM. Borrow the GPU packet tail
                // only for the synchronous decode between frames.
                unsigned words=(size+3)/4;
                if(words>COUNT(command_arena.cd_words)){loading_slot=-1;return;}
                uint32_t *tail=command_arena.cd_words+COUNT(command_arena.cd_words)-words;
                fence_packet_write(tail,words*4);
                memcpy(tail,source,size);
                source=(const unsigned char*)tail;
            }
            if(!inflate_arrival((unsigned char*)page_input,e.count*2048u,source,size)){loading_slot=-1;return;}
        }
        loading_slot=-1;
        // Give visible buildings a CD read between neighboring terrain cells.
        if(publish_cell(slot,loading_x,loading_y) && cell_at(px>>12,py>>12) && !preview){
            int direction=heading+(!run.on_foot && run.speed<0?2048:0);
            int ahead_x=px+((isin(direction)*48*UNIT)>>12);
            int ahead_y=py+((icos(direction)*48*UNIT)>>12);
            int ahead_id=city_id(ahead_x>>12,ahead_y>>12);
            if(ahead_id<0 || !city_index[ahead_id].count || cell_at(ahead_x>>12,ahead_y>>12))return;
        }
    }
    if(pause_requests)return;
    int center_x=px>>12,center_y=py>>12;
    if(center_x==settled_x && center_y==settled_y)return;
    settled_x=settled_y=0x7fff;
    for(int i=0;i<9;i++){
        struct CityCell *cell=city_cells+i;
        int nearby=abs(cell->x-center_x)<=1 && abs(cell->y-center_y)<=1;
        if(cell->retired && nearby){
            // The slot still owns both its decoded mesh and its VRAM tiles.
            // A turn back across the boundary needs no seek or new upload.
            cell->retired=0;cell->valid=1;run.city_reuses++;
        }else if(cell->valid && !nearby){
            cell->retired=1;cell->valid=0;run.city_evictions++;
        }
    }
    // Queue adjoining ground before a wheel leaves the detailed corridor.
    static const signed char neighbors[9][2]={{0,0},{0,1},{0,-1},{1,0},{-1,0},{1,1},{-1,1},{1,-1},{-1,-1}};
    int best=0x7fffffff,x=0,y=0,id=-1;
    if(!preview && !run.on_foot && run.speed<0)heading+=2048;
    int aim_x=(px>>6)+(isin(heading)*48>>12),aim_y=(py>>6)+(icos(heading)*48>>12);
    for(int k=0;k<9;k++){
        int nx=center_x+neighbors[k][0],ny=center_y+neighbors[k][1],nid=city_id(nx,ny);
        if(nid<0 || !city_index[nid].count || cell_at(nx,ny))continue;
        int dx=nx*64+32-aim_x,dy=ny*64+32-aim_y;
        int score=k?dx*dx+dy*dy:-2;
        if(k && !preview && px>=nx*4096-3*UNIT && px<(nx+1)*4096+3*UNIT &&
           py>=ny*4096-3*UNIT && py<(ny+1)*4096+3*UNIT)score=-1;
        if(nid==ground_id)score=-3;
        if(score<best){best=score;x=nx;y=ny;id=nid;}
    }
    if(id>=0){
        int slot=slot_at(x,y);CdlLOC pos;
        struct CityEntry e=city_index[id];
        city_compressed=NULL;
        if(e.stored<e.count){
            city_compressed=(unsigned)(e.stored+e.count)<=COUNT(page_input)/512 ?
                page_input+COUNT(page_input)-e.stored*512u : page_input;
        }
        CdIntToPos(CdPosToInt(&city_file.pos)+e.sector,&pos);
        if(select_data_location("CITY.BIN",&pos) && diag_read(e.stored,city_compressed?city_compressed:page_input,CdlModeSpeed,1)){
            // The read targets staging memory. Keep the previous cell visible until publication.
            loading_slot=slot;loading_x=x;loading_y=y;
        }
        return;
    }
    settled_x=center_x;settled_y=center_y;
}
