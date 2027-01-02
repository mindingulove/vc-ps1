/* Vice City weapon.dat, fistfite.dat, CPed::FightHitPed and CWeapon::Reload.
 * Distances are in 1/64 m. Animation clocks are in NTSC VBlanks. */
struct Attack {int catalog,start,end,reach,damage,capacity,reload_ticks;};
#include "combat_data.h"
#include "combat_clips.h"
#include "combat_audio.h"
static CdlFILE fight_file;
static int action=-1,requested_action=-1,cached_action=-1,action_start,last_action_tick;
static int hit_done,reload_until[3],total_ammo[]={0,34,8},clip_ammo[]={0,17,1};
static void combat_cancel(void);
static int owned_guns=6,unlimited_ammo;
static void give_gun(int w){
    owned_guns|=1<<w;
    int capacity=attacks[w+1].capacity;
    total_ammo[w]=bound(total_ammo[w]+(w==1?34:8),0,9999);
    clip_ammo[w]=capacity;reload_until[w]=0;
    run.weapon=w;
}
static void confiscate_guns(void){
    combat_cancel();
    owned_guns=0;run.weapon=run.ammo=run.clip_ammo=0;
    for(int w=1;w<=2;w++)total_ammo[w]=clip_ammo[w]=reload_until[w]=0;
}
#include "ped_punch.h"
static int counter_until[STREET_PEDS],punch_start[STREET_PEDS],punch_hit[STREET_PEDS];
static int aim_lock=-1,aiming;
static unsigned fight_random=1;
// Time, signed cash, health with heart, wanted stars, and reserve/clip ammo.
// Each character uses a foreground quad and a shadow quad.
static POLY_FT4 hud_glyphs[2*(5+12+4+6+7)];
static unsigned glyph_count;
static POLY_FT4 weapon_icon;

static void combat_init(void){
    boot_stage("06 ENGINE READY - COMBAT AUDIO");
    CdlFILE file;
    if(!CdSearchFile(&fight_file,"\\COMBAT.BIN;1") || !CdSearchFile(&file,"\\COMSOUND.BIN;1"))boot_error("ERROR COMBAT OR COMSOUND FILE");
    int sectors=(file.size+2047)/2048;
    if(sectors*2048u>sizeof(north_buffer) || !select_data_location("COMSOUND.BIN",&file.pos) ||
       !diag_read(sectors,north_buffer,CdlModeSpeed,3) || diag_sync(0,0)!=0)boot_error("ERROR COMSOUND.BIN READ");
    SpuSetTransferStartAddr(0x1040+SOUND_BYTES);
    SpuWrite(north_buffer,file.size);SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
    boot_stage("07 COMBAT READY - MOTOR AUDIO");
    if(!CdSearchFile(&file,"\\MOTORS.BIN;1") ||
       ((file.size+2047)/2048)*2048u>sizeof(command_arena) || !select_data_location("MOTORS.BIN",&file.pos) ||
       !diag_read((file.size+2047)/2048,command_arena.cd_words,CdlModeSpeed,3) || diag_sync(0,0)!=0)boot_error("ERROR MOTORS.BIN READ");
    SpuSetTransferStartAddr(vehicle_samples[0].address);
    SpuWrite(command_arena.cd_words,file.size);SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
    run.health=100;
}

static void combat_cancel(void){
    requested_action=action=-1;aim_lock=-1;aiming=0;
}

static int clear_attack_path(int dx,int dy,int distance,int dz){
    for(int t=24;t<distance;t+=24){
        int x=run.player_x+dx*t/distance,y=run.player_y+dy*t/distance;
        struct GroundSample ground=surface_at(x,y);
        if(ground.kind==3 || camera_obstacle_on_surface(x,y,foot_height+75+dz*t/distance,ground) || traffic_at(x,y,0))return 0;
        if(abs(x-run.x)<70 && abs(y-run.y)<120 && abs(foot_height-(chassis_height-40))<70)return 0;
    }
    return 1;
}

/* 4096 engine angle units per turn. Find the nearest facing angle
 * without allocating a floating-point trig table. */
static int aim_angle(int x,int y){
    int lo=0,hi=1024;
    while(hi-lo>1){
        int mid=(lo+hi)/2;
        if(isin(mid)*abs(y)<icos(mid)*abs(x))lo=mid;else hi=mid;
    }
    int a=lo;
    if(y<0)a=2048-a;
    return (x<0?-a:a)&4095;
}

static void update_aim(int buttons,int edge){
    aiming=run.on_foot && run.weapon && !clip_open && (buttons&PAD_R1);
    if(!aiming){aim_lock=-1;return;}
    run.player_heading=(run.player_heading+run.orbit_yaw)&4095;
    run.orbit_yaw=0;
    volatile PADTYPE *mouse=(volatile PADTYPE*)pad[1];
    if(!mouse->stat && mouse->type==PAD_ID_MOUSE && (~mouse->btn&0x0c00)){
        aim_lock=-1;
        return;
    }
    struct AimCandidate { int ped,rank,distance,angle; } candidates[STREET_PEDS];
    int old=aim_lock,count=0;
    aim_lock=-1;
    int range=attacks[run.weapon+1].reach;
    for(int i=0;i<STREET_PEDS;i++){
        struct PedBody *p=ped_bodies+i;
        int dx=p->x-run.player_x,dy=p->y-run.player_y;
        if(!p->active || p->damage>=100 || abs(dx)>range || abs(dy)>range)continue;
        int distance=root_int(dx*dx+dy*dy);
        if(!distance || distance>range)continue;
        int angle=aim_angle(dx,dy);
        int diff=abs(((angle-run.player_heading+2048)&4095)-2048);
        if(diff>(i==old?1024:520))continue;
        int rank=distance+diff*5;
        if(i==old)rank+=(edge&(PAD_L2|PAD_R2))?16000:-16000;
        // Keep the original slot order on ties. Only test line of sight
        // until the highest-ranked visible target has been found.
        int at=count++;
        while(at && candidates[at-1].rank>rank){candidates[at]=candidates[at-1];at--;}
        candidates[at]=(struct AimCandidate){i,rank,distance,angle};
    }
    for(int i=0;i<count;i++){
        const struct AimCandidate *c=candidates+i;
        const struct PedBody *p=ped_bodies+c->ped;
        if(clear_attack_path(p->x-run.player_x,p->y-run.player_y,c->distance,p->z-foot_height)){
            aim_lock=c->ped;run.player_heading=c->angle;break;
        }
    }
}

static int aimed_target(int move,int spread){
    int heading=run.player_heading+spread,s=isin(heading),c=icos(heading);
    int ox=cam_x,oy=cam_y,oz=eye_height,slope=-pitch_s*4096/pitch_c;
    if(aim_lock>=0){
        struct PedBody *p=ped_bodies+aim_lock;
        ox=run.player_x;oy=run.player_y;oz=foot_height+75;
        int dx=p->x-ox,dy=p->y-oy;
        int d=root_int(dx*dx+dy*dy);
        slope=(p->z+(p->down_until?18:64)-oz)*4096/(d?d:1);
    }
    int start=((run.player_x-ox)*s+(run.player_y-oy)*c)>>12;
    int best=start+attacks[move].reach,target=-1;
    for(int i=0;i<STREET_PEDS;i++){
        struct PedBody *p=ped_bodies+i;
        if(!p->active || p->damage>=100)continue;
        int dx=p->x-ox,dy=p->y-oy;
        int depth=(dx*s+dy*c)>>12,side=(dx*c-dy*s)>>12;
        if(depth<=start || depth>=best || abs(side)>18)continue;
        int z=oz+((slope*depth)>>12);
        if(z<p->z || z>p->z+(p->down_until?28:112))continue;
        if(!clear_attack_path(p->x-run.player_x,p->y-run.player_y,depth-start,z-foot_height-75))continue;
        target=i;best=depth;
    }
    return target;
}

static LINE_F2 aim_ring[2][16];
static void draw_aim(void){
    if(!aiming)return;
    int x=160,y=110;
    if(aim_lock>=0){
        struct PedBody *p=ped_bodies+aim_lock;
        int dx=p->x-cam_x,dy=p->y-cam_y,dz=p->z+(p->down_until?18:64)-eye_height;
        int forward=(dx*cam_s+dy*cam_c)>>12;
        int depth=(pitch_c*forward-pitch_s*dz)>>12;
        if(depth<16)return;
        x+=170*((dx*cam_c-dy*cam_s)>>12)/depth;
        y+=170*((-pitch_s*forward-pitch_c*dz)>>12)/depth;
    }
    static const signed char circle[16][2]={{8,0},{7,3},{6,6},{3,7},{0,8},{-3,7},{-6,6},{-7,3},
                                          {-8,0},{-7,-3},{-6,-6},{-3,-7},{0,-8},{3,-7},{6,-6},{7,-3}};
    // The ordering table draws the last insertion first. Outline goes behind.
    for(int outline=0;outline<2;outline++){
        for(int i=0;i<16;i++){
            const signed char *a=circle[i],*b=circle[(i+1)&15];
            LINE_F2 *line=&aim_ring[outline][i];setLineF2(line);
            setRGB0(line,outline?20:255,outline?20:aim_lock<0?255:110,outline?20:aim_lock<0?255:70);
            setXY2(line,x+a[0]+outline,y+a[1]+outline,x+b[0]+outline,y+b[1]+outline);
            addPrim(order,line);
        }
    }
}

static int fight_target(int move,int heading){
    int best=attacks[move].reach+1,target=-1;
    int s=isin(heading),c=icos(heading);
    for(int i=0;i<STREET_PEDS;i++){
        struct PedBody *p=ped_bodies+i;
        if(!p->active || p->damage>=100 || abs(foot_height-p->z)>64)continue;
        int dx=p->x-run.player_x,dy=p->y-run.player_y;
        if(abs(dx)>best+64 || abs(dy)>best+64)continue;
        int forward=(s*dx+c*dy)>>12,side=abs((c*dx-s*dy)>>12);
        int width=move<2?40:18;
        if(forward<=0 || forward>=best || side>width || (p->down_until && move<2))continue;
        if(clear_attack_path(dx,dy,forward,p->z-foot_height)){target=i;best=forward;}
    }
    return target;
}

static void blood_pool(int x,int y,int z);

// Test the weapon ray against the mission vehicle in its own coordinate system.
static int hit_mission_car(int move){
    if(!car_objective(run.story_step) || target_step!=run.story_step ||
       target_owner<0 || !traffic_hulls[0].active)return 0;
    const struct TrafficHull *h=traffic_hulls;
    if(abs(h->z-foot_height)>UNIT)return 0;
    int s=isin(run.player_heading),c=icos(run.player_heading);
    for(int d=0;d<=attacks[move].reach;d+=16){
        int dx=run.player_x+((s*d)>>12)-h->x,dy=run.player_y+((c*d)>>12)-h->y;
        if(abs((dx*h->c-dy*h->s)>>12)>vehicle_half(target_owner,0) ||
           abs((dx*h->s+dy*h->c)>>12)>vehicle_half(target_owner,1))continue;
        if(!clear_attack_path(s*d>>12,c*d>>12,d?d:1,0))return 0;
        engine_hp[target_owner]=bound(engine_hp[target_owner]-(move<2?8:attacks[move].damage),0,100);
        if(move<2)play_sound(7,SND_KICK,0x2300);
        return 1;
    }
    return 0;
}

static void strike(int move){
    const struct Attack *a=attacks+move;
    int weapon=run.weapon;
    if(move>=2){
        if(!clip_ammo[weapon])return;
        clip_ammo[weapon]--;if(!unlimited_ammo)total_ammo[weapon]--;run.shots++;report_crime(10);
        if(!clip_ammo[weapon] && total_ammo[weapon])
            reload_until[weapon]=VSync(-1)+a->reload_ticks;
        if(weapon==1)play_sound(7,SND_COLT,0x3000);
        else play_sound(7,SND_SHOTGUN,0x3000);
    }
    // reVC FireShotgun fires three rays across nine degrees.
    int rays=move==3?3:1;
    for(int ray=0;ray<rays;ray++){
        int spread=rays==3?(1-ray)*51:0;
        int target=aiming && move>=2?aimed_target(move,spread):fight_target(move,run.player_heading+spread);
        if(target<0){if(ray==0)hit_mission_car(move);continue;}
        struct PedBody *p=ped_bodies+target;
        int damage=a->damage;
        if(move<2){
            fight_random=fight_random*1664525u+1013904223u;
            damage=(damage*(2+(fight_random>>31))+1)*3;
            if(move==0)play_sound(7,SND_JAB,0x2300);
            else play_sound(7,SND_KICK,0x2300);
            counter_until[target]=run.frames;
            punch_start[target]=punch_hit[target]=0;
            flee_steps[target]=0;
        }
        p->damage=bound(p->damage+damage,0,100);
        if(move>=2 && p->damage<100)blood_pool(p->x,p->y,p->z);
        if(move>=2)flee_steps[target]=p->damage<100?28:0;
        if(p->damage==100 || move>=1){
            p->down_until=run.frames+50;p->angle=run.player_heading;
            if(move>=2 || p->damage==100)counter_until[target]=0;
        }
        report_crime(p->damage==100?80:30);
        run.combat_hits++;
    }
}

static void fight_input(int buttons,int edge){
    int now=VSync(-1);
    for(int w=1;w<=2;w++){
        if(reload_until[w] && now>=reload_until[w]){
            int capacity=attacks[w+1].capacity;
            clip_ammo[w]=total_ammo[w]<capacity?total_ammo[w]:capacity;
            reload_until[w]=0;
        }
    }
    if(!aiming && (edge&(PAD_L2|PAD_R2))){combat_cancel();do {run.weapon=(run.weapon+((edge&PAD_R2)?1:2))%3;} while(run.weapon && !(owned_guns&(1<<run.weapon)));}
    if(action<0 && requested_action<0 && ((edge&PAD_CIRCLE) || (aiming && (buttons&PAD_CIRCLE)))){
        if(!run.weapon || (clip_ammo[run.weapon] && !reload_until[run.weapon])){
            requested_action=run.weapon?run.weapon+1:!!(buttons&PAD_R1);
            // Resolve the shot against the sight picture on the trigger frame.
            // Animation streaming and a released aim button can follow later.
            if(run.weapon)strike(requested_action);
        }
    }
    if(requested_action>=0){
        int move=requested_action;
        if(cached_action!=move){
            if(roster_reading || building_reading || loading_slot>=0 || run.stream==NORTH_READING)return;
            const struct Clip *clip=combat_clips+move;
            int sectors=(clip->frames*COUNT(preview_points)*6+2047)/2048;
            CdlLOC pos;CdIntToPos(CdPosToInt(&fight_file.pos)+clip->sector,&pos);
            requested_action=-1;cached_action=loaded_clip=-1;
            if(sectors*2048u>sizeof(preview_buffer) || !select_data_location("COMBAT.BIN",&pos) ||
               !diag_read(sectors,preview_buffer,CdlModeSpeed,1) || diag_sync(0,0)!=0)return;
            cached_action=move;
        }
        action=move;requested_action=-1;action_start=VSync(-1);now=action_start;
        last_action_tick=-1;hit_done=move>=2;
    }
    if(action>=0){
        int elapsed=now-action_start;
        const struct Attack *a=attacks+action;
        if(!hit_done && elapsed>=a->start && last_action_tick<=a->end){
            if(action>=2 || car_objective(run.story_step) || fight_target(action,run.player_heading)>=0){strike(action);hit_done=1;}
        }
        last_action_tick=elapsed;
        if(elapsed>=combat_clips[action].ticks)action=-1;
    }
    run.ammo=total_ammo[run.weapon];run.clip_ammo=clip_ammo[run.weapon];
}

static const struct Point *fight_pose_base(int buttons){
    if(action<0 && !clip_open && run.weapon && (buttons&PAD_R1))return aim_poses[run.weapon-1];
    if(action<0)return clip_pose();
    const struct Clip *clip=combat_clips+action;
    int frame=bound((VSync(-1)-action_start)*clip->frames/clip->ticks,0,clip->frames-1);
    const int16_t *src=(const int16_t*)preview_buffer+frame*COUNT(preview_points)*3;
    for(unsigned i=0;i<COUNT(preview_points);i++,src+=3)
        preview_points[i]=(struct Point){src[0],src[1],src[2],0};
    return preview_points;
}

static int arm_s,arm_c;
static const struct Point *fight_pose(int buttons){
    const struct Point *pose=fight_pose_base(buttons);
    arm_s=0;arm_c=4096;
    if(!aiming || !run.weapon)return pose;
    int angle=run.orbit_pitch;
    if(aim_lock>=0){
        struct PedBody *p=ped_bodies+aim_lock;
        int dx=p->x-run.player_x,dy=p->y-run.player_y;
        angle=aim_angle(p->z+64-foot_height-87,root_int(dx*dx+dy*dy));
        angle=bound(((angle+2048)&4095)-2048,-520,520);
    }
    if(!angle)return pose;
    arm_s=isin(angle);arm_c=icos(angle);
    if(pose!=preview_points)__builtin_memcpy(preview_points,pose,sizeof(preview_points));
    for(unsigned i=0;i<COUNT(aim_arm);i++){
        if(aim_arm[i].left && run.weapon==1)continue;
        struct Point *p=preview_points+aim_arm[i].vertex;
        int y=p->y,z=p->z-87,w=aim_arm[i].weight;
        p->y+=((((arm_c-4096)*y-arm_s*z)>>12)*w)/255;
        p->z+=(((arm_s*y+(arm_c-4096)*z)>>12)*w)/255;
    }
    return preview_points;
}

/* reVC CHud::Draw uses the heading face for time, money and health,
 * and the standard star glyph for six wanted slots. */
static void hud_quad(POLY_FT4 *p, struct TextureTile t,int u,int v,int size,
                     int x,int y,int w,int h,int rgb){
    setPolyFT4(p);setRGB0(p,(rgb>>16&255)/2,(rgb>>8&255)/2,(rgb&255)/2);
    setXY4(p,x,y,x+w,y,x,y+h,x+w,y+h);
    setUV4(p,u,v,u+size-1,v,u,v+size-1,u+size-1,v+size-1);
    p->tpage=t.page;p->clut=t.clut;addPrim(order,p);
}
static void hud_character(int id,int x,int y,int w,int h,int color){
    if(glyph_count+2>COUNT(hud_glyphs))return;
    struct TextureTile t=hud_font[0];
    int u=t.u+16*(id%4),v=t.v+16*(id/4);
    hud_quad(hud_glyphs+glyph_count++,t,u,v,16,x,y,w,h,color);
    hud_quad(hud_glyphs+glyph_count++,t,u,v,16,x+1,y+1,w,h,0);
}
static void hud_number(const char *text,int right,int y,int w,int h,int color){
    for(int i=strlen(text);i-->0;){
        int ch=text[i],id=ch==':'?10:ch=='$'?11:ch=='-'?14:ch-'0';
        int width=ch==':'?3:w;
        right-=width;hud_character(id,right,y,width,h,color);right--;
    }
}
static void fight_hud(int minute){
    struct HudValues {int minute,money,health,wanted,weapon,ammo,clip,show_health;};
    static struct HudValues previous;
    static uint32_t head;
    struct HudValues current={minute,run.money,run.health,run.wanted,run.weapon,run.ammo,run.clip_ammo,
                              !run.health || run.health>=10 || (run.frames&8)!=0};
    // Only the first glyph's outgoing link belongs to the previous scene.
    // Interior HUD links and texture coordinates stay valid across frames.
    if(head && !memcmp(&current,&previous,sizeof(current))){
        setaddr(hud_glyphs,getaddr(order));
        setaddr(order,head);
        return;
    }
    previous=current;
    glyph_count=0;
    char line[24];
    int right=264;
    snprintf(line,sizeof(line),"%02d:%02d",minute/60,minute%60);
    hud_number(line,right,12,7,9,0x61c2f7);
    snprintf(line,sizeof(line),"$%d",run.money);
    hud_number(line,right,24,7,9,0x00cf85);
    if(current.show_health){
        snprintf(line,sizeof(line),"%03d",run.health);
        hud_number(line,right,36,7,9,0xff96e1);
        hud_character(12,right-35,36,9,9,0xff96e1);
    }
    for(int i=0;i<6;i++)
        hud_character(13,right-9-i*11,48,10,10,i<run.wanted?0x61c2f7:0x1b5982);
    struct TextureTile icon=hud_icons[run.weapon];
    hud_quad(&weapon_icon,icon,icon.u,icon.v,64,271,12,33,33,0xffffff);
    if(run.weapon){
        if(attacks[run.weapon+1].capacity<=1)snprintf(line,sizeof(line),"%d",run.ammo);
        else snprintf(line,sizeof(line),"%d-%d",run.ammo-run.clip_ammo,run.clip_ammo);
        hud_number(line,302,48,5,7,0xff96e1);
    }
    head=getaddr(order);
}
