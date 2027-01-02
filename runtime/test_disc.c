#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "libretro.h"
#include <math.h>

static int moving_fps_target(void){
    const char *value=getenv("VC_CHECK_MOVING_FPS");
    return value ? (!strcmp(value,"20") ? 20 : 23) : 0;
}

static enum retro_pixel_format format;
static const char *capture;
static unsigned frame;
static unsigned pressed,analog_device=RETRO_DEVICE_ANALOG,mouse_device=RETRO_DEVICE_MOUSE;
static int steer_x,stick_x,stick_y,mouse_x,mouse_y,mouse_right,mouse_left;
static int want_capture,inspect_frame,inspected_movies;
static const char *snapshot;
#include "game_state.h"
static void logger(enum retro_log_level level,const char *fmt,...) { va_list args; va_start(args,fmt); vfprintf(stderr,fmt,args); va_end(args); }
static bool env(unsigned cmd, void *data) {
    switch(cmd) {
    case RETRO_ENVIRONMENT_GET_VARIABLE:{
        struct retro_variable *option=data;
        if(!strcmp(option->key,"pcsx_rearmed_memcard1"))option->value="libretro";
        else if(!strcmp(option->key,"pcsx_rearmed_memcard2"))option->value="disabled";
        else if(!strcmp(option->key,"beetle_psx_cd_fastload"))option->value="2x(native)";
        else if(!strcmp(option->key,"beetle_psx_cd_access_method"))option->value="sync";
        else return false;
        return true;
    }
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:{
        const struct retro_controller_info *info=data;
        for(unsigned i=0;i<info[0].num_types;i++){
            const struct retro_controller_description *d=info[0].types+i;
            if(!d->desc)continue;
            if(!strcasecmp(d->desc,"analog") || !strcasecmp(d->desc,"DualShock"))analog_device=d->id;
            if(!strcasecmp(d->desc,"mouse"))mouse_device=d->id;
        }
        return true;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log=logger; return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = "build/disc"; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        format = *(enum retro_pixel_format *)data; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false; return true;
    default: return false;
    }
}
static void video(const void *data,unsigned w,unsigned h,size_t pitch) {
    if(data && inspect_frame && w>=320 && h>=200){
        const unsigned char *picture=data;
        unsigned bytes=format==RETRO_PIXEL_FORMAT_XRGB8888?4:2;
        // Some cores include horizontal overscan around the 320-pixel image.
        picture+=(w-320)/2*bytes;
        int different=0;
        for(unsigned x=48;x<288;x+=16){
            int rows=0;
            for(unsigned y=40;y<200;y+=4)
                rows+=memcmp(picture+y*pitch+bytes*x,picture+y*pitch+bytes*(x-16),16*bytes)!=0;
            different+=rows>1;
        }
        if(different<4){fprintf(stderr,"Repeated video strips in scene %d\n",inspect_frame);exit(1);}
        inspected_movies|=1<<(inspect_frame-1);inspect_frame=0;
    }
    if (!data || !want_capture) return;
    want_capture=0;
    FILE *out = fopen(snapshot ? snapshot : capture,"wb");
    snapshot=NULL;
    if (!out) exit(2);
    // Beetle includes 15 overscan pixels at either side of the 320x240
    // framebuffer. Screenshot checks use coordinates inside the framebuffer.
    if(w==350 && h==240){
        unsigned bytes=format==RETRO_PIXEL_FORMAT_XRGB8888?4:2;
        data=(const unsigned char *)data+15*bytes;
        w=320;
    }
    fprintf(out,"P6\n%u %u\n255\n",w,h);
    for (unsigned y=0;y<h;y++) {
        const uint16_t *row=(const uint16_t *)((const char *)data+y*pitch);
        for(unsigned x=0;x<w;x++){
            unsigned p=row[x];
            unsigned char rgb[3];
            if (format==RETRO_PIXEL_FORMAT_XRGB8888) {
                p=((const uint32_t *)row)[x];rgb[0]=p>>16;rgb[1]=p>>8;rgb[2]=p;
            } else {
                unsigned green=format==RETRO_PIXEL_FORMAT_RGB565?6:5;
                rgb[0]=(p>>(5+green)&31)*255/31;
                rgb[1]=(p>>5&((1<<green)-1))*255/((1<<green)-1);
                rgb[2]=(p&31)*255/31;
            }
            fwrite(rgb,1,3,out);
        }
    }
    fclose(out);
}
static FILE *sound_capture;
static int peak,measure_story,story_peak;
static size_t batch(const int16_t *s,size_t n){
    if(measure_story)for(size_t i=0;i<2*n;i++)if(abs(s[i])>story_peak)story_peak=abs(s[i]);
    if(sound_capture){
        for(size_t i=0;i<2*n;i++)if(abs(s[i])>peak)peak=abs(s[i]);
        fwrite(s,2*sizeof(*s),n,sound_capture);
    }
    return n;
}
static void sample(int16_t l,int16_t r){int16_t stereo[]={l,r};batch(stereo,1);}
static void poll(void){}
static int16_t input(unsigned port,unsigned dev,unsigned index,unsigned id){
    if(port==1 && dev==RETRO_DEVICE_MOUSE && id==RETRO_DEVICE_ID_MOUSE_LEFT)return mouse_left;
    if(port==1 && dev==RETRO_DEVICE_MOUSE && id==RETRO_DEVICE_ID_MOUSE_RIGHT)return mouse_right;
    if(port==1 && dev==RETRO_DEVICE_MOUSE && id==RETRO_DEVICE_ID_MOUSE_Y)return mouse_y;
    if(port==1 && dev==RETRO_DEVICE_MOUSE && id==RETRO_DEVICE_ID_MOUSE_X)return mouse_x;
    if(!port && dev==RETRO_DEVICE_ANALOG && index==RETRO_DEVICE_INDEX_ANALOG_LEFT)return id?0:steer_x;
    if(!port && dev==RETRO_DEVICE_ANALOG && index==RETRO_DEVICE_INDEX_ANALOG_RIGHT)return id?stick_y:stick_x;
    return port==0 && dev==RETRO_DEVICE_JOYPAD && id<16 && (pressed & (1u<<id)) ? 1 : 0;}
int main(int argc,char **argv){
    if(argc!=9)return 2;
    capture=argv[2];
    retro_set_environment(env);retro_set_video_refresh(video);
    retro_set_audio_sample(sample);retro_set_audio_sample_batch(batch);
    retro_set_input_poll(poll);retro_set_input_state(input);
    retro_init();
    struct retro_game_info game={.path=argv[1]};
    if(!retro_load_game(&game))return 1;
    int extras=getenv("VC_CURB_TEST") && !strcmp(getenv("VC_CURB_TEST"),"traffic-controls");
    int analog_skid=getenv("VC_CURB_TEST") && !strcmp(getenv("VC_CURB_TEST"),"analog-skid");
    const char *variant=getenv("VC_CURB_TEST");
    int slow_map=variant && !strcmp(variant,"slow-map-report");
    int aim_stick=variant && !strcmp(variant,"aim-strafe-stick");
    int aim_strafe=aim_stick || (variant && !strcmp(variant,"aim-strafe-pad"));
    retro_set_controller_port_device(0,(extras || aim_stick || analog_skid || (getenv("VC_CURB_TEST") && strstr(getenv("VC_CURB_TEST"),"j-turn")))?analog_device:RETRO_DEVICE_JOYPAD);
    if(extras || (getenv("VC_CURB_TEST") && !strcmp(getenv("VC_CURB_TEST"),"aim-target")))retro_set_controller_port_device(1,mouse_device);
    const unsigned address=strtoul(argv[3],NULL,16)&0x1fffff;
    unsigned end=strtoul(argv[4],NULL,16)&0x1fffff;
    struct retro_system_av_info av; retro_get_system_av_info(&av);
    unsigned char *ram=retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    unsigned finish_wheels=0;
    int last_stage=-1, braking=0, braked=0, start_speed=0, finish_crossings=0;
    int last_gameframe=-1,turning=0,finish_frame=0,reverse=0;
    struct State state={0};
    int supported=0,travel_min=0,travel_max=0,max_split=0;
    int clean_before_curb=1,post_contacts=0;
    int slow=variant && strcmp(variant,"slow")==0;
    int left=variant && strcmp(variant,"left")==0;
    int right=variant && strcmp(variant,"right")==0;
    int camera=variant && strcmp(variant,"camera")==0;
    int solid=variant && !strcmp(variant,"hotel")?1:
              variant && !strcmp(variant,"north-palm")?3:
              variant && !strcmp(variant,"south-palm")?4:0;
    int palm_cam=variant && !strcmp(variant,"palm-camera")?3:
                 variant && !strcmp(variant,"south-camera")?4:0;
    int contact_frame=0,contact_x=0,contact_y=0,max_advance=0;
    int min_boom=480, last_boom=480, shortened=0, cleared=0;
    int story_test=variant && !strcmp(variant,"mission-card");
    int movie_boot=variant && !strcmp(variant,"mission-movie");
    int opening_frames=0;
    int brawl=variant && !strcmp(variant,"campaign-brawl");
    int movies=variant && !strcmp(variant,"movie-inspection");
    int lawyer=variant && !strcmp(variant,"campaign-lawyer");
    unsigned scenes_seen=0;
    int booted=0,menu_ticks=0,empty_checked=0;
    for(frame=0;frame<(movies?18000:9000);frame++){
        retro_run();
        memcpy(&state,ram+address,sizeof(state));
        // Delay presentation to one frame per ten refreshes on this replay only.
        if(slow_map && state.frames>=3 && !state.map_active && frame%10!=0){
            unsigned tick=strtoul(getenv("VC_PRESENTATION_TICK"),NULL,16)&0x1fffff;
            memset(ram+tick,0,sizeof(unsigned));
        }
        if(state.title_active==1 && state.frames==0){
            menu_ticks++;
            if(variant && !strcmp(variant,"title-idle") && menu_ticks<1100){
                pressed=0;
                continue;
            }
            if(story_test && !booted && menu_ticks==2){snapshot="build/disc/title-menu.ppm";want_capture=1;}
            if(story_test && state.card_result<0 && !booted)empty_checked=1;
            int row=movie_boot?0:story_test?(booted || !empty_checked?2:0):1;
            if(menu_ticks%6==2)pressed=1u<<(state.title_row==row?RETRO_DEVICE_ID_JOYPAD_B:RETRO_DEVICE_ID_JOYPAD_DOWN);
            else pressed=0;
            continue;
        }
        if(variant && !strcmp(variant,"title-idle")){
            pressed=0;
            if(menu_ticks>=1100 && state.frames>=5){
                printf("Title idle survived %d VBlanks and reached Free Roam\n",menu_ticks);
                return 0;
            }
            if(frame>2000)return 1;
            continue;
        }
        if(movie_boot){
            pressed=0;
            if(state.story_movie==1){
                if(state.story_movie_frame>opening_frames)opening_frames=state.story_movie_frame;
                if(state.story_movie_frame==76)inspect_frame=1;
                measure_story=state.story_movie_frame>=160;
            }
            if(state.story_movie==2 && state.story_movie_frame>=2){
                printf("Opening played %d frames, image check %d, audio peak %d, next cutscene started\n",
                       opening_frames,inspected_movies,story_peak);
                return !(opening_frames>=559 && (inspected_movies&1) && story_peak>2000);
            }
            if(frame==8999){fprintf(stderr,"Opening stalled after %d frames\n",opening_frames);return 1;}
            continue;
        }
        if(movies && state.title_active==0){
            static int seeded;
            if(!seeded && state.frames>=4){
                *(unsigned *)(ram+(strtoul(getenv("VC_MOVIE_QUEUE"),NULL,16)&0x1fffff))=0x7ff;
                seeded=1;
            }
            pressed=0;
            if((state.story_movie_frame==24 || state.story_movie_frame==76 || state.story_movie_frame==127) && state.story_movie)inspect_frame=state.story_movie;
            if(state.story_movie_frame>=129 && state.story_movie)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(seeded && !state.story_movie && inspected_movies){
                printf("Checked decoded images in movie mask %03x\n",inspected_movies);
                return inspected_movies!=0x7ff;
            }
            continue;
        }
        measure_story=story_test && state.story_movie==1 && state.story_movie_frame>160;
        if((story_test || brawl || lawyer) && state.story_movie){
            if(state.story_movie==1){
                pressed=0;
                if(state.story_movie_frame==240){snapshot="build/disc/opening-story.ppm";want_capture=1;}
                if(state.story_movie_frame>=560)scenes_seen|=1;
                continue;
            }
            if(lawyer && state.story_movie==10 && state.story_movie_frame<100){
                if(state.story_movie_frame==96){snapshot="build/disc/jury-office.ppm";want_capture=1;}
                pressed=0;
                continue;
            }
            if(state.story_movie_frame>=10){
                scenes_seen|=1u<<(state.story_movie-1);
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;

            }else pressed=0;
            continue;
        }
        if(state.frames<1 || state.frames==last_gameframe)continue;
        if(story_test){
            static int last_step,seen;
            pressed=0;
            if(booted && state.frames>2){
                printf("Loaded story step %d, money %d, position %d %d\n",state.story_step,state.money,state.x,state.y);
                printf("Scenes %02x, dialogue peak %d, suit %d\n",scenes_seen,story_peak,state.story_suit);
                return !(state.story_step==7 && state.story_suit && scenes_seen==63 && story_peak>2000 && state.money==100 && abs(state.x+7588)<256 && abs(state.y+12794)<256);
            }
            if(!booted && state.frames>4 && state.story_step>0 && state.story_step<7){
                const int marks[][3]={{-6250,28710,7},{412,-84,83},{-6250,28710,7},{-7792,8985,-19},{-29642,-5447,-166},{-7588,-12794,-19}};
                int n=state.story_step-1;
                if(state.story_step!=last_step){last_step=state.story_step;seen++;}
                if(n==5 && state.story_passenger!=2)n=4;
                memcpy(ram+address,marks[n],2*sizeof(int));
                int z=marks[n][2]+40;
                memcpy(ram+(strtoul(getenv("VC_CHASSIS"),NULL,16)&0x1fffff),&z,4);
            }else if(!booted && state.story_step==7){
                if(seen!=6 || state.money!=100)return 1;
                pressed=1u<<(state.map_active?RETRO_DEVICE_ID_JOYPAD_A:RETRO_DEVICE_ID_JOYPAD_START);
                if(state.card_result<0){puts("Slot 1 write failed");return 1;}
                if(state.save_generation){
                    size_t bytes=retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
                    void *card=retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
                    if(!card || bytes!=128*1024)return 1;
                    unsigned char *image=malloc(bytes);if(!image)return 1;
                    memcpy(image,card,bytes);
                    retro_unload_game();retro_deinit();retro_init();
                    if(!retro_load_game(&game) || bytes!=retro_get_memory_size(RETRO_MEMORY_SAVE_RAM))return 1;
                    memcpy(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM),image,bytes);free(image);
                    ram=retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
                    booted=1;pressed=0;menu_ticks=0;last_gameframe=-1;
                    puts("Saved completed story route to slot 1; rebooting");
                    continue;
                }
            }
            last_gameframe=state.frames;
            if(state.frames>150)return 1;
            continue;
        }
        last_gameframe=state.frames;
        if(variant && !strcmp(variant,"safehouse")){
            struct State *live=(struct State *)(ram+address);
            static int attempt;
            pressed=0;
            if(state.frames<5)continue;
            if(++attempt>80)return 1;
            live->on_foot=1;live->player_x=-49712;live->player_y=126656;
            *(int *)(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff))=691;
            if(attempt==7 && state.safehouses_owned)return 1;
            if(attempt==8)live->money=1000;
            if(attempt%6==4)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_L3;
            if(state.save_generation){
                printf("Safehouse ownership mask %x, balance %d, card writes %d\n",state.safehouses_owned,state.money,state.save_generation);
                return !(state.money==0 && state.safehouses_owned==64);
            }
            continue;
        }
        if(variant && !strcmp(variant,"street-races")){
            static int course,balance=100000,ticks,paid;
            struct State *live=(struct State *)(ram+address);
            int point=*(int *)(ram+(strtoul(getenv("VC_RACE_POINT"),NULL,16)&0x1fffff));
            int selected=*(int *)(ram+(strtoul(getenv("VC_RACE_INDEX"),NULL,16)&0x1fffff));
            const int *gates=(int *)(ram+(strtoul(getenv("VC_RACE_GATES"),NULL,16)&0x1fffff));
            const int starts[]={0,24,50,79,126,175};
            const int fees[]={100,500,1000,2000,5000,10000};
            if(state.frames<5)continue;
            pressed=0;
            if(point<0 && paid){
                balance+=3*fees[course];
                if(state.money!=balance)return 1;
                paid=0;
                if(++course==6){printf("Completed six courses, balance %d\n",balance);return 0;}
            }
            if(point<0){
                live->on_foot=1;live->player_x=-75960;live->player_y=28587;
                *(int *)(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff))=-251;
                if(!course)live->money=balance;
                if(++ticks%9==3)pressed=1u<<(selected==course?RETRO_DEVICE_ID_JOYPAD_L3:RETRO_DEVICE_ID_JOYPAD_R3);
            }else{
                if(state.money!=balance-fees[course])return 1;
                paid=1;
                const int *gate=gates+3*(starts[course]+point);
                live->on_foot=0;live->speed=0;live->x=gate[0];live->y=gate[1];
                *(int *)(ram+(strtoul(getenv("VC_CHASSIS"),NULL,16)&0x1fffff))=gate[2]+40;
            }
            continue;
        }
        if(variant && !strcmp(variant,"campaign-cortez")){
            static int last_step, ticks, retry;
            struct State *live=(struct State *)(ram+address);
            int *ped=(int *)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff))+9;
            int *floor=(int *)(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff));
            const int marks[][3]={{-29500,-5458,-168},{16649,83571,83},{16515,83539,88},
                {7075,109139,39},{-29500,-5458,-168},{-14402,21803,-18},{-14402,21803,-18},
                {-14402,21803,-18},{-29546,-5467,-168}};
            if(state.frames<5)continue;
            if(!state.story_step){live->story_step=24;continue;}
            int step=state.story_step;
            if(step==33){
                printf("Cortez payouts %d, courier escape retry %d\n",state.money,retry);
                return !(state.money==750 && retry==2);
            }
            if(step<24 || step>32)return 1;
            if(step!=last_step){last_step=step;ticks=0;}
            if(++ticks>180){printf("Cortez objective stalled at %d\n",step);return 1;}
            const int *point=marks[step-24];
            live->player_x=point[0];live->player_y=point[1];*floor=point[2];live->on_foot=1;
            if(step==26 || step==30){
                if(step==30 && !retry && ped[0]){live->player_x+=100*64;retry=1;}
                else if(ticks>8 && ped[0])ped[8]=100;
            }
            if(step==27){
                if(ticks==1 && state.wanted<2)return 1;
                if(ticks>8){live->on_foot=0;live->x=point[0];live->y=point[1];live->speed=0;
                    *(int *)(ram+(strtoul(getenv("VC_CHASSIS"),NULL,16)&0x1fffff))=point[2]+40;}
            }
            if(step==28 && retry==1)retry=2;
            if(step==31){live->player_x=state.passenger_x;live->player_y=state.passenger_y;*floor=state.passenger_z;}
            continue;
        }
        if(lawyer){
            struct State *live=(struct State *)(ram+address);
            static int last,ticks,failed;
            const int marks[][3]={{-6250,28710,7},{-1751,15513,-19},{20464,95539,250},
                {-6250,28710,7},{-7760,8953,-19},{5270,61491,109},
                {4483,62291,141},{6115,62124,141},{6115,62380,141}};
            int *ped=(int *)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff))+9;
            int *ids=(int *)(ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff));
            int *hp=(int *)(ram+(strtoul(getenv("VC_ENGINE"),NULL,16)&0x1fffff));
            int *hull=(int *)(ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff));
            pressed=0;
            if(state.frames<5)continue;
            if(!state.story_step){live->story_step=15;continue;}
            int step=state.story_step;
            if(step==24){printf("Jury Fury and Riot payout %d, scenes %x, retry %d\n",state.money,scenes_seen,failed);return !(state.money==1400 && scenes_seen==0x600 && failed==2 && state.story_suit==2);}
            if(step<15 || step>23)return 1;
            if(last!=step){last=step;ticks=0;}
            if(++ticks>170){printf("Lawyer mission stalled at %d, ids %d %d %d\n",step,ids[0],ids[1],ids[2]);return 1;}
            const int *point=marks[step-15];
            live->on_foot=1;live->player_x=point[0]-140;live->player_y=point[1];
            *(int *)(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff))=point[2];
            if(step==15 && failed==1)failed=2;
            if(step==16 && !failed && ticks>8 && ped[0]){ped[8]=100;failed=1;}
            else if(step==20 && ticks>6 && ped[0]){ped[8]=25;ped[-1]=25;}
            else if(step==16 || step==17 || step>=21){
                int wanted=step==16?41:step==17?5:65;
                if(hull[0] && abs(hull[1]-point[0])<128 && ticks>8 && ids[1]==wanted){
                    if(step==16 && hp[1]==100){
                        live->player_x=hull[1];live->player_y=hull[2]-80;live->player_heading=0;
                        if(ticks%10==0)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_A;
                    }else hp[1]=step>=21?0:60;
                }
            }
            continue;
        }
        if(brawl){
            static int previous,waiting;
            struct State *live=(struct State *)(ram+address);
            int *chassis=(int *)(ram+(strtoul(getenv("VC_CHASSIS"),NULL,16)&0x1fffff));
            int *floor=(int *)(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff));
            const int marks[][3]={{-6250,28710,7},{17558,76652,45},{13852,44774,-6},
                {13852,44774,-6},{13852,44774,-6},{13737,39680,58},{-17303,-13280,45},{412,-84,83}};
            pressed=0;
            if(state.frames<6)continue;
            if(!state.story_step){live->story_step=7;continue;}
            if(previous!=state.story_step){previous=state.story_step;waiting=0;}
            if(++waiting>110){printf("Brawl stalled at step %d, car %d, target %d, foot %d\n",previous,state.vehicle_model,state.lance_car,state.on_foot);return 1;}
            if(previous==15){printf("Back Alley Brawl payout %d, cutscene mask %x\n",state.money,scenes_seen);return !(state.money==200 && scenes_seen==0x1c0);}
            if(previous<7 || previous>14)return 1;
            const int *mark=marks[previous-7];
            if(previous>=8 && previous<=12 && (previous!=12 || state.on_foot)){
                live->on_foot=1;live->player_x=mark[0]+(previous==12?66:0);live->player_y=mark[1];*floor=mark[2];
            }else {live->x=mark[0];live->y=mark[1];*chassis=mark[2]+40;}
            if(previous==10){
                int *chef=(int *)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff))+9;
                if(waiting>8 && chef[0])chef[8]=100;
            }
            if(previous==14 && waiting<88){
                // Capture the return drive after the Ocean Drive frontage loads.
                live->x=-19*64;live->y=-180*64;live->heading=100;
                live->orbit_yaw=-1350;live->orbit_pitch=45;
                if(waiting==80){snapshot="build/disc/brawl-return.ppm";want_capture=1;}
            }
            if(previous==12 && waiting%8==6 && state.on_foot)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            continue;
        }
        if(variant && !strcmp(variant,"wheel-scrape")){
            static int visible;
            unsigned missing=1;
            if(state.frames==4){
                unsigned offset=strtoul(getenv("VC_CRASH_DAMAGE"),NULL,16)&0x1fffff;
                memcpy(ram+offset+sizeof(short)*12+sizeof(unsigned),&missing,sizeof(missing));
            }
            if(state.frames<18 && state.sparks_visible)return 1;
            pressed=state.frames>=18?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(state.frames>20 && state.sparks_visible)visible++;
            if(state.frames==48){
                printf("Missing rear wheel: %d moving frames with sparks, %d collisions\n",visible,state.solid_hits);
                return visible<8 || state.solid_hits!=0;
            }
            continue;
        }
        if(variant && (!strcmp(variant,"police-audio") || !strcmp(variant,"ambulance-audio") || !strcmp(variant,"roster-dent") || !strcmp(variant,"wheel-loss"))){
            int severe=!strcmp(variant,"wheel-loss");
            int desired=(severe || !strcmp(variant,"roster-dent"))?5:!strcmp(variant,"police-audio")?25:15,id;
            int request=strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff;
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames==4)memcpy(ram+request,&desired,4);
            if(state.frames>180)return 1;
            if(id!=desired)continue;
            static int elapsed;
            elapsed++;
            if(desired==5){
                if(elapsed==3 || (severe && elapsed==35)){
                    int pose[]={25*64,8*64,severe?2800:3072,severe?86:44};
                    memcpy(ram+address,pose,sizeof(pose));
                }
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(state.solid_hits && state.dented && state.vehicle_health<100){
                    if(getenv("VC_CRASH_DAMAGE")){
                        struct {short corner[4][3];unsigned lamps,missing;} damage;
                        memcpy(&damage,ram+(strtoul(getenv("VC_CRASH_DAMAGE"),NULL,16)&0x1fffff),sizeof(damage));
                        int mount=0;
                        for(int i=0;i<4;i++)mount+=abs(damage.corner[i][1]);
                        printf("Wheel mount displacement %d, broken lamp mask %u\n",mount,damage.lamps);
                        printf("Detached wheel mask %u, ground contact mask %d\n",damage.missing,state.wheel_mask);
                        if(severe && elapsed<35){
                            if(damage.missing)return 1;
                            continue;
                        }
                        if(severe && !damage.missing && elapsed<=40)continue;
                        if(severe && damage.missing && (state.wheel_mask&damage.missing))continue;
                        if(severe!=!!damage.missing)return 1;
                        if(!mount || !damage.lamps || damage.lamps==15)return 1;
                    }
                    printf("Sentinel collision %d, %d body vertex changes, health %d\n",state.solid_kind,state.dented,state.vehicle_health);
                    return 0;
                }
            }else{
                static int idle_peak;
                if(elapsed==5){peak=0;sound_capture=tmpfile();if(!sound_capture)return 1;}
                if(elapsed==20){idle_peak=peak;peak=0;}
                pressed=elapsed==20 || elapsed==21?1u<<RETRO_DEVICE_ID_JOYPAD_L3:0;
                if(elapsed==40){
                    int siren;memcpy(&siren,ram+(strtoul(getenv("VC_SIREN"),NULL,16)&0x1fffff),sizeof(siren));
                    printf("Vehicle %d engine mix peak %d, siren engaged %d, siren mix peak %d\n",id,idle_peak,siren,peak);
                    fclose(sound_capture);return !(idle_peak>50 && siren && peak>50);
                }
            }
            continue;
        }
        if(variant && (!strcmp(variant,"mule-speed") || !strcmp(variant,"infernus-speed"))){
            int desired=!strcmp(variant,"mule-speed")?13:10,id;
            int request=strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff;
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames==4)memcpy(ram+request,&desired,4);
            if(state.frames>200)return 1;
            if(id!=desired)continue;
            static int elapsed,first20,top,x,y,h;
            if(!elapsed){x=state.x;y=state.y;h=state.heading;}
            // Repeat the same flat road segment so collisions cannot cap speed.
            memcpy(ram+address,&x,4);memcpy(ram+address+4,&y,4);memcpy(ram+address+8,&h,4);
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(state.speed>top)top=state.speed;
            if(state.speed>=20 && !first20)first20=elapsed;
            if(++elapsed==125){
                printf("Vehicle %d reached 20 in %d updates, peak %d distance units/update\n",id,first20,top);
                return !first20 || (desired==10?top!=65:top!=38);
            }
            continue;
        }
        if(variant && (!strcmp(variant,"mall-sidewalk374") || !strcmp(variant,"mall-sign374"))){
            int toward_sign=!strcmp(variant,"mall-sign374");
            int f=state.frames;
            if(f==6){
                int pose[]={-305*64,(toward_sign?371:367)*64,560,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=f>=90?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(f==160 || (f>90 && state.x>-296*64)){
                printf("Mall sidewalk X %.2f Y %.2f, hits %d kind %d\n",state.x/64.,state.y/64.,state.solid_hits,state.solid_kind);
                if(toward_sign)return state.solid_kind!=5 || !state.solid_hits || abs(state.x+302*64)>64;
                return state.x<=-298*64 || state.solid_hits;
            }
            continue;
        }
        if(variant && !strcmp(variant,"grass-turn371")){
            int van=13,id;
            unsigned request=strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff;
            if(state.frames==4)memcpy(ram+request,&van,4);
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames>300)return 1;
            if(id!=van)continue;
            static int t,turning,peak;
            if(t==0){
                int pose[]={-298*64,355*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(t==85){
                int speed=50;
                memcpy(ram+address+offsetof(struct State,speed),&speed,4);
            }
            pressed=t>=85?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(state.y>=368*64)turning=1;
            if(turning)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_LEFT;
            if(abs(state.body_roll)>peak)peak=abs(state.body_roll);
            if(++t==165){
                printf("Grass turn reached %.2f %.2f, peak roll %.1f degrees\n",state.x/64.,state.y/64.,peak*360./4096);
                return !turning || state.y<370*64 || peak>=210;
            }
            continue;
        }
        if(variant && !strncmp(variant,"power-corner-",13)){
            static int start,origin[2],rear_ticks,front_ticks,peak,settled;
            int model=!strcmp(variant+13,"fwd")?2:!strcmp(variant+13,"rwd")?5:!strcmp(variant+13,"infernus")?10:0;
            if(state.frames==4)*(int *)(ram+(strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff))=model;
            int id=*(int *)(ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff));
            if(id!=model)continue;
            if(state.frames<5)continue;
            if(!start){
                start=state.frames;
                memcpy(origin,ram+address,sizeof(origin));
                ((struct State *)(ram+address))->speed=48;
            }
            // Hold clear asphalt under the car while leaving heading and velocity live.
            memcpy(ram+address,origin,sizeof(origin));
            int t=state.frames-start;
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(t<16)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            if(t<=20){
                if(state.sliding_wheels&10)front_ticks++;
                if((state.sliding_wheels&5) && state.side_velocity< -256)rear_ticks++;
                if(-state.side_velocity>peak)peak=-state.side_velocity;
            }
            if(t>=45 && abs(state.side_velocity)<256)settled=1;
            if(t>=60){
                printf("Powered corner model %d: %d front-slip, %d rear-slip ticks, peak outward speed %.2f, recovered %d\n",model,front_ticks,rear_ticks,peak/256.,settled);
                if(!settled || front_ticks<4)return 1;
                if(model==2)return rear_ticks>2 || peak>2*256;
                if(model==5 || model==10)return rear_ticks<4 || peak<6*256;
                return peak>9*256;
            }
            continue;
        }
        int van_test=-1;
        const char *van_turns[]={"pony-turn","moonbeam-turn","rumpo-turn","burrito-turn","mule-turn-left"};
        const int van_ids[]={12,17,36,64,13};
        if(variant)for(unsigned i=0;i<sizeof(van_ids)/sizeof(*van_ids);i++){
            if(!strcmp(variant,van_turns[i]))van_test=van_ids[i];
        }
        if(variant && (van_test>=0 || !strcmp(variant,"tall-turn") || !strcmp(variant,"low-turn") || !strcmp(variant,"moderate-turn") || !strcmp(variant,"washington-turn"))){
            int moderate=!strcmp(variant,"moderate-turn");
            int tall=moderate || !strcmp(variant,"tall-turn"),desired=van_test>=0?van_test:tall?13:!strcmp(variant,"washington-turn")?20:10,id;
            unsigned request=strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff;
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames==4)memcpy(ram+request,&desired,4);
            if(state.frames>180)return 1;
            if(id!=desired)continue;
            static int t,peak,min_wheels=4,origin[3];
            if(!t){
                memcpy(origin,ram+address,sizeof(origin));
                int speed=moderate?15:desired==20?55:30;memcpy(ram+address+offsetof(struct State,speed),&speed,4);
            }
            pressed=(1u<<(van_test>=0?RETRO_DEVICE_ID_JOYPAD_LEFT:RETRO_DEVICE_ID_JOYPAD_RIGHT))|(1u<<RETRO_DEVICE_ID_JOYPAD_B);
            // Repeat the same clear pavement with body and steering state intact.
            memcpy(ram+address,origin,sizeof(origin));
            if(moderate && state.speed>=15)pressed&=~(1u<<RETRO_DEVICE_ID_JOYPAD_B);
            if(abs(state.body_roll)>peak)peak=abs(state.body_roll);
            if(t && state.grounded<min_wheels)min_wheels=state.grounded;
            if(++t==65){
                printf("Vehicle %d peak roll %.1f degrees, minimum %d grounded wheels, final angle %.1f degrees\n",
                    id,peak*360./4096,min_wheels,state.body_roll*360./4096);
                if(moderate)return peak>=96 || min_wheels<4;
                return peak<4 || peak>=96 || min_wheels<4;
            }
            continue;
        }
        if(variant && !strcmp(variant,"incoming-traffic")){
            int actor[6];memcpy(actor,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff),sizeof(actor));
            static int y0,prev_y,stopped,max_stopped,stop_y;
            if(state.frames==20){
                if(!actor[0])return 1;
                y0=actor[2];
                int pose[]={actor[1]+64,actor[2]+8*64,1024,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(state.frames>20 && state.frames<105){
                if(!actor[0])continue;
                if(actor[2]>=state.y){printf("Actor crossed %d active %d y %d player %d\n",state.frames,actor[0],actor[2],state.y);return 1;}
                stopped=prev_y==actor[2]?stopped+1:0;
                if(stopped>max_stopped)max_stopped=stopped;
                prev_y=actor[2];
            }
            if(state.frames==105){
                if(max_stopped<20 || actor[2]-y0<100){printf("Stopped %d advance %d player %d actor %d\n",max_stopped,actor[2]-y0,state.y,actor[2]);return 1;}
                stop_y=actor[2];int x=state.x-10*64;memcpy(ram+address,&x,4);
            }
            if(state.frames==130){printf("Incoming traffic stopped for %d frames and resumed %.2f m after clearance\n",max_stopped,(actor[2]-stop_y)/64.);return actor[2]<=stop_y+64;}
            continue;
        }
        if(variant && !strcmp(variant,"roster-wheels")){
            int id;memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            pressed=id<2 && state.frames%8==4?1u<<RETRO_DEVICE_ID_JOYPAD_L3:0;
            if(id==2){
                static int t;
                int yaw=1100,phase=t<10?0:330;
                memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,4);
                memcpy(ram+address+offsetof(struct State,front_roll),&phase,4);
                memcpy(ram+address+offsetof(struct State,rear_roll),&phase,4);
                if(t==8 || t==18){snapshot=t==8?"build/disc/stinger-wheel-a.ppm":"build/disc/stinger-wheel-b.ppm";want_capture=1;}
                if(t>20)return 0;
                t++;
            }
            if(state.frames>140)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"trainer-menu")){
            unsigned menu_addr=strtoul(getenv("VC_TRAINER"),NULL,16)&0x1fffff;
            unsigned ids_addr=strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff;
            unsigned hp_addr=strtoul(getenv("VC_ENGINE"),NULL,16)&0x1fffff;
            int menu,id,hp;memcpy(&menu,ram+menu_addr,4);memcpy(&id,ram+ids_addr,4);memcpy(&hp,ram+hp_addr,4);
            int f=state.frames;
            pressed=0;
            if((f>=5 && f<=6) || (f>=47 && f<=48))pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_L)|(1u<<RETRO_DEVICE_ID_JOYPAD_START);
            if((f>=8 && f<=9) || (f>=14 && f<=15) || (f>=53 && f<=54) || (f>=59 && f<=60) || (f>=65 && f<=66))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(f>=10 && f<=11)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            if(f==12){if(menu!=2)return 1;snapshot="build/disc/trainer-cars.ppm";want_capture=1;}
            if(f==44){if(menu || id!=76){printf("Spawn result menu %d id %d\n",menu,id);return 1;}int low=17;memcpy(ram+hp_addr,&low,4);}
            if((f>=50 && f<=51) || (f>=56 && f<=57) || (f>=62 && f<=63))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_DOWN;
            if(f==70){
                int police,god;memcpy(&police,ram+(strtoul(getenv("VC_NOPOLICE"),NULL,16)&0x1fffff),4);
                memcpy(&god,ram+(strtoul(getenv("VC_GOD"),NULL,16)&0x1fffff),4);
                printf("Trainer spawned Blista Compact from page 2, health %d, police disabled %d, god mode %d\n",hp,police,god);
                return !(hp==100 && police && god);
            }
            continue;
        }
        if(variant && !strcmp(variant,"hood-view")){
            int model=1,id;
            if(state.frames==4)memcpy(ram+(strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff),&model,4);
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(id==model){
                static int count;
                int yaw=1800;
                memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,4);
                if(++count==6){snapshot="build/disc/hood-front.ppm";want_capture=1;}
                if(count==9)return 0;
            }
            if(state.frames>100)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"roster-closeup")){
            static int last=-1,captured;
            int id;memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            int yaw=1200;
            memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,4);
            if(id!=last){captured=0;last=id;}
            pressed=0;
            if(id<0 || captured>5)pressed=state.frames%2?1u<<RETRO_DEVICE_ID_JOYPAD_L3:0;
            if(++captured==4 && (id==0 || id==2)){
                snapshot=id?"build/disc/stinger-close.ppm":"build/disc/landstalker-close.ppm";want_capture=1;
            }
            if(id==2 && captured==6)return 0;
            if(state.frames>100)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"roster-cycle")){
            static int last=-1,start;
            int id;memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(id!=last){
                if(id!=last+1)return 1;
                last=id; start=state.frames;
            }
            if(last==86){printf("Selected all 87 retail models through disc reads.\n");return 0;}
            pressed=(state.frames%8==4)?(1u<<RETRO_DEVICE_ID_JOYPAD_L3)|(1u<<RETRO_DEVICE_ID_JOYPAD_L2):0;
            if(state.frames-start>80){printf("Selection stalled after %d\n",last);return 1;}
            continue;
        }
        if(variant && !strcmp(variant,"patrol-contact")){
            static int aligned,hit,impact_x,impact_y,player_x,player_y;
            int actor[6];
            memcpy(actor,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff)+2*sizeof(actor),sizeof(actor));
            if(state.frames==4){
                int level=2;memcpy(ram+address+offsetof(struct State,wanted),&level,sizeof(level));
            }
            if(!aligned && actor[0]){
                int heading=(int)lround(atan2(actor[4],actor[5])*4096/(2*M_PI));
                int pose[]={actor[1]-(actor[4]*300>>12),actor[2]-(actor[5]*300>>12),heading&4095,38};
                memcpy(ram+address,pose,sizeof(pose));
                aligned=1;
            }
            if(aligned)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(!hit && state.solid_kind==14){
                hit=1;impact_x=actor[1];impact_y=actor[2];player_x=state.x;player_y=state.y;
            }
            if(hit && actor[0] && hypot(actor[1]-impact_x,actor[2]-impact_y)>64 && hypot(state.x-player_x,state.y-player_y)>64){
                printf("Patrol pushed %.2f m, player advanced %.2f m after impact\n",hypot(actor[1]-impact_x,actor[2]-impact_y)/64.,hypot(state.x-player_x,state.y-player_y)/64.);
                return 0;
            }
            if(state.frames>600)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"ocean-facades")){
            if(state.frames==12){
                int pose[]={591,-5988,2220,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(state.frames==96){snapshot="build/disc/ocean-facades.ppm";want_capture=1;}
            if(state.frames==97){
                int heading=2752;
                memcpy(ram+address+offsetof(struct State,heading),&heading,sizeof(heading));
            }
            if(state.frames==145){snapshot="build/disc/ocean-hotel-side.ppm";want_capture=1;}
            if(state.frames==148)return !state.city_drawn;
            pressed=0;continue;
        }
        if(variant && (!strcmp(variant,"patrol-ocean153") || !strcmp(variant,"ambulance-ocean153"))){
            int medic=!strcmp(variant,"ambulance-ocean153");
            int hull[6],slot=medic?3:2;
            unsigned hulls=strtoul(getenv("VC_TRAFFIC_HULL"),0,16)&0x1fffff;
            memcpy(hull,ram+hulls+slot*sizeof(hull),sizeof(hull));
            static int seen,queued;
            static double initial,best=1000;
            pressed=0;
            if(state.frames==10){
                int pose[]={4535,9804,2090,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(state.frames==95){
                if(medic){
                    unsigned bodies=strtoul(getenv("VC_PED_BODY"),0,16)&0x1fffff;
                    int ped[]={1,state.x,state.y+3*64,state.vehicle_height-40,0,0,4096,0,100};
                    memcpy(ram+bodies,ped,sizeof(ped));
                    ped[2]+=2*64;memcpy(ram+bodies+sizeof(ped),ped,sizeof(ped));
                }else{
                    int stars=2;memcpy(ram+address+offsetof(struct State,wanted),&stars,4);
                }
            }
            if(hull[0]){
                double d=hypot(hull[1]-state.x,hull[2]-state.y-(medic?3*64:0))/64.;
                if(!seen){initial=d;seen=1;}
                if(!queued){
                    int bx=hull[1]+(14*64*hull[4]>>12),by=hull[2]+(14*64*hull[5]>>12);
                    int parked[]={1,bx,by,hull[3],(int)lround(atan2(hull[4],hull[5])*4096/(2*M_PI)),0,0,0,0,0,0,1};
                    memcpy(ram+(strtoul(getenv("VC_IMPACT"),0,16)&0x1fffff),parked,sizeof(parked));queued=1;
                }
                if(d<best)best=d;
                if(d<=(medic?21:10)){
                    printf("%s approached from %.1f m to %.1f m through queued traffic\n",variant,initial,d);return 0;
                }
            }
            if(state.frames>1450){printf("%s spawned=%d start=%.1f closest=%.1f last=(%.2f,%.2f)\n",variant,seen,initial,best,hull[1]/64.,hull[2]/64.);return 1;}
            continue;
        }
        if(variant && !strcmp(variant,"patrol-pass")){
            pressed=0;
            int h[6];memcpy(h,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),0,16)&0x1fffff)+2*sizeof(h),sizeof(h));
            static int blocked,bx,by,sn,cs,passed;
            if(state.frames==10){
                int stars=2;memcpy(ram+address+offsetof(struct State,wanted),&stars,4);
            }
            if(h[0] && !blocked){
                sn=h[4];cs=h[5];bx=h[1]+(14*64*sn>>12);by=h[2]+(14*64*cs>>12);
                int parked[]={1,bx,by,h[3],(int)lround(atan2(sn,cs)*4096/(2*M_PI)),0,0,0,0,0,0,1};
                memcpy(ram+(strtoul(getenv("VC_IMPACT"),0,16)&0x1fffff),parked,sizeof(parked));
                blocked=1;
            }
            if(blocked && h[0]){
                double along=((h[1]-bx)*sn+(h[2]-by)*cs)/(4096.*64);
                double side=fabs(((h[1]-bx)*cs-(h[2]-by)*sn)/(4096.*64));
                if(fabs(along)<2 && side<2.2)return 1;
                if(along>6)passed=1;
                if(passed && hypot(h[1]-state.x,h[2]-state.y)<11*64){
                    puts("Patrol cleared parked traffic and reached the player");return 0;
                }
            }
            if(state.frames>1300){printf("Patrol pass blocked=%d passed=%d\n",blocked,passed);return 1;}
            continue;
        }
        if(variant && !strcmp(variant,"street-casualties")){
            pressed=0;
            int peds[6][9],ambulance;
            memcpy(peds,ram+(strtoul(getenv("VC_PED_BODY"),0,16)&0x1fffff),sizeof(peds));
            memcpy(&ambulance,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),0,16)&0x1fffff)+18*sizeof(int),4);
            static int peak,target=-1,last,casualties;
            int active=0,hurt=0;
            for(int i=0;i<6;i++){
                active+=!!peds[i][0];hurt+=peds[i][0] && peds[i][8]>=100;
            }
            if(active>peak)peak=active;
            if(hurt>casualties)casualties=hurt;
            if(active>=4 && hurt<2 && state.frames>=last+12){
                // Position the car for a bumper impact with a naturally spawned walker.
                // Damage, wanted level and emergency dispatch all run in the game.
                double nearest=28*64;target=-1;
                for(int i=0;i<6;i++){
                    double d=hypot(peds[i][1]-state.x,peds[i][2]-state.y);
                    if(peds[i][0] && !peds[i][6] && peds[i][8]<100 && d<nearest){target=i;nearest=d;}
                }
                if(target>=0){
                    int pose[]={peds[target][1],peds[target][2]-175,0,54};
                    memcpy(ram+address,pose,sizeof(pose));last=state.frames;
                }
            }else if(hurt>=2){
                int stopped=0;memcpy(ram+address+offsetof(struct State,speed),&stopped,4);
            }
            if(ambulance && casualties>=2 && peak>2){
                printf("%d active sidewalk pedestrians, %d vehicle casualties, ambulance dispatched\n",peak,casualties);return 0;
            }
            if(state.frames>1600){printf("Peak %d, casualties %d, wanted %d\n",peak,casualties,state.wanted);return 1;}
            continue;
        }
        if(variant && !strcmp(variant,"ambulance-approach")){
            pressed=0;
            unsigned bodies=strtoul(getenv("VC_PED_BODY"),0,16)&0x1fffff;
            unsigned hulls=strtoul(getenv("VC_TRAFFIC_HULL"),0,16)&0x1fffff;
            int hull[6];
            memcpy(hull,ram+hulls+3*sizeof(hull),sizeof(hull));
            static int second,seen,parked,patient_x,patient_y,last_x,last_y,engine_sounded;
            static double initial,nearest=1000;
            if(state.frames==12 || (!second && state.vblanks>=1900)){
                int extra=state.frames!=12;
                int ped[]={1,state.x+2*64*extra,state.y+3*64,state.vehicle_height-40,0,0,4096,0,100};
                memcpy(ram+bodies+extra*sizeof(ped),ped,sizeof(ped));
                if(!extra){patient_x=ped[1];patient_y=ped[2];}
                else second=1;
            }
            if(hull[0]){
                if(!second)return 1;
                double d=hypot(hull[1]-patient_x,hull[2]-patient_y)/64.;
                if(!seen){seen=1;initial=d;if(hypot(hull[1]-state.x,hull[2]-state.y)<99.9*64)return 1;}
                if(d<nearest)nearest=d;
                if(state.solid_kind==15 || d<12)return 1;
                int voices[24];
                memcpy(voices,ram+(strtoul(getenv("VC_MOTOR_VOICES"),0,16)&0x1fffff),sizeof(voices));
                if(voices[11] && voices[12])engine_sounded=1;
                parked=d<=21 && hull[1]==last_x && hull[2]==last_y?parked+1:0;
                last_x=hull[1];last_y=hull[2];
                if(parked>=30 && engine_sounded){
                    printf("Ambulance approached from %.1f m, stopped %.1f m from first patient, no player impact\n",initial,nearest);
                    return 0;
                }
            }
            if(state.frames>2200){printf("Ambulance arrived=%d initial=%.1f closest=%.1f m\n",seen,initial,nearest);return 1;}
            continue;
        }
        if(variant && (!strcmp(variant,"ambulance-view") || !strcmp(variant,"patrol-view"))){
            pressed=0;
            int ambulance=!strcmp(variant,"ambulance-view");
            int hull[6];
            memcpy(hull,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff)+(ambulance?3:2)*sizeof(hull),sizeof(hull));
            if(state.frames==12){
                if(ambulance){
                    int ped[]={1,state.x,state.y+3*64,state.vehicle_height-40,0,0,4096,0,100};
                    unsigned bodies=strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff;
                    memcpy(ram+bodies,ped,sizeof(ped));
                    ped[1]+=2*64;
                    memcpy(ram+bodies+sizeof(ped),ped,sizeof(ped));
                }else{
                    int level=2;memcpy(ram+address+offsetof(struct State,wanted),&level,4);
                }
            }
            static int seen;
            if(hull[0] && !seen){
                double distance=hypot(hull[1]-state.x,hull[2]-state.y)/64.;
                printf("%s first dispatched %.1f m from player at game frame %d\n",variant,distance,state.frames);
                if(distance<(ambulance?99.9:39.9))return 1;
                int pose[]={hull[1]+(ambulance?6:2)*64,hull[2]+(ambulance?3:0)*64,ambulance?2750:3072,0};
                if(ambulance)memcpy(ram+address,pose,sizeof(pose));
                else{
                    int foot[]={1,hull[1]+5*64,hull[2]-64,3220};
                    memcpy(ram+address+offsetof(struct State,on_foot),foot,sizeof(foot));
                    memcpy(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff),hull+3,sizeof(int));
                }
                seen=state.frames;
            }
            if(seen && state.frames==seen+4){
                snapshot=ambulance?"build/disc/ambulance-view.ppm":"build/disc/patrol-view.ppm";
                want_capture=1;
            }
            if(seen && state.frames>=seen+6)return ambulance?!hull[0]:!state.on_foot;
            if(state.frames>1400)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"patrol-response")){
            pressed=0;
            static int escalated;
            if(state.frames==4){
                int level=1;memcpy(ram+address+offsetof(struct State,wanted),&level,4);
            }
            if(!escalated){
                int active;memcpy(&active,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff)+12*sizeof(int),4);
                if(active)return 1;
                if(state.vblanks<540)continue;
                int level=2;memcpy(ram+address+offsetof(struct State,wanted),&level,4);
                escalated=1;
            }
            static int seen,siren;
            if(state.wanted){
                int h[6];memcpy(h,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff)+2*sizeof(h),sizeof(h));
                if(h[0]){
                    int yaw=((int)lround(atan2(h[1]-state.x,h[2]-state.y)*4096/(2*M_PI))-state.heading)&4095;
                    memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,4);
                }
            }
            if(state.police_beacons && !seen && state.siren_volume){snapshot="build/disc/patrol-response.ppm";want_capture=1;}
            seen|=state.police_beacons;siren|=state.siren_volume;
            static int arrest,release_y;
            if(seen && siren && !state.wanted && !arrest){
                arrest=state.frames;release_y=state.player_y;
            }
            if(arrest){
                if(getenv("VC_FOOT_HEIGHT")){
                    int height;
                    memcpy(&height,ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff),4);
                    if(abs(height-65)>4){printf("Station release frame %d floor %d\n",state.frames-arrest,height);return 1;}
                }
                pressed=state.frames==arrest+15?1u<<RETRO_DEVICE_ID_JOYPAD_R2:0;
                if(state.frames>=arrest+35 && state.player_y>release_y-40)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_DOWN;
                if(state.frames==arrest+65){
                    int z=0;
                    if(getenv("VC_FOOT_HEIGHT"))memcpy(&z,ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff),4);
                    printf("Arrest at %.2f %.2f, floor %d, weapon %d, ammo %d\n",state.player_x/64.,state.player_y/64.,z,state.weapon,state.ammo);
                    return !state.on_foot || state.weapon || state.ammo || state.player_y>release_y-40;
                }
            }
            if(state.frames>900){printf("Patrol result %d %d wanted %d\n",seen,siren,state.wanted);return 1;}
            continue;
        }
        if(variant && (!strcmp(variant,"median-traffic155") || !strcmp(variant,"median-traffic284"))){
            int bend=!strcmp(variant,"median-traffic155");
            double ax=bend?-406.6:-266.1,ay=bend?152.4:-279.7;
            double dx=bend?12.1:4.4,dy=bend?12.9:52.2,length=hypot(dx,dy);
            double tx=dx/length,ty=dy/length,lane=bend?6.27:5.52;
            if(state.frames==6){
                double start=length*.5-42;
                int pose[]={lround((ax+tx*start)*64),lround((ay+ty*start)*64),
                            lround(atan2(tx,ty)*4096/(2*M_PI)),0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            static unsigned seen;
            unsigned hull=strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff;
            for(int i=0;i<2;i++){
                int car[6];memcpy(car,ram+hull+i*sizeof(car),sizeof(car));
                double x=car[1]/64.-ax,y=car[2]/64.-ay,along=x*tx+y*ty;
                double facing=(car[4]*tx+car[5]*ty)/4096.;
                if(!car[0] || along<2 || along>length-2 || fabs(facing)<.98)continue;
                double offset=(x*ty-y*tx)*(facing>0?1:-1);
                if(fabs(offset)>10)continue;
                if(fabs(offset-lane)>.5){printf("Unexpected lane offset %.2f m\n",offset);return 1;}
                seen|=facing>0?1:2;
            }
            if(seen==3){printf("Both traffic directions followed lanes %.2f m from the median centre\n",lane);return 0;}
            if(state.frames>360){printf("Observed traffic direction mask %u\n",seen);return 1;}
            continue;
        }
        if(variant && !strcmp(variant,"oncoming-contact")){
            static int aligned,initial_gap;
            int actor[6];
            memcpy(actor,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff)+sizeof(actor),sizeof(actor));
            if(!aligned && actor[0]){
                initial_gap=actor[2]-state.y;
                if(initial_gap<32*64 || actor[5]>=0)return 1;
                // Start in the opposing lane, then drive entirely on controller input.
                int x=actor[1]-initial_gap*actor[4]/actor[5],heading=120;
                memcpy(ram+address+offsetof(struct State,x),&x,4);
                memcpy(ram+address+offsetof(struct State,heading),&heading,4);
                aligned=1;
            }
            if(aligned)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            int impact[12];
            memcpy(impact,ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff)+sizeof(impact),sizeof(impact));
            if(state.solid_kind==7 && impact[0] && impact[7]){
                printf("Oncoming spawn %.1f m ahead, collision at frame %d, crush %.2f m\n",initial_gap/64.,state.frames,impact[7]/64.);
                return 0;
            }
            if(state.frames>200)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"roster-contact")){
            static int hit,x,y;
            if(state.frames==25){
                int actor[6];memcpy(actor,ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff),sizeof(actor));
                if(!actor[0])return 1;
                x=actor[1];y=actor[2];
                int pose[]={x,y-320,0,38};memcpy(ram+address,pose,sizeof(pose));
            }
            if(state.frames>=25)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(state.solid_kind==6 || state.solid_kind==7)hit=1;
            int impact[10];memcpy(impact,ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff),sizeof(impact));
            if(hit && impact[0] && impact[7]>0){printf("Roster collision kind %d, struck car displacement %.2f m, crush %.2f m\n",state.solid_kind,hypot(impact[1]-x,impact[2]-y)/64.,impact[7]/64.);return 0;}
            if(state.frames>90)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"starting-sidewalk")){
            static int seen;
            seen |= state.actor_mask;
            if(state.frames==18){snapshot="build/disc/starting-sidewalk.ppm";want_capture=1;}
            if(state.frames>=30){printf("Starting block actor mask %x at %.1f %.1f\n",seen,state.x/64.,state.y/64.);return !(seen&12) || !(seen&3);}
            continue;
        }

        if(variant && !strcmp(variant,"reverse-lamps") && state.frames>=6){
            static int lit,extinguished;
            int t=state.frames-6;
            pressed=t<22?1u<<RETRO_DEVICE_ID_JOYPAD_Y:1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(state.speed<0 && state.reverse_lights==2 && !lit){
                lit=1;snapshot="build/disc/reverse-lamps.ppm";want_capture=1;
            }
            if(lit && state.speed>=0 && !state.reverse_lights)extinguished=1;
            if(t>52){printf("White reverse pair lit %d, switched off going forward %d\n",lit,extinguished);return !(lit && extinguished);}
            continue;
        }
        if(variant && !strcmp(variant,"damage-effects") && state.frames>=6){
            static int smoke,blast,death,seated_flash,minimum=100;
            int t=state.frames-6;
            pressed=0;
            if(t%30==0 && t<600 && state.vehicle_health>0 && !death){
                // Replay the same high-speed strike against the hotel wall.
                int pose[]={25*64,8*64,3072,52};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(state.vehicle_health>0 && !death)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(state.health<minimum)minimum=state.health;
            if(!smoke && state.damage_particles){smoke=1;snapshot="build/disc/engine-smoke.ppm";want_capture=1;}
            if(state.explosions && state.damage_particles && !state.on_foot)seated_flash=1;
            if(!blast && state.explosions && state.damage_particles){blast=1;snapshot="build/disc/car-explosion.ppm";want_capture=1;}
            if(!death && state.death_until && state.blood_pools && !state.health && state.vblanks+100<state.death_until){
                death=1;
            }
            if(death && state.death_until && state.vblanks+85>=state.death_until && state.vblanks+75<=state.death_until){
                snapshot="build/disc/player-pool.ppm";want_capture=1;
            }
            if((death && !state.death_until) || t>700){
                printf("Engine %d, smoke %d, blast %d, player death %d, minimum health %d, respawn health %d, pools %d\n",state.vehicle_health,smoke,blast,death,minimum,state.health,state.blood_pools);
                return !(smoke && blast && seated_flash && state.explosions==1 && death && state.health==100 && state.vehicle_health==0);
            }
            continue;
        }
        if(variant && !strcmp(variant,"alley-599") && state.frames>=6){
            int t=state.frames-6;
            if(!t){
                int pose[]={lround(180.11*64),lround(599.11*64),3328,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=100?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>=100 && state.vehicle_height<0){
                printf("Car fell below the alley floor at %.2f, %.2f\n",state.x/64.,state.y/64.);
                return 1;
            }
            if(t>=170){
                printf("Alley crossing reached X %.2f at height %.2f\n",state.x/64.,state.vehicle_height/64.);
                return state.x>=174*64;
            }
            continue;
        }
        if(variant && (!strcmp(variant,"median-255") || !strcmp(variant,"lane-294")) && state.frames>=6){
            int lane=!strcmp(variant,"lane-294"),t=state.frames-6;
            if(!t){
                int pose[]={lround((lane?-294.28:-297.44)*64),
                            lround((lane?294.08:255.25)*64),lane?224:256,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=100?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>=160){
                printf("%s reached Y %.2f with %d contacts\n",variant,state.y/64.,state.solid_hits);
                return state.y<(lane?320:280)*64 || state.solid_hits!=0;
            }
            continue;
        }
        if(variant && !strcmp(variant,"grass-median-drive") && state.frames>=6){
            int t=state.frames-6;
            static int captured;
            if(t<=4 && abs(state.x-(int)lround(-256.55*64))>64){
                int pose[]={lround(-256.55*64),lround(-165.80*64),56,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=70?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>=70 && !captured && abs(state.x+256*64)<2*64 && state.y>=-158*64 && state.speed>0 && state.grounded>=3){
                captured=1;snapshot="build/disc/grass-median-drive.ppm";want_capture=1;
            }
            if((t>=70 && state.y>=-150*64) || t>=220){
                printf("Driven median at %.2f %.2f, moving frame captured %d\n",state.x/64.,state.y/64.,captured);
                return !(captured && state.y>=-150*64);
            }
            continue;
        }
        if(variant && !strcmp(variant,"grass-tyres") && state.frames>=6){
            static int marks,loose_skid,paved_skid;
            int t=state.frames-6;
            if(!t){
                int pose[]={-307*64,lround(355.92*64),3072,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=80?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(state.x< -310*64 && state.x> -317*64)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_R;
            if(state.grass_tracks>marks)marks=state.grass_tracks;
            const int *voices=(const int*)(ram+(strtoul(getenv("VC_MOTOR_VOICES"),NULL,16)&0x1fffff));
            loose_skid|=voices[18]!=0;paved_skid|=voices[16]!=0;
            if(state.x< -322*64 || t>=220){
                printf("Median tyre pass: X %.2f, %d grass strips, loose skid %d, paved skid %d\n",
                       state.x/64.,marks,loose_skid,paved_skid);
                return state.x>=-322*64 || !marks || !loose_skid || !paved_skid;
            }
            continue;
        }
        if(variant && !strcmp(variant,"corner702-views") && state.frames>=6){
            int t=state.frames-6;
            if(!t){
                int pose[]={lround(61.73*64),lround(702.19*64),320,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            unsigned views[]={0,1u<<RETRO_DEVICE_ID_JOYPAD_R2,
                (1u<<RETRO_DEVICE_ID_JOYPAD_R2)|(1u<<RETRO_DEVICE_ID_JOYPAD_L2),
                1u<<RETRO_DEVICE_ID_JOYPAD_L2};
            int view=t/100;
            pressed=views[view];
            if(t%100==99){
                printf("Corner 702 view %d: %d terrain cells, %d building pages\n",
                       view,state.city_drawn,state.building_pages+state.backdrop);
                if(!state.city_drawn || !(state.building_pages+state.backdrop))return 1;
                if(view==3)return 0;
            }
            continue;
        }
        if(variant && !strcmp(variant,"corner702") && state.frames>=6){
            int t=state.frames-6;
            static int empty,stationary,longest_stationary,last_x,last_y,captured;
            if(!t){
                int pose[]={lround(51.46*64),lround(682.98*64),320,0};
                memcpy(ram+address,pose,sizeof(pose));
                ((struct State*)(ram+address))->radio=5;
            }
            pressed=t>=70?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>=80){
                empty+=state.city_drawn==0;
                if(state.speed>20 && last_x==state.x && last_y==state.y){
                    stationary++;
                    if(stationary>longest_stationary)longest_stationary=stationary;
                }else stationary=0;
            }
            last_x=state.x;last_y=state.y;
            if(t>=70 && !captured && state.y>=702*64){
                captured=1;
                snapshot="build/disc/corner702.ppm";want_capture=1;
            }
            if(state.y>=722*64 || t>=200){
                printf("Corner 702 at %.2f %.2f: %d empty frames, longest stationary interval %d updates, %d contacts, %d wheels\n",
                       state.x/64.,state.y/64.,empty,longest_stationary,state.solid_hits,state.grounded);
                return state.y<722*64 || empty || longest_stationary>1 || state.solid_hits || state.grounded!=4;
            }
            continue;
        }
        if(variant && !strcmp(variant,"radio-road-boundary") && state.stream==3){
            static int start;
            if(!start){
                int pose[]={lround(-376.80*64),lround(-148.09*64),4000,0};
                memcpy(ram+address,pose,sizeof(pose));
                ((struct State*)(ram+address))->radio=7; // Espantoso
                start=state.frames;
            }
            int t=state.frames-start;
            pressed=t>=100?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t==165){
                printf("Radio road boundary: Y %.2f, %d contacts, %d wheels, %d radio updates\n",
                       state.y/64.,state.solid_hits,state.grounded,state.radio_chunks);
                return state.y<=-110*64 || state.solid_hits || state.grounded!=4 || !state.radio_chunks;
            }
            continue;
        }
        if(variant && !strcmp(variant,"street-583") && state.stream==3){
            static int start,hits,y;
            if(!start){
                int pose[]={13467,37310,39,0};
                memcpy(ram+address,pose,sizeof(pose));start=state.frames;
            }
            int t=state.frames-start;pressed=0;
            if(t==100){hits=state.solid_hits;y=state.y;snapshot="build/disc/street583.ppm";want_capture=1;}
            if(t>=100 && t<165)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(t==165){
                printf("Street 583: advanced %.2fm, %d contacts, last %d, %d wheels\n",
                       (state.y-y)/64.,state.solid_hits-hits,state.solid_kind,state.grounded);
                return state.y-y<20*64 || state.solid_hits!=hits || state.grounded!=4;
            }
            continue;
        }
        if(variant && (!strcmp(variant,"grass-release") || !strcmp(variant,"grass-release-damaged")) && state.frames>=6){
            const int start_x=lround(257.42*64),start_y=lround(942.08*64);
            int damaged=!strcmp(variant,"grass-release-damaged"),t=state.frames-6;
            if(!t){
                int pose[]={start_x,start_y,3460,0};
                memcpy(ram+address,pose,sizeof(pose));
                if(damaged){
                    unsigned front_left=2;
                    unsigned offset=strtoul(getenv("VC_CRASH_DAMAGE"),NULL,16)&0x1fffff;
                    memcpy(ram+offset+sizeof(short)*12+sizeof(unsigned),&front_left,sizeof(front_left));
                }
            }
            pressed=t>=75?1u<<RETRO_DEVICE_ID_JOYPAD_Y:0;
            if(t>=75 && (state.x>=start_x+3*64 || t==140)){
                printf("Grass release: reversed %.2f m, %d contacts, %d wheels grounded\n",
                       hypot(state.x-start_x,state.y-start_y)/64.,state.solid_hits,state.grounded);
                return state.x<start_x+3*64 || state.y>=start_y || state.grounded<3 ||
                       (damaged && (state.wheel_mask&2));
            }
            continue;
        }
        if(variant && (!strcmp(variant,"alley382") || !strcmp(variant,"alley356"))){
            static int t=-1,peak=-32768;
            int north=!strcmp(variant,"alley382"),pickup=21,id;
            if(state.frames==4)memcpy(ram+(strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff),&pickup,4);
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames>250)return 1;
            if(id!=pickup)continue;
            t++;
            if(!t){
                int pose[]={north?6*64:-29*64,north?379*64:350*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=75?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>=75 && state.vehicle_height>peak)peak=state.vehicle_height;
            if(t==150){
                printf("Alley approach ended at %.2f, %.2f, chassis %.2f, contacts %d\n",
                       state.x/64.,state.y/64.,state.vehicle_height/64.,state.solid_hits);
                return peak>(north?1:2)*64 || !state.solid_hits || (north?state.y>=382*64:state.y>=356*64);
            }
            continue;
        }
        if(variant && !strcmp(variant,"hotel-wall-release") && state.frames>=6){
            static int contact_frame,contact_x;
            int t=state.frames-6;
            if(!t){
                int pose[]={313*64,1664*64,1024,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=0;
            if(t>=75){
                if(!contact_frame && state.solid_kind==5){contact_frame=t;contact_x=state.x;}
                pressed=1u<<(contact_frame?RETRO_DEVICE_ID_JOYPAD_Y:RETRO_DEVICE_ID_JOYPAD_B);
                if(contact_frame && contact_x-state.x>=2*64){
                    printf("Hotel wall stopped car at %.2f, reversed %.2f m, %d wheels supported\n",
                           contact_x/64.,(contact_x-state.x)/64.,state.grounded);
                    return state.grounded<3;
                }
            }
            if(t>=225){printf("Wall release timed out at %.2f, %.2f, contact %d\n",state.x/64.,state.y/64.,state.solid_kind);return 1;}
            continue;
        }
        if(variant && (!strcmp(variant,"club-approach") || !strcmp(variant,"ramp-drive")) && state.frames>=6){
            int ramp=!strcmp(variant,"ramp-drive"),t=state.frames-6;
            static int samples,supported,low=32767,high=-32768;
            if(!t){
                int pose[]={(ramp?366:282)*64,(ramp?2135:1181)*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=0;
            if(t>=80){
                if(state.speed<18)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(state.vehicle_height<low)low=state.vehicle_height;
                if(state.vehicle_height>high)high=state.vehicle_height;
                // At the stair lip one axle can unload while the other carries the car.
                samples++;supported+=state.grounded>=(ramp?3:2);
                if(state.y>=(ramp?2152:1190)*64 || t==210){
                    printf("%s reached Y %.2f, chassis %.2f to %.2f m, supported %d/%d\n",
                           variant,state.y/64.,low/64.,high/64.,supported,samples);
                    return state.y<(ramp?2152:1188)*64 || low<(ramp?6:-1)*64 || high>(ramp?10:2)*64 ||
                           supported*10<samples*9;
                }
            }
            continue;
        }
        if(variant && !strcmp(variant,"north-stream-drive") && state.frames>=6){
            int elapsed=state.frames-6;
            static int start_blank,start_loads,supported,samples,empty;
            if(!elapsed || (elapsed<=4 && (abs(state.x+165*64)>64 || abs(state.y-2302*64)>64))){
                int pose[]={-165*64,2302*64,3072,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=0;
            if(elapsed==75){start_blank=state.vblanks;start_loads=state.city_loads;}
            if(elapsed>=75){
                if(state.speed<45)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                samples++;supported+=state.grounded>=3;empty+=state.city_drawn==0;
                if(elapsed==125){snapshot="build/disc/north-stream-drive.ppm";want_capture=1;}
                if(state.x< -222*64 || elapsed==225){
                    double fps=(samples-1)*av.timing.fps/(state.vblanks-start_blank);
                    printf("Northern road travelled %.1f m, %.2f FPS, %d loads, %d empty frames, grounded %d/%d\n",
                           -165-state.x/64.,fps,
                           state.city_loads-start_loads,empty,supported,samples);
                    return state.x>=-222*64 || empty || supported*10<samples*9 || fps<moving_fps_target();
                }
            }
            continue;
        }
        if(variant && (!strcmp(variant,"bridge-crossing") || !strcmp(variant,"bridge-return")) && state.frames>=6){
            int south=!strcmp(variant,"bridge-return");
            int elapsed=state.frames-6;
            if(!elapsed){
                int pose[]={south?-43*64:-54*64,south?730*64:590*64,south?2048:78,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=0;
            static int supported,samples,captured,crest_height;
            if(elapsed>90){
                double y=state.y/64.;
                double lane=-54+fmin(11.,fmax(0.,(y+(south?-8:8)-590)*.14));
                int desired=(int)lround(atan2(lane-state.x/64.,south?-8.:8.)*4096/(2*M_PI));
                int error=((desired-state.heading+6144)&4095)-2048;
                if(state.speed<28)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(error< -40)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_LEFT;
                if(error>40)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
                samples++;supported+=state.grounded==4;
                if(!captured && (south?y<=650:y>=650)){crest_height=state.vehicle_height;snapshot=south?"build/disc/bridge-return.ppm":"build/disc/bridge-crossing.ppm";want_capture=captured=1;}
                int crossed=south?y<590:y>730;
                if(crossed || elapsed>650){
                    printf("Bridge crossing reached Y %.2f, chassis %.2f m at crest, four wheels grounded %d/%d frames\n",y,crest_height/64.,supported,samples);
                    return !(crossed && captured && crest_height>7*64 && crest_height<10*64 && supported>=samples*95/100);
                }
            }
            continue;
        }
        if(variant && (!strcmp(variant,"palm42-hit") || !strcmp(variant,"palm42-pass")) && state.frames>=6){
            int pass=!strcmp(variant,"palm42-pass"),t=state.frames-6;
            if(!t){
                int pose[]={lround((pass?46.7:49.9)*64),lround(-33.55*64),2368,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=80 && state.speed<22?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>=80 && (state.solid_hits || state.y< -49*64 || t>200)){
                printf("Palm approach X %.2f, Y %.2f, contacts %d, kind %d\n",
                       state.x/64.,state.y/64.,state.solid_hits,state.solid_kind);
                if(pass)return state.solid_hits || state.y>= -49*64;
                return state.solid_kind!=5 || state.y> -41*64 || state.y< -45*64;
            }
            continue;
        }
        if(variant && (!strcmp(variant,"median306-ne") || !strcmp(variant,"median306-sw")) && state.frames>=6){
            int heading=!strcmp(variant,"median306-ne")?512:2560,t=state.frames-6;
            double angle=heading*6.283185307179586/4096;
            static int start_hits,start_damage,peak;
            if(!t){
                int pose[]={lround((-202.09-10*sin(angle))*64),lround((-305.98-10*cos(angle))*64),heading,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=t>=80?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t==78){start_hits=state.solid_hits;start_damage=state.dented;}
            if(t>=80){
                double travel=(state.x/64.+202.09)*sin(angle)+(state.y/64.+305.98)*cos(angle);
                if(abs(state.vehicle_height)>peak)peak=abs(state.vehicle_height);
                if(travel>7 || t>150){
                    printf("Median crossing heading %d, travel %.2f m, peak height %.2f m, contacts %d kind %d, damage %d\n",heading,travel+10,peak/64.,state.solid_hits-start_hits,state.solid_kind,state.dented-start_damage);
                    return travel<=7 || state.solid_hits!=start_hits || state.dented!=start_damage || peak>128;
                }
            }
            continue;
        }
        if(variant && (!strcmp(variant,"sand-drive") || !strcmp(variant,"median-cross")) && state.frames>=6){
            int sand=!strcmp(variant,"sand-drive"),t=state.frames-6;
            static int samples,supported,dust,tracks,start_y,start_hits,airborne,max_airborne;
            if(!t){
                int pose[]={sand?21676:-12855,sand?7636:-20032,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=0;
            if(t==70){start_y=state.y;start_hits=state.solid_hits;}
            if(t>=70){
                if(sand || state.speed<15)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                samples++;supported+=state.grounded>=3;
                dust+=state.sand_dust!=0;tracks+=state.sand_ruts!=0;
                airborne=state.grounded?0:airborne+1;
                if(airborne>max_airborne)max_airborne=airborne;
                if(state.y-start_y>=(sand?24:17)*64 || t>=215){
                    printf("%s travelled %.2fm, supported %d/%d frames, solid hits %d, dust %d, tracks %d\n",
                           variant,(state.y-start_y)/64.,supported,samples,state.solid_hits-start_hits,dust,tracks);
                    return state.y-start_y<(sand?24:17)*64 || max_airborne>8 ||
                        (sand?(!dust || !tracks || supported*10<samples*9):
                         (state.solid_hits!=start_hits || state.grounded!=4));
                }
            }
            continue;
        }
        static const struct {const char *name;double x,y;int heading,yaw,pitch;} views[]={
            {"starlite-curb",43.86,58.39,3072,0},{"starlite-approach",51.22,47.59,0,-680},
            {"facade294",99.89,294.27,3072,0},{"facade430",128.05,429.91,0,-650},
            {"ocean-sidewalk",63,135,0,700},
            {"dock929",270.89,928.95,3072,1024},{"dock1040",260.70,1039.98,0,-650},{"wall1823",245.27,1823.64,3680,0},
            {"highway-drive",-420.03,2363.30,3072,0},{"highway2363",-420.03,2363.30,3072,0},{"north2234",65.52,2233.89,3072,0},{"north2302",-164.88,2302.09,3072,0},{"lod2559",129.58,2559.17,3072,1024},{"stream2014",12.84,2014.41,2048,0},{"blue1956",116.48,1956.05,1450,-1450},
            {"bank2573",260.81,2572.75,160,1850},{"ramp2141",366.52,2141.36,2010,-1700},{"side1492",289.23,1491.50,3750,320},{"hotel1650",297.97,1650.11,480,990},{"wall1664",317.22,1663.72,475,-490},
            {"club1184",282.16,1184.14,440,-350},{"alley1246",279.97,1245.94,3100,-470},{"court1270",257.67,1269.75,1050,960},{"walk1304",320.42,1303.70,1030,600},
            {"bridge-bank883",194.08,882.64,512,0,140},
            {"hill-far2565",139.25,2565.53,3072,0},{"hill-near2562",36.08,2562.03,3072,0},
            {"hotel-wall2141",92.11,2141.48,2048,0},
            {"grass887",37.56,887.48,2535,-1120},{"canal994",236.73,993.86,3310,0},{"canal999",227.92,999.13,3130,570},
            {"median242",-327.70,-242.17,3780,0},{"median100",-388.16,-100.34,0,0},
            {"wash435",-69.22,434.94,3127,480},{"grass528",-25.61,528.42,3735,0},{"grass532",-28.31,532.20,3735,0},{"wash429",-69.92,429,772,-1024},{"signals562",4.84,562.44,4052,-600},
            {"yard170",-404.30,170.39,1024,0},{"yard182",-380.41,181.92,1024,0},{"yard194",-339.31,194.63,2048,0},
            {"neon-ocean-night",55,39,3072,0},{"neon-ocean-day",55,39,3072,0},
            {"star-mid-west",-277,822,3072,0},{"star-mid-east",-277,822,1024,0},
            {"docks-mid",-745,344,3072,0},{"roosevelt-mid",-610,1310,1024,0},
            {"star831",-207.16,831.02,3072,0},{"star807",-405.48,807.42,3072,0},
            {"star800",-443.81,800.73,1024,0},{"star794",-557.41,794.88,3072,0},
            {"roosevelt",-653,1308,1024,0},{"dockspan",-632,347,3072,0},
            {"golfnorth",-126,1680,0,0},{"golfped",-28,1653,0,0},{"golfisle",-174,1122,0,0},
            {"golfwood",-226,1405,0,0},{"girdbridge",-1419,1232,0,0},
            {"northspan",-7,2246,3072,0},{"beachlink",157,1427,0,0},{"washapproach",-468,337,1024,0},{"airportbridge",-1615,712,0,0},
            {"street-downtown",-748.86,2387.72,1296,0},{"street-airport",-1506.73,410.84,1777,0},
            {"street-vicepoint",218.30,1839.09,3066,0},{"street-havana",-1319.66,867.88,1972,0},
            {"street-starfish",-605.64,791.33,3049,0},{"street-viceport",-1000.47,112.70,1820,0},
            {"street-washington",-69.27,528.42,2297,0},{"sand119",338.69,119.31,0,1024},{"median305",-200.86,-305.02,3072,0},
            {"bridge-wall819",41.44,819.23,3072,-1024},{"palm42-view",45.17,-42.05,2048,0},{"median306-view",-202.09,-305.98,3650,-710},{"median308",-147.28,-308.50,3072,0},{"shore319",-85.31,-319.08,2048,0},
            {"site832",-155.22,832.11,3072,550},{"tower697",260.08,697.61,256,0},{"ocean442",151.58,442.09,0,1024},{"street33",-131.27,-33.89,3000,0},{"lot299",-403.77,299.23,2200,0},{"lot335",-362.78,335.36,1300,0},{"store426",-140.19,426.05,1024,-900},
            {"median138",-384.34,-138.25,0,0},{"median307",-306.28,307.17,0,0},{"pole683",-35.11,683.42,0,-650},
            {"bridge915",219.05,915.91,3180,0},{"bridge936",119.20,936.56,1150,0},
            {"bridge614",-45.88,614.02,260,0},{"road785",0.64,785.53,2048,0},{"pole627",-44.83,627.63,0,-800},
            {"bridge920",191.06,919.72,2970,0},{"bridge592",-32.08,592.38,2492,1900},{"bridge636",-35.56,636.55,1125,1700},{"river573",-40.28,573.31,3072,1024},{"river629",-51.09,629.78,0,-1024},
            {"bridge684",-43.41,684.39,2290,-300},{"bridge668",-40.91,668.84,4091,0},{"road726",-41.33,726.34,2018,0},
            {"road726north",-42.75,726.44,3904,0},{"street834",10.28,833.98,52,1000},{"street923",-16.56,922.75,2224,0},
            {"shore712",21.14,712.16,0,0},{"island1293",30.88,1293.56,3498,1024},{"floor1109",78.78,1109.55,399,0},{"floor787",-22.77,787.48,0,0},{"bridge813",58.36,812.61,1024,600},{"bridge825side",66.77,825.48,3207,1024},{"bridge825",66.77,825.48,3207,-1024},{"wall888",205.56,888.23,0,0},
            {"street983",157.72,982.88,536,0},{"street1073",45.73,1072.81,2236,1024},
            {"street1092",71.94,1092.41,3295,600},
            {"quay988",-1043.33,988.50,0,400,320},{"jetty916",-1044.63,915.78,510,0},
            {"bridge775",-1010.91,775.50,2950,500,168},{"pier938",140.56,937.81,2890,-360,168},
            {"skyline907",62.11,907.17,2670,0},
            {"start-road-rear",28,-28,220,1828,96},
            {"northstar281",-60.19,-280.95,2800,0},
            {"northstar281-turn",-60.19,-280.95,2500,0},
            {"grass-median158",-255.86,-157.80,0,0},
            {"grass-median134",-253.78,-133.80,2104,0},
            {"northstar292",-81.13,-292.58,2780,0},
            {"deco-west328",-10.28,328.22,3130,-20},{"deco-west332",-23,332.23,3180,0},
            {"deco-north534",-0.22,534.25,350,-55,-65},{"deco-north542",6.22,542.86,350,-40,-65},
            {"shop-orbit445",-105.55,445.11,768,0,60},
            {"frontage-orbit749",273.31,749.59,3450,0,-50},
            {"ocean-grass94",62.97,94.03,2180,-1300,100},
            {"ocean-lines15",36.41,15.25,170,0,90},
            {"ocean-lines83",47.52,83.61,0,150,185},{"ocean-lines83-reverse",47.52,83.61,2048,0,185},
            {"tides-approach42",39.80,42.14,220,-220,-75},
            {"pillar724",-38.05,724.28,3000,-470},
            {"brown332",-23.20,332.34,1160,0},{"brown328",-1.11,327.69,1160,0},
            {"hospital-east",-333.31,189.33,3920,0},{"hospital-west",-408.05,166.70,3500,0},
            {"green166",-362.95,-166.63,900,0},{"green166-side",-362.95,-166.63,900,410},
            {"alley-sidewall",-7.88,-33.95,3088,1024},
            {"road-edge351",96.97,350.88,220,0},{"road-edge355",98.34,354.66,220,440},
            {"verge160",72,160,165,380},{"verge250",82,250,165,380},
            {"verge430",143,430,245,380},{"verge520",183,520,245,380},
            {"verge475",163.72,475.45,245,380},{"road-edge355-side",98.34,354.66,220,-1024}
        };
        int scene=-1;
        if(variant)for(unsigned i=0;i<sizeof(views)/sizeof(*views);i++)if(!strcmp(variant,views[i].name))scene=(int)i;
        if(scene>=0 && state.frames>=6){
            int t=state.frames-6;pressed=0;
            // The emulator can yield mid-physics and overwrite an injected pose.
            // Retry during setup if the first frame did not take it.
            if(!t || (t<=4 && (abs(state.x-(int)lround(views[scene].x*64))>64 ||
                                abs(state.y-(int)lround(views[scene].y*64))>64))){
                int pose[]={(int)lround(views[scene].x*64),(int)lround(views[scene].y*64),views[scene].heading,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(!strcmp(variant,"neon-ocean-night") && (t==20 || t==25))
                pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_L2)|(1u<<RETRO_DEVICE_ID_JOYPAD_SELECT);
            if(t==65 && (!strcmp(variant,"highway-drive") || !strcmp(variant,"highway2363") || !strcmp(variant,"north2234"))){
                // Both roads cross lower terrain at the same XY. Start the car on the deck.
                const char *height_symbol=getenv("VC_CHASSIS"),*ready_symbol=getenv("VC_SUSPENSION_READY");
                if(!height_symbol || !ready_symbol)return 2;
                int z=(!strcmp(variant,"north2234")?826:491)+40,ready=0;
                memcpy(ram+(strtoul(height_symbol,NULL,16)&0x1fffff),&z,sizeof(z));
                memcpy(ram+(strtoul(ready_symbol,NULL,16)&0x1fffff),&ready,sizeof(ready));
            }
            if(views[scene].pitch)
                memcpy(ram+address+offsetof(struct State,orbit_pitch),&views[scene].pitch,sizeof(int));
            memcpy(ram+address+offsetof(struct State,orbit_yaw),&views[scene].yaw,sizeof(int));
            static char path[96];
            static int first_building=-1;
            if(t>1 && first_building<0 && (state.building_pages || state.backdrop))first_building=t;
            static int start_blank,previous_blank,peak_blank;
            if(t==60)start_blank=previous_blank=state.vblanks;
            if(t>60){int gap=state.vblanks-previous_blank;if(gap>peak_blank)peak_blank=gap;previous_blank=state.vblanks;}
            int shop=!strcmp(variant,"shop-orbit445");
            if(shop || !strcmp(variant,"frontage-orbit749")){
                struct State *live=(struct State *)(ram+address);
                if(!shop && t==5)*(int *)(ram+(strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff))=10;
                *(int *)(ram+(strtoul(getenv("VC_CLOCK"),NULL,16)&0x1fffff))=21*60+24;
                // Repeat the second turn under draw-command pressure so losing a
                // submitted facade is observable even on an otherwise quiet street.
                if(!shop && t>=248){
                    const char *limit=getenv("VC_PACKET_LIMIT");
                    if(!limit || !*limit)return 2;
                    *(int *)(ram+(strtoul(limit,NULL,16)&0x1fffff))=2400;
                }
                int heading=t<120?1024:(1024+(t-120)*32)&4095;
                live->orbit_yaw=heading-live->heading;
                static int shop_contact[2];
                if(shop && t>=120 && t<376 && state.camera_obstacle==CAMERA_FACADE && state.camera_distance<440)
                    shop_contact[(t-120)/128]=1;
                if(shop && t>=120 && t<376 && (heading==1024 || heading==3584)){
                    snprintf(path,sizeof(path),"build/disc/shop445-%d-%d.ppm",(t-120)/128,heading);
                    snapshot=path;want_capture=1;
                }
                if(!shop && t>=120 && (heading==2944 || heading==3200 || heading==3584)){
                    snprintf(path,sizeof(path),"build/disc/orbit749-%d-%d.ppm",(t-120)/128,heading);
                    snapshot=path;want_capture=1;
                }
                if(t==376){
                    if(shop){
                        printf("Shop camera retracted on two passes: %d %d\n",shop_contact[0],shop_contact[1]);
                        return !(shop_contact[0] && shop_contact[1] && first_building>=0);
                    }
                    puts("Completed two night camera orbits at the Ocean Drive intersection");
                    // The final heading can show only the skyline under pressure.
                    // verify.sh checks the facade pixels captured on both turns.
                    return first_building<0;
                }
                continue;
            }
            if(t==5 && !strcmp(variant,"start-road-rear")){
                snapshot="build/disc/start-road-boot.ppm";want_capture=1;
            }
            if(t==115){snprintf(path,sizeof(path),"build/disc/%s.ppm",variant);snapshot=path;want_capture=1;}
            if(!strcmp(variant,"highway-drive") && t>=120){
                static int samples,supported;
                pressed=state.speed<22?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
                samples++;supported+=state.grounded>=3;
                if(state.x<=-440*64 || t>=280){
                    printf("Elevated highway travelled %.2f m, chassis %.2f m, supported %d/%d frames\n",
                           -420.03-state.x/64.,state.vehicle_height/64.,supported,samples);
                    return state.x>-440*64 || state.vehicle_height<4*64 || supported*10<samples*9;
                }
                continue;
            }
            if(t==121){
                printf("Settled view %.2f FPS, peak %d VBlanks over 61 frames\n",61*av.timing.fps/(state.vblanks-start_blank),peak_blank);
                printf("First visible building page at frame %d after arrival\n",first_building);
                printf("Chassis %.2f m, grounded %d, camera boom %.2f m\n",state.vehicle_height/64.,state.grounded,state.camera_distance/64.);
                printf("%s at %.2f %.2f: %d cells, %d signals, %d vehicle lamps\n",variant,state.x/64.,state.y/64.,state.city_drawn,state.signal_lights,state.vehicle_lights);
                if(!strcmp(variant,"neon-ocean-night") && state.clock_minute>=5*60)return 1;
                if(!strcmp(variant,"highway2363") || !strcmp(variant,"north2234"))
                    return state.grounded!=4 || abs(state.vehicle_height-(!strcmp(variant,"north2234")?866:531))>48;
                if(!strcmp(variant,"bridge920"))
                    return state.grounded!=4 || state.vehicle_height<4*64 || state.vehicle_height>5*64 || state.camera_distance<5*64;
                if(!strncmp(variant,"starlite-",9) || !strcmp(variant,"ocean-grass94"))return state.stream!=3;
                if(!strncmp(variant,"facade",6)){
                    printf("%d near building pages at %s\n",state.building_pages,variant);
                    return state.building_pages<(!strcmp(variant,"facade294")?3:5);
                }
                int timed=!strcmp(variant,"wash435") || !strcmp(variant,"street983") || !strcmp(variant,"bridge636");
                return !state.city_drawn || (timed && (first_building<0 || first_building>24)) ||
                       (!strcmp(variant,"road726") && !state.signal_lights);
            }
            continue;
        }
        if(variant && (!strcmp(variant,"sidewalk-311") || !strcmp(variant,"sidewalk-342") || !strcmp(variant,"sidewalk-431")) && state.stream==3){
            int corner=!strcmp(variant,"sidewalk-311");
            int park=!strcmp(variant,"sidewalk-431");
            static int start;
            if(!start){
                int pose[]={corner?3613:park?8935:-3810,corner?19911:park?27578:21894,corner?3509:park?734:3397,0};memcpy(ram+address,pose,sizeof(pose));start=state.frames;
            }
            int t=state.frames-start;pressed=0;
            int yaw=t<130?(corner?0:2048):1024;
            memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,sizeof(yaw));
            if(t==120 || t==145){
                snapshot=corner?(t==120?"build/disc/walk311.ppm":"build/disc/walk311-side.ppm"):park?(t==120?"build/disc/park431-front.ppm":"build/disc/park431-side.ppm"):(t==120?"build/disc/walk342-front.ppm":"build/disc/walk342-side.ppm");want_capture=1;
            }
            if(t==150)return !(state.city_drawn && state.grounded==4);
            continue;
        }
        if(variant && !strcmp(variant,"wheel-view") && state.frames>=6){
            int t=state.frames-6;pressed=0;
            int yaw=850,phase=t>=12?510:0;
            memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,sizeof(yaw));
            memcpy(ram+address+offsetof(struct State,front_roll),&phase,sizeof(phase));
            memcpy(ram+address+offsetof(struct State,rear_roll),&phase,sizeof(phase));
            if(t==8 || t==18){
                snapshot=t==8?"build/disc/wheels-rest.ppm":"build/disc/wheels-turned.ppm";want_capture=1;
            }
            if(t==20){puts("Captured matching side-camera wheel poses.");return 0;}
            continue;
        }
        if(variant && (!strcmp(variant,"gunshot-death") || !strcmp(variant,"gunshot-flee")) && state.stream==3){
            static int begin,down_y,down_frame;
            int flee=!strcmp(variant,"gunshot-flee");
            if(!begin){
                int pose[]={70*64,196*64,0,0};memcpy(ram+address,pose,sizeof(pose));begin=state.frames;
            }
            int t=state.frames-begin-50;
            pressed=t==1?1u<<RETRO_DEVICE_ID_JOYPAD_X:0;
            if(t==5)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R2;
            const int *p=(const int *)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff));
            if(t>=7 && t<250){
                int xy[]={p[1],p[2]-(state.shots<1?4:16)*64},heading=0;
                memcpy(ram+address+offsetof(struct State,player_x),xy,sizeof(xy));
                memcpy(ram+address+offsetof(struct State,player_heading),&heading,4);
                pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_R;
                if(t>=20 && state.shots<(flee?1:4))pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_A;
            }
            if(flee && p[6] && !down_frame){down_frame=state.frames;down_y=p[2];}
            if(flee && down_frame && state.frames==down_frame+68){
                printf("Single hit: damage %d, recovered %d, fled %.2f metres away\n",p[8],!p[6],(p[2]-down_y)/64.);
                return !(p[8]==25 && !p[6] && p[2]-down_y>64);
            }
            if(t==300){
                printf("Pistol at 4 and 16 metres: %d shots, %d hits, pedestrian damage %d, blood pools %d, down %d\n",state.shots,state.combat_hits,p[8],state.blood_pools,p[6]);
                return !(state.shots==4 && state.combat_hits==4 && p[8]==100 && p[6] && state.blood_pools>=4);
            }
            continue;
        }
        if(variant && !strcmp(variant,"aim-target") && state.stream==3){
            static int begin,first,second,locked_hits,miss_hits;
            // An arrest clears the weapon during the long mouse-input fixture.
            if(!begin && getenv("VC_NOPOLICE")){
                int disabled=1;
                memcpy(ram+(strtoul(getenv("VC_NOPOLICE"),NULL,16)&0x1fffff),&disabled,4);
            }
            if(!begin){
                int pose[]={70*64,196*64,0,0};memcpy(ram+address,pose,sizeof(pose));begin=state.frames;
            }
            int t=state.frames-begin-50;
            pressed=t==1?1u<<RETRO_DEVICE_ID_JOYPAD_X:0;
            if(t==5)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R2;
            if(t>=8 && t<53)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_R;
            if(t==16)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_L2;
            if(t==24 || t==68 || (t>=107 && t<135 && state.shots<3 && (t&1)))
                pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_A;
            if(t>=7){
                const int *p=(const int *)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff));
                int xy[]={p[1]-(t>=53?28:80),p[2]-260};
                memcpy(ram+address+offsetof(struct State,player_x),xy,sizeof(xy));
            }
            if(t==14){first=state.player_heading;snapshot="build/disc/aim-lock.ppm";want_capture=1;}
            if(t==21)second=state.player_heading;
            if(t==53)locked_hits=state.combat_hits;
            mouse_right=t>=53 && t<135;
            mouse_y=t>=54 && t<60?-18:0;
            if(t>=53 && t<135){int zero=0;memcpy(ram+address+offsetof(struct State,player_heading),&zero,4);}
            if(t==100){
                miss_hits=state.combat_hits;
                int zero=0;memcpy(ram+address+offsetof(struct State,orbit_pitch),&zero,4);
            }
            if(t==105){snapshot="build/disc/aim-free.ppm";want_capture=1;}
            if(t==140){
                printf("Acquired and retained headings %d -> %d, held weapon %d, hits after lock/high mouse/level mouse %d/%d/%d, shots %d\n",
                       first,second,state.weapon,locked_hits,miss_hits,state.combat_hits,state.shots);
                if(!(first>0 && first<512 && second>0 && second<512 && state.weapon==1 && locked_hits==1 &&
                     miss_hits==1 && state.combat_hits==2 && state.shots==3))return 1;
            }
            mouse_left=t>=142 && t<240;
            mouse_x=t>=148 && t<152?5:0;
            if(t==162){snapshot="build/disc/mouse-held-ring.ppm";want_capture=1;}
            if(t==265){
                printf("Left mouse alone: %d further shots, heading %d.\n",state.shots-3,state.player_heading);
                return !(state.shots>=5 && state.player_heading>0);
            }
            continue;
        }
        if(aim_strafe && state.stream==3){
            static int begin,last_x,last_y,last_heading,last_shots,walking_shots[2],start_vblanks;
            static double sideways[2];
            if(!begin){
                int disabled=1;
                memcpy(ram+(strtoul(getenv("VC_NOPOLICE"),NULL,16)&0x1fffff),&disabled,sizeof(disabled));
                int pose[]={70*64,196*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
                begin=state.frames;
            }
            int t=state.frames-begin-50;
            pressed=(t>=1 && t<=3)?1u<<RETRO_DEVICE_ID_JOYPAD_X:(t>=5 && t<=7)?1u<<RETRO_DEVICE_ID_JOYPAD_R2:0;
            if(t==10){
                if(!state.on_foot || state.weapon!=1)return 1;
                // Start clear of the car door so both directions are walkable.
                int start[]={state.x,state.y+4*64,0};
                memcpy(ram+address+offsetof(struct State,player_x),start,sizeof(start));
            }
            if(t==12)start_vblanks=state.vblanks;
            if(t>=13 && t<=92){
                int leg=t>=53;
                double yaw=last_heading*(6.283185307179586/4096.0);
                double right=(state.player_x-last_x)*cos(yaw)-(state.player_y-last_y)*sin(yaw);
                sideways[leg]+=leg?right:-right;
                if((leg?right:-right)>0 && state.shots>last_shots)walking_shots[leg]++;
            }
            last_x=state.player_x;last_y=state.player_y;last_heading=state.player_heading;last_shots=state.shots;
            if(t>=12 && t<92){
                int left=t<52;
                pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_R)|(1u<<RETRO_DEVICE_ID_JOYPAD_A);
                if(aim_stick)steer_x=left?-32767:32767;
                else pressed|=1u<<(left?RETRO_DEVICE_ID_JOYPAD_LEFT:RETRO_DEVICE_ID_JOYPAD_RIGHT);
            }
            if(t==92){
                printf("%s moved left %.2f m, right %.2f m and fired on %d/%d moving frames (left/right)\n",
                       variant,sideways[0]/64,sideways[1]/64,walking_shots[0],walking_shots[1]);
                double fps=80*av.timing.fps/(state.vblanks-start_vblanks);
                printf("Armed strafe averaged %.2f FPS over 80 frames\n",fps);
                const char *minimum=getenv("VC_MIN_STRAFE_FPS");
                if(minimum && fps<atof(minimum)){
                    fprintf(stderr,"Armed strafe below requested %s FPS minimum\n",minimum);
                    return 1;
                }
                if(sideways[0]<64 || sideways[1]<64 || !walking_shots[0] || !walking_shots[1])return 1;
                if(!aim_stick)return 0;
            }
            if(aim_stick && t>=92){
                // Sweep both pitch stops, first aiming, then in ordinary third person.
                pressed=t<142?1u<<RETRO_DEVICE_ID_JOYPAD_R:0;
                steer_x=0;
                stick_y=(t<117 || (t>=142 && t<167))?-32767:32767;
                if(t>93 && state.player_packets<4){
                    printf("Player clipped at pitch %d (frame %d, %d packets)\n",state.orbit_pitch,t,state.player_packets);
                    return 1;
                }
                if(t==116 || t==141 || t==166 || t==191){
                    int target=t==116?520:t==141?-520:t==166?320:-100;
                    printf("Pitch %d, player submitted %d packets\n",state.orbit_pitch,state.player_packets);
                    if(state.orbit_pitch!=target)return 1;
                    if(t==191)return 0;
                }
            }
            continue;
        }
        if(variant && !strcmp(variant,"weapon-aim") && state.stream==3){
            static int begin;
            if(!begin){
                if(getenv("VC_NOPOLICE")){int disabled=1;memcpy(ram+(strtoul(getenv("VC_NOPOLICE"),NULL,16)&0x1fffff),&disabled,4); }
                int pose[]={70*64,196*64,0,0};memcpy(ram+address,pose,sizeof(pose));begin=state.frames;
            }
            int t=state.frames-begin-50;
            pressed=t==1?1u<<RETRO_DEVICE_ID_JOYPAD_X:0;
            if((t>=5 && t<=7) || (t>=70 && t<=72))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R2;
            if((t>=10 && t<60) || (t>=75 && t<150))pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_R;
            if((t>=25 && t<=27) || (t>=95 && t<=97))pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_A;
            if(t==17 || t==32 || t==83 || t==105){
                snapshot=t==17?"build/disc/aim-colt.ppm":t==32?"build/disc/fire-colt.ppm":
                    t==83?"build/disc/aim-shotgun.ppm":"build/disc/fire-shotgun.ppm";
                want_capture=1;
            }
            if(t==20 && (!state.on_foot || state.weapon!=1 || state.shots)){printf("Colt setup: foot %d weapon %d shots %d\n",state.on_foot,state.weapon,state.shots);return 1;}
            if(t==89 && (state.weapon!=2 || state.shots!=1))return 1;
            if(t==151){printf("Aimed both weapons without consuming rounds, fired %d shots.\n",state.shots);return state.shots!=2;}
            continue;
        }
        if(variant && !strcmp(variant,"dense-cell") && state.frames>=6){
            int t=state.frames-6;
            if(!t){
                int pose[]={288*64,-416*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            int x,y;
            memcpy(&x,ram+(strtoul(getenv("VC_SETTLED_X"),NULL,16)&0x1fffff),4);
            memcpy(&y,ram+(strtoul(getenv("VC_SETTLED_Y"),NULL,16)&0x1fffff),4);
            if((x==4 && y==-7) || t>=360){
                printf("Dense cell at (4,-7): %d loads, neighbourhood settled at (%d,%d) in %d frames\n",state.city_loads,x,y,t);
                return !(x==4 && y==-7 && state.city_drawn);
            }
            continue;
        }
        if(variant && !strcmp(variant,"cell-revisit") && state.frames>=6){
            static int phase,evictions,reuses,started;
            pressed=0;
            if(!phase && state.city_loads>=9){
                started=state.frames;evictions=state.city_evictions;reuses=state.city_reuses;
                int pose[]={28*64,8*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
                phase=1;
            }else if(phase==1 && state.city_evictions>evictions){
                int pose[]={28*64,-8*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
                phase=2;
            }else if(phase==2 && state.city_reuses>reuses && state.grounded==4){
                printf("Boundary return restored %d resident cells, wheels grounded %d/4\n",
                       state.city_reuses-reuses,state.grounded);
                return 0;
            }
            if((!phase && state.frames>600) || (phase && state.frames-started>100)){
                fprintf(stderr,"Boundary return timed out in phase %d after %d loads and %d reuses\n",
                        phase,state.city_loads,state.city_reuses);
                return 1;
            }
            continue;
        }
        if(variant && !strcmp(variant,"cell-return") && state.frames>=6){
            int t=state.frames-6;
            static int loads,evictions;
            pressed=0;
            if(t==0 || t==130 || t==260){
                int pose[]={78*64,(t==130?325:180)*64,t==260?2048:0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(t==129 || t==259 || t==389){
                printf("Cell replay at y=%.1f, loaded %d, evicted %d, visible %d, wheels %d\n",
                       state.y/64.,state.city_loads-loads,state.city_evictions-evictions,state.city_drawn,state.grounded);
                if(state.city_loads<=loads || (t>129 && state.city_evictions<=evictions) ||
                   !state.city_drawn || state.grounded!=4)return 1;
                loads=state.city_loads;evictions=state.city_evictions;
                if(t==389)return 0;
            }
            continue;
        }
        if(variant && !strcmp(variant,"xa-drive-fx") && state.frames>=6){
            static int last_chunk,last_tick,worst_gap,effects,initial_loads;
            int t=state.frames-6;
            pressed=t==3?1u<<RETRO_DEVICE_ID_JOYPAD_UP:0;
            if(t==6){sound_capture=fopen("build/disc/radio-driving.pcm","wb");if(!sound_capture)return 1;}
            if(t==6){int pose[]={70*64,180*64,0,0};memcpy(ram+address,pose,sizeof(pose));initial_loads=state.city_loads;}
            if(t>=65 && t<225){
                pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(t%45<10)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_L3;
                if(t%45>=20 && t%45<25)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_R;
                effects+=state.skid_segments!=0;
            }
            if(state.radio_chunks!=last_chunk){
                if(last_tick && state.vblanks-last_tick>worst_gap)worst_gap=state.vblanks-last_tick;
                last_tick=state.vblanks;last_chunk=state.radio_chunks;
            }
            if(t==245){
                fclose(sound_capture);sound_capture=NULL;
                printf("Driving with horn and handbrake: station %d, %d SPU playback updates, %d cell loads, %d frames with tyre strips, longest observed progress interval %d VBlanks, %d underruns\n",
                       state.radio,last_chunk,state.city_loads-initial_loads,effects,worst_gap,state.radio_underruns);
                return !(last_chunk>10 && state.radio==1 && state.city_loads>initial_loads && effects && !state.radio_underruns && worst_gap<40);
            }
            continue;
        }
        if(variant && !strcmp(variant,"radio-arrival") && state.frames>=6){
            int t=state.frames-6;
            static int before,during,was_open;
            pressed=t==3?1u<<RETRO_DEVICE_ID_JOYPAD_UP:
                    t==50?1u<<RETRO_DEVICE_ID_JOYPAD_START:
                    t==55?1u<<RETRO_DEVICE_ID_JOYPAD_R:
                    t==145?1u<<RETRO_DEVICE_ID_JOYPAD_Y:0;
            if(t==50)before=state.radio_chunks;
            if(state.map_active){was_open=1;during=state.radio_chunks-before;}
            if(t==240){
                printf("District travel: %d SPU advances with map open, %d city loads, %d underruns\n",
                       during,state.city_loads,state.radio_underruns);
                return !(was_open && during>2 && !state.map_active && state.city_loads &&
                         state.radio==1 && !state.radio_underruns);
            }
            continue;
        }
        if(variant && !strcmp(variant,"xa-radio") && state.frames>=6){
            int t=state.frames-6;
            static int before_loads,before_audio;
            pressed=(t==5 || t==115)?1u<<RETRO_DEVICE_ID_JOYPAD_UP:0;
            if(t==45 || t==150){
                sound_capture=fopen(t==45?"build/disc/xa-flash.pcm":"build/disc/xa-vrock.pcm","wb");
                if(!sound_capture)return 1;
            }
            if(t==105 || t==210){fclose(sound_capture);sound_capture=NULL;}
            if(t==215){
                int pose[]={70*64,180*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
                before_loads=state.city_loads;before_audio=state.radio_chunks;
            }
            if(t==435){
                printf("Buffered station %d, position updates %d + %d after crossing, city loads %d, peak PCM %d\n",
                    state.radio,before_audio,state.radio_chunks-before_audio,state.city_loads-before_loads,peak);
                return !(state.radio==2 && before_audio>2 && state.radio_chunks>before_audio+2 &&
                         state.city_loads>before_loads && peak>0);
            }
            continue;
        }
        if(analog_skid && state.stream==3){
            static int start,marks;
            if(!start)start=state.frames;
            int t=state.frames-start;
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(t<3){int pose[]={40*64,35*64,0,45};memcpy(ram+address,pose,sizeof(pose));}
            steer_x=t>=3 && t<13?22000:0;
            if(state.skid_segments>marks){
                marks=state.skid_segments;snapshot="build/disc/analog-skid.ppm";want_capture=1;
            }
            if(t>=30){printf("Analog-only turn drew %d tyre strips\n",marks);return marks<2;}
            continue;
        }
        if(extras && state.stream==3){
            static int start,yaw,stick,mouse,taken,tracks,driven,last_phase,rolled,last_blanks,peak_switch;
            if(!start)start=state.frames;
            int t=state.frames-start;pressed=0;
            // Let the northern taxi spawn outside the player's 32 m exclusion
            // radius before placing the player beside its door.
            if(t==0 || t==5){
                int pose[]={54*64-230,(t==0?102:63)*64,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            // Hold each press through an analog-controller poll while the
            // arrival stream is busy. Entry and exit still require two edges.
            if((t>=9 && t<=12) || (t>=17 && t<=20))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            if(t==15){
                int pose[]={54*64-90,63*64,0};
                memcpy(ram+address+offsetof(struct State,player_x),pose,sizeof(pose));
            }
            if(t>54 && t<82 && state.front_roll!=last_phase)rolled++;
            last_phase=state.front_roll;
            if(t>=50 && t<=71 && state.vblanks-last_blanks>peak_switch)peak_switch=state.vblanks-last_blanks;
            last_blanks=state.vblanks;
            if(t==22)taken=!state.on_foot && state.vehicle_model==1;
            stick_x=t>=23 && t<32?25000:0;stick_y=stick_x/2;
            if(t==33){stick=state.orbit_yaw && state.orbit_pitch;yaw=state.orbit_yaw;}
            mouse_x=t>=35 && t<45?9:0;
            if(t==46)mouse=state.orbit_yaw!=yaw;
            if(t==48)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R3;
            if((t>=50 && t<52) || (t>=58 && t<60) || (t>=66 && t<68))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_UP;
            if((t>=54 && t<56) || (t>=62 && t<64))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_DOWN;
            if(t==70){snapshot="build/disc/station-hud.ppm";want_capture=1;}
            if(t>51 && t<82){pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_B;driven|=state.speed>20;}
            if(t>=82 && t<93){pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R;steer_x=24000;}
            if(state.skid_segments>tracks){tracks=state.skid_segments;snapshot="build/disc/traffic-skid.ppm";want_capture=1;}
            if(t==245){
                printf("taxi entry %d driving %d camera stick %d mouse %d device %u skid strips %d station %d chunks %d\n",taken,driven,stick,mouse,analog_device,tracks,state.radio,state.radio_chunks);
                printf("Moving taxi wheel phase advanced %d frames, longest station-switch frame %.1f ms\n",rolled,peak_switch*1000./60);
                return !(rolled>8 && taken && driven && stick && mouse && tracks && state.radio==1 && state.radio_chunks>=2);
            }
            continue;
        }
        if(variant && !strcmp(variant,"sidewalk-308") && state.stream==3){
            static int start,hits;
            if(!start){
                int pose[]={3334,19714,3133,0};
                memcpy(ram+address,pose,sizeof(pose));start=state.frames;hits=state.solid_hits;
            }
            int t=state.frames-start;
            pressed=t>55 && t<90?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t==50 || t==87){snapshot=t==50?"build/disc/sidewalk-308.ppm":"build/disc/sidewalk-308-impact.ppm";want_capture=1;}
            if(t==91){printf("308 sidewalk at %.2f %.2f: %d new contacts, last kind %d, %d facade pages\n",state.x/64.,state.y/64.,state.solid_hits-hits,state.solid_kind,state.building_pages);return 0;}
            continue;
        }
        if(variant && !strcmp(variant,"combat") && state.stream==3){
            static int phase,start,entered,last_shot,first_hit,jab_captured;
            int peaceful=0;
            memcpy(ram+address+offsetof(struct State,wanted),&peaceful,sizeof(peaceful));
            if(!start)start=state.frames;
            int t=state.frames-start;
            pressed=0;
            if(!entered){
                if(t==0){int pose[]={70*64,196*64,0,0};memcpy(ram+address,pose,sizeof(pose));}
                if(t==50)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
                if(state.on_foot){entered=1;start=state.frames;}
                if(t>90)return 1;
                continue;
            }
            int ped[9];
            memcpy(ped,ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff),sizeof(ped));
            if(t>140){printf("Combat phase %d stalled, hp %d, hits %d, shots %d, weapon %d ammo %d/%d, ped %d damage %d\n",phase,state.health,state.combat_hits,state.shots,state.weapon,state.clip_ammo,state.ammo,ped[0],ped[8]);return 1;}
            if(phase<4 && ped[0] && !(phase==1 && state.combat_hits)){
                int pose[]={ped[1],ped[2]-(phase==3?230:58),phase==0?2048:0};
                memcpy(ram+address+offsetof(struct State,player_x),pose,sizeof(pose));
            }
            if(phase==0 || phase==1 || phase==2 || phase==3){
                if(t==4)pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_A)|(phase==2?1u<<RETRO_DEVICE_ID_JOYPAD_R:0);
                if(phase==1 && state.combat_hits==1 && !jab_captured){
                    int retreat=state.player_x+112;
                    memcpy(ram+address+offsetof(struct State,player_x),&retreat,sizeof(retreat));
                    jab_captured=1;snapshot="build/disc/combat-jab.ppm";want_capture=1;
                }
                if(t==20 && phase==1){snapshot="build/disc/combat-standing.ppm";want_capture=1;}
                if(t==(phase==1?64:36)){
                    printf("Combat phase %d: hits %d, hp %d, ped damage %d, down %d, weapon %d, shots %d\n",phase,state.combat_hits,state.health,ped[8],ped[6],state.weapon,state.shots);
                    if(phase==0 && state.combat_hits)return 1;
                    if(phase==1){if(state.combat_hits!=1 || !ped[8] || state.health>=100){printf("Retaliation failed: hits %d, damage %d, HP %d, target (%d,%d,%d) player (%d,%d)\n",state.combat_hits,ped[8],state.health,ped[1],ped[2],ped[3],state.player_x,state.player_y);return 1;}first_hit=ped[8];}
                    if(phase==2){if(state.combat_hits!=2 || ped[8]<=first_hit || !ped[6])return 1;}
                    if(phase==3 && (state.weapon!=1 || state.shots!=1 || state.ammo!=33 || state.clip_ammo!=16))return 1;
                    phase++;start=state.frames;
                    if(phase==3 || phase==4)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R2;
                }
            }else{
                if(t==3)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_A;
                if(t==14 && state.shots==2){snapshot="build/disc/combat-shotgun.ppm";want_capture=1;}
                if(t==48){
                    if(state.weapon!=2 || state.ammo!=8-(state.shots-1) ||
                       state.clip_ammo!=(state.ammo?1:0))return 1;
                    if(last_shot==state.shots && !state.ammo){
                        printf("Jab missed behind, hit ahead for %d, kick knocked down, HP %d; pistol fired, shotgun reloaded and exhausted, %d shots.\n",first_hit,state.health,state.shots);
                        return !(state.shots==9 && !state.ammo);
                    }
                    static int idle_reloads;
                    if(last_shot==state.shots && ++idle_reloads>3){printf("Shotgun stalled: hp %d ammo %d clip %d foot %d weapon %d\n",state.health,state.ammo,state.clip_ammo,state.on_foot,state.weapon);return 1;}
                    if(last_shot!=state.shots)idle_reloads=0;
                    last_shot=state.shots;start=state.frames;
                }
            }
            continue;
        }
        if(variant && !strcmp(variant,"dakota") && state.stream==3){
            static int first,view;static char file[64];
            static const int headings[]={3442,3430,3454};
            if(!first)first=state.frames;
            int t=state.frames-first;
            if(t==0){int pose[]={4265,13747,headings[view],0};memcpy(ram+address,pose,sizeof(pose));}
            pressed=0;
            if(t==64){snprintf(file,sizeof(file),"build/disc/dakota-%d.ppm",view);snapshot=file;want_capture=1;}
            if(t==66){if(++view==3)return 0;first=state.frames+1;}
            continue;
        }
        if(variant && (!strcmp(variant,"bridge") || !strcmp(variant,"traffic-signal")) && state.stream==3){
            int signal=!strcmp(variant,"traffic-signal");
            static int start, supported, hits, pole_hit,wall_hit, pass;
            int sx=signal?(pass?5962:5949):-3386,sy=signal?(pass?48380:48201):38188;
            if(!start){
                start=state.frames;
                int pose[]={sx,sy,signal?(pass?2048:2862):253,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            int elapsed=state.frames-start;
            pressed=elapsed>=65?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(elapsed==64){
                snapshot="build/disc/bridge-deck.ppm";
                if(signal)snapshot=pass==0?"build/disc/traffic-intersection.ppm":
                    pass==1?"build/disc/traffic-signal.ppm":"build/disc/traffic-signal-return.ppm";
                want_capture=1;
                hits=state.solid_hits;pole_hit=wall_hit=supported=0;
            }
            if(elapsed>65){
                supported+=state.grounded==4;
                if(state.solid_hits>hits){pole_hit|=state.solid_kind==12;wall_hit|=state.solid_kind==5;}
                if(signal && pass==1 && elapsed==83){snapshot="build/disc/traffic-signal-fallen.ppm";want_capture=1;}
            }
            if(elapsed==(pass?85:104)){
                double meters=hypot(state.x-sx,state.y-sy)/64.;
                printf("%s approach: %.1f m driven, %d/%d frames on four wheels, %d contacts, kind %d\n",
                       signal?"Traffic signal":"Bridge",meters,supported,elapsed-65,state.solid_hits-hits,state.solid_kind);
                if(!signal)return !(meters>18 && supported==39 && state.solid_hits==hits);
                printf("Signal pass %d, pole contacts %d, static wall contacts %d\n",pass,pole_hit,wall_hit);
                if(!pass && (meters<10 || supported!=39 || wall_hit))return 1;
                if(pass && (meters<3 || (pass==1 && !pole_hit) || (pass==2 && pole_hit)))return 1;
                if(++pass==3)return 0;
                start=0;
            }
            continue;
        }
        if(variant && (!strcmp(variant,"ped-brush") || !strcmp(variant,"ped-sprint"))){
            static int start,initial_y,pushed,fallen;
            int *ped=(int*)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff));
            int sprint=!strcmp(variant,"ped-sprint");
            pressed=0;
            if(!start && state.frames>=12 && ped[0] && !ped[6]){
                int player[]={1,ped[1]+8,ped[2]-32,0};
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                memcpy(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff),ped+3,4);
                initial_y=player[2];start=state.frames;
            }
            if(start){
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_UP;
                if(sprint)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(abs(ped[4])>=6)pushed=1;
                if(ped[6]>state.frames)fallen=1;
                if(state.wanted || ped[8])return 1;
                if(state.frames>=start+20){
                    printf("Ped contact: pushed %d, fell %d, travelled %d, wanted %d\n",pushed,fallen,state.player_y-initial_y,state.wanted);
                    return !(pushed && fallen==sprint && state.player_y-initial_y>35);
                }
            }
            if(state.frames>260)return 1;
            continue;
        }
        if(variant && (!strcmp(variant,"pull-ped") || !strcmp(variant,"pull-driver"))){
            int driver=!strcmp(variant,"pull-driver"),t=state.frames;
            int *ped=(int*)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff));
            int *target=driver?(int*)(ram+(strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff)):ped;
            static int start,y;
            pressed=0;
            if(!start && t>=12 && target[0] && (driver || !ped[6])){
                int player[]={1,target[1]+(driver?85:10),target[2],0};
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                memcpy(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff),target+3,4);
                y=target[2];pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;start=t;
            }
            if(start && t==start+10){
                int *body=driver?(int*)(ram+(strtoul(getenv("VC_PULLED_DRIVER"),NULL,16)&0x1fffff)):ped;
                printf("Pulled %s, down timer %d, moved %.2f m, on foot %d\n",driver?"driver":"pedestrian",body[6],(body[2]-y)/64.,state.on_foot);
                return !body[0] || body[6]<=t || (driver?state.on_foot:!state.on_foot || body[2]<=y+20);
            }
            if(t>260)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"ped-sprites")){
            static const int distances[]={24,19,14,19,24};
            static const int expected[]={1,1,0,0,1};
            static int phase,ticks;
            int *ped=(int*)(ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff))+9;
            unsigned mask=*(unsigned*)(ram+(strtoul(getenv("VC_PED_SPRITES"),NULL,16)&0x1fffff));
            struct State *live=(struct State*)(ram+address);
            pressed=0;
            if(state.frames>160)return 1;
            if(phase==5){
                // Look down the northern sidewalk toward the second fixed walker.
                live->on_foot=1;live->player_heading=live->orbit_yaw=0;
                live->player_x=57*64;live->player_y=38*64;
                if(state.stream!=3 || ++ticks<24)continue;
                int distance=ped[2]-state.player_y+state.camera_distance;
                printf("Northern sidewalk: %.1f m, sprite %d\n",distance/64.,!!(mask&2));
                return !(ped[0] && distance>55*64 && (mask&2) && (state.actor_mask&8));
            }
            if(!ped[0] || state.frames<12)continue;
            if(++ticks==8){
                printf("Pedestrian at %d m: sprite %d, visible %d\n",distances[phase],!!(mask&2),!!(state.actor_mask&8));
                if(!(state.actor_mask&8) || !!(mask&2)!=expected[phase])return 1;
                ++phase;
                ticks=0;
                if(phase==5)continue;
            }
            live->on_foot=1;live->player_heading=live->orbit_yaw=0;
            live->player_x=ped[1];live->player_y=ped[2]-distances[phase]*64+state.camera_distance;
            *(int*)(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff))=ped[3];
            continue;
        }
        if(variant && !strcmp(variant,"ped-clearance") && state.frames>=6){
            static int checks,positioned,seen;
            int t=state.frames-6;
            pressed=0;
            if(!t){int pose[]={70*64,196*64,0,0};memcpy(ram+address,pose,sizeof(pose));}
            const unsigned base=strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff;
            const unsigned hulls=strtoul(getenv("VC_TRAFFIC_HULL"),NULL,16)&0x1fffff;
            for(int j=0;j<2;j++){
                int ped[9];memcpy(ped,ram+base+j*sizeof(ped),sizeof(ped));
                if(!ped[0] || ped[6])continue;
                if(t>=70 && !positioned){
                    int pose[]={ped[1],ped[2],1024,0};
                    memcpy(ram+address,pose,sizeof(pose));positioned=t;break;
                }
                if(!positioned || t<positioned+3)continue;
                for(int car=0;car<3;car++){
                    int h[]={1,state.x,state.y,state.vehicle_height-40,4096,0};
                    if(car)memcpy(h,ram+hulls+(car-1)*sizeof(h),sizeof(h));
                    if(!h[0] || abs(ped[3]-h[3])>80)continue;
                    int dx=ped[1]-h[1],dy=ped[2]-h[2];
                    int side=(dx*h[5]-dy*h[4])>>12,along=(dx*h[4]+dy*h[5])>>12;
                    if(abs(side)<86 && abs(along)<191){
                        printf("Pedestrian %d overlaps car %d at %d,%d\n",j,car,side,along);return 1;
                    }
                    seen|=1<<car;checks++;
                }
            }
            if(t>=205){printf("Pedestrian clearance after parking across path: %d checks, cars %x\n",checks,seen);return !(checks>100 && seen==7);}
            continue;
        }
        if(variant && (!strcmp(variant,"ped-light") || !strcmp(variant,"ped-heavy") || !strcmp(variant,"ped-hood")) && state.stream==3){
            static int start,impact_frame,ground,start_y,raised,carried,landed;
            int hood=!strcmp(variant,"ped-hood");
            if(!start)start=state.frames;
            int t=state.frames-start,heavy=!strcmp(variant,"ped-heavy");
            int ped[9];
            memcpy(ped,ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff),sizeof(ped));
            pressed=0;
            // A VBlank can interrupt a physics update that already read the old
            // position. Confirm the staged street before timing the impact.
            if(t<8 && (abs(state.x-70*64)>64 || abs(state.y-196*64)>64)){
                int pose[]={70*64,196*64,0,0};memcpy(ram+address,pose,sizeof(pose));
            }
            if(t==8 && (abs(state.x-70*64)>64 || abs(state.y-196*64)>64))return 1;
            if(t==65){
                if(!ped[0])return 1;
                int pose[]={ped[1],ped[2]-168,0,heavy?52:hood?32:20};
                ground=ped[3];start_y=ped[2];
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(t>65 && !impact_frame && ped[6]){
                impact_frame=t;
                printf("Vehicle hit: damage %d, fall timer %d\n",ped[8],ped[6]);
                // Move the car clear to distinguish recovery from a second wheel hit.
                int pose[]={ped[1],ped[2]-9*64,0,0};if(!hood)memcpy(ram+address,pose,sizeof(pose));
            }
            if(hood && impact_frame){
                if(ped[3]>ground+32){
                    raised=1;
                    if(ped[2]>start_y+64 && abs(ped[2]-state.y)<180)carried=1;
                }
                if(raised && abs(ped[3]-ground)<12 && abs(ped[1]-state.x)>60)landed=1;
            }
            if(heavy && impact_frame && t==impact_frame+35){snapshot="build/disc/pedestrian-pool.ppm";want_capture=1;}
            if(impact_frame && t==impact_frame+64){
                printf("After 64 frames: active %d, damage %d, %s\n",ped[0],ped[8],ped[6]?"down":"standing");
                if(hood){printf("Hood rise %d, carry %d, landing %d\n",raised,carried,landed);if(!raised || !carried || !landed)return 1;}
                return !(ped[0] && (heavy?(ped[8]==100 && ped[6] && state.blood_pools):(ped[8]>0 && ped[8]<100 && !ped[6])));
            }
            if(t>185)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"street-contact") && state.stream==3){
            static int start,phase,initial_hits,hit_frame,target_x,target_y,down_seen;
            if(!start)start=state.frames;
            int t=state.frames-start;
            if(t==0){
                int pose[]={-1058,21404,3307,0};
                if(phase>=1){pose[0]=70*64;pose[1]=196*64;pose[2]=0;}
                memcpy(ram+address,pose,sizeof(pose));initial_hits=state.solid_hits;
            }
            pressed=0;
            if(!phase){
                if(t>=65)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(t==94){
                    double meters=hypot(state.x+1058,state.y-21404)/64.;
                    printf("Reported curb: crossed %.1f m, contact %d, wheels %d\n",meters,state.solid_kind,state.grounded);
                    if(meters<10 || state.grounded!=4 || state.solid_kind!=12)return 1;
                    phase=1;start=state.frames+1;
                }
            }else{
                if(t==65){
                    const char *symbol=getenv(phase==1?"VC_PED_BODY":"VC_TRAFFIC_HULL");
                    if(!symbol)return 1;
                    int actor[6];memcpy(actor,ram+(strtoul(symbol,NULL,16)&0x1fffff),sizeof(actor));
                    if(!actor[0])return 1;
                    target_x=actor[1];target_y=actor[2];hit_frame=down_seen=0;
                    int pose[]={target_x,target_y-260,0,30};
                    memcpy(ram+address,pose,sizeof(pose));initial_hits=state.solid_hits;
                }
                if(t>=65)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(t>65 && !hit_frame && state.solid_hits>initial_hits && state.solid_kind==(phase==1?13:9)){
                    hit_frame=t;
                    printf("Moving %s contact at %.2f %.2f, kind %d\n",phase==1?"pedestrian":"vehicle",state.x/64.,state.y/64.,state.solid_kind);
                }
                if(hit_frame && phase==1){
                    int ped[8];memcpy(ped,ram+(strtoul(getenv("VC_PED_BODY"),NULL,16)&0x1fffff),sizeof(ped));
                    down_seen|=(ped[6]>state.frames);
                    if(down_seen && state.y>ped[2]+155){
                        printf("Car cleared the fallen pedestrian by %.2f m\n",(state.y-ped[2])/64.);
                        phase=2;start=state.frames+1;
                    }
                }else if(hit_frame && phase==2 && t>=hit_frame+12){
                    int hit[10];memcpy(hit,ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff),sizeof(hit));
                    double moved=hypot(hit[1]-target_x,hit[2]-target_y)/64.;
                    printf("Struck car moved %.2f m, body crush %.2f m\n",moved,hit[7]/64.);
                    return !(hit[0] && moved>1.0 && hit[7]>0);
                }
                if(t>125){printf("Actor contact timeout phase %d kind %d\n",phase,state.solid_kind);return 1;}
            }
            continue;
        }
        if(variant && !strcmp(variant,"macalpin") && state.stream==3){
            static int start,stage,initial_hits;
            if(!start)start=state.frames;
            int t=state.frames-start;
            if(t==0){
                int pose[]={stage==0?3232:(stage==1?52:50)*64,stage==0?9514:139*64,stage==0?3180:108,0};
                memcpy(ram+address,pose,sizeof(pose));initial_hits=state.solid_hits;
            }
            pressed=stage && t>30?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(stage==0 && t==64){snapshot="build/disc/macalpin-front.ppm";want_capture=1;}
            if(stage==1 && t==57){snapshot="build/disc/macalpin-sidewalk.ppm";want_capture=1;}
            if(stage==2 && state.solid_hits>initial_hits){
                printf("Solid contact kind %d at %.2f, %.2f on trunk approach.\n",state.solid_kind,state.x/64.,state.y/64.);
                return state.solid_kind!=11;
            }
            if(stage==1 && state.solid_hits>initial_hits){
                printf("Pavement blocked at %.2f, %.2f kind %d.\n",state.x/64.,state.y/64.,state.solid_kind);return 1;
            }
            if((stage==0 && t==66) || (stage==1 && state.y>=168*64 && t>30)){
                if(stage)printf("Passed Macalpin palm on pavement, %.1f m north, zero contacts.\n",state.y/64.-139);
                stage++;start=state.frames+1;
            }
            if(t>150)return 1;
            continue;
        }
        if(variant && (!strcmp(variant,"packer-jump") || !strcmp(variant,"packer-moving"))){
            int moving=!strcmp(variant,"packer-moving");
            static int start,base,highest,air;
            int x=40*64,y=-60*64,id;
            unsigned ids=strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff;
            memcpy(&id,ram+ids+4,4);
            if(state.frames==6){int pose[]={x,y,0,0};memcpy(ram+address,pose,sizeof(pose));}
            if(!start && state.frames>=65){
                int packer=39;
                if(id!=packer)memcpy(ram+(strtoul(getenv("VC_AMBIENT_REQUEST"),NULL,16)&0x1fffff)+4,&packer,4);
                else {start=state.frames;base=state.vehicle_height;}
            }
            if(!start){if(state.frames>400)return 1;continue;}
            int t=state.frames-start;
            int truck_y=y+50*64+(moving?6*t:0);
            int car[]={1,x+(moving?32:0),truck_y,base-40,0,0,0,0,0,0,0};
            memcpy(ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff),car,sizeof(car));
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(state.vehicle_height-base>highest)highest=state.vehicle_height-base;
            if(state.y>truck_y && state.y<truck_y+12*64 && state.vehicle_height-base>190 && !state.grounded)air++;
            if(t>240 || (state.y>truck_y+15*64 && air && state.grounded==4)){
                printf("Packer ramp travel %.2f m, rise %.2f m, airborne %d updates, hits %d\n",(state.y-y)/64.,highest/64.,air,state.solid_hits);
                printf("Last solid kind %d, wheels %d, speed %d\n",state.solid_kind,state.grounded,state.speed);
                return !(state.y>truck_y+15*64 && highest>190 && air && state.grounded==4);
            }
            continue;
        }
        if(variant && !strcmp(variant,"sidewalk344")){
            int t=state.frames;
            if(t==6){
                int pose[]={-2938,21983,928,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            static int initial_hits;
            if(t==85)initial_hits=state.solid_hits;
            pressed=t>=85?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(t>85 && state.x>=-34*64){
                printf("Passed sidewalk obstruction at %.2f %.2f, hits %d, wheels grounded %d\n",
                       state.x/64.,state.y/64.,state.solid_hits-initial_hits,state.grounded);
                return state.solid_hits!=initial_hits || state.grounded<3;
            }
            if(t==142)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"truck-queue")){
            pressed=0;
            // The parked truck has already been pushed off its original route.
            unsigned route=strtoul(getenv("VC_WALKERS"),NULL,16)&0x1fffff;
            unsigned impact=strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff;
            unsigned ids=strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff;
            unsigned request=strtoul(getenv("VC_AMBIENT_REQUEST"),NULL,16)&0x1fffff;
            int x=98*64,y=355*64,truck_y=y+56*64,truck=39,sedan=5;
            static int start,stopped;
            if(state.frames==6){int pose[]={x,y,0,0};memcpy(ram+address,pose,sizeof(pose));}
            if(!start && state.frames>=100){
                int loaded[2];memcpy(loaded,ram+ids+4,sizeof(loaded));
                if(loaded[0]!=truck)memcpy(ram+request+4,&truck,4);
                if(loaded[1]!=sedan)memcpy(ram+request+8,&sedan,4);
                if(loaded[0]==truck && loaded[1]==sedan){
                    int z=state.vehicle_height-40,sy=truck_y-17*64;
                    int parked[12]={1,x,truck_y,z,0};
                    int lane[17]={1,0,0,x,sy,z,0,100*64,0,0,100*64,0,x,sy,z,0,0};
                    memcpy(ram+impact,parked,sizeof(parked));
                    memcpy(ram+route+sizeof(lane),lane,sizeof(lane));
                    start=state.frames;
                }else if(state.frames>400){printf("Queue models %d and %d failed to load\n",loaded[0],loaded[1]);return 1;}
            }
            if(start && state.frames>start){
                int sy;memcpy(&sy,ram+route+(17+4)*4,4);
                // Packed truck tail is 644 units behind its origin. Sedan nose is 166 units ahead.
                int gap=truck_y-644-(sy+166);
                if(gap<0){printf("Queue gap %d at frame %d, route y %d\n",gap,state.frames-start,sy);return 1;}
                if(!stopped && state.frames-start>65){
                    if(gap>36){printf("Sedan stopped %d units short\n",gap);return 1;}
                    int hit[12]={1,x,sy,state.vehicle_height-40,0,0,48};
                    memcpy(ram+impact+sizeof(hit),hit,sizeof(hit));stopped=state.frames;
                }
                if(stopped && state.frames-stopped>=5){
                    int hit[12];memcpy(hit,ram+impact+sizeof(hit),sizeof(hit));
                    int final_gap=truck_y-644-(hit[2]+166);
                    printf("Stopped sedan %.2f m behind truck, gap after shunt %.2f m\n",gap/64.,final_gap/64.);
                    return final_gap<0 || hit[6]!=0;
                }
            }
            continue;
        }
        if(variant && !strcmp(variant,"traffic-close")){
            static int start,replacement,pending_frames;
            int x=8195,y=27514;
            pressed=0;
            if(state.frames==6){
                int pose[]={x,y,0,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            int id;
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff)+sizeof(int),sizeof(id));
            if(!start && state.frames>=100 && id>=0 && state.city_drawn && state.grounded==4)start=state.frames;
            if(!start){if(state.frames>300)return 1;continue;}
            int t=state.frames-start;
            if(t==0 || t==14 || t==28){
                int ahead=t==0?5:t==14?35:18;
                int car[]={1,x+(t?7:2)*64,y+ahead*64,state.vehicle_height-40,t?1300:0,0,0,0,0,0,0};
                memcpy(ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff),car,sizeof(car));
            }
            if(t==24){snapshot="build/disc/traffic-distant.ppm";want_capture=1;}
            if(t==38){snapshot="build/disc/traffic-medium.ppm";want_capture=1;}
            if(t==12 || t==26 || t==40){
                printf("Traffic model %d, %s, visible %d, full detail %d\n",id,
                       t==12?"beside player":t==26?"35 m ahead":"18 m ahead",state.actor_mask&1,state.traffic_near&1);
                if(!(state.actor_mask&1) || (state.traffic_near&1)!=(t==12))return 1;
                if(t==12){snapshot="build/disc/traffic-close.ppm";want_capture=1;}
            }
            if(t==42){
                int car[]={1,x-64,y+9*64,state.vehicle_height-40,1200,0,0,0,0,0,0};
                memcpy(ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff),car,sizeof(car));
            }
            if(t==48){snapshot="build/disc/traffic-road.ppm";want_capture=1;}
            if(t==51 && !(state.actor_mask&1))return 1;
            if(t==52 || t==66 || t==80){
                int distance=t==52?78:t==66?28:5;
                int car[]={1,x+2*64,y+distance*64,state.vehicle_height-40,0,0,0,0,0,0,0};
                memcpy(ram+(strtoul(getenv("VC_IMPACT"),NULL,16)&0x1fffff),car,sizeof(car));
            }
            if(t==63 || t==77){
                snapshot=t==63?"build/disc/traffic-sprite.ppm":"build/disc/traffic-lod.ppm";
                want_capture=1;
            }
            if(t==64 || t==78 || t==92){
                unsigned sprite;
                memcpy(&sprite,ram+(strtoul(getenv("VC_TRAFFIC_SPRITES"),NULL,16)&0x1fffff),sizeof(sprite));
                printf("Traffic approach frame %d, visible %d, sprite %u, full %d\n",t,state.actor_mask&1,sprite&1,state.traffic_near&1);
                if(!(state.actor_mask&1) || (sprite&1)!=(t==64) || (state.traffic_near&1)!=(t==92))return 1;
                if(t==92){
                    replacement=id==1?2:1;
                    unsigned requests=strtoul(getenv("VC_AMBIENT_REQUEST"),NULL,16)&0x1fffff;
                    memcpy(ram+requests+sizeof(int),&replacement,sizeof(replacement));
                }
            }
            if(t>92){
                unsigned sprite;
                memcpy(&sprite,ram+(strtoul(getenv("VC_TRAFFIC_SPRITES"),NULL,16)&0x1fffff),sizeof(sprite));
                if(!(state.actor_mask&1) || (sprite&1)){
                    printf("Nearby traffic lost its 3D mesh during CD handoff, frame %d, sprite %u\n",t,sprite&1);
                    return 1;
                }
                if(id==replacement){
                    printf("Near traffic stayed 3D through %d pending frames and loaded model %d\n",pending_frames,id);
                    return !pending_frames;
                }
                pending_frames++;
                if(t>=250)return 1;
            }
            continue;
        }
        if(variant && !strcmp(variant,"taxi") && state.stream==3){
            static int first;
            if(!first)first=state.frames;
            int t=state.frames-first-5;
            if(t<0){
                if(t==-5){
                    int pose[]={17*64,78*64,0,0};
                    memcpy(ram+address,pose,sizeof(pose));
                }
                pressed=0;continue;
            }
            if(t==0 || t==16 || t==32 || t==48){
                int rear=t%32!=0,dx=t>=32?6:0,dy=t>=32?37:0;
                int pose[]={(dx+(rear?53:54))*64,(dy+(rear?66:59))*64,rear?3840:2304,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=0;
            if(t==12 || t==28 || t==44 || t==60){
                if(!(state.traffic_near&(t<32?1:2)))return 1;
                static const char *shots[]={"build/disc/taxi-front.ppm","build/disc/taxi-rear.ppm","build/disc/sentinel-front.ppm","build/disc/sentinel-rear.ppm"};
                snapshot=shots[t/16];want_capture=1;
            }
            if(t==64){printf("Captured front and rear of detailed taxi and Sentinel.\n");return 0;}
            continue;
        }
        if(variant && (!strcmp(variant,"beach") || !strcmp(variant,"storefront")) && state.y>180*64){
            static int seeded,start_hits,seawall,sand_frame;
            int beach=!strcmp(variant,"beach");
            if(!seeded){
                int pose[]={75*64,195*64,beach?1024:3072,0};
                memcpy(ram+address,pose,sizeof(pose));seeded=state.frames;start_hits=state.solid_hits;
            }
            int t=state.frames-seeded;
            if(!beach){
                pressed=0;
                if(t==70){snapshot="build/disc/storefront.ppm";want_capture=1;}
                if(t==75)return !(state.building_pages && state.backdrop);
            }else{
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(t%40==0)printf("Beach x=%.2f y=%.2f hits=%d kind=%d support=%d speed=%d\n",state.x/64.,state.y/64.,state.solid_hits-start_hits,state.solid_kind,state.grounded,state.speed);
                if(!seawall && state.solid_hits>start_hits){
                    if(state.x<136*64 || state.x>141*64 || state.solid_kind!=5)return 1;
                    seawall=state.x;snapshot="build/disc/beach-seawall.ppm";want_capture=1;
                }
                if(seawall && !sand_frame){
                    pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
                    if(state.x<seawall-2*64){
                        int pose[]={150*64,195*64,1024,0};memcpy(ram+address,pose,sizeof(pose));
                        sand_frame=state.frames;start_hits=state.solid_hits;
                    }
                }else if(sand_frame && state.x>=186*64){
                    printf("Crossed the sidewalk and grass, stopped at mapped seawall x=%.2f, reversed clear; drove %.1f m on sand with %d hits and %d supported wheels.\n",seawall/64.,state.x/64.-150,state.solid_hits-start_hits,state.grounded);
                    return !(state.solid_hits==start_hits && state.grounded==4);
                }
                if(t>400)return 1;
            }
            continue;
        }
        if(variant && !strcmp(variant,"walking-detail")){
            int frame=state.frames;
            static int standing,minimum,start_x,start_y;
            static unsigned starting_slots,downgraded;
            pressed=0;
            if(frame==6){
                int player[]={1,6393,18833,3072};
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
            }
            if(frame==105){
                standing=minimum=state.building_pages;
                starting_slots=state.near_building_slots;
                start_x=state.player_x;start_y=state.player_y;
            }
            if(frame>=105 && frame<117)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_UP;
            if(frame>105 && frame<=117){
                downgraded|=starting_slots & state.far_building_slots;
                if(state.building_pages<minimum)minimum=state.building_pages;
            }
            if(frame==117){
                double travel=hypot(state.player_x-start_x,state.player_y-start_y)/64.;
                printf("On-foot detail: %d near pages standing, at least %d walking %.2f m\n",standing,minimum,travel);
                return !(standing>0 && minimum>0 && !downgraded && travel>0.25);
            }
            continue;
        }
        if(variant && !strcmp(variant,"pool-ramp769")){
            static int f;
            int pickup=60,id;
            if(state.frames==4)memcpy(ram+(strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff),&pickup,4);
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames>350)return 1;
            if(id!=pickup)continue;
            if(++f==1){
                int pose[]={-42*64,lround(769.73*64),3072,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=f>=80 && state.speed<16?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(state.x<=-55*64 || f==230){
                printf("Pool ramp X %.2f, height %.2f, contacts %d\n",state.x/64.,state.vehicle_height/64.,state.solid_hits);
                return state.x> -55*64 || state.vehicle_height<3*64 || state.grounded<3;
            }
            continue;
        }
        if(variant && !strcmp(variant,"alley-jump736")){
            int f=state.frames;
            if(f==6){
                int pose[]={1,lround(235.22*64),lround(736.61*64),2048},z=8;
                memcpy(ram+address+offsetof(struct State,on_foot),pose,sizeof(pose));
                memcpy(ram+(strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff),&z,4);
            }
            pressed=f>=85 && f<115?1u<<RETRO_DEVICE_ID_JOYPAD_Y:0;
            static int apex;
            if(state.jump_lift>apex)apex=state.jump_lift;
            if(f==145){
                printf("Alley jump ended Y %.2f, apex %.2f m\n",state.player_y/64.,apex/64.);
                return state.player_y>735*64 || apex<45 || state.jump_phase;
            }
            continue;
        }
        if(variant && !strcmp(variant,"drive1086")){
            int t=state.frames;
            int x0=lround(264.7*64),y0=lround(1086.17*64),heading=4032;
            if(t==6){int pose[]={x0,y0,heading,0};memcpy(ram+address,pose,sizeof(pose));}
            pressed=t>=85 && state.speed<6?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(state.y>=y0+6*64 || t>250){
                double angle=heading*(2*M_PI/4096.);
                double miss=((state.x-x0)*cos(angle)-(state.y-y0)*sin(angle))/64.;
                printf("Straight line, error %.3f m, travel %.2f m heading %d hits %d\n",miss,(state.y-y0)/64.,state.heading,state.solid_hits);
                return fabs(miss)>.05 || state.solid_hits || state.heading!=heading;
            }
            continue;
        }
        if(variant && !strcmp(variant,"station-wall-jump")){
            int f=state.frames,z;
            unsigned height=strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff;
            memcpy(&z,ram+height,4);pressed=0;
            if(f==6){
                int player[]={1,183*64,807*64,0},landing=65;
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                memcpy(ram+height,&landing,4);
            }
            static int apex,cleared;
            if(f>=110 && f<=180){
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_UP;
                if(f==180)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
                if(!state.jump_phase && state.player_y>808.7*64){
                    printf("Walk passed through station railing at height %.2f\n",z/64.);return 1;
                }
            }
            if(state.jump_phase && z>apex)apex=z;
            if(state.player_y>809*64 && z>=100)cleared=1;
            if(f==265){
                printf("Station wall jump reached Y %.2f, apex %.2f, landed %.2f, cleared %d\n",state.player_y/64.,apex/64.,z/64.,cleared);
                return !cleared || state.jump_phase || z>60;
            }
            continue;
        }
        if(variant && !strcmp(variant,"lake-ramp1157")){
            int f=state.frames;
            static int apex,flight;
            if(f==6){
                int pose[]={239*64,1157*64-6,3072,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=f>=90?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(f>90){
                if(state.vehicle_height>apex)apex=state.vehicle_height;
                if(state.x<230*64 && state.x>185*64 && !state.grounded)flight++;
                if(!state.grounded && flight){
                    short m[3][3];
                    unsigned view=strtoul(getenv("VC_CAR_VIEW"),NULL,16)&0x1fffff;
                    memcpy(m,ram+view,sizeof(m));
                    for(int i=0;i<3;i++)for(int j=i;j<3;j++){
                        int dot=0;
                        for(int row=0;row<3;row++)dot+=m[row][i]*m[row][j];
                        if(abs(dot-(i==j?4096*4096:0))>4096*4096/50){
                            printf("Airborne car matrix failed at X %.2f, dot %d\n",state.x/64.,dot);
                            return 1;
                        }
                    }
                }
                if((state.x<181*64 && state.grounded==4) || f>=310){
                    printf("Waterfront jump X %.2f, apex %.2f m, %d airborne frames, hits %d\n",state.x/64.,apex/64.,flight,state.solid_hits);
                    return state.grounded!=4 || state.x<164*64 || state.x>=181*64 || state.vehicle_height>2*64 || apex<5*64 || flight<5 || state.solid_hits;
                }
            }
            continue;
        }
        if(variant && !strcmp(variant,"bridge-drive817")){
            int f=state.frames,z;
            unsigned height=strtoul(getenv("VC_CHASSIS"),NULL,16)&0x1fffff;
            memcpy(&z,ram+height,4);
            if(f==6){
                int pose[]={128*64,817*64,3072,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=f>=90?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            static int climbed,previous_hits;
            if(state.solid_hits!=previous_hits){printf("Impact at %.2f %.2f height %.2f kind %d\n",state.x/64.,state.y/64.,z/64.,state.solid_kind);previous_hits=state.solid_hits;}
            if(f>90 && state.x<92*64 && z>3*64)climbed=1;
            if(f>90 && (state.x<77*64 || f>=410)){
                printf("Bridge drive X %.2f Y %.2f chassis %.2f, hits %d kind %d, climbed %d\n",state.x/64.,state.y/64.,z/64.,state.solid_hits,state.solid_kind,climbed);
                return !climbed || state.x>=77*64 || state.solid_hits;
            }
            continue;
        }
        if(variant && !strcmp(variant,"bridge-foot815")){
            int f=state.frames,z;
            unsigned height=strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff;
            memcpy(&z,ram+height,4);pressed=0;
            if(f==6){
                int player[]={1,130*64,816*64,3072},deck=-45;
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                memcpy(ram+height,&deck,4);
            }
            if(f>=100){
                pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_UP)|(1u<<RETRO_DEVICE_ID_JOYPAD_B);
                if(state.player_x<=124*64 && state.player_x>=118*64){
                    double expected=-.51+(122.05-state.player_x/64.)*.055;
                    if(fabs(z/64.-expected)>.14){
                        printf("Bridge deck mismatch X %.2f foot %.2f expected %.2f\n",state.player_x/64.,z/64.,expected);return 1;
                    }
                }
                if(state.player_x<=114*64){printf("Ran over bridge at Y 816, final height %.2f\n",z/64.);return 0;}
                if(f>450){printf("Bridge run stopped at X %.2f height %.2f\n",state.player_x/64.,z/64.);return 1;}
            }
            continue;
        }
        if(variant && !strcmp(variant,"hospital-stairs")){
            int f=state.frames,z;
            unsigned height=strtoul(getenv("VC_FOOT_HEIGHT"),NULL,16)&0x1fffff;
            memcpy(&z,ram+height,4);pressed=0;
            if(f==6){
                int player[]={1,-1091*64,805*64,3072},paving=24;
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                memcpy(ram+height,&paving,4);
            }
            static int landing,levels;
            if(f>=110){
                if(z>24 && z<152)levels|=1<<(z/12);
                if(state.player_x<=-1100*64 && abs(z-152)<=3)landing=1;
                if(landing && state.player_x>=-1091*64){
                    printf("Hospital stair round trip, %d intermediate heights, final %.2f m\n",__builtin_popcount((unsigned)levels),z/64.);
                    return __builtin_popcount((unsigned)levels)<7 || abs(z-24)>3;
                }
                pressed=1u<<(landing?RETRO_DEVICE_ID_JOYPAD_DOWN:RETRO_DEVICE_ID_JOYPAD_UP);
                if(f>550){printf("Hospital stairs stopped at %.2f %.2f height %.2f landing %d\n",state.player_x/64.,state.player_y/64.,z/64.,landing);return 1;}
            }
            continue;
        }
        if(variant && (!strcmp(variant,"station-stairs") || !strcmp(variant,"station-east-stairs"))){
            int east=!strcmp(variant,"station-east-stairs");
            int f=state.frames,z;
            const char *height=getenv("VC_FOOT_HEIGHT");
            if(!height)return 1;
            unsigned addr=strtoul(height,NULL,16)&0x1fffff;
            memcpy(&z,ram+addr,4);pressed=0;
            if(f==6){
                int player[]={1,east?11821:11670,east?51607:51673,east?1478:3526},landing=65;
                memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                memcpy(ram+addr,&landing,4);
            }
            static int bottom,descending_samples,ascending_samples;
            if(f>=100){
                if(!bottom && z< -38 && (east?state.player_x>187*64:state.player_x<179*64))bottom=f;
                if(z> -30 && z<48){
                    if(bottom)ascending_samples++;else descending_samples++;
                }
                if(bottom && (east?state.player_x<184.5*64:state.player_x>181.9*64) && z>56){
                    printf("Station stair round trip, %d descending and %d ascending slope samples, final height %.2f m\n",descending_samples,ascending_samples,z/64.);
                    return !descending_samples || !ascending_samples;
                }
                pressed=1u<<(bottom?RETRO_DEVICE_ID_JOYPAD_DOWN:RETRO_DEVICE_ID_JOYPAD_UP);
                if(f>450){printf("Stairs stopped at %.2f %.2f height %.2f bottom %d\n",state.player_x/64.,state.player_y/64.,z/64.,bottom);return 1;}
            }
            continue;
        }
        if(variant && !strcmp(variant,"bridge-rail")){
            int f=state.frames;
            if(f==6){
                int pose[]={-46*64,641*64,3072,0};memcpy(ram+address,pose,sizeof(pose));
            }
            pressed=f>=95?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(f==160){
                printf("West bridge rail: X %.2f Y %.2f contacts %d ground %d height %.2f m\n",
                    state.x/64.,state.y/64.,state.solid_hits,state.grounded,state.vehicle_height/64.);
                return !(state.solid_hits && state.x> -54*64 && state.x< -48*64 && state.grounded==4);
            }
            continue;
        }
        if(variant && (!strcmp(variant,"bumper-entry") || !strcmp(variant,"convertible-driver"))){
            int entry=!strcmp(variant,"bumper-entry"),id,model=entry?8:46;
            if(!getenv("VC_ROSTER_REQUEST") || !getenv("VC_ROSTER_IDS"))return 1;
            unsigned request=strtoul(getenv("VC_ROSTER_REQUEST"),NULL,16)&0x1fffff;
            if(state.frames==4)memcpy(ram+request,&model,4);
            memcpy(&id,ram+(strtoul(getenv("VC_ROSTER_IDS"),NULL,16)&0x1fffff),4);
            if(state.frames>240)return 1;
            if(id!=model)continue;
            static int t;t++;pressed=0;
            if(entry){
                if(t==12){
                    int player[]={1,state.x+(int)round(sin(state.heading*2*M_PI/4096)*264),
                                    state.y+(int)round(cos(state.heading*2*M_PI/4096)*264),state.heading};
                    memcpy(ram+address+offsetof(struct State,on_foot),player,sizeof(player));
                }
                if(t==14)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
                if(t==20){printf("Stretch front entry at 4.12 m from centre, seated %d\n",!state.on_foot);return state.on_foot;}
            }else{
                if(t==8)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_SELECT;
                int yaw=-760;memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,4);
                if(t==36){snapshot="build/disc/convertible-driver.ppm";want_capture=1;}
                if(t==39)return state.on_foot;
            }
            continue;
        }
        if(variant && !strcmp(variant,"run-jump")){
            static int start_y,start_tick,phases,apex,landed;
            int f=state.frames;
            pressed=0;
            if(f==10)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            if(f>=20 && f<55)pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_UP)|(1u<<RETRO_DEVICE_ID_JOYPAD_B);
            if(f==23){start_y=state.player_y;start_tick=state.vblanks;}
            if(f==54){
                double speed=(state.player_y-start_y)*60.0/(64*(state.vblanks-start_tick));
                printf("Ground run %.2f m/s\n",speed);
                if(!state.on_foot || speed<6.1 || speed>6.8)return 1;
            }
            if(f>=55 && f<120)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
            if(state.jump_phase){
                if(landed)return 1;
                phases|=1<<state.jump_phase;
                if(state.jump_lift>apex){apex=state.jump_lift;snapshot="build/disc/player-jump.ppm";want_capture=1;}
            }else if(phases==14)landed=1;
            if(f==125){
                printf("Jump phases %x, peak %.2f m, landed %d, final lift %d\n",phases,apex/64.,landed,state.jump_lift);
                return !(landed && apex>=45 && apex<=70 && state.jump_lift==0);
            }
            continue;
        }
        if(variant && !strcmp(variant,"bush-lod")){
            // Six bearings across the Ocean Drive bushes, then approach the mesh.
            static const int cameras[][3]={
                {65,-55,0},{4,-20,683},{55,222,1365},{110,254,2048},
                {126,52,2731},{126,-20,3413},{65,-4,0}
            };
            static unsigned seen,near;
            static char shot[64];
            int t=state.frames-6;
            pressed=0;
            if(t<0)continue;
            int leg=t/90,tick=t%90;
            if(leg==7){
                printf("Bush sprite bearings %02x, close mesh %u\n",seen,near!=0);
                return seen!=63 || !near;
            }
            if(tick<3){
                int pose[]={cameras[leg][0]*64,cameras[leg][1]*64,cameras[leg][2],0};
                memcpy(ram+address,pose,sizeof(pose));
                memset(ram+address+offsetof(struct State,orbit_yaw),0,sizeof(int));
            }
            if(tick>=55){
                if(leg<6)seen|=state.bush_views&(1u<<leg);
                else near|=state.bush_views&64;
            }
            if(tick==80){
                snprintf(shot,sizeof(shot),"build/disc/bush-view-%d.ppm",leg);
                snapshot=shot;want_capture=1;
            }
            continue;
        }
        if(variant && !strcmp(variant,"foliage-view")){
            pressed=0;
            if(state.frames==6){
                int pose[]={40*64,16*64,1024,0};
                memcpy(ram+address,pose,sizeof(pose));
            }
            if(state.frames==80){snapshot="build/disc/ocean-bushes.ppm";want_capture=1;}
            if(state.frames==82)return !(state.grounded==4 && state.building_pages+state.backdrop>0);
            continue;
        }
        if(variant && !strcmp(variant,"city-curb") && state.y>185*64){
            static int seeded,first_crossing,top;
            if(!seeded){
                int pose[]={75*64,195*64,1024,0};
                memcpy(ram+address,pose,sizeof(pose));seeded=state.frames;
                first_crossing=state.curb_crossings;
            }else if(!top && state.x>=84*64){
                top=state.x;
                snapshot="build/disc/city-pavement.ppm";want_capture=1;
            }else if(top && state.x<=76*64){
                printf("Retail streamed curb: drove to x=%.2f m, reversed to x=%.2f m, rise=%d/64 m, crossings=%d, supported wheels=%d\n",top/64.,state.x/64.,state.curb_rise,state.curb_crossings-first_crossing,state.grounded);
                return !(state.grounded==4 && state.curb_crossings>first_crossing);
            }
            pressed=1u<<(top?RETRO_DEVICE_ID_JOYPAD_Y:RETRO_DEVICE_ID_JOYPAD_B);
            if(state.frames-seeded>150){printf("Streamed curb stalled at %.2f, contacts=%d\n",state.x/64.,state.solid_kind);return 1;}
            continue;
        }
        if(variant && (aim_strafe || !strcmp(variant,"combat") || !strcmp(variant,"gunshot-flee") || !strcmp(variant,"gunshot-death") || !strcmp(variant,"aim-target") || !strcmp(variant,"weapon-aim") || !strcmp(variant,"dakota") || !strcmp(variant,"ped-hood") || !strcmp(variant,"ped-heavy") || !strcmp(variant,"ped-light") || !strcmp(variant,"traffic-signal") || !strcmp(variant,"bridge") || !strcmp(variant,"street-contact") || !strcmp(variant,"macalpin") || !strcmp(variant,"taxi") || !strcmp(variant,"city-drive") || !strcmp(variant,"city-curb") || !strcmp(variant,"beach") || !strcmp(variant,"storefront"))){
            static int point,remote_frame,remote_blanks,peak,previous,first_loads,previous_loads;
            static int timed_frames[2],timed_vblanks[2];
            static int hotel_lod_frames;
            static const int waypoints[][2]={{55,110},{65,150},{71,181},{76,219},{78,248},{80,276},{86,305},{93,324}};
            double x=state.x/64.,y=state.y/64.;
            while(point<7 && y>=waypoints[point][1]-4)point++;
            if(y>=140 && !remote_frame){remote_frame=state.frames;remote_blanks=state.vblanks;first_loads=state.city_loads;}
            if(remote_frame && state.frames>remote_frame){
                int elapsed=state.vblanks-previous;
                int loaded=state.city_loads!=previous_loads;
                if(!strcmp(variant,"city-drive")){
                    if(state.duplicate_building_slots){
                        puts("Hotel skyline and streamed mesh both selected");
                        return 1;
                    }
                    if(state.skyline_slots)hotel_lod_frames++;
                }
                timed_frames[loaded]++;
                timed_vblanks[loaded]+=elapsed;
                if(elapsed>peak)peak=elapsed;
            }
            previous_loads=state.city_loads;
            previous=state.vblanks;
            if(state.frames%100==0)printf("City drive frame %d at %.1f %.1f loaded %d drawn %d paths %x speed %d contact %d hits %d\n",state.frames,x,y,state.city_loads,state.city_drawn,state.path_moves,state.speed,state.solid_kind,state.hits);
            if(state.frames==240){snapshot="build/disc/city-street.ppm";want_capture=1;}
            if(y>=320 || state.frames>800){
                double fps=remote_frame && state.vblanks>remote_blanks ? (state.frames-remote_frame)*av.timing.fps/(state.vblanks-remote_blanks) : 0;
                printf("Continuous drive from hotel to (%.2f,%.2f), %d loads, path travel %d/%d, %.2f FPS, max %d VBlanks\n",x,y,state.city_loads,state.path_distance[0],state.path_distance[1],fps,peak);
                printf("Wheels in contact at route end: %d\n",state.grounded);
                if(!strcmp(variant,"city-drive")){
                    printf("Hotel skyline handoff active on %d timed frames\n",hotel_lod_frames);
                    if(!hotel_lod_frames)return 1;
                }
                int target=moving_fps_target();
                if(target){
                    if(fps<=0){puts("No timed driving frames");return 1;}
                    printf("Moving frame budget: %.1f ms/frame, target %.1f ms/frame (%d FPS)\n",1000./fps,1000./target,target);
                    for(int loaded=0;loaded<=1;loaded++)if(timed_frames[loaded])
                        printf("Frames %s a city cell load completion: %d at %.1f ms/frame\n",
                               loaded?"with":"without",timed_frames[loaded],1000.*timed_vblanks[loaded]/(timed_frames[loaded]*av.timing.fps));
                    if(fps<target)return 1;
                }
                return !(y>=320 && state.city_loads>first_loads && state.city_drawn && state.grounded==4 && (state.path_moves&5)==5);
            }
            double target_x=waypoints[point][0], target_y=waypoints[point][1];
            // Waypoints follow the road centre. Drive the northbound lane.
            if(!strcmp(variant,"city-drive"))target_x+=2.8;
            int head=(int)lround(atan2(target_x-x,target_y-y)*4096/(2*M_PI));
            int error=((head-state.heading+6144)&4095)-2048;
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(error< -64)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_LEFT;
            if(error>64)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            continue;
        }
        if(variant && !strcmp(variant,"arrival-fallback")){
            static int selected,damaged;
            int buffered;
            unsigned buffer_address=strtoul(getenv("VC_ARRIVAL_BUFFERED"),NULL,16)&0x1fffff;
            memcpy(&buffered,ram+buffer_address,sizeof(buffered));
            pressed=0;
            if(state.frames==6)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_START;
            if(state.map_active && !selected){pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R;selected=1;}
            if(state.map_active && buffered==1 && !damaged){
                // Simulate an unreadable destination bundle after the CD transfer.
                unsigned arena=strtoul(getenv("VC_COMMAND_ARENA"),NULL,16)&0x1fffff;
                memset(ram+arena,0,4);
                damaged=1;
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
            }
            if(damaged && !state.map_active && state.x< -47000 && state.y>152000 && state.grounded==4 && state.city_drawn){
                puts("Downtown loaded from terrain cells after rejected arrival bundle");
                return 0;
            }
            if(state.frames>240)return 1;
            continue;
        }
        if(variant && !strcmp(variant,"districts")){
            static int phase,start,place,x0,y0,requested,first_visible,ready_at,first_scene,near_seen,far_seen,car_detail;
            static const char *shots[]={"downtown","airport","vice-point","little-havana","starfish","viceport","washington"};
            static char file[100];
            int t=state.frames-start;pressed=0;
            if(phase==0 && t>=6){
                if(state.map_active){phase=1;start=state.frames;}
                else pressed=1u<<RETRO_DEVICE_ID_JOYPAD_START;
            }
            else if(phase==1 && t==4)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R;
            else if(phase==1 && t==8){pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;phase=2;start=state.frames;requested=frame;first_visible=ready_at=first_scene=near_seen=far_seen=car_detail=0;}
            else if(phase==2 && state.map_active && t<6)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
            else if(phase==2 && !state.map_active){first_scene=frame-requested;phase=3;start=state.frames;x0=state.x;y0=state.y;}
            else if(phase==3){
                if(state.building_pages>near_seen)near_seen=state.building_pages;if(state.backdrop>far_seen)far_seen=state.backdrop;car_detail|=state.traffic_near;
                if(!first_visible && state.city_drawn>0)first_visible=frame-requested;
                if(!ready_at && state.city_drawn>=4)ready_at=frame-requested;
                if(t==3){snprintf(file,sizeof(file),"build/disc/arrival-%s.ppm",shots[place]);snapshot=file;want_capture=1;}
                if(t>=30 && t<68)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(t==54){snprintf(file,sizeof(file),"build/disc/district-%s.ppm",shots[place]);snapshot=file;want_capture=1;}
                if(t==70){
                    printf("District %s position=(%.1f,%.1f) drove %.1f m, cells=%d supports=%d actors=%x\n",shots[place],x0/64.,y0/64.,hypot(state.x-x0,state.y-y0)/64.,state.city_drawn,state.grounded,state.path_moves);
                    printf("Arrival %s first detail %d vblanks, four visible cells %d vblanks\n",shots[place],first_visible,ready_at);
                    if(!state.city_drawn || hypot(state.x-x0,state.y-y0)<3*64 || state.grounded!=4)return 1;
                    printf("First playable %d VBlanks, near mesh pages %d, far mesh pages %d, intact cars %x, peak packets %d\n",first_scene,near_seen,far_seen,car_detail,state.max_packets);
                    if(!(near_seen || far_seen) || state.max_packets>=5000)return 1;
                    if(++place==7)return 0;
                    start=state.frames;phase=0;
                }
            }
            if(t>180){printf("District %s timed out in phase %d, map %d at frame %d\n",shots[place],phase,state.map_active,state.frames);return 1;}
            continue;
        }
        if(variant && !strcmp(variant,"library")){
            int f=state.frames;
            pressed=0;
            if(f==5)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            if(f==8 || f==84)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_SELECT;
            if(f>=12 && f<=14)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_DOWN;
            if(f==17)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(f==30 || f==46){
                if(!state.clip_preview)return 1;
                snapshot=f==30?"build/disc/clip-a.ppm":"build/disc/clip-b.ppm";want_capture=1;
            }
            if(f>=90 && f<=100)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_SELECT;
            if((f>=90 && f<=92) || (f>=97 && f<=100))pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_L2;
            if(f==105){
                printf("Midnight %d, lamps on screen %d, exited preview %d\n",state.clock_minute,state.lamps_visible,!state.clip_preview);
                if(state.clock_minute>60 || !state.lamps_visible || state.clip_preview)return 1;
                snapshot="build/disc/night.ppm";want_capture=1;
            }
            if(f==108)return 0;
            continue;
        }
        if(variant && !strcmp(variant,"animation")){
            int f=state.frames;
            static char filename[100];
            static int seen[4],base_y,run_start,backstep_start;
            pressed=0;
            // Hold exit through the controller poll during the initial CD read.
            if(f>=5 && f<=7 && !state.on_foot)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            if(f>10){
                if(!state.on_foot)return 1;
                int section=f<80?0:f<115?1:f<155?2:3;
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R3;
                if(section==1 || section==2)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_UP;
                if(section==2)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(section==3)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_DOWN;
                if(f==79)base_y=state.player_y;
                if(f==114){if(state.player_y<=base_y)return 1;run_start=state.player_y;}
                if(f==154){
                    backstep_start=state.player_y;
                    if(backstep_start-run_start<=run_start-base_y)return 1;
                }
                if(f%3==0 && f<184){
                    snprintf(filename,sizeof(filename),"build/disc/anim-%03d.ppm",f);
                    snapshot=filename;want_capture=1;seen[section]++;
                }
                if(f==185){
                    printf("Idle, walk, run, backstep captured (%d/%d/%d/%d frames), %d footfalls.\n",
                           seen[0],seen[1],seen[2],seen[3],state.steps);
                    return !(state.steps>=6 && state.player_y<backstep_start);
                }
            }
            continue;
        }
        if(variant && !strcmp(variant,"player")){
            int f=state.frames;
            static int idle_peak,horn_peak,step_peak,start_y;
            pressed=0;
            if(f==3)sound_capture=fopen("build/disc/gameplay.pcm","wb");
            if(f==17){idle_peak=peak;peak=0;}
            if(f>=18 && f<=27)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_L3;
            if(f==30){horn_peak=peak;peak=0;}
            if(f>=32 && f<=34)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            if(f==39){
                if(!state.on_foot){printf("Exit failed\n");return 1;}
                start_y=state.player_y;
            }
            if(f==55)peak=0;
            if(f>=56 && f<78)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_UP;
            if(f==78){
                step_peak=peak;
                if(state.player_y<start_y+90 || !state.steps){printf("Walk failed: dy=%d steps=%d\n",state.player_y-start_y,state.steps);return 1;}
            }
            if(f>=79 && f<=98)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R3;
            if(f==89){snapshot="build/disc/tommy.ppm";want_capture=1;}
            // Walk back to the door. Backward and forward strides differ.
            if(f>=100 && state.on_foot){
                if(state.player_y>start_y+24)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_DOWN;
                else if((f%8)<4)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_X;
            }
            if(f==210){
                printf("Tommy exited, walked %d steps, re-entered=%d. Captured PCM peaks: engine %d, horn %d, footsteps %d; refresh %.0f Hz.\n",
                       state.steps,!state.on_foot,idle_peak,horn_peak,step_peak,av.timing.sample_rate);
                fclose(sound_capture);sound_capture=NULL;
                return !(!state.on_foot && state.steps>=2 && idle_peak>30 && horn_peak>30 && step_peak>30);
            }
            continue;
        }
        if(variant && (!strcmp(variant,"stream") || !strcmp(variant,"night-drive") || !strcmp(variant,"north-wall"))){
            static int start_vblanks,start_frame,previous,worst,seen_read,ready_y,captured,actors;
            actors|=state.actor_mask;
            static int reversing,contact,wall_setup;
            int wall=!strcmp(variant,"north-wall");
            if(wall && state.stream==3){
                if(!wall_setup){
                    int pose[]={42*64,100*64,3072,0};
                    memcpy(ram+address,pose,sizeof(pose));wall_setup=1;
                }else if(state.solid_kind==5 && !contact){
                    contact=state.x;
                    snapshot="build/disc/north-wall.ppm";want_capture=1;
                }
                pressed=1u<<(contact?RETRO_DEVICE_ID_JOYPAD_Y:RETRO_DEVICE_ID_JOYPAD_B);
                if(contact && state.x>contact+64){
                    printf("Streamed facade blocked car at x=%.2f m; reversed clear.\n",contact/64.);
                    return 0;
                }
                if(state.frames>300){printf("Facade replay stalled: %.2f %.2f kind %d\n",state.x/64.,state.y/64.,state.solid_kind);return 1;}
                continue;
            }
            if(reversing){
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
                if(state.y<40*64){
                    printf("Returned across seam under reverse power, %d wheels supported.\n",state.grounded);
                    return !(state.grounded==4 && !state.hits);
                }
                if(state.frames>700)return 1;
                continue;
            }
            if(state.stream==1)seen_read=1;
            if(state.stream==3 && !ready_y)ready_y=state.y;
            if(!start_frame && state.y>=8*64){start_frame=state.frames;start_vblanks=state.vblanks;}
            if(start_frame && state.vblanks-previous>worst){
                worst=state.vblanks-previous;
                printf("Crossing frame %d at %.1f m, %d VBlanks, near traffic mask %x, stream %d\n",state.frames,state.y/64.,worst,state.traffic_near,state.stream);
            }
            previous=state.vblanks;
            int dark=!strcmp(variant,"night-drive");
            if(!captured && state.y>84*64){snapshot=dark?"build/disc/night-drive.ppm":"build/disc/next-block.ppm";want_capture=1;captured=1;}
            if(state.y>59*64 && state.y<60*64 && !wall && !dark){
                snapshot="build/disc/street-actors.ppm";want_capture=1;
            }
            if(state.y>115*64 || state.frames>360){
                printf("Street actor render mask %x\n",actors);
                if(actors!=15 || (dark && state.clock_minute>60))return 1;
                double fps=(state.frames-start_frame)*av.timing.fps/(state.vblanks-start_vblanks);
                printf("CD crossing: read=%d ready_y=%.1f end=(%.1f,%.1f) supports=%d hits=%d fps=%.2f worst=%d VBlanks\n",
                       seen_read,ready_y/64.,state.x/64.,state.y/64.,state.grounded,state.hits,fps,worst);
                if(!(seen_read && ready_y && ready_y<43*64 && state.y>115*64 && captured && state.grounded==4 && !state.hits && fps>=20 && worst<=3))return 1;
                reversing=1;
            }
            double target_x=34+.21*(state.y/64.+12);
            int desired=(int)lround(atan2(target_x-state.x/64.,12.)*4096/(2*M_PI));
            int error=((desired-state.heading+6144)&4095)-2048;
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(dark && state.clock_minute>=360 && state.frames%6==0)pressed|=(1u<<RETRO_DEVICE_ID_JOYPAD_L2)|(1u<<RETRO_DEVICE_ID_JOYPAD_SELECT);
            if(error< -65)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_LEFT;
            if(error>65)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            continue;
        }
        if(variant && !strcmp(variant,"radar-compass")){
            static const char *shots[]={"build/disc/radar-n.ppm","build/disc/radar-e.ppm","build/disc/radar-s.ppm","build/disc/radar-w.ppm"};
            int t=state.frames-8;
            if(t>=0 && t<32){
                int heading=(t/8)*1024;
                memcpy(ram+address+offsetof(struct State,heading),&heading,4);
                if(t%8==5){snapshot=shots[t/8];want_capture=1;}
            }
            if(t>=34)return 0;
            continue;
        }
        if(variant && !strcmp(variant,"handbrake-wheels")){
            static int rear,front,front_moved;
            int t=state.frames-8;
            if(t<0)continue;
            if(!t){int pose[]={40*64,35*64,0,48};memcpy(ram+address,pose,sizeof(pose));}
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(t<10)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_R;
            if(t==2){rear=state.rear_roll;front=state.front_roll;}
            if(t>=3 && t<=10){
                if(state.rear_roll!=rear)return 1;
                front_moved|=state.front_roll!=front;
            }
            if(t==5){int fronts=10;memcpy(ram+address+offsetof(struct State,wheel_mask),&fronts,4);}
            if(t==15){
                printf("Rear phase held %d, after release %d, front moved %d\n",rear,state.rear_roll,front_moved);
                return !(front_moved && state.rear_roll!=rear);
            }
            continue;
        }
        if(variant && (strstr(variant,"j-turn")!=NULL || !strcmp(variant,"handbrake-turn"))){
            static int turned,peak_speed,previous,phase,release,brake_start;
            int reverse=strstr(variant,"j-turn")!=NULL,t=state.frames-8;
            if(t==0 && !reverse){
                int pose[]={40*64,35*64,128,reverse?0:50};
                memcpy(ram+address,pose,sizeof(pose));
                previous=128;
            }
            if(t<0)continue;
            if(t>0)turned+=((state.heading-previous+2048)&4095)-2048;
            previous=t || reverse?state.heading:128;
            if(-state.speed>peak_speed)peak_speed=-state.speed;
            if(!phase && (!reverse || state.speed<=-25)){phase=1;brake_start=t;}
            if(phase==1 && abs(turned)>=700){phase=2;release=t;}
            pressed=phase==2?1u<<RETRO_DEVICE_ID_JOYPAD_B:
                    reverse?1u<<RETRO_DEVICE_ID_JOYPAD_Y:1u<<RETRO_DEVICE_ID_JOYPAD_R;
            if(phase==1 && reverse){pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R;steer_x=strstr(variant,"left")?-32767:32767;}
            else steer_x=0;
            if(phase==1 && strstr(variant,"lift-off"))pressed=0;
            if(phase==1 && strstr(variant,"brake-first") && t-brake_start<2)steer_x=0;
            if(phase==1 && !reverse)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            if((phase==2 && t-release>=(reverse?40:25)) || t>=125){
                printf("%s: reverse peak %d, turn %.0f degrees, exit speed %d, yaw %.1f degrees/update\n",variant,peak_speed,turned*360./4096,state.speed,state.yaw_velocity*360./(4096*256));
                return !(phase==2 && (!reverse || (abs(turned)>=1750 && abs(turned)<=2350)) && state.speed>0 && abs(state.yaw_velocity)<12*256);
            }
            continue;
        }
        if(variant && !strcmp(variant,"reverse-lock")){
            static int start_heading;
            if(state.frames==8)start_heading=state.heading;
            if(state.frames>=8)pressed=(1u<<RETRO_DEVICE_ID_JOYPAD_Y)|(1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT);
            if(state.frames==43){
                int turn=((state.heading-start_heading+2048)&4095)-2048;
                printf("Full right reverse: speed %d, heading change %.1f degrees\n",state.speed,turn*360./4096);
                return !(state.speed<0 && turn< -230 && turn> -1500);
            }
            continue;
        }
        if(variant && !strcmp(variant,"chase-orbit")){
            int t=state.frames;
            pressed=0;
            if(t==10){
                int yaw=1024;
                memcpy(ram+address+offsetof(struct State,orbit_yaw),&yaw,4);
            }
            if(t==20 && state.orbit_yaw!=1024)return 1;
            if(t>=20 && t<60)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(t==55 && abs(((state.orbit_yaw+2048)&4095)-2048)>100)return 1;
            if(t==56){
                int heading=(state.heading+512)&4095;
                memcpy(ram+address+offsetof(struct State,heading),&heading,4);
            }
            // If the host wrote the turn after chase_camera ran, its first
            // response is visible one sample later.
            static int turn_lag;
            if(t==57 || t==58)turn_lag|=abs(((state.orbit_yaw+2048)&4095)-2048)>=150;
            if(t==58 && !turn_lag)return 1;
            if(t>=60){
                // Repeat a clear reverse segment while the chase camera swings around.
                int speed=-18,x=28*64,y=-28*64;
                memcpy(ram+address+offsetof(struct State,speed),&speed,4);
                memcpy(ram+address+offsetof(struct State,x),&x,4);
                memcpy(ram+address+offsetof(struct State,y),&y,4);
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
            }
            if(t==125){
                printf("Stopped orbit held, forward recentered, turn lagged, reverse yaw %d/4096\n",state.orbit_yaw);
                return abs(state.orbit_yaw-2048)>100;
            }
            continue;
        }
        if(slow_map){
            int f=state.frames;
            pressed=(f>=30 && f<=32) || (f>=54 && f<=56) ? 1u<<RETRO_DEVICE_ID_JOYPAD_START : 0;
            if(f==40 || f==52){
                const char *stats=(const char *)ram+(strtoul(getenv("VC_MAP_STATS"),NULL,16)&0x1fffff);
                const char *phase=(const char *)ram+(strtoul(getenv("VC_MAP_PHASE"),NULL,16)&0x1fffff);
                int fps=0;
                printf("Map frame %d: %.48s; %.48s\n",f,stats,phase);
                if(!state.map_active || sscanf(stats,"GAME FPS %d",&fps)!=1 || fps<5 || fps>7 || !strchr(phase,'/') || strstr(phase,"NO FRAME"))return 1;
                if(f==40){snapshot="build/disc/slow-map-report.ppm";want_capture=1;}
            }
            if(f==60)return state.map_active;
            continue;
        }
        if(variant && !strcmp(variant,"map")){
            int frame=state.frames;
            pressed=0;
            if((frame>=6 && frame<=9) || (frame>=36 && frame<=39))pressed=1u<<RETRO_DEVICE_ID_JOYPAD_START;
            if(frame>=16 && frame<=18)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
            if(frame>=21 && frame<27)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            if(frame==13 || frame==30){
                if(!state.map_active || state.map_zoomed!=(frame==30) ||
                   (frame==30 && state.map_center_x<=256))return 1;
                snapshot=frame==13?"build/disc/city-overview.ppm":"build/disc/city-zoom.ppm";
                want_capture=1;
            }
            if(frame==43){
                printf("Map opened, zoomed, panned, returned to driving: %d\n",!state.map_active);
                return state.map_active;
            }
            continue;
        }
        if(solid && state.frames>=5){
            static int observed_worst=0;
            if(state.worst>observed_worst){
                printf("Contact replay: frame=%d interval=%d VBlanks, hits=%d position=(%.2f,%.2f)\n",state.frames,state.worst,state.solid_hits,state.x/64.,state.y/64.);
                observed_worst=state.worst;
            }
            const int heading=solid==1?3072:135;
            if(state.frames==5){
                struct {int x,y,heading,speed;} pose={
                    solid==1?25*64:solid==3?1730:1130,
                    solid==1?8*64:solid==3?1144:-1820,heading,0};
                memcpy(ram+address,&pose,sizeof(pose));
            } else {
                pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(state.solid_kind && state.solid_kind!=12 && state.solid_kind!=solid)return 1;
                if(!contact_frame && state.solid_kind==solid){
                    contact_frame=state.frames;contact_x=state.x;contact_y=state.y;
                }
                if(contact_frame){
                    int advance=solid==1?contact_x-state.x:state.y-contact_y;
                    if(advance>max_advance)max_advance=advance;
                    if(state.frames-contact_frame>=12)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
                    if(advance < -64 && state.frames-contact_frame>=12){
                        printf("Solid %d: blocked at (%.2f,%.2f), forward creep %.3f m, reversed clear; worst %d VBlanks\n",
                            solid,contact_x/64.,contact_y/64.,max_advance/64.,state.worst);
                        int ok=max_advance<=16 && state.solid_kind==solid;
                        retro_unload_game();retro_deinit();return ok?0:1;
                    }
                }
                if(state.frames==100){printf("Solid test stalled: target=%d pos=(%d,%d) hits=%d speed=%d\n",solid,state.x,state.y,state.solid_hits,state.speed);return 1;}
            }
            continue;
        }
        if ((camera || palm_cam) && state.frames>=5) {
            if (state.frames==5) {
                // Seed a stationary car on the hotel-side sidewalk, facing
                // away from the facade. Subsequent motion uses controller input.
                struct {int x,y,heading,speed;} pose={palm_cam==3?28*64:palm_cam==4?19*64:25*64,palm_cam==3?31*64:palm_cam==4?-15*64:8*64,palm_cam?3970:1024,0};
                memcpy(ram+address,&pose,sizeof(pose));
            } else {
                if(state.camera_obstacle==(palm_cam?palm_cam:1) && state.camera_distance<480)shortened++;
                if(state.camera_distance<min_boom)min_boom=state.camera_distance;
                if(state.camera_distance>last_boom+16){printf("Unexpected camera extension %d to %d at frame %d\n",last_boom,state.camera_distance,state.frames);return 1;}
                if(state.frames==12){snapshot=palm_cam==3?"build/disc/camera-palm.ppm":palm_cam==4?"build/disc/camera-south-palm.ppm":"build/disc/camera-wall.ppm";want_capture=1;}
                if(state.frames>=15)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
                if(state.frames>15 && !state.camera_obstacle)cleared++;
                if(cleared && state.camera_distance==480){
                    printf("%s camera: %d obstructed frames, minimum %d/64 m, recovered to %d/64 m at gameframe %d\n",
                           palm_cam?"Palm":"Hotel",shortened,min_boom,state.camera_distance,state.frames);
                    retro_unload_game();retro_deinit();return shortened>=3 && min_boom>=0 && min_boom<480?0:1;
                }
                last_boom=state.camera_distance;
            }
            continue;
        }
        supported+=state.grounded==4;
        if(!state.hits && state.dented)clean_before_curb=0;
        int low=16,high=-11;
        for(int i=0;i<4;i++){
            int travel=state.travel[i];
            if(travel<low)low=travel;
            if(travel>high)high=travel;
        }
        if(low<travel_min)travel_min=low;
        if(high>travel_max)travel_max=high;
        if(high-low>max_split)max_split=high-low;
        if(slow && state.curb_crossings){
            printf("Slow curb: speed=%d/64 m per tick, crossings=%d damage=%d hits=%d\n",
                   state.speed,state.curb_crossings,state.dented,state.hits);
            int ok=state.speed<=6 && !state.dented && !state.hits;
            retro_unload_game();retro_deinit();return ok?0:1;
        }
        if((right || left) && state.hit_wheel && state.sparks_visible){
            printf("Opposite approach: impacted wheel=%d, curb rise=%d/64 m, dent changes=%d\n",
                   state.hit_wheel,state.curb_rise,state.dented);
            int ok=state.speed>0 && state.hit_wheel==(right?4:2) && !state.dented && !state.hits && state.vehicle_health==100 && state.curb_rise>=3;
            retro_unload_game();retro_deinit();return ok?0:1;
        }
        static int logged_hits;
        if(!variant && state.hits!=logged_hits){
            printf("Contact at %.1f, %.1f heading %d speed %d kind %d curb wheel %d\n",
                   state.x/64.,state.y/64.,state.heading,state.speed,state.solid_kind,state.hit_wheel);
            if(state.solid_kind==12)post_contacts+=state.hits-logged_hits;
            logged_hits=state.hits;
        }
        static int smoke,sparks;
        if(!variant && state.smoke_visible && !state.hits && !smoke){
            smoke=state.smoke_visible;snapshot="build/disc/tyre-smoke.ppm";want_capture=1;
        }
        if(!variant && state.sparks_visible && state.hit_wheel && !sparks){
            sparks=state.sparks_visible;printf("Impact sparks %d, tyre smoke %d\n",sparks,smoke);snapshot="build/disc/sparks.ppm";want_capture=1;
        }
        if(state.stage!=last_stage){
            printf("stage=%d gameframe=%d position=(%d,%d) worst=%d vsyncs\n",
                state.stage,state.frames,state.x,state.y,state.worst);
            last_stage=state.stage;want_capture=1;
            if(state.stage==1)turning=1;
            if(state.stage==2){finish_crossings=state.curb_crossings;finish_frame=state.frames;}
        }
        if(state.frames<5)continue;
        if(slow || left || right){
            // Approach the west curb at a shallow angle so the left tyre leads.
            int target=right?420:4096-420;
            if(state.frames==5 && !right){
                // Start on the clear approach north of the southern traffic loop.
                int pose[]={40*64,34*64,target,slow?0:30};
                memcpy(ram+address,pose,sizeof(pose));
            }
            int error=((target-state.heading+6144)&4095)-2048;
            pressed=(!slow || state.speed<4)?1u<<RETRO_DEVICE_ID_JOYPAD_B:0;
            if(error< -54)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_LEFT;
            else if(error>54)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
            continue;
        }
        if(state.frames==5){snapshot="build/disc/start.ppm";want_capture=1;}
        if(state.frames==30)want_capture=1;
        if(finish_frame && state.frames==finish_frame+3){snapshot="build/disc/complete.ppm";want_capture=1;}
        if(state.stage==2 && state.curb_crossings>finish_crossings && state.hit_wheel){
            if(state.hit_wheel>=1 && state.hit_wheel<=4)finish_wheels|=1u<<(state.hit_wheel-1);
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
            if(state.gear==0 && state.speed<0){reverse=1;break;}
            continue;
        }
        pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
        if(!braked && !braking && state.speed>=32){braking=3;start_speed=state.speed;}
        if(braking){
            pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
            if(--braking==0)braked=(state.speed<start_speed);
        }
        double target_y=state.stage==0?32:state.y/64.-12;
        double target_x=(state.stage==0?34:41)+0.21*target_y;
        int desired=(int)lround(atan2(target_x-state.x/64.,target_y-state.y/64.)*4096/(2*M_PI));
        if(state.stage==2)desired=1024;
        int error=((desired-state.heading+6144)&4095)-2048;
        if(turning && abs(error)<240)turning=0;
        if(!turning && state.speed>=52)pressed=0;
        if(turning && state.speed>18)pressed=1u<<RETRO_DEVICE_ID_JOYPAD_Y;
        if(turning || error>64)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT;
        else if(error< -64)pressed|=1u<<RETRO_DEVICE_ID_JOYPAD_LEFT;
        if(state.frames%100==0)printf("drive %d pos %d %d speed %d stage %d input %x hits %d roll %d mask %x side %d yaw %d frac %d\n",state.frames,state.x,state.y,state.speed,state.stage,state.buttons,state.hits,state.body_roll,state.wheel_mask,state.side_velocity,state.yaw_velocity,state.forward_fraction);
    }
    printf("frames=%d vblanks=%d worst=%d stage=%d braked=%d collisions=%d\n",
           state.frames,state.vblanks,state.worst,state.stage,braked,state.hits);
    int curb_clean=!state.dented && state.hits==post_contacts && state.vehicle_health==100;
    // The curb replay ends with an intact car. Strike the hotel for the dent comparison.
    int wall_pose[]={25*64,8*64,3072,44};
    memcpy(ram+address,wall_pose,sizeof(wall_pose));
    pressed=1u<<RETRO_DEVICE_ID_JOYPAD_B;
    for(int i=0;i<120 && !((struct State *)(ram+address))->dented;i++)retro_run();
    pressed=0;
    // Compare the live mesh with its rest mesh, then render both at the
    // identical stopped inspection pose. Only the comparison pass edits RAM.
    unsigned body=strtoul(argv[5],NULL,16)&0x1fffff;
    unsigned rest=strtoul(argv[6],NULL,16)&0x1fffff;
    unsigned mask=strtoul(argv[7],NULL,16)&0x1fffff;
    unsigned count=strtoul(argv[8],NULL,16);
    int moved=0,wheel_changes=0,peak_sq=0,over_limit=0;
    for(unsigned i=0;i<count;i++){
        int16_t before[4],after[4];memcpy(before,ram+rest+8*i,8);memcpy(after,ram+body+8*i,8);
        int dx=after[0]-before[0],dy=after[1]-before[1],dz=after[2]-before[2];
        int squared=dx*dx+dy*dy+dz*dz;
        if(squared){moved++;if(!ram[mask+i])wheel_changes++;}
        int limit=ram[mask+i];
        if(squared>(limit+1)*(limit+1))over_limit++;
        if(squared>peak_sq)peak_sq=squared;
    }
    printf("damage: %d of %u vertices moved; protected wheel changes=%d; max=%.3f m\n",
           moved,count,wheel_changes,sqrt(peak_sq)/64.);
    pressed=1u<<RETRO_DEVICE_ID_JOYPAD_R3;
    for(int i=0;i<90;i++)retro_run();
    snapshot="build/disc/dent-after.ppm";want_capture=1;
    for(int i=0;i<12;i++)retro_run();
    memcpy(ram+body,ram+rest,8*count);
    for(int i=0;i<12;i++)retro_run();
    snapshot="build/disc/dent-before.ppm";want_capture=1;
    for(int i=0;i<12;i++)retro_run();
    unsigned stack_low=0x1fc000;
    for(;stack_low<0x200000;stack_low+=4){
        uint32_t mark;memcpy(&mark,ram+stack_low,4);
        if(mark!=0xc561b00b)break;
    }
    unsigned stack_bound=0x200000-stack_low;
    printf("suspension: supported on four wheels %d/%d frames; travel [%d,%d]/64 m; max split %d/64 m; impacted wheel %d; curb rise %d/64 m\n",supported,state.frames,travel_min,travel_max,max_split,state.hit_wheel,state.curb_rise);
    printf("Curb run: dents %d health %d posts %d solids %d wheels %u crossings %d to %d reverse %d gear %d\n",
           state.dented,state.vehicle_health,post_contacts,state.solid_hits,finish_wheels,finish_crossings,state.curb_crossings,reverse,state.peak_gear);
    printf("Curb clean %d prior %d dent limits exceeded %d peak squared %d RAM end %u\n",curb_clean,clean_before_curb,over_limit,peak_sq,end);
    int passed=curb_clean && state.solid_hits==post_contacts && clean_before_curb && supported>100 && max_split>=3 && travel_min>=-11 &&
               travel_max<=16 && finish_wheels && state.curb_rise>=3 &&
               state.stage==2 && braked && state.curb_crossings>finish_crossings && state.hit_wheel && reverse &&
               state.peak_gear==5 && moved>0 && moved<(int)count && !wheel_changes && !over_limit && peak_sq<=43*43 && stack_bound<0x4000 && end+state.heap_bytes+stack_bound<=0x200000 && state.vram_bytes<=1048576;
    printf("gears forward=%d reverse=%d refresh=%.4f Hz average=%.2f fps worst=%.2f ms\n",
           state.peak_gear,reverse,av.timing.fps,(state.frames-1)*av.timing.fps/state.vblanks,
           state.worst*1000./av.timing.fps);
    printf("RAM static=%u heap=%d stack_upper_bound=%u app_upper_bound=%u VRAM=%d bytes\n",
           end-0x10000,state.heap_bytes,stack_bound,end-0x10000+state.heap_bytes+stack_bound,state.vram_bytes);
    printf("Emulated RAM: %zu bytes\n",retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM));
    retro_unload_game();retro_deinit();return passed?0:1;
}
