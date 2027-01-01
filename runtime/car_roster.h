#include "car_index.h"
#include "car_lod_index.h"
struct TrafficLod {
    unsigned short np,nf,source[TRAFFIC_LOD_POINTS];
    struct Point points[TRAFFIC_LOD_POINTS];
    struct Face faces[TRAFFIC_LOD_FACES];
    struct Wheel wheels[4];
};
static struct TrafficLod traffic_lod[3];
static uint32_t roster_geometry[60*512];
static unsigned roster_words[3];
static struct Mesh roster_meshes[3];
static int ambient_request[3]={-1,-1,-1};
static unsigned ambient_sequence=4;
static int roster_requested=-1;
static unsigned char traffic_paint[3]={1,6,4};
static unsigned char paint_counter[COUNT(car_index)];
static CdlFILE roster_file;

// Packed point padding stores accumulated signed offsets so repair is lossless.
static int dent_imported(int owner,int cx,int cy,int cz,int dx,int dy,int depth,int previous){
    int id=roster_ids[owner];
    if(id<0)return 0;
    struct Mesh *mesh=roster_meshes+owner;
    struct Point *points=(struct Point*)mesh->points;
    int count=roster_wheels[id][0].count?roster_wheels[id][0].first:mesh->points_n;
    int changed=0;
    for(int i=0;i<count;i++){
        struct Point *p=points+i;
        int ox=(int8_t)(p->pad&255),oy=(int8_t)((uint16_t)p->pad>>8);
        int x=p->x-ox,y=p->y-oy;
        int nx=0,ny=0;
        if(depth){
            int a=x-cx,b=y-cy,c=p->z+roster_lift[id]-40-cz;
            int sq=a*a+b*b+c*c,r=70+depth*2;
            int fold=zone_shift(owner,x,y);
            if(sq>=r*r && !fold)continue;
            int d=root_int(sq),step=displacement(d,depth)-displacement(d,previous);
            nx=bound(ox+dx*step/4096,-42,42);ny=bound(oy+dy*step/4096,-42,42);
            if((fold<0 && ny>fold)||(fold>0 && ny<fold))ny=bound(fold,-100,100);
            fit_wheel_arch(owner,x,y,p->z,&nx,&ny);
        }
        changed+=nx!=ox || ny!=oy;
        p->x=x+nx;p->y=y+ny;p->pad=(uint8_t)nx|((uint8_t)ny<<8);
    }
    if(changed){
        struct TrafficLod *low=traffic_lod+owner;
        for(unsigned i=0;i<low->np;i++){
            struct Point *p=low->points+i;
            int offsets=points[low->source[i]].pad;
            p->x+=(int8_t)offsets-(int8_t)p->pad;
            p->y+=(int8_t)(offsets>>8)-(int8_t)(p->pad>>8);
            p->pad=offsets;
        }
    }
    return changed;
}

// A close car gets the next free read once the ground under the player is ready.
static int nearby_roster_request(int x,int y){
    int nearest=-1,best=45*UNIT*45*UNIT;
    for(int i=0;i<2;i++){
        int owner=traffic_models[i];
        const struct TrafficHull *car=traffic_hulls+i;
        if(ambient_request[owner]<0 || !car->active)continue;
        int dx=car->x-x,dy=car->y-y;
        if(abs(dx)>45*UNIT || abs(dy)>45*UNIT)continue;
        int distance=dx*dx+dy*dy;
        if(distance<best){best=distance;nearest=owner;}
    }
    return nearest;
}

static void load_roster_car(int nearby){
    static int pending_owner,pending_id,was_player;
    if(!roster_reading && (building_reading || loading_slot>=0 || arrival_requested>=0 ||
       requested_action>=0 || run.stream==NORTH_READING || map_open || clip_open))return;
    int owner=run.vehicle_model,id=roster_requested;
    if(roster_reading){owner=pending_owner;id=pending_id;}
    else if(id<0 && nearby>=0){owner=nearby;id=ambient_request[owner];}
    else if(id<0){
        for(int i=0;i<2;i++){
            owner=traffic_models[i];id=ambient_request[owner];
            if(id>=0)break;
        }
        if(id<0)return;
    }
    unsigned sectors=car_index[id].count;
    if(owner!=run.vehicle_model && sectors>20){ambient_request[owner]=-1;return;}
    unsigned words=sectors*512,start=0,total=0;
    for(int i=0;i<3;i++){if(i<owner)start+=roster_words[i];total+=roster_words[i];}
    if(!roster_file.size || total-roster_words[owner]+words>COUNT(roster_geometry)){
        if(owner==run.vehicle_model)roster_requested=-1;
        else ambient_request[owner]=-1;
        return;
    }
    if(!roster_reading){
        unsigned total_sectors=sectors+2+car_lod_index[id].extra;
        if(total_sectors<=sizeof(page_input)/2048 &&
           start_building_read(&roster_file,car_lod_index[id].sector,total_sectors,page_input)){
            pending_owner=owner;pending_id=id;was_player=owner==run.vehicle_model;
            roster_reading=1;
        }
        return;
    }
    int remaining=diag_sync(1,0);
    if(remaining>0)return;
    roster_reading=0;
    if(remaining<0 || (!was_player && ambient_request[owner]!=id) || was_player!=(owner==run.vehicle_model))return;
    unsigned np=page_input[0],nf=page_input[1];
    if(np>COUNT(screen) || 8+8*np+14*nf>sectors*2048)return;
    const unsigned short *lod=(const unsigned short*)(page_input+(sectors+2)*512);
    unsigned ln=lod[0],lf=lod[1];
    if(!ln || ln>TRAFFIC_LOD_POINTS || !lf || lf>TRAFFIC_LOD_FACES || 4+sizeof(struct Point)*ln+lf*sizeof(struct Face)>car_lod_index[id].extra*2048u)return;
    struct TrafficLod *low=traffic_lod+owner;
    const struct Point *shell=(const struct Point*)(lod+2);
    for(unsigned i=0;i<ln;i++)if((unsigned short)shell[i].pad>=np)return;
    low->np=ln;low->nf=lf;
    for(unsigned i=0;i<ln;i++){
        low->source[i]=shell[i].pad;
        low->points[i]=shell[i];
        low->points[i].pad=0;
    }
    memcpy(low->faces,shell+ln,lf*sizeof(struct Face));
    for(int k=0;k<4;k++){
        struct Wheel wheel=roster_wheels[id][k];
        int lo=0,hi=0;
        for(unsigned i=0;i<ln;i++)if(low->source[i]>=wheel.first && low->source[i]<wheel.first+wheel.count){
            if(!hi)lo=i;
            hi=i+1;
        }
        wheel.first=lo;wheel.count=hi-lo;low->wheels[k]=wheel;
    }
    memmove(roster_geometry+start+words,roster_geometry+start+roster_words[owner],(total-start-roster_words[owner])*4);
    roster_words[owner]=words;
    __builtin_memcpy(roster_geometry+start,page_input,sectors*2048);
    unsigned next=start+words;
    for(int i=owner+1;i<3;i++){
        if(roster_words[i]){
            roster_meshes[i].points=(struct Point*)(roster_geometry+next+2);
            roster_meshes[i].faces=(struct Face*)(roster_meshes[i].points+roster_meshes[i].points_n);
        }
        next+=roster_words[i];
    }
    struct Point *points=(struct Point*)(roster_geometry+start+2);
    roster_meshes[owner]=(struct Mesh){points,(struct Face*)(points+np),np,nf};
    struct Face *faces=(struct Face*)(points+np);
    RECT tile={64+64*owner,480,64,32};
    unsigned variant=paint_counter[id];
    paint_counter[id]=(variant+1)%paint_spans[id][1];
    const unsigned char *pair=paint_pairs[paint_spans[id][0]+variant];
    traffic_paint[owner]=pair[0];
    unsigned short *pixels=(unsigned short*)(page_input+words);
    for(int slot=0;slot<8;slot++){
        int channel=roster_tile_paints[id][slot];
        if(!channel)continue;
        const unsigned char *rgb=retail_palette[pair[channel-1]];
        for(int y=0;y<16;y++)for(int x=0;x<16;x++){
            unsigned short *pixel=pixels+(slot/4*16+y)*64+slot%4*16+x;
            unsigned color=*pixel;
            unsigned r=(color&31)*rgb[0]/255;
            unsigned g=((color>>5)&31)*rgb[1]/255;
            unsigned b=((color>>10)&31)*rgb[2]/255;
            *pixel=(color&32768)|r|(g<<5)|(b<<10);
        }
    }
    for(unsigned i=0;i<nf+lf;i++){
        struct Face *f=i<nf?faces+i:low->faces+(i-nf);
        if(f->tex==112)f->tex+=owner;
        unsigned char *uv=f->uv;
        if(f->tex==253 && uv[3]){
            const unsigned char *rgb=retail_palette[pair[uv[3]-1]];
            for(int k=0;k<3;k++)uv[k]=uv[k]*rgb[k]/255;
        }
    }
    LoadImage(&tile,page_input+words);DrawSync(0);
    crash_damage[owner]=(struct VehicleDamage){0};
    engine_hp[owner]=100;ignition_tick[owner]=blast_tick[owner]=0;
    roster_ids[owner]=id;ambient_request[owner]=-1;
    if(owner!=run.vehicle_model)return;
    set_vehicle_gears(id);
    roster_id=id;roster_requested=-1;
}
