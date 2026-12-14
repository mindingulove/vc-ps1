/* Northern geometry and contact data stream together. Its textures are resident. */
#include <psxcd.h>
#include "north_limits.h"
static int loading_slot=-1,building_reading,roster_reading;
static int select_data_location(const char *asset,const CdlLOC *pos);
#define NORTH_MESH_SIZE (NORTH_SIZE-7*8192)
static uint32_t north_buffer[((NORTH_MESH_SIZE+2047)/2048)*512];
static struct Mesh north_meshes[COUNT(north_bounds)];
static CdlFILE north_file;
static int north_available, north_retry;
enum { NORTH_IDLE, NORTH_READING, NORTH_READY=3 };


static void north_init(void){
    if (!CdInit()) boot_error("ERROR CD INIT");
    north_available= CdSearchFile(&north_file,"\\NORTH.BIN;1") && north_file.size==NORTH_MESH_SIZE;
    if (!north_available) boot_error("ERROR NORTH.BIN SIZE OR FILE");
}

static void north_tick(void){
    unsigned char *data=(unsigned char *)north_buffer;
    if(roster_reading || building_reading || loading_slot>=0 || !north_available || run.stream==NORTH_READY)return;
    if(run.stream==NORTH_IDLE){
        int x=run.on_foot?run.player_x:run.x,y=run.on_foot?run.player_y:run.y;
        int approach=(!run.on_foot && run.speed>0 && icos(run.heading)>2048)?-16:8;
        if(y<approach*UNIT || y>174*UNIT || abs(x)>140*UNIT || run.frames<north_retry)return;
        north_retry=run.frames+60;
        if(select_data_location("NORTH.BIN",&north_file.pos) &&
           diag_read((NORTH_MESH_SIZE+2047)/2048,north_buffer,CdlModeSpeed,3))
            run.stream=NORTH_READING;
    }else if(run.stream==NORTH_READING){
        int left=diag_sync(1,0);
        if(left>0)return;
        run.stream=NORTH_IDLE;
        if(left<0 || north_buffer[0]!=0x324e444f)return;
        size_t offset=4+NORTH_GRID_SIZE;
        for(int i=0;i<(int)COUNT(north_bounds);i++){
            if(offset+8>NORTH_MESH_SIZE)return;
            uint32_t *counts=(uint32_t *)(data+offset);
            unsigned np=counts[0],nf=counts[1];
            if(!np || np>NORTH_MAX_POINTS || nf>NORTH_FACES)return;
            offset+=8;
            struct Mesh *m=north_meshes+i;
            m->points=(const struct Point *)(data+offset);m->points_n=np;
            offset+=np*sizeof(*m->points);
            if(offset+nf*sizeof(*m->faces)>NORTH_MESH_SIZE)return;
            m->faces=(const struct Face *)(data+offset);m->faces_n=nf;
            offset=(offset+nf*sizeof(*m->faces)+3)&~3u;
        }
        if(offset!=NORTH_MESH_SIZE)return;
        run.stream=NORTH_READY;
    }
}
