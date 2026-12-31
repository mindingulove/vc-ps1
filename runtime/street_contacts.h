#include "posts.h"
#include "post_window.h"
static unsigned char fallen_posts[(COUNT(posts)+7)/8];
static unsigned char post_reverse[(COUNT(posts)+7)/8];
static struct {unsigned index,start;} tipping[16];
static unsigned next_tipping;
static int post_tilt(unsigned index){
    if(!(fallen_posts[index>>3]&(1<<(index&7))))return 0;
    int angle=1024;
    for(unsigned j=0;j<COUNT(tipping);j++){
        if(tipping[j].index!=index+1)continue;
        unsigned elapsed=run.frames-tipping[j].start;
        if(elapsed<12)angle=(elapsed+1)*(elapsed+1)*7;
    }
    return post_reverse[index>>3]&(1<<(index&7))?-angle:angle;
}
static unsigned short nearby_posts[POST_WINDOW_CAPACITY];
static unsigned nearby_post_count;
static void find_posts(int x,int y){
    static int last_x=-1000000,last_y;
    if(abs(x-last_x)<12*64 && abs(y-last_y)<12*64)return;
    last_x=x;last_y=y;nearby_post_count=0;
    unsigned lo=0,hi=COUNT(posts);
    while(lo<hi){
        unsigned mid=(lo+hi)/2;
        if(posts[mid].x<x-84*64)lo=mid+1;else hi=mid;
    }
    for(unsigned i=lo;i<COUNT(posts) && posts[i].x<=x+84*64;i++)
        if(abs(posts[i].y-y)<84*64)nearby_posts[nearby_post_count++]=i;
}
struct PedBody {int active,x,y,z,offset_x,offset_y,down_until,angle,damage;};
enum { STREET_PEDS=6 };
static struct PedBody ped_bodies[STREET_PEDS];
static int flee_steps[STREET_PEDS];
static struct HoodRide {int start,side,owner;} hood_rides[STREET_PEDS];
static struct PedBody *pedestrian_at(int x,int y,int height){
    for(int i=0;i<STREET_PEDS;i++){
        const struct PedBody *p=ped_bodies+i;
        int dx=x-p->x,dy=y-p->y;
        if(p->active && !p->down_until && abs(p->z-height)<80 && abs(dx)<35 && abs(dy)<35 && dx*dx+dy*dy<35*35)return ped_bodies+i;
    }
    return 0;
}
static void movable_contacts(int x,int y,int h){
    int s=isin(h),c=icos(h);
    find_posts(x,y);
    for(unsigned j=0;j<nearby_post_count;j++){
        unsigned i=nearby_posts[j];const struct Post *p=posts+i;
        if(fallen_posts[i>>3]&(1<<(i&7)))continue;
        int dx=p->x+p->bx-x,dy=p->y+p->by-y;
        if(abs(dx)>205 || abs(dy)>205 || abs(p->z+p->bz-(chassis_height-40))>90)continue;
        if(abs((dx*c-dy*s)>>12)>63+p->r || abs((dx*s+dy*c)>>12)>148+p->r)continue;
        // Retail object.dat column G uses 240 for lamps and 280 for signals.
        // Convert closing speed from 1/64 m per simulation step to impact impulse.
        int uproot=p->model<4?240:280;
        if(abs(run.speed)*1000/64<uproot){run.speed=0;continue;}
        fallen_posts[i>>3]|=1<<(i&7);
        if((c*p->c+s*p->s)*(run.speed<0?-1:1)<0)post_reverse[i>>3]|=1<<(i&7);
        tipping[next_tipping].index=i+1;tipping[next_tipping].start=run.frames;
        next_tipping=(next_tipping+1)%COUNT(tipping);
        run.hits++;run.solid_hits++;run.solid_kind=12;
        run.speed-=run.speed/4;
    }
    for(int i=0;i<STREET_PEDS;i++){
        struct PedBody *p=ped_bodies+i;
        int dx=p->x-x,dy=p->y-y;
        if(!p->active || p->damage>=100 || abs(dx)>220 || abs(dy)>220 || abs(p->z-(chassis_height-40))>90)continue;
        int side=(dx*c-dy*s)>>12,along=(dx*s+dy*c)>>12;
        if(p->down_until){
            // A tyre crossing a fallen actor is a separate run-over impact.
            if(!hood_rides[i].start && abs(run.speed)>=18 && abs(abs(side)-53)<22 && abs(abs(along)-90)<27)p->damage=100;
            continue;
        }
        int width=vehicle_half(run.vehicle_model,0),length=vehicle_half(run.vehicle_model,1);
        int sx=bound(abs(side)-width,0,220),sy=bound(abs(along)-length,0,220);
        if(sx*sx+sy*sy>=14*14)continue;
        if(abs(run.speed)>=12 && abs(side)<=width && along*(run.speed<0?-1:1)>length/2){
            p->damage=bound(p->damage+(abs(run.speed)>36?100:30),0,100);
            report_crime(p->damage==100?90:40);
            p->down_until=run.frames+50;
            if(run.speed>=24)hood_rides[i]=(struct HoodRide){run.frames,side,run.vehicle_model};
            p->angle=(h+(run.speed<0?2048:0))&4095;
            run.solid_kind=13;run.solid_hits++;run.speed-=run.speed/12;
            continue;
        }
        int push=(side<0?-1:1)*(width+15-abs(side));
        int ox=(c*push)>>12,oy=-(s*push>>12);
        p->offset_x+=ox;p->offset_y+=oy;p->x+=ox;p->y+=oy;
        run.solid_kind=13;run.solid_hits++;run.speed-=run.speed/8;
    }
}
