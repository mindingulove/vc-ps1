#include <string.h>
struct Clip { const char *package,*name; unsigned sector; unsigned short frames,ticks; };
#include "clip_list.h"
static CdlFILE pose_file;
static int pose_available,clip_open,clip_index,loaded_clip=-1,playing_since,clip_request;
static uint32_t preview_buffer[(16*COUNT(pose_vertex)*6+2047)/2048*512];
struct StreetModel { const struct Point *points; const struct Face *faces; int np,nf; };
#include "street_actors.h"
// Player poses and deformed street actors are projected in separate draws.
static union {
    struct Point player[COUNT(pose_vertex)];
    struct Point street[COUNT(sentinel_near_poses[0])];
} actor_vertices;
#define preview_points actor_vertices.player
#define damaged_near actor_vertices.street
static int last_actor=-1;

static void clip_init(void){
    pose_available=CdSearchFile(&pose_file,"\\POSES.BIN;1")!=0;
    while(clip_index<(int)COUNT(clips)-1 && !clips[clip_index].frames)clip_index++;
}
static __attribute__((noinline)) void clip_input(int edge,int enabled){
    static unsigned char last_select,last_play;
    unsigned char select=preview_select_count,play=preview_play_count;
    edge &= ~(PAD_SELECT|PAD_CROSS);
    if(select!=last_select)edge|=PAD_SELECT;
    if(play!=last_play)edge|=PAD_CROSS;
    last_select=select;last_play=play;
    if(!enabled)return;
    if(edge&PAD_SELECT){clip_open=!clip_open;clip_request=0;}
    if(!clip_open)return;
    int dir=!!(edge&(PAD_RIGHT|PAD_DOWN))-!!(edge&(PAD_LEFT|PAD_UP));
    if(dir){
        int old=clip_index;
        do{
            clip_index=(clip_index+dir+(int)COUNT(clips))%(int)COUNT(clips);
        }while((edge&(PAD_UP|PAD_DOWN)) && !strcmp(clips[clip_index].package,clips[old].package));
        loaded_clip=-1;clip_request=0;
    }
    if(edge&PAD_CROSS)clip_request=1;
    const struct Clip *clip=clips+clip_index;
    if(!clip_request || roster_reading || building_reading || loading_slot>=0 || run.stream==NORTH_READING)return;
    clip_request=0;
    if(!pose_available || !clip->frames)return;
    unsigned sectors=(clip->frames*COUNT(preview_points)*6+2047)/2048;
    CdlLOC pos;CdIntToPos(CdPosToInt(&pose_file.pos)+clip->sector,&pos);
    if(select_data_location("POSES.BIN",&pos) && diag_read(sectors,preview_buffer,CdlModeSpeed,1) && diag_sync(0,0)==0){
        loaded_clip=clip_index;playing_since=VSync(-1);
    }
}
static const struct Point *clip_pose(void){
    if(!clip_open || loaded_clip!=clip_index){
        static struct PackedPosePoint decoded[POSE_TRACKS];
        static int cached=-1;
        unsigned block=pose_reference[foot_pose];
        const unsigned char *base=pose_data+pose_offsets[block];
        const struct PackedPosePoint *points=(const struct PackedPosePoint *)base;
        if(block!=(unsigned)foot_pose){
            if(cached!=foot_pose){
                unsigned char *delta=(unsigned char *)decoded;
                if(!inflate_arrival(delta,sizeof(decoded),pose_data+pose_offsets[foot_pose],
                                    pose_offsets[foot_pose+1]-pose_offsets[foot_pose]))return preview_points;
                for(unsigned i=0;i<sizeof(decoded);i++)delta[i]+=base[i];
                cached=foot_pose;
            }
            points=decoded;
        }
        for(unsigned i=0;i<COUNT(preview_points);i++){
            struct PackedPosePoint p=points[pose_vertex[i]];
            preview_points[i]=(struct Point){p.x,p.y,p.z,0};
        }
        return preview_points;
    }
    const struct Clip *clip=clips+clip_index;
    unsigned frame=((unsigned)(VSync(-1)-playing_since)%clip->ticks)*clip->frames/clip->ticks;
    const int16_t *src=(const int16_t *)preview_buffer+frame*3*COUNT(preview_points);
    for(unsigned i=0;i<COUNT(preview_points);i++,src+=3)
        preview_points[i]=(struct Point){src[0],src[1],src[2],0};
    return preview_points;
}
