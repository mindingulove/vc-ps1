#include "fx_data.h"
struct Lamp {short x,y,z;unsigned char r,g,b;};
#include "daylight_data.h"
#include "city_lights.h"
static int minute_of_day=720,weather_index,clock_ticks,last_clock,street_shade=128,night;
static void clock_tick(int edge,int frame){
    int now=VSync(-1),dt=last_clock?bound(now-last_clock,0,8):0;
    last_clock=now;clock_ticks+=dt;
    if(edge&PAD_L2)minute_of_day=(minute_of_day+360)%1440;
    if(clock_ticks>=60){clock_ticks-=60;minute_of_day=(minute_of_day+1)%1440;}
    if(edge&PAD_L1)weather_index=(weather_index+1)%COUNT(daylight);
    int h=minute_of_day/60,frac=minute_of_day%60,channel[6];
    for(int i=0;i<6;i++)channel[i]=(daylight[weather_index][h][i]*(60-frac)+daylight[weather_index][(h+1)%24][i]*frac)/60;
    setRGB0(draw+frame,channel[0],channel[1],channel[2]);
    street_shade=bound(35+(channel[3]+channel[4]+channel[5])/4,50,140);
    night=h<6 || h>=19;
    run.clock_minute=minute_of_day;
}
// One DMA packet resets the texture window and submits the billboard.
struct FxSprite {uint32_t tag;POLY_FT4 quad;};
static void submit_sprite(struct FxSprite *packet,int bucket){
    packet->quad.tag=0xe2000000;
    setlen(packet,sizeof(POLY_FT4)/4);
    addPrim(depth_tag(bucket),packet);
}
static struct FxSprite fx_packets[96];
static int fx_count,visible_reverse,visible_damage,visible_signals;
static int fx_draw(struct Point point,int radius,int r,int g,int b){
    struct Screen s;
    project(&point,&s,1);
    if(s.depth<NEAR_PLANE || s.depth>=8192 || s.x< -32 || s.x>352 || s.y< -32 || s.y>272 || fx_count>=96)return 0;
    int w=bound(radius*170/s.depth,1,24);
    struct FxSprite *packet=fx_packets+fx_count++;
    POLY_FT4 *p=&packet->quad;
    int u=0,v=224;
    setPolyFT4(p);setSemiTrans(p,1);setRGB0(p,r,g,b);
    setXY4(p,s.x-w,s.y-w,s.x+w,s.y-w,s.x-w,s.y+w,s.x+w,s.y+w);
    setUV4(p,u,v,u+15,v,u,v+15,u+15,v+15);
    p->tpage=getTPage(0,1,0,256);p->clut=getClut(256,480);
    int bucket=bound(s.depth/4-4,1,BUCKETS/2-1);
    submit_sprite(packet,bucket);
    return 1;
}
struct Particle {struct {int x,y,z;} p;short vx,vy,vz;int life,age,smoke;};
static struct Particle particles[20];
static unsigned fx_seed=12345;
static int jitter(void){fx_seed=1664525*fx_seed+1013904223;return (fx_seed>>28)-8;}
static struct Particle *emit_fx(int smoke,int lx,int ly,int lz){
    static int slot;
    struct Particle *p=particles+slot;slot=(slot+1)%20;
    int s=isin(run.heading),c=icos(run.heading);
    p->p=(typeof(p->p)){run.x+((lx*c+ly*s)>>12),run.y+((ly*c-lx*s)>>12),chassis_height+lz};
    p->vx=jitter()/(smoke?4:1);p->vy=jitter()/(smoke?4:1);p->vz=smoke?3:6+abs(jitter());
    if(!smoke){p->vx*=2;p->vy*=2;}
    p->age=0;p->life=smoke?FX_RUBBER_SMOKE_TICKS:FX_SPARK_TICKS;p->smoke=smoke;
    return p;
}
static void wheel_scrape(void){
    static unsigned next_corner;
    unsigned missing=crash_damage[run.vehicle_model].missing;
    if(!missing || run.on_foot || abs(run.speed)<3 || (run.frames&1) || abs(run.body_roll)>=1024)return;
    int lean=isin(run.body_roll);
    for(unsigned n=0;n<4;n++){
        unsigned i=(next_corner+n)&3;
        if(!(missing&(1u<<i)))continue;
        const struct Wheel *w=contact_wheels+i;
        struct GroundSample ground=supports[i].surface;
        if(ground.kind!=ASPHALT && ground.kind!=SIDEWALK)continue;
        int axle=chassis_height+w->z+run.body_lift+
            (((roll_q12+lean)*w->x+pitch_q12*w->y)>>12);
        if(abs(axle-ground.height)>RADIUS+4)continue;
        struct Particle *p=emit_fx(0,w->x,w->y,ground.height+3-chassis_height);
        int side=w->x<0?-14:14,trail=run.speed>0?-20:20;
        int sn=isin(run.heading),cs=icos(run.heading);
        p->vx=p->vx/2+((side*cs+trail*sn)>>12);
        p->vy=p->vy/2+((trail*cs-side*sn)>>12);
        next_corner=i+1;
        break;
    }
}
// Project the original skid sprite onto strips swept by the two rear wheels.
struct SkidStrip {struct Point corners[4];int x,y,born;};
static struct SkidStrip tracks[48];
struct FlatStrip {DR_TPAGE mode;POLY_F4 quad;};
static struct FlatStrip track_packets[48];
static const struct Wheel *rear_track_wheel(int side);
static void draw_tracks(int slip,int now){
    static struct {int x,y,z;} previous[2][2];
    static int connected[2],next;
    int sn=isin(run.heading),cs=icos(run.heading),count=0;
    for(int side=0;side<2;side++){
        int idx=side*2;
        int surface=supports[idx].surface.kind;
        int mode=0;
        if(!run.on_foot && (run.wheel_mask&~crash_damage[run.vehicle_model].missing&(1<<idx))){
            if(surface==SAND || surface==GRASS)mode=abs(run.speed)>=2?surface:0;
            else if(slip)mode=ASPHALT;
        }
        if(!mode){connected[side]=0;continue;}
        const struct Wheel *wheel=rear_track_wheel(side);
        typeof(previous[0]) ends;
        for(int k=0;k<2;k++){
            int lx=wheel->x+(k?9:-9),ly=wheel->y;
            ends[k]=(typeof(ends[0])){run.x+((lx*cs+ly*sn)>>12),run.y+((ly*cs-lx*sn)>>12),supports[idx].surface.height+2};
        }
        if(connected[side]==mode && (ends[0].x!=previous[side][0].x || ends[0].y!=previous[side][0].y) && abs(ends[0].x-previous[side][0].x)<100 && abs(ends[0].y-previous[side][0].y)<100){
            struct SkidStrip *strip=tracks+next;
            strip->x=ends[0].x;strip->y=ends[0].y;strip->born=now;
            for(int k=0;k<4;k++){
                typeof(ends[0]) point=k<2?previous[side][k]:ends[k-2];
                strip->corners[k]=(struct Point){point.x-strip->x,point.y-strip->y,point.z,mode};
            }
            next=(next+1)%COUNT(tracks);
        }
        connected[side]=mode;previous[side][0]=ends[0];previous[side][1]=ends[1];
    }
    run.sand_ruts=run.grass_tracks=0;
    for(unsigned i=0;i<COUNT(tracks);i++){
        struct SkidStrip *strip=tracks+i;
        int age=now-strip->born;
        int surface=strip->corners[0].pad,lifetime=surface==GRASS?180:480;
        if(!strip->born || age>lifetime || abs(strip->x-cam_x)>32*UNIT || abs(strip->y-cam_y)>32*UNIT)continue;
        MATRIX m=world_view;
        for(int r=0;r<3;r++)
            m.t[r]=(m.m[r][0]*(strip->x-cam_x)+m.m[r][1]*(strip->y-cam_y)-m.m[r][2]*eye_height)>>12;
        configure_view(&m);
        struct Screen v[4];project(strip->corners,v,4);
        if(v[0].depth<NEAR_PLANE || v[1].depth<NEAR_PLANE || v[2].depth<NEAR_PLANE || v[3].depth<NEAR_PLANE)continue;
        run.sand_ruts+=surface==SAND;
        run.grass_tracks+=surface==GRASS;
        struct FlatStrip *pkt=track_packets+count++;POLY_F4 *q=&pkt->quad;
        int shade=bound(60*(lifetime-age)/lifetime,0,60);
        setPolyF4(q);setSemiTrans(q,1);if(surface==GRASS)setRGB0(q,shade/3,shade/6,shade/3);
        else if(surface==SAND)setRGB0(q,shade/4,shade/3,shade/2);
        else setRGB0(q,shade,shade,shade);
        setXY4(q,v[0].x,v[0].y,v[1].x,v[1].y,v[2].x,v[2].y,v[3].x,v[3].y);
        setDrawTPage(&pkt->mode,0,1,getTPage(0,2,0,0));
        int bucket=bound((v[0].depth+v[2].depth)/8-3,1,BUCKETS/2-1);
        addPrim(depth_tag(bucket),q);addPrim(depth_tag(bucket),&pkt->mode);
    }
    configure_view(&world_view);
    run.skid_segments=count;
}
static LINE_G2 spark_lines[COUNT(particles)];
static int draw_spark(struct Particle *p,unsigned slot,int fade){
    struct Point start={p->p.x-cam_x,p->p.y-cam_y,p->p.z-eye_height,0};
    struct Point ends[2]={start,start};
    ends[1].x-=p->vx;ends[1].y-=p->vy;ends[1].z-=p->vz;
    struct Screen v[2];project(ends,v,2);
    if(v[0].depth<NEAR_PLANE || v[1].depth<NEAR_PLANE || v[0].depth>=8192 ||
       v[0].x<0 || v[0].x>=320 || v[0].y<0 || v[0].y>=240)return 0;
    LINE_G2 *line=spark_lines+slot;
    setLineG2(line);setRGB0(line,2*fade-1,fade+fade/2,fade/2);
    setRGB1(line,fade,fade/3,0);
    setXY2(line,v[0].x,v[0].y,v[1].x,v[1].y);
    addPrim(depth_tag(bound(v[0].depth/4-3,1,BUCKETS/2-1)),line);
    return 1;
}
// An untextured, Gouraud-shaded puff. Use a half-additive blend to
// soften the edges without storing a smoke sprite or its palette.
static struct {DR_TPAGE mode;POLY_G4 poly;} smoke_packets[COUNT(particles)];
static int tyre_smoke(struct Particle *p,int slot){
    struct Point point={p->p.x-cam_x,p->p.y-cam_y,p->p.z-eye_height,0};
    struct Screen v;project(&point,&v,1);
    if(v.depth<NEAR_PLANE || v.x< -32 || v.x>352 || v.y< -32 || v.y>272)return 0;
    int w=bound((13+p->age)*170/v.depth,1,30),shade=bound(95-p->age,4,95);
    POLY_G4 *q=&smoke_packets[slot].poly;setPolyG4(q);setSemiTrans(q,1);
    setRGB0(q,shade/3,shade/3,shade/3);setRGB1(q,shade,shade,shade);
    setRGB2(q,shade/2,shade/2,shade/2);setRGB3(q,shade/4,shade/4,shade/4);
    if(p->smoke==2){
        setRGB0(q,shade/2,shade/3,shade/5);setRGB1(q,shade,shade*3/4,shade/2);
        setRGB2(q,shade/2,shade/3,shade/5);setRGB3(q,shade/3,shade/4,shade/6);
    }
    if(p->smoke==3){
        w=bound(w/2,1,12);
        setRGB0(q,shade/4,shade/3,shade/10);setRGB1(q,shade/2,shade*2/3,shade/5);
        setRGB2(q,shade/3,shade/2,shade/8);setRGB3(q,shade/6,shade/4,shade/12);
    }
    setXY4(q,v.x-w,v.y-w/3,v.x,v.y-w,v.x,v.y+w,v.x+w,v.y);
    int bucket=bound(v.depth/4,1,BUCKETS/2-1);
    DR_TPAGE *mode=&smoke_packets[slot].mode;setDrawTPage(mode,0,1,getTPage(0,0,0,0));
    addPrim(depth_tag(bucket),q);addPrim(depth_tag(bucket),mode);return 1;
}

// An additive fan shades the physical surface at the center and four edges.
// Sampling each edge lets headlights follow the approach to a raised bridge.
static struct {DR_TPAGE mode;POLY_G3 poly;} illumination[48];
static int illuminated;
static void light_patch(int x,int y,int z,int sn,int cs,int near,int far,int width,int r,int g,int b){
    if(illuminated+4>(int)COUNT(illumination))return;
    const int along[]={0,-near,0,far,0},side[]={0,0,width,0,-width};
    struct Point points[5];struct Screen v[5];
    for(int i=0;i<5;i++){
        int wx=x+((sn*along[i]+cs*side[i])>>12),wy=y+((cs*along[i]-sn*side[i])>>12);
        struct GroundSample floor=ground_query(wx,wy,1,z);
        if(!floor.kind || floor.kind==3 || abs(floor.height-z)>2*UNIT)return;
        points[i]=(struct Point){wx-cam_x,wy-cam_y,floor.height+4-eye_height,0};
    }
    project(points,v,5);
    for(int i=1;i<=4;i++){
        int j=i%4+1;
        if(v[0].depth<NEAR_PLANE || v[i].depth<NEAR_PLANE || v[j].depth<NEAR_PLANE)continue;
        typeof(illumination[0]) *p=illumination+illuminated++;
        POLY_G3 *q=&p->poly;setPolyG3(q);setSemiTrans(q,1);
        setXY3(q,v[0].x,v[0].y,v[i].x,v[i].y,v[j].x,v[j].y);
        setRGB0(q,r,g,b);setRGB1(q,0,0,0);setRGB2(q,0,0,0);
        int bucket=bound((v[0].depth+v[i].depth+v[j].depth)/12-12,1,BUCKETS/2-1);
        setDrawTPage(&p->mode,0,1,getTPage(0,1,0,0));
        addPrim(depth_tag(bucket),q);addPrim(depth_tag(bucket),&p->mode);
    }
}
static void headlight_beams(int owner,int x,int y,int z,int sn,int cs){
    for(int side=-1;side<=1;side+=2){
        if(owner>=0 && crash_damage[owner].lamps&(1u<<(side>0?3:1)))continue;
        int wx=x+((sn*380+cs*side*60)>>12),wy=y+((cs*380-sn*side*60)>>12);
        light_patch(wx,wy,z,sn,cs,244,530,145,62,59,44);
    }
}

static void street_fx(int buttons){
    static int last;static unsigned last_burst;
    int now=VSync(-1),dt=bound(now-last,1,6);last=now;fx_count=0;visible_signals=run.vehicle_lights=visible_reverse=0;
    int slip=tyres_skidding();
    draw_tracks(slip,now);
    if(!run.on_foot && !(run.frames&1)){
        for(int i=0;i<4;i+=2){
            if(!(run.wheel_mask&~crash_damage[run.vehicle_model].missing&(1<<i)))continue;
            if(supports[i].surface.kind==GRASS){
                if(slip){
                    struct Particle *clump=emit_fx(3,contact_wheels[i].x,contact_wheels[i].y,supports[i].surface.height+3-chassis_height);
                    clump->life=9;clump->vz=2;
                }
                continue;
            }
            int sand=supports[i].surface.kind==SAND;
            if(sand?abs(run.speed)>=4:slip)
                emit_fx(sand?2:1,contact_wheels[i].x,contact_wheels[i].y,supports[i].surface.height+3-chassis_height);
        }
    }
    wheel_scrape();
    if(impact_bursts!=last_burst){for(int i=0;i<10;i++)emit_fx(0,contact_x,contact_y,contact_z+6);last_burst=impact_bursts;}
    run.sand_dust=run.smoke_visible=run.sparks_visible=run.fx_visible=run.lamps_visible=0;
    MATRIX relative=world_view;
    relative.t[0]=relative.t[1]=relative.t[2]=0;
    configure_view(&relative);
    for(unsigned i=0;i<COUNT(particles);i++){
        struct Particle *p=particles+i;
        if(!p->life || p->age>=p->life)continue;
        int fade=128-p->age*120/p->life;
        if(p->smoke){
            int visible=tyre_smoke(p,i);
            run.smoke_visible+=visible;
            if(p->smoke==2)run.sand_dust+=visible;
        }
        else run.sparks_visible+=draw_spark(p,i,fade);
        p->age+=dt;p->p.x+=p->vx;p->p.y+=p->vy;p->p.z+=p->vz;
        if(!p->smoke)p->vz-=dt;
    }
    run.fx_visible=run.smoke_visible+run.sparks_visible;
    illuminated=0;
    if(night){
        if(engine_hp[run.vehicle_model])headlight_beams(run.vehicle_model,run.x,run.y,chassis_height-40,isin(run.heading),icos(run.heading));
        for(unsigned i=0;i<COUNT(traffic_hulls);i++){
            const struct TrafficHull *h=traffic_hulls+i;
            int owner=i<COUNT(traffic_models)?traffic_models[i]:-1;
            if(h->active && (owner<0 || engine_hp[owner]))headlight_beams(owner,h->x,h->y,h->z,h->s,h->c);
        }
    }
    unsigned lo=0,hi=COUNT(city_lamps);
    while(lo<hi){
        unsigned mid=(lo+hi)/2;
        if(city_lamps[mid].x*16<cam_x-128*UNIT)lo=mid+1;else hi=mid;
    }
    for(unsigned i=lo;i<COUNT(city_lamps);i++){
        const struct CityLamp *l=city_lamps+i;
        int x=l->x*16-cam_x,y=l->y*16-cam_y;
        if(x>128*UNIT)break;
        if(l->post<COUNT(posts) && (fallen_posts[l->post>>3]&(1<<(l->post&7))))continue;
        const struct LampStyle *style=lamp_styles+l->style;
        if(abs(x)>style->range*UNIT || abs(y)>style->range*UNIT || (style->mode==1 && !night))continue;
        if(style->mode>=4 && style->mode<=6 && (now&(16<<(style->mode-4))))continue;
        if(night && abs(x)<18*UNIT && abs(y)<18*UNIT && illuminated<44){
            int wx=l->x*16,wy=l->y*16;
            struct GroundSample floor=surface_at(wx,wy);
            if(floor.kind && l->z>floor.height+UNIT && l->z<floor.height+14*UNIT)
                light_patch(wx,wy,floor.height,0,4096,250,250,250,style->r/4,style->g/4,style->b/4);
        }
        run.lamps_visible+=fx_draw((struct Point){x,y,l->z-eye_height,0},
            style->radius,style->r/2,style->g/2,style->b/2);
    }
    configure_view(&world_view);
}

static int signal_phase(const struct Post *p,int ticks){
    int first=((p->c*2048+p->s*3547<0)!=(p->c*3547-p->s*2048<0));
    int ms=((unsigned)ticks*1000/60)&16383;
    if(first)return ms<5000?2:ms<6000?1:0;
    return ms<6000?0:ms<11000?2:ms<12000?1:0;
}

static void signal_lights(const struct Post *p,int ticks){
    int phase=signal_phase(p,ticks);
    const struct Point *bulb=signal_bulbs[p->model-4]+phase*2;
    for(int i=0;i<2;i++)
        visible_signals+=fx_draw(bulb[i],18,phase==2?8:128,phase==0?6:phase==1?78:128,8);
}

static void car_lights(int model,int facing,int braking,int reversing,int wheel_z){
    int rear=facing<0;
    if(!night && !(rear && (braking || reversing)))return;
    struct Point bulb=vehicle_bulbs[model][rear];
    if(roster_ids[model]>=0){
        bulb=roster_bulbs[roster_ids[model]][rear];
        if(!bulb.x && !bulb.y && !bulb.z)return;
    }else if(model)bulb.z+=wheel_z-vehicle_bulbs[model][2].z;
    for(int side=0;side<2;side++,bulb.x=-bulb.x){
        if(crash_damage[model].lamps&(1u<<((bulb.x>0?2:0)+!rear)))continue;
        if(night || braking){
            int radius=rear?(braking?14:9):18;
            run.vehicle_lights+=fx_draw(bulb,radius,rear?(braking?128:80):125,rear?6:120,rear?3:100);
        }
        if(rear && reversing){
            // These DFFs supply one tail cluster per side. The clear lens
            // sits inboard of the red lens on each cluster.
            struct Point clear=bulb;
            clear.x+=clear.x<0?12:-12;
            visible_reverse+=fx_draw(clear,15,128,128,120);
        }
    }
}
