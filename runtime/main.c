#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "transmission.h"
#include <psxapi.h>
#include <psxetc.h>
#include <psxgpu.h>
#include <psxgte.h>
#include <psxpad.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
/* Freestanding Clang otherwise calls libc for every fixed-point bounds test. */
#define abs(value) __builtin_abs(value)
#define UNIT 64
#define BUCKETS 4096
struct Point { short x,y,z,pad; } __attribute__((aligned(4)));
_Static_assert(sizeof(struct Point)==8, "Packed GTE vertex stride");
struct Face { unsigned short ids[3]; unsigned char uv[6],tex,shade; };
struct Mesh { const struct Point *points; const struct Face *faces; int points_n, faces_n; };
enum { FACES_PER_GROUP=24 };
struct MeshBounds {
    short axis[3][2];
    unsigned short first,last;
};

static void measure_groups(const struct Mesh *m,struct MeshBounds *bounds,unsigned capacity,int clustered){
    int count=(m->faces_n+FACES_PER_GROUP-1)/FACES_PER_GROUP;
    if((unsigned)count>capacity)return;
    for(int g=0;g<count;g++){
        struct MeshBounds b={{{32767,-32768},{32767,-32768},{32767,-32768}},65535,0};
        int end=(g+1)*FACES_PER_GROUP;
        if(end>m->faces_n)end=m->faces_n;
        for(int i=g*FACES_PER_GROUP;i<end;i++)for(int j=0;j<3;j++){
            unsigned original=m->faces[i].ids[j];
            for(int lod=0;lod<=clustered;lod++){
                unsigned id=lod?(unsigned)m->points[original].pad:original;
                if(id<b.first)b.first=id;
                if(id>b.last)b.last=id;
                const struct Point *v=m->points+id;
                const short xyz[3]={v->x,v->y,v->z};
                for(int k=0;k<3;k++){
                    if(xyz[k]<b.axis[k][0])b.axis[k][0]=xyz[k];
                    if(xyz[k]>b.axis[k][1])b.axis[k][1]=xyz[k];
                }
            }
        }
        bounds[g]=b;
    }
}

struct RigidStyle {uint32_t window;unsigned short tpage,clut;};
struct TextureTile {unsigned short page,clut;unsigned char u,v;};
struct PixelUpload {short x,y,w,h;unsigned short word;};
struct PixelBatch {unsigned short sector,count,first,uploads;};
#include "pixels.h"
#include "block.h"
#include "player_packed.h"
struct FaceGroup {short nx,ny,nz;unsigned short start,count;int min_plane;};
#include "rear_faces.h"
#include "chase_lod.h"
#include "resident_batches.h"
static const struct Mesh hero={car_points,car_faces,COUNT(car_points),COUNT(car_faces)};
// GTE IR1/IR2 are signed 16-bit camera coordinates; MAC3 keeps full depth.
struct Screen { short x,y; int depth;short vx,vy; unsigned clip; };
_Static_assert(sizeof(struct Screen)==16,"GTE projection output stride");
struct Packet { DR_TWIN window; POLY_FT3 triangle; };
#include "game_state.h"
volatile struct State run;
static int police_disabled,god_mode;
// The SDK evaluates the same 4096 fixed-point angles for each wheel and
// camera transform. Cache its exact results once during startup.
static short angle_sines[1025];
static void init_angles(void){
    for(int i=0;i<=1024;i++)angle_sines[i]=isin(i);
}
static __attribute__((noinline)) int angle_sine(unsigned angle){
    unsigned phase=angle&2047;
    int value=angle_sines[phase>1024?2048-phase:phase];
    return angle&2048?-value:value;
}
#define isin(a) angle_sine((unsigned)(a))
#define icos(a) angle_sine((unsigned)(a)+1024)
#include "wanted.h"
static int engine_hp[3]={100,100,100},blast_tick[3],ignition_tick[3];
static int traffic_models[2]={1,2};
static uint8_t pad[2][34];
#include "north_limits.h"
struct CityEntry {unsigned short sector;unsigned char count,stored;};
#include "city_cd.h"
enum { VEHICLE_POINTS=1400, WORLD_POINTS=CITY_MAX_POINTS>NORTH_MAX_POINTS?CITY_MAX_POINTS:NORTH_MAX_POINTS,
       ACTOR_POINTS=VEHICLE_POINTS>MAX_POINTS?VEHICLE_POINTS:MAX_POINTS };
// Collision simulation finishes before screen projection starts for the frame.
static union {
    struct Screen vertices[WORLD_POINTS>ACTOR_POINTS?WORLD_POINTS:ACTOR_POINTS];
    // Skinned player sorting ends before another mesh uses the projection buffer.
    struct {struct Screen points[COUNT(pose_vertex)+2];short depth[COUNT(player_faces)];} player;
    short collision_offsets[WORLD_POINTS>ACTOR_POINTS?WORLD_POINTS:ACTOR_POINTS][3];
} projection_work;
#define screen projection_work.vertices
// Reserve a CD staging tail so the largest reads still leave room for foreground primitives.
static union {struct Packet draw_packets[3696];uint32_t cd_words[3696*sizeof(struct Packet)/4];} command_arena;
#define packets command_arena.draw_packets
static int body_cache_frame=-2,body_cache_end;
// Preserve close depth ordering and separate the final background layers.
enum { NEAR_BUCKETS=512, LAST_LAYERS=4, ORDER_SIZE=NEAR_BUCKETS+(BUCKETS-NEAR_BUCKETS-LAST_LAYERS)/4+LAST_LAYERS };
static uint32_t order[ORDER_SIZE];
static inline __attribute__((always_inline)) uint32_t *depth_tag(int bucket){
    if(bucket<NEAR_BUCKETS)return order+bucket;
    if(bucket>=BUCKETS-LAST_LAYERS)return order+ORDER_SIZE-(BUCKETS-bucket);
    return order+NEAR_BUCKETS+((bucket-NEAR_BUCKETS)>>2);
}
// One DMA tag submits GP0(E2h) and the textured triangle in order.
static inline __attribute__((always_inline)) void submit_textured(struct Packet *packet,int bucket,uint32_t window){
    uint32_t *dma=packet->window.code;
    packet->triangle.tag=window;
    uint32_t *head=depth_tag(bucket);
    // Ordering table entries are zero-length GPU links initialized by ClearOTagR.
    *dma=(8u<<24)|*head;
    *head=(uintptr_t)dma&0xffffff;
}
_Static_assert(sizeof(POLY_FT3)==8*sizeof(uint32_t),"FT3 packet layout");
_Static_assert(__builtin_offsetof(struct Packet,triangle)==__builtin_offsetof(struct Packet,window.code)+4,"contiguous commands");

static DRAWENV draw[2];
static DISPENV display[2];
// begin_scene waits for the previous HUD packets before reusing this buffer.
static unsigned char hud_packets[4096] __attribute__((aligned(4)));
static DR_TWIN hud_window;
static int support_floor_face,support_ceiling,support_depth,vehicle_floor_bucket;
static int terrain_floor_x,terrain_floor_y,testing_terrain_floor;
enum { TARGET_DRIVE_FPS=23 };
static int lower_detail,frame_pressure,heavy_frames;
static int roster_drawing,traffic_mesh,rigid_actor,used,far_building_texture,active_building_slot,packet_limit=COUNT(packets);
extern void setup_lens(int distance, int center_x, int center_y);
extern void configure_view(const MATRIX *matrix);
extern void project_batch(const struct Point*,struct Screen*,int);
extern void project(const struct Point *points, struct Screen *output, int count);

static int roster_ids[3]={-1,-1,-1};
static int handling_id(int owner){
    static const unsigned char resident_models[]={10,19,5};
    return roster_ids[owner]>=0?roster_ids[owner]:resident_models[owner];
}
#include "vehicle_dynamics.h"
static int bound(int,int,int);
#include "diagnostics.h"
static void boot_stage(const char *label);
static void boot_error(const char *label);
#include "north_stream.h"
#include "game_audio.h"
#include "city_stream.h"
#include "roster_specs.h"
#include "damage.h"
#include "landmarks.h"
#include "water.h"
#include "building_stream.h"
#include "suspension.h"
#include "world_collision.h"

#include "mission_routes.h"
static int target_step, target_owner=-1, riot_hits, riot_deaths;
static int car_objective(int step){return step==16 || step==17 || (step>=21 && step<=23);}
static int mission_actor(int step){return step==16 || step==17;}
static int race_index,race_point=-1,race_limit;
#include "city_map.h"
#include "arrival.h"

static int read_buttons(void) {
    volatile PADTYPE *controller=(volatile PADTYPE *)pad[0];
    int connected = controller->stat == 0 && controller->len >= 1;
    return connected ? (uint16_t)~controller->btn : 0;
}

static void orbit_camera(int edge,int aiming_gun){
    volatile PADTYPE *p=(volatile PADTYPE*)pad[0],*mouse=(volatile PADTYPE*)pad[1];
    static int last;
    int now=VSync(-1),dt=bound(now-last,1,8);last=now;
    if(!p->stat && (p->type==PAD_ID_ANALOG || p->type==PAD_ID_ANALOG_STICK) && p->len>=3){
        int x=p->rs_x-128,y=p->rs_y-128;
        if(abs(x)>18)run.orbit_yaw=(run.orbit_yaw+x*dt/5)&4095;
        if(abs(y)>18)run.orbit_pitch=bound(run.orbit_pitch-y*dt/10,aiming_gun?-520:-100,aiming_gun?520:320);
    }
    if(!mouse->stat && mouse->type==PAD_ID_MOUSE){
        run.orbit_yaw=(run.orbit_yaw+mouse->x_mov*5)&4095;
        run.orbit_pitch=bound(run.orbit_pitch-mouse->y_mov*2,aiming_gun?-520:-100,aiming_gun?520:320);
    }
    if(!aiming_gun)run.orbit_pitch=bound(run.orbit_pitch,-100,320);
    if(edge&PAD_R3)run.orbit_yaw=run.orbit_pitch=0;
}


static int chase_initialized,chase_last_heading,chase_x,chase_y,chase_time;
static int chase_reverse,chase_reverse_ticks,chase_manual_until;

static void chase_camera(int edge){
    int now=VSync(-1),dt=bound(now-chase_time,1,6);
    int turn=((run.heading-chase_last_heading+2048)&4095)-2048;
    if(!chase_initialized || abs(run.x-chase_x)+abs(run.y-chase_y)>20*UNIT){
        turn=0;chase_reverse=chase_reverse_ticks=0;chase_manual_until=now;
        run.orbit_yaw=0;
    }
    chase_initialized=1;chase_last_heading=run.heading;
    chase_x=run.x;chase_y=run.y;chase_time=now;
    // Keep the camera's world bearing as the chassis turns underneath it.
    run.orbit_yaw=(run.orbit_yaw-turn)&4095;
    int before=run.orbit_yaw,pitch=run.orbit_pitch;
    orbit_camera(edge,0);
    if(before!=run.orbit_yaw || pitch!=run.orbit_pitch || (edge&PAD_R3))
        chase_manual_until=now+15;
    if(abs(run.speed)<3){chase_reverse_ticks=0;return;}
    int reverse=run.speed<0;
    if(reverse!=chase_reverse){
        chase_reverse_ticks+=dt;
        if(chase_reverse_ticks<10)return;
        chase_reverse=reverse;
    }
    chase_reverse_ticks=0;
    if(now<chase_manual_until)return;
    int error=(((chase_reverse?2048:0)-run.orbit_yaw+2048)&4095)-2048;
    int slack=abs(turn)>2?125:0;
    int gap=abs(error)-slack;
    if(gap>0){
        int rate=bound(gap/23+1,1,20);
        int step=bound(rate*dt,1,gap);
        run.orbit_yaw=(run.orbit_yaw+(error<0?-step:step))&4095;
    }
}

static int reverse_slide,slide_remaining,slide_rate;
static int drive_remainder_x,drive_remainder_y,cornering_load;
static void reset_tyre_motion(void){
    drive_remainder_x=drive_remainder_y=cornering_load=0;
    reverse_slide=0;
    run.side_velocity=run.yaw_velocity=run.forward_fraction=run.sliding_wheels=0;
    run.locked_wheels=run.spinning_wheels=0;
}

#define roster_id (roster_ids[run.vehicle_model])
static void set_vehicle_gears(int id){
    run.body_roll=run.roll_velocity=run.body_pitch=run.body_lift=0;run.wheel_mask=15;
    if(id<0)id=handling_id(run.vehicle_model);
    forward_gears=id>=0?car_specs[id].gears:5;
    boost_flags=id>=0?car_specs[id].boost:2;
    int top=(car_specs[id].top*5+2)/4;
    init_gear_ratios(top,-bound(top*3/4,20,45));
    if(run.gear>forward_gears)run.gear=forward_gears;
    reset_tyre_motion();
}
static int wheel_steer;
static int roll_delta(int forward,int radius){
    // reVC ProcessWheelRotation, expressed in 4096 angle units per turn.
    return -forward*652/radius;
}

// Integrate cornering torque around the outside tyre contact. Angles use
// 4096 units per turn. Beyond wheel lift, gravity acts around the hull edge.
static void chassis_motion(int lateral,int acceleration){
    int id=handling_id(run.vehicle_model);
    const struct Dynamics *d=dynamics+id;
    int track=(contact_wheels[2].x-contact_wheels[0].x)/2;
    int height=bound((roster_id>=0?roster_lift[id]:40)+d->com_z,8,d->height-2);
    int angle=run.body_roll,velocity=run.roll_velocity;
    int side=angle<0?-1:1,mag=abs(angle);
    // The sprung body takes several ticks to transfer weight across the axles.
    cornering_load+=(lateral-cornering_load)/6;
    int moment=cornering_load*height/(track>0?track:1);
    int spring_angle=bound(moment*19/d->spring,-72,72);
    // The chassis can pivot around an outside tyre only after the inside
    // suspension has used its droop. Steering force alone cannot lift it.
    int inside=moment<0?3:12;
    int unloaded=(run.wheel_mask && !(run.wheel_mask&inside)) ||
                 track*abs(isin(mag))>=d->droop*4096;
    int pivot=mag>=210 || (abs(moment)>=258 && unloaded);
    if(!pivot){
        velocity+=(spring_angle-angle)/8-velocity/2;
        if(!lateral && mag<6 && abs(velocity)<3){angle=0;velocity=0;}
    }else{
        int sn=isin(mag),cs=icos(mag);
        int lever=(mag<1024?height:d->height-height);
        int restoring=(track*cs-lever*sn)>>12;
        if(mag>=1024)restoring=(track*cs+lever*sn)>>12;
        int load=mag<840?moment:0;
        int pivot_side=mag<72 && abs(load)>=258?(load<0?-1:1):side;
        int torque=load-pivot_side*restoring*256/track;
        velocity+=bound(torque/10,-65,65)-velocity/12;
    }
    velocity=bound(velocity,-145,145);
    int next=angle+velocity;
    // Dissipate the normal impulse when a door or roof lands.
    for(int stop=1024;stop<=2048;stop+=1024){
        if((mag<stop && abs(next)>=stop) || (mag>=stop && abs(next)<stop)){
            next=side*stop;
            velocity=abs(velocity)<50?0:velocity/3;
            break;
        }
    }
    if(next>2048)next-=4096;
    if(next< -2048)next+=4096;
    run.body_roll=next;run.roll_velocity=velocity;
    int sn=isin(next),cs=icos(next);
    int radius=pivot?
        (track*abs(sn)+(cs>=0?height:d->height-height)*abs(cs))>>12:height;
    run.body_lift=bound(radius-height,0,d->height);
    run.body_pitch+=(bound(acceleration*(256-d->antidive)/12,-100,100)-run.body_pitch)/3;
    for(int i=0;i<4;i++){
        int travel=supports[i].travel-((sn*contact_wheels[i].x)>>12)-run.body_lift;
        if(cs<=0 || travel< -d->droop)run.wheel_mask&=~(1<<i);
        supports[i].travel=run.travel[i]=bound(travel,-d->droop,d->bump);
    }
    run.wheel_mask&=~crash_damage[run.vehicle_model].missing;
    run.grounded=__builtin_popcount((unsigned)run.wheel_mask);
}

// reVC ProcessWheel resolves impulses in the steered contact frame. Speeds
// and linear impulses here are Q8 world units per simulation update.
static int tyre_motion(int buttons,int steer,int stunt_steer,int *side_step,int *lateral_load){
    int id=handling_id(run.vehicle_model);
    const struct Dynamics *d=dynamics+id;
    const struct CarSpec *spec=car_specs+id;
    int mask=suspension_ready?run.wheel_mask:15;
    mask&=~crash_damage[run.vehicle_model].missing;
    int contacts=__builtin_popcount((unsigned)mask);
    int driven=d->drive=='F'?10:d->drive=='R'?5:15;
    int drive_count=__builtin_popcount((unsigned)driven);
    int speed=run.speed*256+run.forward_fraction;
    int side=run.side_velocity,yaw=run.yaw_velocity;
    int pedal=!!(buttons&PAD_CROSS)-!!(buttons&PAD_SQUARE);
    int braking=(speed>256 && pedal<0) || (speed< -256 && pedal>0);
    int thrust=0;
    if(!braking && pedal>0)thrust=forward_acceleration(run.gear,run.speed)*spec->accel;
    if(!braking && pedal<0 && speed>gears[0].limit){
        int reverse_limit=-gears[0].limit;
        thrust=-spec->accel*((boost_flags&2)?2:1)*(reverse_limit+speed)/reverse_limit;
    }
    if(contacts<3 || (reverse_slide && steer*reverse_slide>d->steer_lock/2))
        reverse_slide=0;
    if(!reverse_slide && stunt_steer && contacts>=3 && speed<=-18*256){
        reverse_slide=stunt_steer>0?-1:1;
        slide_rate=bound((-speed/256)*3,44,112);
        slide_remaining=2048;
    }
    thrust=thrust*(60+engine_hp[run.vehicle_model]*40/100)/100;
    // Under power a hard, fast turn consumes lateral grip on the driven axle.
    // Blend by speed and steering so parking and gentle bends retain traction.
    int corner_load=0;
    if(thrust>0 && speed>0 && !reverse_slide){
        int steering_load=bound(abs(steer)*384/d->steer_lock-96,0,256);
        corner_load=steering_load*bound((speed/256-18)*8,0,256)/256;
    }
    int fx=0,fy=0,torque=0,sliding=0,roll_grip=0;
    run.locked_wheels=run.spinning_wheels=0;
    for(int i=0;i<4 && contacts;i++){
        if(!(mask&(1<<i)))continue;
        int x=contact_wheels[i].x-d->com_x,y=contact_wheels[i].y-d->com_y;
        int front=contact_wheels[i].y>0;
        int sn=front?isin(steer):0,cs=front?icos(steer):4096;
        int vx=side+y*yaw/652,vy=speed-x*yaw/652;
        int right=-((vx*cs-vy*sn)>>12)/contacts;
        int longitudinal=(vy*cs+vx*sn)>>12;
        int bias=front?d->traction_bias:256-d->traction_bias;
        int tyre_grip=d->grip;
        int sand=supports[i].surface.kind==SAND;
        if(sand)tyre_grip=tyre_grip*2/3;
        else if(supports[i].surface.kind==GRASS)tyre_grip=tyre_grip*3/4;
        int grip=tyre_grip*6*bias/(128*contacts);
        if(driven&(1<<i)){
            int reduction=d->drive=='4'?(front?32:75):front?100:185;
            grip=grip*(256-corner_load*reduction/256)/256;
        }
        if(reverse_slide)grip=grip*(front?2:3)/8;
        struct CornerDamage mount=crash_damage[run.vehicle_model].corner[i];
        grip=grip*(128-bound(abs(mount.x)+abs(mount.y),0,48))/128;
        int sliding_before=run.sliding_wheels&(1<<i);
        if(sliding_before)grip=grip*d->loss/256;
        int locked=!front && (buttons&PAD_R1);
        int forward=0;
        if(thrust && (driven&(1<<i)) && !locked){
            forward=thrust/drive_count;
        }else{
            int brake=0;
            if(locked)brake=grip*2;
            else if(braking)
                brake=spec->brake*2*(front?d->brake_bias:256-d->brake_bias)/contacts;
            else if(!pedal)brake=bound(409600/d->mass,32,512)/contacts;
            if(brake>grip && abs(longitudinal)>64)locked=1;
            forward=locked?-longitudinal/contacts:bound(-longitudinal/contacts,-brake,brake);
        }
        if(sand && !locked){
            int resistance=bound(32+abs(longitudinal)/64,32,384);
            forward-=bound(longitudinal,-resistance,resistance)/contacts;
        }
        if(locked)run.locked_wheels|=1<<i;
        unsigned squared=(unsigned)(right*right+forward*forward);
        if(squared>(unsigned)(grip*grip)){
            int magnitude=root_int(squared);
            sliding|=1<<i;
            if(!locked && thrust && (driven&(1<<i)) && abs(longitudinal)<10*256)run.spinning_wheels|=1<<i;
            if(!sliding_before)grip=grip*d->loss/256;
            right=right*grip/magnitude;forward=forward*grip/magnitude;
        }
        roll_grip+=(sliding_before || (sliding&(1<<i)))?tyre_grip*d->loss/256:tyre_grip;
        int ix=(right*cs+forward*sn)>>12,iy=(forward*cs-right*sn)>>12;
        fx+=ix;fy+=iy;
        // reVC ProcessWheel removes part of the longitudinal impulse from
        // the turning force according to the suspension anti-dive factor.
        int anti=(locked || braking)?d->antidive:thrust?d->antidive/2:0;
        int longitudinal_turn=forward*anti/256;
        torque+=y*(ix-(longitudinal_turn*sn>>12))-x*(iy-(longitudinal_turn*cs>>12));
    }
    run.sliding_wheels=sliding;
    int inertia=(spec->width*spec->width+spec->length*spec->length)/3;
    yaw=bound(yaw+torque/(inertia/652+1),-96*256,96*256);
    if(speed<0 && !reverse_slide && (mask&5) && (mask&10) && !(buttons&PAD_R1)){
        int wheelbase=contact_wheels[1].y-contact_wheels[0].y;
        if(wheelbase>0){
            int tangent=(isin(steer)*4096)/icos(steer);
            int reverse_yaw=(speed*tangent/4096)*652/wheelbase;
            yaw+=(reverse_yaw-yaw)/3;
        }
    }
    if(reverse_slide){
        // Keep translational momentum through broadside instead of letting the
        // tyres cancel it as soon as the driver releases the reverse pedal.
        int rate=bound(slide_remaining/4,10,slide_rate);
        yaw+=(reverse_slide*rate*256-yaw)/2;
    }
    int rotation=yaw/256;
    if(reverse_slide){
        slide_remaining-=reverse_slide*rotation;
        if(slide_remaining<=12)reverse_slide=0;
    }
    run.yaw_velocity=yaw;
    if(contacts)roll_grip/=contacts;
    // Only the lateral impulse sustained by the actual turn loads the body.
    // Initial front-tyre scrub can be large before the chassis begins to yaw.
    int cornering=abs(run.speed)*abs(yaw)/652;
    int load_limit=bound(cornering,0,roll_grip);
    *lateral_load=bound(fx/2,-load_limit,load_limit);
    side+=fx;speed+=fy;
    // Express the same world velocity in the chassis axes after yaw.
    int sn=isin(rotation),cs=icos(rotation);
    run.side_velocity=bound((side*cs-speed*sn)>>12,-16000,16000);
    int longitudinal=(speed*cs+side*sn)>>12;
    run.speed=longitudinal/256;run.forward_fraction=longitudinal%256;
    *side_step=run.side_velocity/256;
    return rotation;
}

static void drive(int buttons) {
    volatile PADTYPE *p=(volatile PADTYPE*)pad[0];
    int stick=(!p->stat && (p->type==PAD_ID_ANALOG || p->type==PAD_ID_ANALOG_STICK))?p->ls_x-128:0;
    int previous_speed=run.speed;
    if(abs(run.body_roll)>=840){
        run.buttons=buttons;run.speed-=bound(run.speed,-2,2);
        int nx=run.x+(run.speed*isin(run.heading)>>12),ny=run.y+(run.speed*icos(run.heading)>>12);
        sweep_car(&nx,&ny,run.heading,0);
        run.x=nx;run.y=ny;suspension(nx,ny,0,NULL);chassis_motion(0,0);
        return;
    }
    int previous_buttons=run.buttons;
    run.buttons = buttons;
    run.gear = select_gear(run.gear,run.speed);
    if (run.gear>run.peak_gear) run.peak_gear=run.gear;
    int turn=!!(buttons&PAD_RIGHT)-!!(buttons&PAD_LEFT);
    const struct Dynamics *tune=dynamics+handling_id(run.vehicle_model);
    int input=turn?turn*128:abs(stick)>18?stick:0;
    // Either input can complete the handbrake-and-steering chord.
    static int previous_lock;
    int lock=abs(input)>=96?(input>0?1:-1):0;
    int brake_chord=(buttons&PAD_R1) && (!(previous_buttons&PAD_R1) || lock!=previous_lock);
    int lift_off=!(buttons&PAD_SQUARE) && ((previous_buttons&PAD_SQUARE) || lock!=previous_lock);
    int initiate=lock && (brake_chord || lift_off);
    previous_lock=lock;
    int target=input*abs(input)*tune->steer_lock/(128*128);
    wheel_steer+=bound(target-wheel_steer,target?-40:-64,target?40:64);
    int old_heading=run.heading,side_step=0,lateral_load=0;
    set_contact_wheels();
    if(!suspension_ready)reset_tyre_motion();
    int rotation=tyre_motion(buttons,wheel_steer,initiate?input:0,&side_step,&lateral_load);
    run.heading=(old_heading+rotation)&4095;
    // Keep sub-unit travel on each axis between ticks. Rounding each step
    // independently pulls a slow car sideways on shallow diagonals.
    int sn=isin(run.heading),cs=icos(run.heading);
    drive_remainder_x+=run.speed*sn+side_step*cs;
    drive_remainder_y+=run.speed*cs-side_step*sn;
    int nx=run.x+(drive_remainder_x>>12),ny=run.y+(drive_remainder_y>>12);
    drive_remainder_x&=4095;drive_remainder_y&=4095;
    // A tyre can leave a ledge. An unloaded city cell must still hold the car.
    struct GroundSample wheel_samples[4];
    int supported=0,missing=0,has_surface=0;
    for(int i=0;i<4;i++){
        int wx=nx+((contact_wheels[i].x*cs+contact_wheels[i].y*sn)>>12);
        int wy=ny+((contact_wheels[i].y*cs-contact_wheels[i].x*sn)>>12);
        int ref=wheel_reference(i);
        struct GroundSample ground=wheel_ground(i,wx,wy,ref);
        packer_wheel_contact(wx,wy,ref,&ground);
        wheel_samples[i]=ground;
        has_surface|=ground.kind;
        if(ground.kind && (detailed(wx,wy) || ground.height<=chassis_height+60))supported++;
        else if(!detailed(wx,wy)){
            int cell=city_id(wx>>12,wy>>12);
            if(cell>=0 && city_index[cell].count && !cell_at(wx>>12,wy>>12))missing=1;
        }
    }
    int on_chunk=!missing && (supported || !has_surface);
    if(!on_chunk){
        if(!missing)run.speed=0;
        nx=run.x;ny=run.y;
    }
    int hits=run.solid_hits;
    sweep_car(&nx,&ny,old_heading,rotation);
    if(!on_chunk || hits!=run.solid_hits)reset_tyre_motion();
    int forward=((nx-run.x)*isin(run.heading)+(ny-run.y)*icos(run.heading))>>12;
    int phase=roll_delta(forward,tune->radius);
    int axle_phase[2]={0,0};
    for(int i=0;i<4;i++){
        int front=i&1;
        int step=phase;
        if(run.locked_wheels&(1<<i))step=0;
        else if(run.spinning_wheels&(1<<i))step=-717;
        else if(rotation || wheel_steer){
            int lateral=side_step+rotation*contact_wheels[i].y/652;
            int speed=forward-rotation*contact_wheels[i].x/652;
            if(front)speed=(speed*icos(wheel_steer)+lateral*isin(wheel_steer))>>12;
            step=roll_delta(speed,tune->radius);
        }
        axle_phase[front]+=step;
    }
    run.front_roll=(run.front_roll+axle_phase[1]/2)&4095;
    if(!(buttons&PAD_R1))run.rear_roll=(run.rear_roll+axle_phase[0]/2)&4095;

    run.x=nx;run.y=ny;
    suspension(nx,ny,1,on_chunk && hits==run.solid_hits?wheel_samples:NULL);
    chassis_motion(lateral_load,run.speed-previous_speed);
    if (!run.stage && run.y > 27*UNIT) run.stage=1;
    if (run.stage==1 && run.y < -24*UNIT) run.stage=2;
}

static int camera_heading,cam_s,cam_c,cam_x,cam_y,view_s,view_c,eye_height,pitch_s,pitch_c;
#include "camera.h"
#include "on_foot.h"
#include "clip_browser.h"
#include "combat.h"
static MATRIX car_view,world_view;
// Suspension reports rise/run in Q12. Convert to a rotation angle so
// pitching off a ramp preserves wheelbase and panel lengths.
static int slope_angle(int slope){
    if(!slope)return 0;
    int lo=0,hi=1024;
    int magnitude=bound(abs(slope),0,32767);
    while(hi-lo>1){
        int mid=(lo+hi)/2;
        if(isin(mid)*4096>magnitude*icos(mid))hi=mid;
        else lo=mid;
    }
    return slope<0?-lo:lo;
}
static void view(int vehicle) {
    // The pitch increases as the camera moves over the rear of the car.
    MATRIX m={0};
    int s=vehicle?view_s:cam_s, c=vehicle?view_c:cam_c;
    m.m[0][0]=c; m.m[0][1]=-s;
    m.m[1][0]=-(s*pitch_s>>12); m.m[1][1]=-(c*pitch_s>>12); m.m[1][2]=-pitch_c;
    m.m[2][0]=s*pitch_c>>12; m.m[2][1]=c*pitch_c>>12; m.m[2][2]=-pitch_s;
    int x=(vehicle==2?run.player_x:vehicle?run.x:0)-cam_x;
    int y=(vehicle==2?run.player_y:vehicle?run.y:0)-cam_y;
    int forward=(x*cam_s+y*cam_c)>>12;
    int height=(vehicle==2?foot_height:vehicle?chassis_height:0)-eye_height;
    m.t[0]=(x*cam_c-y*cam_s)>>12;
    m.t[1]=(-pitch_s*forward-pitch_c*height)>>12;
    m.t[2]=(pitch_c*forward-pitch_s*height)>>12;
    if(vehicle==2 && run.death_until){
        for(int i=0;i<3;i++){
            int forward=m.m[i][1];m.m[i][1]=-m.m[i][2];m.m[i][2]=forward;
            m.t[i]+=world_view.m[i][2]*10>>12;
        }
    }
    if(!vehicle)world_view=m;
    if(vehicle==1){
        int roll=run.body_roll+slope_angle(roll_q12);
        int pitch=run.body_pitch+slope_angle(pitch_q12);
        int sr=isin(roll),cr=icos(roll),sp=isin(pitch),cp=icos(pitch);
        for(int row=0;row<3;row++){
            int x=m.m[row][0],y=m.m[row][1],z=m.m[row][2];
            m.t[row]+=z*run.body_lift>>12;
            m.m[row][0]=(x*cr+z*sr)>>12;
            z=(z*cr-x*sr)>>12;
            m.m[row][1]=(y*cp+z*sp)>>12;
            m.m[row][2]=(z*cp-y*sp)>>12;
        }
        car_view=m;
    }
    configure_view(&m);
}

#define NEAR_PLANE 96

#include "street_fx.h"
struct Corner { struct Screen point; int u,v; };
static void clip_large(const struct Screen*,const struct Screen*,const struct Screen*,const unsigned char*,const struct Face*,int,int);
static void facade_tile_xy(int slot,int *x,int *y){
    if(slot<24){*x=640+8*slot;*y=128;}
    else if(slot<36){*x=976+8*((slot-24)%6);*y=128+32*((slot-24)/6);}
    else {*x=960+8*((slot-36)%8);*y=448+32*((slot-36)/8);}
}
// Parallel facade layers need the same depth reference on both halves of a quad.
// Intersect the camera axis with nearly front-facing planes at close range.
static int facade_depth(const struct Screen *a,const struct Screen *b,const struct Screen *c,int average){
    int ux=(b->vx-a->vx)>>2,uy=(b->vy-a->vy)>>2,uz=(b->depth-a->depth)>>2;
    int vx=(c->vx-a->vx)>>2,vy=(c->vy-a->vy)>>2,vz=(c->depth-a->depth)>>2;
    int nz=ux*vy-uy*vx,nx=uy*vz-uz*vy,ny=uz*vx-ux*vz;
    if(!nz || abs(nx)>2*abs(nz) || abs(ny)>abs(nz))return average;
    while(abs(nz)>32767){nx>>=1;ny>>=1;nz>>=1;}
    int plane=a->depth+(nx*a->vx+ny*a->vy)/nz;
    return bound(plane/4,bound(average-120,0,BUCKETS/2-1),average+120);
}

static struct RigidStyle shell_style[BUILDING_SLOTS];
static struct RigidStyle wall_styles[9][16],floor_styles[9],facade_styles[10][2][17];
static struct RigidStyle indexed_style(int x,int y,int px,int py,RECT window){
    DR_TWIN command;
    setTexWindow_T(&command,&window);
    return (struct RigidStyle){command.code[0],getTPage(0,0,x,y),getClut(px,py)};
}
static void init_world_styles(void){
    for(int s=0;s<BUILDING_SLOTS;s++){
        int x=960+8*(s%8),y=448+32*(s/8);
        shell_style[s]=indexed_style(x,y,512+s*16,185,(RECT){(x&63)/2,(y&255)/8,28,28});
    }
    for(unsigned s=0;s<COUNT(floor_styles);s++){
        floor_styles[s]=indexed_style(320+(s/4)*64,0,512+16*s,190,(RECT){8*(s%4),24,24,24});
        for(int t=0;t<16;t++)wall_styles[s][t]=indexed_style(832+(s/4)*64,0,512+16*s,189,
            (RECT){8*(s%4)+2*(t%4),16+2*(t/4),30,30});
    }
    for(int s=0;s<BUILDING_SLOTS;s++)for(int far=0;far<2;far++)for(int t=0;t<=16;t++){
        int x=far?960+8*(s%8):512+32*s,y=far?448+32*(s/8):128;
        RECT window={(x&63)/2,(y&255)/8,far?28:24,far?30:28};
        if(t<16){
            if(far){window.x+=t%4;window.y+=t/4;window.w=window.h=31;}
            else{
                int strip=2*s+t/8;
                x=512+64*(strip/4);
                window=(RECT){8*(strip%4)+2*(t%4),16+2*((t%8)/4),30,30};
            }
        }
        facade_styles[s][far][t]=indexed_style(x,y,512+s*16,185,window);
    }
}

// GTE screen coordinates saturate to signed 11 bits. Test X and Y in
// parallel. Bit 11 in each biased sum means the upper edge was crossed.
static inline __attribute__((always_inline)) int outside_view(const struct Screen *a,const struct Screen *b,const struct Screen *c){
    uint32_t pa,pb,pc;
    __builtin_memcpy(&pa,a,4);__builtin_memcpy(&pb,b,4);__builtin_memcpy(&pc,c,4);
    if(pa&pb&pc&0x80008000u)return 1;
    const uint32_t mask=0x07ff07ffu,sign=0x04000400u;
    const uint32_t bias=((1024u-240)<<16)+(1024u-320);
    pa=((pa&mask)^sign)+bias;
    pb=((pb&mask)^sign)+bias;
    pc=((pc&mask)^sign)+bias;
    return (pa&pb&pc&0x08000800u)!=0;
}

static inline __attribute__((always_inline)) int collapsed_extent(const struct Screen *a,const struct Screen *b,const struct Screen *c){
    uint32_t pa,pb,pc;
    __builtin_memcpy(&pa,a,4);__builtin_memcpy(&pb,b,4);__builtin_memcpy(&pc,c,4);
    unsigned change=(pa^pb)|(pa^pc);
    return (change>>16)==0 || (change&65535)==0;
}

// These biased ranges guarantee spans within the GPU limits of 1023 by 511.
static inline __attribute__((always_inline)) unsigned span_flags(const struct Screen *p){
    uint32_t xy;
    __builtin_memcpy(&xy,p,4);
    return ((xy&0x07ff07ffu)+0x00800100u)&0x06000400u;
}

// Exact unsigned division by twelve for three positive projected depths.
static inline __attribute__((always_inline)) int face_bucket(unsigned depth_sum){
    return ((uint64_t)depth_sum*0xaaaaaaabu)>>35;
}

// Integer projection can leave a one-pixel crack where a long road edge
// meets two shorter ones. Give large deck faces a one-pixel raster overlap.
static __attribute__((noinline)) void seal_deck_edge(POLY_FT3 *p){
    int sx=p->x0+p->x1+p->x2,sy=p->y0+p->y1+p->y2;
    if(abs(p->x0-p->x1)+abs(p->x1-p->x2)<24 || abs(p->y0-p->y1)+abs(p->y1-p->y2)<8)return;
    if(abs(p->x0)>500 || abs(p->x1)>500 || abs(p->x2)>500 ||
       p->y0< -120 || p->y1< -120 || p->y2< -120 || p->y0>380 || p->y1>380 || p->y2>380)return;
    // Limit overlap to a single pixel, including on narrow sidewalk slivers.
    p->x0+=(3*p->x0>sx)-(3*p->x0<sx);p->y0+=(3*p->y0>sy)-(3*p->y0<sy);
    p->x1+=(3*p->x1>sx)-(3*p->x1<sx);p->y1+=(3*p->y1>sy)-(3*p->y1<sy);
    p->x2+=(3*p->x2>sx)-(3*p->x2<sx);p->y2+=(3*p->y2>sy)-(3*p->y2<sy);
}

static inline __attribute__((always_inline)) void textured_uv(struct Packet *packet,int bucket,const struct Screen *a,const struct Screen *b,
                                 const struct Screen *c,const unsigned char *uv,struct RigidStyle style,
                                 unsigned rgb,int semi,int half_uv){
    POLY_FT3 *p=&packet->triangle;
    unsigned color=0x24000000u|((unsigned)semi<<25)|(rgb&255)*0x010101u;
    __builtin_memcpy(&p->r0,&color,4);
    __builtin_memcpy(&p->x0,a,4);__builtin_memcpy(&p->x1,b,4);__builtin_memcpy(&p->x2,c,4);
    unsigned short uv0,uv1,uv2;
    __builtin_memcpy(&uv0,uv,2);__builtin_memcpy(&uv1,uv+2,2);__builtin_memcpy(&uv2,uv+4,2);
    if(half_uv){uv0=(uv0&0xfefe)>>1;uv1=(uv1&0xfefe)>>1;uv2=(uv2&0xfefe)>>1;}
    unsigned pair0=((unsigned)style.clut<<16)|uv0,pair1=((unsigned)style.tpage<<16)|uv1;
    __builtin_memcpy(&p->u0,&pair0,4);__builtin_memcpy(&p->u1,&pair1,4);__builtin_memcpy(&p->u2,&uv2,2);
    submit_textured(packet,bucket,style.window);

}
static inline void textured_face(struct Packet *packet,int bucket,const struct Screen *a,const struct Screen *b,
                                 const struct Screen *c,const struct Face *face,struct RigidStyle style,
                                 unsigned rgb,int semi,int half_uv){
    textured_uv(packet,bucket,a,b,c,face->uv,style,rgb,semi,half_uv);
    if(face->tex==54 || face->tex==59)seal_deck_edge(&packet->triangle);
}
// Land under the boardwalk draws after water and before the paved surface.
static int near_paved_ground,near_bridge_deck;
static inline int coastal_bucket(int z){
    if(!near_paved_ground)return bound(z+24,1,BUCKETS/2-1);
    // Pavement needs a local depth bias. Sending the lawn to the background
    // lets distant bridge piers paint over the bank beside the camera.
    return bound(z+96,1,BUCKETS/2-1);
}

#include "construction_lod.h"
// A verge can extend under a sidewalk and still be the visible canal bank.
// Keep it behind local pavement while retaining depth against structures
// farther down the bank.
static inline int verge_bucket(int z,int backed){
    int bucket=coastal_bucket(z);
    return backed?bound(bucket+96,1,BUCKETS/2-1):bucket;
}
static int building_above_cover;
static int clipped_sky_bucket,shop_depth_bias;
static struct RigidStyle clipped_sky_style;
enum { SHOP_INTERIOR=43, SKYLINE_CLIP=47, OCEAN_TOWER=119 };
static int hotel_bucket(int depth){
    return BUCKETS-180+bound(depth/UNIT,0,96);
}
static int building_floor_z=-32768;
static inline int terrain_contact_face(const struct Face *f){
    return f->tex==252 || f->tex==59 || f->tex==54 || (f->tex==253 && f->shade==121);
}
static int close_architecture(const struct Face *f,int z){
    return building_floor_z!=-32768 && z<12*UNIT && (f->tex==254 || f->tex==253);
}
// Estimate the midpoint error of PS1 affine mapping in screen pixels.
static int hotel_edge_warps(const struct Screen *a,const struct Screen *b){
    int dx=abs(a->x-b->x),dy=abs(a->y-b->y);
    int span=dx>dy?dx:dy;
    return span>10 && span*abs(a->depth-b->depth)>5*(a->depth+b->depth);
}
static int hotel_face_near(const struct Face *f,int depth){
    return f->tex==254 && (f->shade&0xc0) && building_floor_z!=-32768 && depth<32*UNIT;
}
static inline int bridge_detail(const struct Face *f,int depth){
    return near_bridge_deck && depth<32*UNIT &&
           ((f->tex==251 && (f->shade&32)) || f->tex==54 ||
            (building_floor_z!=-32768 && f->tex==254));
}
static inline int below_car(const struct Point *a,const struct Point *b,const struct Point *c){
    return a->z<=building_floor_z && b->z<=building_floor_z && c->z<=building_floor_z;
}
static int covered_material(unsigned tex){
    return tex==48?57:tex==49?253:254;
}

static inline int material_single_sided(const struct Face *f){
    return f->tex==OCEAN_TOWER || f->tex==58 || (f->tex==254 && (f->shade&64)) || (f->tex==251 && (f->shade&32)) ||
           (f->tex==253 && (f->shade==123 || f->shade==122));
}

// Neon meshes live in streamed city cells. The detailed starting block
// supplies its own daytime streets, but needs the same night signs.
enum { CITY_NEON=45 };
static int neon_only;
static inline __attribute__((always_inline)) int skip_city_face(const struct Face *f){
    if(f->tex!=CITY_NEON)return neon_only;
    const unsigned char *m=neon_materials[f->shade];
    return minute_of_day>=m[2]*60 && minute_of_day<m[1]*60;
}

static int bridge_support_behind_deck;

static inline __attribute__((always_inline)) int support_surface(const struct Face *f){
    return (f->tex==58 && (f->shade&128)) || (f->tex==251 && (f->shade&64)) || (f->tex==253 && f->shade==122);
}

static inline __attribute__((always_inline)) int view_above_support(const struct Face *f,const struct Point *points,unsigned a,unsigned b,unsigned c){
    if(!support_surface(f))return 0;
    return eye_height>points[a].z && eye_height>points[b].z && eye_height>points[c].z;
}

static inline int cabin_lining(const struct Face *f){
    return f->tex==CAR_SOLID_TILE && f->uv[0]==1 && f->uv[1]==1 && (f->shade==23 || f->shade==30);
}

// Long road faces and cabin liners can cover objects resting on them when
// sorted by their centroid. Use their far edge with a small tie-breaking bias.
static __attribute__((noinline)) int far_edge_bucket(const struct Screen *a,const struct Screen *b,const struct Screen *c){
    int far=a->depth>b->depth?a->depth:b->depth;
    if(c->depth>far)far=c->depth;
    return bound(far/4+3,0,BUCKETS/2-1);
}

// Streamed vehicles use body paint, window glass and one direct-colour atlas.
// Retain the same depth ties and glass blending on clipped and subdivided faces.
static __attribute__((noinline)) void emit_roster_triangle(const struct Screen *a,const struct Screen *b,const struct Screen *c,
                                const unsigned char *uv,const struct Face *f){
    int area=(b->x-a->x)*(c->y-a->y)-(b->y-a->y)*(c->x-a->x);
    int bucket=face_bucket(a->depth+b->depth+c->depth);
    if(!area || bucket>=BUCKETS/2 || used>=packet_limit)return;
    if(area>0)bucket=far_edge_bucket(a,b,c)+8;
    else if(f->shade&128)bucket=bound(bucket-3,0,BUCKETS/2-1);
    struct Packet *packet=packets+used++;
    if(f->tex==253){
        POLY_F3 *p=(POLY_F3*)&packet->triangle;
        setPolyF3(p);
        if(f->uv[4]==231)setSemiTrans(p,1);
        setRGB0(p,f->uv[0]*street_shade>>7,f->uv[1]*street_shade>>7,f->uv[2]*street_shade>>7);
        __builtin_memcpy(&p->x0,a,4);__builtin_memcpy(&p->x1,b,4);__builtin_memcpy(&p->x2,c,4);
        addPrim(depth_tag(bucket),p);
    }else{
        struct RigidStyle style={0xe2000000,getTPage(2,0,64+64*(f->tex-112),256),0};
        textured_uv(packet,bucket,a,b,c,uv,style,(f->shade&127)*street_shade>>7,0,0);
    }
}

static __attribute__((noinline)) void emit_triangle(const struct Screen *a,const struct Screen *b,const struct Screen *c,
                   const unsigned char *uv,const struct Face *f,int ground,int single_sided,int guard) {
    int ax=a->x,bx=b->x,cx=c->x;
    int ay=a->y,by=b->y,cy=c->y;
    if(guard!=2 && outside_view(a,b,c))return;
    if(guard && (span_flags(a)|span_flags(b)|span_flags(c)) && (abs(ax-bx)>1023 || abs(ax-cx)>1023 || abs(bx-cx)>1023 ||
                 abs(ay-by)>511 || abs(ay-cy)>511 || abs(by-cy)>511 ||
                 ax<=-1023 || bx<=-1023 || cx<=-1023 || ax>=1023 || bx>=1023 || cx>=1023 ||
                 ay<=-1023 || by<=-1023 || cy<=-1023 || ay>=1023 || by>=1023 || cy>=1023)){
        clip_large(a,b,c,uv,f,ground,single_sided);return;
    }
    if(roster_drawing && (f->tex==253 || (f->tex>=112 && f->tex<=114))){
        emit_roster_triangle(a,b,c,uv,f);return;
    }
    // Streamed wall triangles all use the current page's atlas. Finish them
    // here, including depth bias and alpha, before testing unrelated materials.
    if(f->tex==254 && !single_sided && !ground && building_floor_z!=-32768){
        int shade=f->shade;
        int area=(bx-ax)*(cy-ay)-(by-ay)*(cx-ax);
        if(!area || ((shade&64) && area>0) || used>=packet_limit)return;
        int bucket=face_bucket(a->depth+b->depth+c->depth);
        if(bucket>=BUCKETS/2)return;
        if((shade&0xb0) && bucket>24 && bucket<1000 &&
           !close_architecture(f,bucket*4) && !hotel_face_near(f,bucket*4)){
            bucket=facade_depth(a,b,c,bucket);
            if(shade&32)bucket=bound(bucket-12,0,BUCKETS/2-1);
        }
        if(support_floor_face && bucket<vehicle_floor_bucket)bucket=vehicle_floor_bucket;
        int light=(shade&16)?street_shade*3/4:street_shade;
        struct RigidStyle style=facade_styles[active_building_slot][far_building_texture][shade&128?16:shade&15];
        textured_uv(packets+used++,bucket,a,b,c,uv,style,light,(shade&80)==16,far_building_texture);
        return;
    }
    // Common opaque surfaces are two-sided. The rasterizer discards zero-area
    // triangles; these materials need no CPU winding test or facade plane solve.
    if(f->tex==56 || f->tex==DRIVE_COVER){
        int z=face_bucket(a->depth+b->depth+c->depth);
        if(z>=BUCKETS/2 || used>=packet_limit)return;
        if(f->tex==DRIVE_COVER && building_above_cover)z=BUCKETS-8;
        if(building_floor_z!=-32768 && support_floor_face && z<vehicle_floor_bucket)z=vehicle_floor_bucket;
        textured_uv(packets+used++,z,a,b,c,uv,shell_style[active_building_slot],street_shade,0,0);
        return;
    }
    if((f->tex==252 || (f->tex==254 && !(f->shade&0xf0))) && !single_sided && (!ground || f->tex==252) && !roster_drawing && !traffic_mesh){
        int z=face_bucket(a->depth+b->depth+c->depth);
        if(z>=BUCKETS/2 || used>=packet_limit)return;
        const struct RigidStyle *style;
        if(f->tex==252){z=far_edge_bucket(a,b,c);style=road_styles+(f->shade&127);}
        else style=&facade_styles[active_building_slot][far_building_texture][f->shade];
        if(support_floor_face && z<vehicle_floor_bucket)z=vehicle_floor_bucket;
        textured_uv(packets+used++,z,a,b,c,uv,*style,street_shade,0,far_building_texture && f->tex==254);
        return;
    }
    int area=(bx-ax)*(cy-ay)-(by-ay)*(cx-ax);
    if (!area || ((single_sided || material_single_sided(f)) && area>0)) return;
    int z=face_bucket(a->depth+b->depth+c->depth);
    int bucket=z;
    if(cabin_lining(f))bucket=far_edge_bucket(a,b,c);
    if(f->tex==254 && (f->shade&0xb0) && bucket>24 && bucket<1000 && !close_architecture(f,bucket*4) && !hotel_face_near(f,bucket*4)){
        bucket=facade_depth(a,b,c,bucket);
        if(f->shade&32)bucket=bound(bucket-12,0,BUCKETS/2-1);
    }
    if(bucket>=BUCKETS/2 && f->tex!=46 && f->tex!=SKYLINE_CLIP && f->tex!=OCEAN_TOWER && f->tex!=52 && !(f->tex>=60 && f->tex<64) && !(f->tex==253 && (f->shade==125 || f->shade==124))) return;
    if((ground && f->tex!=252) || (f->tex==251 && (f->shade&16)) || (f->tex==253 && f->shade==126))bucket+=BUCKETS/2;
    // Paint the supporting terrain before the retail road and pavement overlays.
    // Deck faces share their elevation with actor feet. Bias their local pieces
    // away from the camera by one wheelbase so tyres and shoes stay on top.
    if(bridge_support_behind_deck && support_surface(f))bucket=BUCKETS/2+(bucket>>3);
    // A long street face can run from the camera to the far side of a car.
    // Sort the supporting pavement by its far edge, including clipped pieces.
    if(f->tex==252)bucket=far_edge_bucket(a,b,c);
    if(f->tex==54)bucket=bound(bucket+(near_bridge_deck?2:40),1,BUCKETS/2-1);
    if(f->tex>=120 && f->tex<124)bucket=BUCKETS-181+bound(bucket>>6,0,95);
    if(f->tex==55)bucket=BUCKETS-210+bound(bucket/32,0,24);
    if(f->tex==51 || f->tex==59 || (ground && f->tex==NORTH_GRASS))
        bucket=verge_bucket(z,f->tex==59 && (f->shade&128));
    if(f->tex==57 || (f->tex==251 && (f->shade&16)) || (f->tex==253 && f->shade==126))
        bucket=BUCKETS-700+bound((z)>>3,0,170);
    if((f->tex==250 || f->tex==253) && f->shade==127)bucket=BUCKETS-300;
    if(f->tex==OCEAN_TOWER)bucket=hotel_bucket(bucket);
    if(f->tex==52 || (f->tex==253 && f->shade==125))bucket=BUCKETS-1;
    if((f->tex==253 && f->shade==124) || (f->tex>=60 && f->tex<64))bucket=BUCKETS-515+bound(bucket/6,0,510);
    if(support_floor_face && (building_floor_z!= -32768 || terrain_contact_face(f))){
        if(bucket<vehicle_floor_bucket)bucket=vehicle_floor_bucket;
    }
    if(roster_drawing || traffic_mesh==2){
        // Keep two-sided trim visible, but let an exterior face win ties
        // with its inner lining in the PS1 ordering table.
        if(area>0)bucket=far_edge_bucket(a,b,c)+8;
        else if(f->shade&128)bucket=bound(bucket-3,0,BUCKETS-1);
    }
    if(traffic_mesh==1 && (f->shade&128))bucket=bound(bucket-14,0,BUCKETS-1);
    if(used>=packet_limit)return;
    struct Packet *packet=packets+used++;
    POLY_FT3 *p=&packet->triangle;
    int tex=f->tex;
    if(tex==SHOP_INTERIOR){tex=254;bucket=bound(bucket+shop_depth_bias,0,BUCKETS/2-1);}
    if(tex>=48 && tex<=50){
        tex=covered_material(tex);
        if(building_above_cover)bucket=BUCKETS-8;
    }
    if(tex==253 || (tex==250 && !f->shade)){
        POLY_F3 *flat=(POLY_F3*)p;setPolyF3(flat);
        if(roster_drawing && f->uv[4]==231)setSemiTrans(flat,1);
        setRGB0(flat,(f->uv[0]*street_shade)>>7,(f->uv[1]*street_shade)>>7,(f->uv[2]*street_shade)>>7);
        __builtin_memcpy(&flat->x0,a,4);__builtin_memcpy(&flat->x1,b,4);__builtin_memcpy(&flat->x2,c,4);addPrim(depth_tag(bucket),flat);return;
    }
    setPolyFT3(p); int shade=((traffic_mesh || roster_drawing)?(f->shade&127):f->shade)*street_shade>>7;setRGB0(p,shade,shade,shade);
    __builtin_memcpy(&p->x0,a,4);__builtin_memcpy(&p->x1,b,4);__builtin_memcpy(&p->x2,c,4);
    setUV3(p,uv[0],uv[1],uv[2],uv[3],uv[4],uv[5]);
    RECT window;
    if(tex==CITY_NEON){
        const unsigned char *m=neon_materials[f->shade];
        const struct RigidStyle *style=neon_styles+m[0];
        setSemiTrans(p,1);setRGB0(p,m[3],m[4],m[5]);
        p->tpage=style->tpage;p->clut=style->clut;
        submit_textured(packet,bound(bucket-8,1,BUCKETS/2-1),style->window);return;
    }
    if(tex==SKYLINE_CLIP){
        p->tpage=clipped_sky_style.tpage;p->clut=clipped_sky_style.clut;
        setRGB0(p,street_shade,street_shade,street_shade);
        submit_textured(packet,clipped_sky_bucket,clipped_sky_style.window);return;
    }
    if(tex==46){
        unsigned sprite=site_sprites[f->shade];
        const struct TextureTile *tile=skyline_tiles+(sprite>>5);
        int row=(sprite>>2)&7;
        int x=tile->u+16*(sprite&3),y=tile->v+8*row;
        p->tpage=tile->page;p->clut=skyline_cluts[sprite>>5][row];
        setRGB0(p,street_shade,street_shade,street_shade);
        window=(RECT){x>>3,y>>3,31,31};
        setTexWindow_T(&packet->window,&window);
        submit_textured(packet,BUCKETS-250+bound(bucket>>4,0,60),packet->window.code[0]);return;
    }
    if(tex==52){
        const struct RigidStyle *style=ground_styles+f->shade;
        setRGB0(p,street_shade,street_shade,street_shade);
        p->tpage=style->tpage;p->clut=style->clut;submit_textured(packet,bucket,style->window);return;
    }
    if(tex>=112 && tex<=114){
        p->tpage=getTPage(2,0,64+64*(tex-112),256);
        submit_textured(packet,bucket,0xe2000000);return;
    }
    if(rigid_styles[tex].window){
        const struct RigidStyle *style=rigid_styles+tex;
        p->tpage=style->tpage;p->clut=style->clut;
        submit_textured(packet,bucket,style->window);return;
    }
    if(tex>=60 && tex<64){
        int slot=f->shade,x,y;facade_tile_xy(slot,&x,&y);
        setRGB0(p,street_shade,street_shade,street_shade);
        p->tpage=getTPage(0,0,x,y);p->clut=getClut(512+16*(slot%20),164+slot/20);
        window=(RECT){(x&63)/2,(y&255)/8,28,28};
    }else if(tex==254 || tex==57 || tex==51){
        int light=(f->shade&16)?street_shade*3/4:street_shade;
        setRGB0(p,light,light,light);
        const struct RigidStyle *style=&facade_styles[active_building_slot][far_building_texture][f->shade&128?16:(f->shade&15)];
        if(far_building_texture)setUV3(p,uv[0]>>1,uv[1]>>1,uv[2]>>1,uv[3]>>1,uv[4]>>1,uv[5]>>1);
        if((f->shade&80)==16)setSemiTrans(p,1);
        p->clut=style->clut;p->tpage=style->tpage;submit_textured(packet,bucket,style->window);return;
    }else if(tex==54 || tex==252 || tex==58 || tex==59){
        if(tex==54 || tex==59)seal_deck_edge(p);
        const struct RigidStyle *style=road_styles+(f->shade&127);
        setRGB0(p,street_shade,street_shade,street_shade);
        p->tpage=style->tpage;p->clut=style->clut;
        submit_textured(packet,bucket,style->window);return;
    }else if(tex==251){
        const struct RigidStyle *style=&wall_styles[city_tex_slot][f->shade&15];
        setRGB0(p,street_shade,street_shade,street_shade);
        p->tpage=style->tpage;p->clut=style->clut;
        submit_textured(packet,bucket,style->window);return;
    }else if(tex==250){
        const struct RigidStyle *style=floor_styles+city_tex_slot;
        p->tpage=style->tpage;p->clut=style->clut;
        submit_textured(packet,bucket,style->window);return;
    }else return;
    setTexWindow_T(&packet->window,&window);
    submit_textured(packet,bucket,packet->window.code[0]);
}

// The PS1 GPU discards triangles wider than 1023 or taller than 511 pixels.
// Clip exceptional near-camera faces before submitting them. Reproject from
// camera space because the GTE's screen XY registers have already saturated.
struct RasterCorner {int x,y,z,u,v;};
// Clip outside the viewport so fixed-point intersections still cover the last raster row.
enum { CLIP_MARGIN=8 };
static inline int viewport_distance(const struct RasterCorner *p,int side){
    switch(side){
        case 0:return 170*p->x+(160+CLIP_MARGIN)*p->z;
        case 1:return (160+CLIP_MARGIN)*p->z-170*p->x;
        case 2:return 170*p->y+(110+CLIP_MARGIN)*p->z;
        default:return (130+CLIP_MARGIN)*p->z-170*p->y;
    }
}
static void clip_large(const struct Screen *a,const struct Screen *b,const struct Screen *c,
                       const unsigned char *uv,const struct Face *f,int ground,int sided){
    const struct Screen *points[]={a,b,c};
    struct RasterCorner poly[2][8];int count=3,src=0;
    for(int i=0;i<3;i++){
        const struct Screen *p=points[i];
        poly[0][i]=(struct RasterCorner){p->vx,p->vy,p->depth,uv[2*i],uv[2*i+1]};
    }
    for(int side=0;side<4 && count;side++){
        int distances[8],outside=0;
        for(int i=0;i<count;i++){
            distances[i]=viewport_distance(&poly[src][i],side);
            outside+=distances[i]<0;
        }
        if(!outside)continue;
        if(outside==count)return;
        int n=0,previous=count-1;
        for(int i=0;i<count;i++){
            int d=distances[previous],e=distances[i];
            if((d<0 && e>0) || (d>0 && e<0)){
                const struct RasterCorner *inside=&poly[src][d>0?previous:i];
                const struct RasterCorner *out=&poly[src][d>0?i:previous];
                unsigned start=d>0?d:e,span=start+(d<0?-d:-e);
                while(span>0xfffffu){start>>=1;span>>=1;}
                int t=(start<<12)/span;
                poly[1-src][n++]=(struct RasterCorner){
                    inside->x+((out->x-inside->x)*t>>12),inside->y+((out->y-inside->y)*t>>12),
                    inside->z+((out->z-inside->z)*t>>12),inside->u+((out->u-inside->u)*t>>12),
                    inside->v+((out->v-inside->v)*t>>12)};
            }
            if(e>=0)poly[1-src][n++]=poly[src][i];
            previous=i;
        }
        count=n;src=1-src;
    }
    struct Screen screen_poly[8];
    for(int i=0;i<count;i++){
        struct RasterCorner p=poly[src][i];
        screen_poly[i]=(struct Screen){bound(160+170*p.x/p.z,-CLIP_MARGIN,320+CLIP_MARGIN),
            bound(110+170*p.y/p.z,-CLIP_MARGIN,240+CLIP_MARGIN),p.z,p.x,p.y};
    }
    for(int i=2;i<count;i++){
        struct RasterCorner *v=poly[src];
        unsigned char coords[]={v[0].u,v[0].v,v[i-1].u,v[i-1].v,v[i].u,v[i].v};
        emit_triangle(screen_poly,screen_poly+i-1,screen_poly+i,coords,f,ground,sided,0);
    }
}
static int clamp_screen(int v) {
    return v < -1023 ? -1023 : v > 1023 ? 1023 : v;
}

// A horizontal or vertical edge already has an exact raster midpoint on
// its constant axis. Only the varying coordinate needs a weighted divide.
static inline int edge_coordinate(int a,int b,int za,int zb){
    if(a==b)return a;
    int sum=za+zb,weighted=a*za+b*zb;
    return (weighted+(weighted<0?-sum/2:sum/2))/sum;
}

// Subdivide nearby road faces in camera space before the GPU's affine UV
// interpolation. The greatest depth difference produces the greatest error.
static void surface_triangle(const struct Screen *a,const struct Screen *b,const struct Screen *c,
                          const unsigned char *uv,const struct Face *f,int level){
    if(outside_view(a,b,c))return;
    if(!level || (roster_drawing && abs(a->x-b->x)<=5 && abs(b->x-c->x)<=5 &&
        abs(c->x-a->x)<=5 && abs(a->y-b->y)<=5 && abs(b->y-c->y)<=5 && abs(c->y-a->y)<=5)){
        emit_triangle(a,b,c,f->tex==253?f->uv:uv,f,f->tex==252,0,2);return;
    }
    // Compare the three edges directly. Keep the original tie order so
    // adjacent triangles choose the same raster midpoint as before.
    int ab=abs(a->depth-b->depth),bc=abs(b->depth-c->depth),ca=abs(c->depth-a->depth);
    const struct Screen *p=a,*q=b,*r=c;
    int uv_p=0,uv_q=2,uv_r=4,delta=ab;
    if(bc>ab){
        p=b;q=c;r=a;
        uv_p=2;uv_q=4;uv_r=0;delta=bc;
    }
    if(ca>delta){
        p=c;q=a;r=b;
        uv_p=4;uv_q=0;uv_r=2;delta=ca;
    }
    int z=(p->depth+q->depth)/2;
    int dx=abs(p->x-q->x),dy=abs(p->y-q->y);
    int pixels=f->tex==253?20:lower_detail?10:5;
    int split=bridge_detail(f,z) ? delta>64 && (dx>16 || dy>14) : close_architecture(f,z) ?
        delta>20 && (dx>8 || dy>8) : roster_drawing ? delta>18 && (dx>pixels || dy>pixels) :
        delta>(f->tex==54?z/6:z/2) && (dx>28 || dy>20);
    if(!split && hotel_face_near(f,z)){
        int span=dx>dy?dx:dy;
        split=span>10 && span*delta>5*(p->depth+q->depth);
    }
    if(split){
        int x=(p->vx+q->vx)/2,y=(p->vy+q->vy)/2;
        int sx,sy;
        // Split along the rasterized edge so a neighbouring unsplit polygon
        // meets this one even when GTE projection rounded the endpoints.
        if((f->tex==54 || f->tex==59 || (building_floor_z!=-32768 && (f->tex==253 || f->tex==254))) && abs(p->x)<1023 && abs(q->x)<1023 && abs(p->y)<1023 && abs(q->y)<1023){
            sx=edge_coordinate(p->x,q->x,p->depth,q->depth);
            sy=edge_coordinate(p->y,q->y,p->depth,q->depth);
        }else{
            sx=clamp_screen(160+170*x/z);
            sy=clamp_screen(110+170*y/z);
        }
        struct Screen mid={sx,sy,z,x,y};
        int u=(uv[uv_p]+uv[uv_q]+1)/2,w=(uv[uv_p+1]+uv[uv_q+1]+1)/2;
        unsigned char left[]={uv[uv_p],uv[uv_p+1],u,w,uv[uv_r],uv[uv_r+1]};
        unsigned char right[]={u,w,uv[uv_q],uv[uv_q+1],uv[uv_r],uv[uv_r+1]};
        if(level==1){
            emit_triangle(p,&mid,r,f->tex==253?f->uv:left,f,f->tex==252,0,1);
            emit_triangle(&mid,q,r,f->tex==253?f->uv:right,f,f->tex==252,0,1);
        }else{
            surface_triangle(p,&mid,r,left,f,level-1);
            surface_triangle(&mid,q,r,right,f,level-1);
        }
        return;
    }
    emit_triangle(a,b,c,f->tex==253?f->uv:uv,f,f->tex==252,0,2);
}
static struct Corner edge_crossing(struct Corner a,struct Corner b) {
    // Neighbouring triangles visit their shared edge in opposite directions.
    // Use one rounding direction so the clipped endpoints coincide.
    if(a.point.depth>b.point.depth){struct Corner tmp=a;a=b;b=tmp;}
    int mix=(NEAR_PLANE-a.point.depth)*4096/(b.point.depth-a.point.depth);
    int vx=a.point.vx+((b.point.vx-a.point.vx)*mix>>12);
    int vy=a.point.vy+((b.point.vy-a.point.vy)*mix>>12);
    struct Corner r={{clamp_screen(160+vx*170/NEAR_PLANE),
                      clamp_screen(110+vy*170/NEAR_PLANE),NEAR_PLANE,vx,vy},
                     a.u+((b.u-a.u)*mix>>12),a.v+((b.v-a.v)*mix>>12)};
    return r;
}

// The car body occupies a contiguous packet span. Keep its first and last
// command in each depth bucket so the next frame can splice in fresh scenery.
struct BodyBucket {short head,tail;};
static union {
    struct BodyBucket chains[160];
    uint32_t heads[160];
} body_links;
static int drawing_first_car;
static int body_low,body_high;
// NCLIP computes the signed screen area from three packed GTE coordinates.
static inline int screen_area(const struct Screen *a,const struct Screen *b,const struct Screen *c){
    int area;
    __asm__ volatile(
        "lwc2 $12, 0(%1)\n"
        "lwc2 $13, 0(%2)\n"
        "lwc2 $14, 0(%3)\n"
        "nop\nnop\n.word 0x4a140006\n"
        ".word 0x4808c000\n" // mfc2 t0, MAC0
        "nop\nmove %0, $8"
        : "=r"(area) : "r"(a),"r"(b),"r"(c),"m"(*a),"m"(*b),"m"(*c) : "$8");
    return area;
}
static inline __attribute__((always_inline)) void submit_rigid_faces(const struct Mesh *m,const unsigned short *indices,int count,int sided,int ground,int detailed_car){
    int light=street_shade;
    for(int i=0;i<count && used<packet_limit;i++){
        const struct Face *f=m->faces+(indices?indices[i]:i);
        const struct Screen *a=screen+f->ids[0],*b=screen+f->ids[1],*c=screen+f->ids[2];
        // Two-sided opaque meshes need no winding result. The GPU already
        // discards a triangle with zero raster area.
        if(detailed_car==2){
            if(!outside_view(a,b,c))emit_roster_triangle(a,b,c,f->uv,f);
            continue;
        }
        int area=sided?screen_area(a,b,c):-1;
        if(!area || (sided && area>0))continue;
        if(outside_view(a,b,c))continue;
        int z=face_bucket(a->depth+b->depth+c->depth);
        int bucket=z;
        if(ground)bucket=f->tex==NORTH_GRASS?coastal_bucket(z):z+BUCKETS/2;
        if(detailed_car && (f->shade&128))bucket=bound(bucket-14,0,BUCKETS-1);
        struct Packet *packet=packets+used++;
        if((m->points==car_points || m->points==chase_points) && cabin_lining(f))bucket=far_edge_bucket(a,b,c);
        if(f->tex==253){
            POLY_F3 *p=(POLY_F3*)&packet->triangle;setPolyF3(p);
            setRGB0(p,f->uv[0]*light>>7,f->uv[1]*light>>7,f->uv[2]*light>>7);
            __builtin_memcpy(&p->x0,a,4);__builtin_memcpy(&p->x1,b,4);__builtin_memcpy(&p->x2,c,4);addPrim(depth_tag(bucket),p);
        }else{
            int k=(detailed_car?(f->shade&127):f->shade)*light>>7;
            textured_face(packet,bucket,a,b,c,f,rigid_styles[f->tex],k,0,0);
        }
    }
}
// Pick the face loop once per group. Solid car panels, two-sided scenery
// and sorted traffic use different winding, lighting and depth rules.
static __attribute__((noinline)) void draw_rigid_faces(const struct Mesh *m,const unsigned short *indices,int count,int sided,int ground,int detailed_car){
    if(sided && !ground && !detailed_car)
        submit_rigid_faces(m,indices,count,1,0,0);
    else submit_rigid_faces(m,indices,count,sided,ground,detailed_car);
}
static const struct FaceGroup *traffic_groups;
static int traffic_group_count,traffic_eye[3];
static inline __attribute__((always_inline)) void draw_rigid_groups(const struct Mesh *mesh,const unsigned short *indices,const struct FaceGroup *g,int n,int x,int y,int z,int allowance,int detailed_car){
    // Each component of the true unit normal differs by at most 32/256.
    int error=32*(abs(x)+abs(y)+abs(z))+allowance*256;
    for(int i=0;i<n;i++,g++){
        if(g->nx*x+g->ny*y+g->nz*z+error<g->min_plane)continue;
        struct Mesh part=*mesh;
        if(!indices)part.faces+=g->start;
        draw_rigid_faces(&part,indices?indices+g->start:0,g->count,1,0,detailed_car);
    }
}
struct WheelPose {
    const struct Wheel *layout;
    MATRIX view;
    int front,rear,steer,player,owner;
};
static struct WheelPose rolling;
static int ambient_travel[4];

// CPU-only workspace. GPU packets and CD/SPU DMA buffers stay in main RAM.
enum { MAX_CULL_GROUPS=CITY_MAX_GROUPS>48?CITY_MAX_GROUPS:48 };
struct RenderScratch {
    union {
        MATRIX wheel_matrix;
        struct Screen corners[8];
    };
    unsigned char group_visible[MAX_CULL_GROUPS];
    unsigned char group_lod[MAX_CULL_GROUPS];
    unsigned char clip_bins[256];
    unsigned char transform_blocks[(COUNT(screen)+31)/32];
};
_Static_assert(sizeof(struct RenderScratch)<=1024,"PS1 scratchpad capacity");
#define RENDER_SCRATCH ((struct RenderScratch *)0x1f800000u)

static int projected_depth_safe(const struct Screen *points,int count,int near){
    for(int i=0;i<count;i++){
        const struct Screen *p=points+i;
        if(p->depth<near || p->depth>=BUCKETS*2 ||
           p->x< -340 || p->x>680 || p->y< -135 || p->y>374)return 0;
    }
    return 1;
}

// Batch projection clamps depths behind the eye to zero. The viewport test is
// safe only when every point is in front of the GTE divide-saturation range.
static int projection_invisible(const struct Screen *p,int count){
    int max_z=0,all_front=1,left=1,right=1,above=1,below=1;
    for(int i=0;i<count;i++){
        int z=p[i].depth;
        if(z>max_z)max_z=z;
        all_front&=z>=NEAR_PLANE;
        left&=p[i].x< -2;right&=p[i].x>=322;
        above&=p[i].y< -2;below&=p[i].y>=242;
        if(max_z>=NEAR_PLANE && (!all_front || !(left|right|above|below)))return 0;
    }
    return max_z<NEAR_PLANE || (all_front && (left|right|above|below));
}

static int car_bounds_safe(void){
    // Enclose all three vehicles, suspension travel, steering and damage.
    static const struct Point box[8]={
        {-132,-230,-72,0},{132,-230,-72,0},{-132,230,-72,0},{132,230,-72,0},
        {-132,-230,128,0},{132,-230,128,0},{-132,230,128,0},{132,230,128,0}
    };
    configure_view(&rolling.view);
    project_batch(box,RENDER_SCRATCH->corners,8);
    return projected_depth_safe(RENDER_SCRATCH->corners,8,NEAR_PLANE);
}

static void project_wheel_points(const struct Point *points,void (*transform)(const struct Point*,struct Screen*,int)){
    for(int i=0;i<4;i++){
        const struct Wheel *w=rolling.layout+i;
        int front=w->y>0,phase=front?rolling.front:rolling.rear;
        int corner=(w->x>0?2:0)+front;
        const struct VehicleDamage *damage=crash_damage+rolling.owner;
        if(damage->missing&(1u<<corner)){
            int age=bound(run.frames-damage->released[corner],0,60);
            if(age>=60){
                memset(screen+w->first,0,w->count*sizeof(*screen));
                continue;
            }
            int distance=age*(120-age)/18;
            int side=w->x+(w->x>0?distance:-distance),along=w->y+distance/2;
            int s=isin(damage->heading[corner]),c=icos(damage->heading[corner]);
            int wx=damage->origin_x[corner]+((side*c+along*s)>>12);
            int wy=damage->origin_y[corner]+((along*c-side*s)>>12);
            int wz=damage->base_z[corner]+RADIUS+(age<12?age*(12-age)/2:0);
            MATRIX m=world_view;
            int spin=age*155,sc=icos(spin),ss=isin(spin);
            for(int row=0;row<3;row++){
                int x=m.m[row][0],y=m.m[row][1],z=m.m[row][2];
                int forward=(x*s+y*c)>>12;
                m.m[row][0]=(x*c-y*s)>>12;
                m.m[row][1]=(forward*sc+z*ss)>>12;
                m.m[row][2]=(z*sc-forward*ss)>>12;
                m.t[row]+=((x*wx+y*wy+z*wz)>>12)-
                    ((m.m[row][0]*w->x+m.m[row][1]*w->y+m.m[row][2]*w->z)>>12);
            }
            configure_view(&m);
            project(points+w->first,screen+w->first,w->count);
            continue;
        }
        int cs=icos(phase),sn=isin(phase),steer=front?rolling.steer:0;
        struct CornerDamage mount=crash_damage[rolling.owner].corner[(w->x>0?2:0)+front];
        int ct=icos(steer),st=isin(steer);
        int travel=rolling.player?supports[(rolling.layout==wheels)?i:(w->x>0?2:0)+front].travel:ambient_travel[i];
        MATRIX *m=&RENDER_SCRATCH->wheel_matrix;
        *m=rolling.view;
        for(int row=0;row<3;row++){
            int x=m->m[row][0],y=m->m[row][1],z=m->m[row][2];
            int sy=(x*st+y*ct)>>12;
            m->m[row][0]=(x*ct-y*st)>>12;
            m->m[row][1]=(sy*cs+z*sn)>>12;
            m->m[row][2]=(z*cs-sy*sn)>>12;
            m->t[row]+=((x-m->m[row][0])*w->x+(y-m->m[row][1])*w->y+(z-m->m[row][2])*w->z+z*travel+x*mount.x+y*mount.y)>>12;
        }
        configure_view(m);
        int first=points==chase_points?chase_wheel_ranges[i][0]:w->first;
        int count=points==chase_points?chase_wheel_ranges[i][1]:w->count;
        transform(points+first,screen+first,count);
    }
}

static void project_wheels(const struct Point *points,void (*transform)(const struct Point*,struct Screen*,int)){
    configure_view(&rolling.view);
    transform(points,screen,points==chase_points?chase_wheel_ranges[0][0]:rolling.layout[0].first);
    project_wheel_points(points,transform);
}

// A ramp can rise above the car at its far end while passing beneath its
// wheels. Test the deck plane at the car, in this terrain cell's coordinates.
static int supports_vehicle(const struct Point *a,const struct Point *b,const struct Point *c){
    if(a->z<=support_ceiling && b->z<=support_ceiling && c->z<=support_ceiling)return 1;
    if(!testing_terrain_floor || (a->z>support_ceiling && b->z>support_ceiling && c->z>support_ceiling))return 0;
    int x=(terrain_floor_x-a->x)>>3,y=(terrain_floor_y-a->y)>>3;
    int bx=(b->x-a->x)>>3,by=(b->y-a->y)>>3,cx=(c->x-a->x)>>3,cy=(c->y-a->y)>>3;
    int det=bx*cy-by*cx;
    if(!det || abs(x)>640 || abs(y)>640)return 0;
    int u=x*cy-y*cx,v=bx*y-by*x;
    if(det<0){det=-det;u=-u;v=-v;}
    // Restrict extrapolation to the neighbourhood of the triangle.
    if(u< -det/2 || v< -det/2 || u+v>det+det/2)return 0;
    return (long long)u*(b->z-a->z)+(long long)v*(c->z-a->z)<=(long long)(support_ceiling-a->z)*det;
}

static void draw_mesh_faces(const struct Mesh *mesh,int ground,int chase,int first,int end,int lod){
    for (int i=first;i<end && used<packet_limit;i++) {
        const struct Face *f=mesh->faces+(chase?rear_faces[i]:i);
        if(skip_city_face(f))continue;
        unsigned ia=f->ids[0],ib=f->ids[1],ic=f->ids[2];
        if(lod){ia=mesh->points[ia].pad;ib=mesh->points[ib].pad;ic=mesh->points[ic].pad;}
        const struct Screen *a=screen+ia,*b=screen+ib,*c=screen+ic;
        int in_front=(a->depth>=NEAR_PLANE)+(b->depth>=NEAR_PLANE)+(c->depth>=NEAR_PLANE);
        if(!in_front || (in_front==3 && outside_view(a,b,c)))continue;
        if(roster_drawing && in_front==3 && (f->tex==253 || (f->tex>=112 && f->tex<=114))){
            // Reuse the general path for near-plane intersections. Fully visible
            // faces can skip all terrain and facade classification.
            if((!lower_detail || f->tex!=253) && a->depth<800 && b->depth<800 && c->depth<800){
                int delta=abs(a->depth-b->depth);
                if(delta>18 || abs(b->depth-c->depth)>18 || abs(c->depth-a->depth)>18){
                    surface_triangle(a,b,c,f->uv,f,lower_detail?1:3);continue;
                }
            }
            if(span_flags(a)|span_flags(b)|span_flags(c))emit_triangle(a,b,c,f->uv,f,0,0,2);
            else emit_roster_triangle(a,b,c,f->uv,f);
            continue;
        }
        // With all corners in front of the near plane, a back-facing wall
        // stays back-facing under subdivision. Skip its lighting and splits.
        if(in_front==3 && f->tex==254 && (f->shade&64) && screen_area(a,b,c)>0)continue;
        bridge_support_behind_deck=view_above_support(f,mesh->points,ia,ib,ic);
        int ground_face=ground;
        // A long pavement face can span both sides of the player in depth.
        // Keep the support underfoot behind Tommy, including its clipped pieces.
        support_floor_face=building_floor_z!= -32768 ? below_car(mesh->points+ia,mesh->points+ib,mesh->points+ic) :
            terrain_contact_face(f) && supports_vehicle(mesh->points+ia,mesh->points+ib,mesh->points+ic);
        int single_sided=traffic_mesh==1 || mesh==&hero;
        if(in_front==3){
            unsigned sum=a->depth+b->depth+c->depth;
            if(sum<3*32*UNIT && bridge_detail(f,0))
                surface_triangle(a,b,c,f->uv,f,2);
            else if((sum<3*12*UNIT && close_architecture(f,0)) || (sum<3*32*UNIT && hotel_face_near(f,0)))
                surface_triangle(a,b,c,f->uv,f,2);
            else if(roster_drawing && (!lower_detail || f->tex!=253) && a->depth<800 && b->depth<800 && c->depth<800)
                surface_triangle(a,b,c,f->uv,f,lower_detail?1:3);
            else if((f->tex==54 || (!lower_detail && (f->tex==252 || f->tex==59 || f->tex==254))) && (a->depth<1000 || b->depth<1000 || c->depth<1000))
                surface_triangle(a,b,c,f->uv,f,lower_detail?(f->tex==54):3);
            else emit_triangle(a,b,c,f->uv,f,ground_face,single_sided,2);
            continue;
        }
        // Before intersecting the near plane, reject faces wholly beyond
        // a side plane. The viewport fits inside |x|, |y| <= depth once
        // GTE perspective division is unsaturated (depth >= lens/2).
        // Pad the cone at small depths to cover the GTE divide limit.
        int da=a->depth+96,db=b->depth+96,dc=c->depth+96;
        if((a->vx>da && b->vx>db && c->vx>dc) ||
           (a->vx< -da && b->vx< -db && c->vx< -dc) ||
           (a->vy>da && b->vy>db && c->vy>dc) ||
           (a->vy< -da && b->vy< -db && c->vy< -dc))continue;
        struct Corner in[3];
        for(int j=0;j<3;j++){
            in[j]=(struct Corner){*(j==0?a:j==1?b:c),f->uv[j*2],f->uv[j*2+1]};
        }
        struct Corner clipped[4];
        int n=0;
        for(int j=0;j<3;j++){
            struct Corner a=in[(j+2)%3],b=in[j];
            if ((a.point.depth>=NEAR_PLANE)!=(b.point.depth>=NEAR_PLANE))
                clipped[n++]=edge_crossing(a,b);
            if (b.point.depth>=NEAR_PLANE)clipped[n++]=b;
        }
        for(int j=1;j<n-1;j++){
            unsigned char uv[]={clipped[0].u,clipped[0].v,clipped[j].u,clipped[j].v,
                                clipped[j+1].u,clipped[j+1].v};
            if(close_architecture(f,clipped[0].point.depth))surface_triangle(&clipped[0].point,&clipped[j].point,&clipped[j+1].point,uv,f,5);
            else if(f->tex==54 || f->tex==252 || f->tex==59 || f->tex==254)surface_triangle(&clipped[0].point,&clipped[j].point,&clipped[j+1].point,uv,f,lower_detail?1:3);
            else emit_triangle(&clipped[0].point,&clipped[j].point,&clipped[j+1].point,uv,f,ground_face,single_sided,1);
        }
    }
}

// The wheel mesh uses only opaque textured faces. Its enclosing car box
// already guarantees safe PS1 primitive extents, including offscreen edges.
static void draw_chase_wheels(void){
    project_wheel_points(chase_points,project_batch);
    for(int i=0;i<(int)COUNT(chase_lod_faces) && used<packet_limit;i++){
        const struct Face *f=chase_lod_faces+i;
        const struct Screen *a=screen+f->ids[0],*b=screen+f->ids[1],*c=screen+f->ids[2];
        if(screen_area(a,b,c)>=0)continue;
        int bucket=face_bucket(a->depth+b->depth+c->depth);
        textured_uv(packets+used++,bucket,a,b,c,f->uv,rigid_styles[f->tex],f->shade*street_shade>>7,0,0);
    }
}

static int draw_cached_body(int chase){
    static struct Screen previous[8];
    static int previous_start,previous_damage,previous_light,previous_chase,previous_first;
    // The starter body is smaller than the fleet-wide safety box. Test only
    // its actual rigid bounds for packet reuse, with margin for dents and wheels.
    static const struct Point box[8]={
        {-96,-182,-56,0},{96,-182,-56,0},{-96,190,-56,0},{96,190,-56,0},
        {-96,-182,60,0},{96,-182,60,0},{-96,190,60,0},{96,190,60,0}
    };
    if(run.dented || crash_damage[rolling.owner].missing){
        if(!car_bounds_safe())return 0;
    }else{
        configure_view(&rolling.view);
        project_batch(box,RENDER_SCRATCH->corners,8);
        if(!projected_depth_safe(RENDER_SCRATCH->corners,8,NEAR_PLANE)){
            if(projection_invisible(RENDER_SCRATCH->corners,8))return 1;
            return 0;
        }
    }
    struct Screen *corners=RENDER_SCRATCH->corners;
    int first=drawing_first_car && used==0;
    int reuse=first==previous_first && body_cache_frame==run.frames-1 && previous_start==used &&
        previous_damage==run.dented && previous_light==street_shade && previous_chase==chase &&
        body_cache_end<=packet_limit;
    int z0=2048,z1=0;
    for(int i=0;i<8;i++){
        if(corners[i].depth<z0)z0=corners[i].depth;
        if(corners[i].depth>z1)z1=corners[i].depth;
        if(abs(corners[i].x-previous[i].x)>2 || abs(corners[i].y-previous[i].y)>2 ||
           abs(corners[i].depth-previous[i].depth)>4)reuse=0;
    }
    int low=bound((z0-16)/4,0,NEAR_BUCKETS-1),high=bound((z1+16)/4,0,NEAR_BUCKETS-1);
    if(z1+16>=4*NEAR_BUCKETS || high-low>=(int)COUNT(body_links.chains))return 0;
    if(reuse && first){
        memcpy(order+body_low,body_links.heads,(body_high-body_low+1)*sizeof(*order));
        used=body_cache_end;
    }else if(reuse){
        unsigned begin=(uintptr_t)(packets+previous_start)&0xffffff;
        unsigned end=(uintptr_t)(packets+body_cache_end)&0xffffff;
        for(int k=body_low;k<=body_high;k++){
            struct BodyBucket *chain=body_links.chains+(k-body_low);
            if(chain->head<0)continue;
            // Walk a chain only when a later frame actually reuses it. A
            // changing camera can replace the body every frame.
            if(chain->tail<0){
                uint32_t *tag=packets[chain->head].window.code;
                unsigned next=getaddr(tag);
                while(next>=begin && next<end){
                    tag=(uint32_t *)(0x80000000u|next);
                    next=getaddr(tag);
                }
                chain->tail=previous_start+(((uintptr_t)tag&0xffffff)-begin)/sizeof(*packets);
            }
            uint32_t *tail=packets[chain->tail].window.code;
            *tail=(8u<<24)|getaddr(order+k);
            setaddr(order+k,packets[chain->head].window.code);
        }
        used=body_cache_end;
    }else{
        previous_first=first;previous_start=used;previous_damage=run.dented;previous_light=street_shade;previous_chase=chase;
        memcpy(previous,corners,sizeof(previous));
        configure_view(&rolling.view);project_batch(body_points,screen,wheels[0].first);
        body_low=low;body_high=high;
        // The exporter checks every body vertex at its maximum deformation
        // against the projected box. Its depth extrema also bound every face.
        const struct FaceGroup *groups=chase?rear_groups:all_car_groups;
        int n=(chase?COUNT(rear_groups):COUNT(all_car_groups))-1;
        if(run.dented)draw_rigid_faces(&hero,0,all_car_groups[COUNT(all_car_groups)-1].start,1,0,0);
        else draw_rigid_groups(&hero,chase?rear_faces:all_car_faces,groups,n,
            chase?0:traffic_eye[0],chase?-resolved_distance:traffic_eye[1],
            chase?eye_height-chassis_height:traffic_eye[2],40,0);
        // The list may already contain lamps and effects. Only retain links
        // inside the newly emitted body span; reconnect the tail on replay.
        unsigned begin=(uintptr_t)(packets+previous_start)&0xffffff;
        unsigned end=(uintptr_t)(packets+used)&0xffffff;
        // With an empty ordering table all tails already point to the preceding
        // bucket. Later scene submissions prepend commands without changing them.
        if(first)memcpy(body_links.heads,order+body_low,(body_high-body_low+1)*sizeof(*order));
        else for(int k=body_low;k<=body_high;k++){
            struct BodyBucket *chain=body_links.chains+(k-body_low);
            unsigned addr=getaddr(order+k);
            chain->tail=-1;
            chain->head=(addr>=begin && addr<end)?previous_start+(addr-begin)/sizeof(*packets):-1;
        }
        body_cache_end=used;
    }
    body_cache_frame=used<packet_limit?run.frames:-2;
    const struct FaceGroup *w=all_car_groups+COUNT(all_car_groups)-1;
    if(crash_damage[rolling.owner].missing){
        project_wheel_points(body_points,project_batch);
        const struct VehicleDamage *damage=crash_damage+rolling.owner;
        for(int i=0;i<4;i++){
            int corner=(wheels[i].x>0?2:0)+(wheels[i].y>0);
            int first=wheel_face_offsets[i],end=wheel_face_offsets[i+1];
            if(!(damage->missing&(1u<<corner))){
                struct Mesh attached=hero;attached.faces+=first;
                draw_rigid_faces(&attached,0,end-first,1,0,0);
            }else if(run.frames-damage->released[corner]<60){
                draw_mesh_faces(&hero,0,0,first,end,0);
            }
        }
    }else if(rolling.player && !run.on_foot && !run.dented && abs(run.speed)>=12 && view_c>3784 && resolved_distance>=320){
        draw_chase_wheels();
    }else{
        project_wheel_points(body_points,project_batch);
        draw_rigid_faces(&hero,all_car_faces+w->start,w->count,1,0,0);
    }
    return 1;
}

// Projection and face sorting write CPU memory only. Prepare the next
// player pose while the GPU still owns the previous frame's command list.
_Static_assert(sizeof(projection_work.player)<=sizeof(projection_work.vertices),"player sort fits projection buffer");
#define player_depth projection_work.player.depth
static void sort_player_skin(const struct Mesh *mesh){
    for(int i=0;i<mesh->faces_n;i++){
        const struct Face *f=mesh->faces+i;
        const struct Screen *a=screen+f->ids[0],*b=screen+f->ids[1],*c=screen+f->ids[2];
        player_depth[i]=outside_view(a,b,c)?-1:face_bucket(a->depth+b->depth+c->depth);
    }
}

enum PlayerProjection { PLAYER_CLIPPED=-1,PLAYER_HIDDEN,PLAYER_PROJECTED };

static enum PlayerProjection prepare_player_skin(const struct Mesh *mesh){
    project_batch(mesh->points,screen,mesh->points_n);
    if(!projected_depth_safe(screen,mesh->points_n,NEAR_PLANE)){
        if(projection_invisible(screen,mesh->points_n))return PLAYER_HIDDEN;
        project(mesh->points,screen,mesh->points_n);
        return PLAYER_CLIPPED;
    }
    sort_player_skin(mesh);
    return PLAYER_PROJECTED;
}
// The resident player skin has one opaque material. Its pose changes every frame,
// but the texture and lighting are shared by all the submitted triangles.
static void draw_player_skin(const struct Mesh *mesh){
    struct RigidStyle style=rigid_styles[player_faces[0].tex];
    int color=player_faces[0].shade*street_shade>>7;
    for(int i=0;i<mesh->faces_n && used<packet_limit;i++){
        const struct Face *f=mesh->faces+i;
        const struct Screen *a=screen+f->ids[0],*b=screen+f->ids[1],*c=screen+f->ids[2];
        int z=player_depth[i];
        if(z<0)continue;
        textured_uv(packets+used++,z,a,b,c,f->uv,style,color,0,0);
    }
}

static void render_mesh(const struct Mesh *mesh,int ground) {
    int chase=abs(run.body_roll)<24 && mesh->points==car_points && !run.dented && !run.on_foot && !view_s && view_c==4096 &&
              resolved_distance>=320 && abs(roll_q12)<384 && abs(pitch_q12)<384;
    if(mesh==&hero && rolling.layout==wheels && draw_cached_body(chase))return;
    int face_count=chase?(int)COUNT(rear_faces):mesh->faces_n;
    int north=(uintptr_t)mesh>=(uintptr_t)north_meshes && (uintptr_t)mesh<(uintptr_t)(north_meshes+COUNT(north_meshes));
    int local=(uintptr_t)mesh>=(uintptr_t)resident && (uintptr_t)mesh<(uintptr_t)(resident+COUNT(resident));
    int pole=(uintptr_t)mesh>=(uintptr_t)signal_meshes && (uintptr_t)mesh<(uintptr_t)(signal_meshes+COUNT(signal_meshes));
    int full_car=rolling.layout==wheels && !chase;
    // Keep the full traffic mesh under frame pressure. Submit its triangles
    // directly when every projected vertex passes the clipping bounds.
    int rigid_roster=roster_drawing && rolling.layout && ((lower_detail && rolling.view.t[2]>8*UNIT) || (!rolling.player && rolling.view.t[2]>800));
    int quick=(rigid_actor || rigid_roster || chase || full_car || traffic_mesh || north || local || pole) &&
              !(rolling.layout && crash_damage[rolling.owner].missing);
    int bounded=quick && !rigid_roster && rolling.layout && roster_ids[rolling.owner]<0 && car_bounds_safe();
    for(;;){
        void (*transform)(const struct Point*,struct Screen*,int)=quick?project_batch:project;
        if(rolling.layout)project_wheels(mesh->points==car_points?body_points:mesh->points,transform);
        else transform(mesh->points,screen,mesh->points_n);
        if(!quick)break;
        if(bounded || projected_depth_safe(screen,mesh->points_n,rigid_roster && !lower_detail?800:NEAR_PLANE)){
            if(mesh->faces==player_faces){sort_player_skin(mesh);draw_player_skin(mesh);}
            else if(rigid_roster)draw_rigid_faces(mesh,0,face_count,0,0,2);
            else if(chase)draw_rigid_groups(mesh,rear_faces,rear_groups,COUNT(rear_groups),0,-resolved_distance,eye_height-chassis_height,40,0);
            else if(full_car){
                if(run.dented)draw_rigid_faces(mesh,0,face_count,1,0,0);
                else draw_rigid_groups(mesh,all_car_faces,all_car_groups,COUNT(all_car_groups),traffic_eye[0],traffic_eye[1],traffic_eye[2],40,0);
            }else if(traffic_mesh)draw_rigid_groups(mesh,0,traffic_groups,traffic_group_count,traffic_eye[0],traffic_eye[1],traffic_eye[2],2,1);
            else draw_rigid_faces(mesh,0,face_count,0,ground,0);
            return;
        }
        if(projection_invisible(screen,mesh->points_n))return;
        quick=0;
    }
    draw_mesh_faces(mesh,ground,chase,0,face_count,0);
}

static void render_resident(unsigned i){
    const struct Mesh *m=&resident[i].m;
    int dx=(cam_x<resident[i].x0?resident[i].x0-cam_x:cam_x>resident[i].x1?cam_x-resident[i].x1:0);
    int dy=(cam_y<resident[i].y0?resident[i].y0-cam_y:cam_y>resident[i].y1?cam_y-resident[i].y1:0);
    int distance=(resident[i].ground?(lower_detail?16:32):run.on_foot?48:20)*UNIT;
    if(resident[i].common==m->faces_n || dx*dx+dy*dy<distance*distance){
        render_mesh(m,resident[i].ground);
        return;
    }
    int count=resident[i].low_points;
    if(!count)return;
    project_batch(m->points,screen,count);
    if(projected_depth_safe(screen,count,NEAR_PLANE)){
        struct Mesh extra=*m;
        extra.faces+=m->faces_n;
        draw_rigid_faces(m,0,resident[i].common,0,resident[i].ground,0);
        draw_rigid_faces(&extra,0,resident[i].extra,0,resident[i].ground,0);
    }else{
        project(m->points,screen,count);
        draw_mesh_faces(m,resident[i].ground,0,0,resident[i].common,0);
        draw_mesh_faces(m,resident[i].ground,0,m->faces_n,m->faces_n+resident[i].extra,0);
    }
}

struct CullPlane {int n[3];unsigned char hi[3];};
static struct CullPlane view_planes[4];
// Conservative Q5 ratios enclose the viewport around optical center (160,110).
static const int frustum_scale[4]={31,31,21,25};
static void update_view_planes(void){
    for(int i=0;i<4;i++){
        int row=i>>1,sign=(i&1)?-1:1;
        for(int k=0;k<3;k++){
            int normal=(world_view.m[2][k]*frustum_scale[i]>>5)+sign*world_view.m[row][k];
            view_planes[i].n[k]=normal;
            view_planes[i].hi[k]=normal>=0;
        }
    }
}

// Store clip tests once per projected vertex. Adjacent street triangles
// share the four viewport bits and the two GPU span guard bits.
enum { CLIP_EDGES=0x33, CLIP_GPU_SPAN=0x40 };

static const unsigned char clip_bins[256]={
    [20 ... 47]=1,[48 ... 63]=65,[64 ... 111]=80,[112 ... 127]=16,
    [128+15 ... 128+23]=2,[128+24 ... 128+63]=66,[128+64 ... 128+119]=96,[128+120 ... 255]=32
};
extern void project_classified(const struct Point*,struct Screen*,int,const unsigned char*);
extern void project_batch_classified(const struct Point*,struct Screen*,int,const unsigned char*);

static void classify_world_points(unsigned first,unsigned end){
    // The viewport edges and conservative hardware span limits are all
    // multiples of 16 pixels. Quantized signed GTE coordinates index 128 bins.
    for(unsigned i=first;i<end;i++){
        uint32_t xy;__builtin_memcpy(&xy,screen+i,4);
        screen[i].clip=RENDER_SCRATCH->clip_bins[(xy>>4)&127]|RENDER_SCRATCH->clip_bins[128+((xy>>20)&127)];
    }
}

static inline __attribute__((always_inline)) int on_building_floor(const struct Mesh *mesh,unsigned a,unsigned b,unsigned c){
    return building_floor_z!=-32768 && below_car(mesh->points+a,mesh->points+b,mesh->points+c);
}

// Distant street faces use a single material and need no affine subdivision.
// Keep exceptional projected spans on the clipping path for the PS1 GPU.
static void draw_far_world(const struct Mesh *mesh,int first,int end,int lod,int batched){
    int light=street_shade;
    for(int i=first;i<end && used<packet_limit;i++){
        const struct Face *f=mesh->faces+i;
        if(skip_city_face(f))continue;
        unsigned ia=f->ids[0],ib=f->ids[1],ic=f->ids[2];
        if(lod){ia=mesh->points[ia].pad;ib=mesh->points[ib].pad;ic=mesh->points[ic].pad;}
        const struct Screen *a=screen+ia,*b=screen+ib,*c=screen+ic;
        uint32_t ca=a->clip,cb=b->clip,cc=c->clip;
        if(ca&cb&cc&CLIP_EDGES)continue;
        // Most streamed street faces are asphalt, verge or a plain wall.
        // Their ordering is independent of bridges and vehicle support.
        unsigned guard=(ca|cb|cc)&CLIP_GPU_SPAN;
        // Thin distant trim often projects to a single row or column.
        // A zero-area GPU triangle cannot contribute a pixel.
        if(!guard && !near_bridge_deck && collapsed_extent(a,b,c))continue;
        if(!guard && (f->tex==56 || f->tex==DRIVE_COVER)){
            int z=face_bucket(a->depth+b->depth+c->depth);
            if(z>=BUCKETS/2)continue;
            if(f->tex==DRIVE_COVER && building_above_cover)z=BUCKETS-8;
            if(z<vehicle_floor_bucket && below_car(mesh->points+ia,mesh->points+ib,mesh->points+ic))z=vehicle_floor_bucket;
            textured_uv(packets+used++,z,a,b,c,f->uv,shell_style[active_building_slot],light,0,0);
            continue;
        }
        if(!guard && f->tex==254 && !(f->shade&0xf0) && !bridge_detail(f,0)){
            int z=face_bucket(a->depth+b->depth+c->depth);
            if(z>=BUCKETS/2)continue;
            if(z<vehicle_floor_bucket && below_car(mesh->points+ia,mesh->points+ib,mesh->points+ic))z=vehicle_floor_bucket;
            textured_uv(packets+used++,z,a,b,c,f->uv,facade_styles[active_building_slot][far_building_texture][f->shade],light,0,far_building_texture);
            continue;
        }
        if(!guard && building_floor_z==-32768 &&
           (f->tex==252 || f->tex==59 || (f->tex==251 && !(f->shade&0x70)))){
            int z=face_bucket(a->depth+b->depth+c->depth);
            if(z>=BUCKETS/2)continue;
            int bucket=z;
            const struct RigidStyle *style;
            if(f->tex==251)style=&wall_styles[city_tex_slot][f->shade&15];
            else{
                style=&road_styles[f->shade&127];
                bucket=f->tex==252?far_edge_bucket(a,b,c):
                    verge_bucket(z,f->shade&128);
            }
            textured_face(packets+used++,bucket,a,b,c,f,*style,light,0,0);
            continue;
        }
        if(f->tex==254 && (f->shade&64) && screen_area(a,b,c)>0)continue;
        bridge_support_behind_deck=view_above_support(f,mesh->points,ia,ib,ic);
        unsigned depth_sum=a->depth+b->depth+c->depth;
        // Both detail paths use the same 32 m cutoff on average vertex depth.
        if(!batched && depth_sum<3*32*UNIT && (bridge_detail(f,0) ||
            (hotel_face_near(f,0) &&
             (hotel_edge_warps(a,b) || hotel_edge_warps(b,c) || hotel_edge_warps(c,a))))){
            support_floor_face=on_building_floor(mesh,ia,ib,ic);
            surface_triangle(a,b,c,f->uv,f,2);continue;
        }
        int area=screen_area(a,b,c);
        if(!area || (area>0 && material_single_sided(f)))continue;
        if(guard &&
           (abs(a->x-b->x)>1023 || abs(a->x-c->x)>1023 || abs(b->x-c->x)>1023 ||
            abs(a->y-b->y)>511 || abs(a->y-c->y)>511 || abs(b->y-c->y)>511 ||
            abs(a->x)>=1023 || abs(b->x)>=1023 || abs(c->x)>=1023 ||
            abs(a->y)>=1023 || abs(b->y)>=1023 || abs(c->y)>=1023)){
            if(batched){
                project(mesh->points+ia,screen+ia,1);
                project(mesh->points+ib,screen+ib,1);
                project(mesh->points+ic,screen+ic,1);
            }
            support_floor_face=on_building_floor(mesh,ia,ib,ic);
            clip_large(a,b,c,f->uv,f,0,0);continue;
        }
        int z=face_bucket(depth_sum);
        if(z>=BUCKETS/2)continue;
        int tex=f->tex,shade=f->shade;
        int covered=tex>=48 && tex<=50;
        if(covered)tex=covered_material(tex);
        if(tex==SHOP_INTERIOR)tex=254;
        int bucket=z;
        if(tex==253){
            if(shade==122 && bridge_support_behind_deck)bucket=BUCKETS/2+(z>>3);
            else if(shade==127)bucket=BUCKETS-300;
            else if(shade==126)bucket=BUCKETS-700+bound(z>>3,0,170);
            if(covered && building_above_cover)bucket=BUCKETS-8;
            if(bucket<vehicle_floor_bucket && on_building_floor(mesh,ia,ib,ic))bucket=vehicle_floor_bucket;
            POLY_F3 *p=(POLY_F3*)&packets[used++].triangle;
            setPolyF3(p);setRGB0(p,f->uv[0]*light>>7,f->uv[1]*light>>7,f->uv[2]*light>>7);
            __builtin_memcpy(&p->x0,a,4);__builtin_memcpy(&p->x1,b,4);__builtin_memcpy(&p->x2,c,4);
            addPrim(depth_tag(bucket),p);continue;
        }
        struct RigidStyle style;
        int rgb=light,half_uv=0,semi=0;
        if(tex>=32 && tex<40){
            style=rigid_styles[tex];
        }else if(tex==252 || tex==54 || tex==58 || tex==59){
            style=road_styles[shade&127];
            if(tex==252)bucket=far_edge_bucket(a,b,c);
            if(tex==54)bucket=bound(bucket+(near_bridge_deck?2:40),1,BUCKETS/2-1);
            if(tex==58 && bridge_support_behind_deck)bucket=BUCKETS/2+(z>>3);
            if(tex==59)bucket=verge_bucket(z,shade&128);
        }else if(tex==251){
            style=wall_styles[city_tex_slot][shade&15];
            if((shade&64) && bridge_support_behind_deck)bucket=BUCKETS/2+(z>>3);
            else if(shade&16)bucket=BUCKETS-700+bound(z>>3,0,170);
        }else if(tex==250 && shade==127){
            bucket=BUCKETS-300;rgb=127*light>>7;
            style=floor_styles[city_tex_slot];
        }else if(tex==254 || tex==57 || tex==51){
            if(tex==51)bucket=coastal_bucket(z);
            else if(tex==57)bucket=BUCKETS-700+bound(z>>3,0,170);
            else if((shade&0xb0) && z<1000 && !hotel_face_near(f,z*4)){
                bucket=facade_depth(a,b,c,z);
                if(shade&32)bucket=bound(bucket-12,0,BUCKETS/2-1);
            }
            half_uv=far_building_texture;
            style=facade_styles[active_building_slot][half_uv][shade&128?16:(shade&15)];
            if(shade&16){semi=!(shade&64);rgb=light*3/4;}
        }else{
            support_floor_face=on_building_floor(mesh,ia,ib,ic);
            emit_triangle(a,b,c,f->uv,f,0,0,1);continue;
        }
        if(covered && building_above_cover)bucket=BUCKETS-8;
        if(bucket<vehicle_floor_bucket && on_building_floor(mesh,ia,ib,ic))bucket=vehicle_floor_bucket;
        if(f->tex==SHOP_INTERIOR)bucket=bound(bucket+shop_depth_bias,0,BUCKETS/2-1);
        textured_face(packets+used++,bucket,a,b,c,f,style,rgb,semi,half_uv);
    }
}

// The city packer verifies the materials of each street group. Keep the
// oversize GPU primitive fallback, depth bias and raster seam treatment.
static void draw_far_street(const struct Mesh *mesh,int first,int end,int lod,int batched){
    for(int i=first;i<end && used<packet_limit;i++){
        const struct Face *f=mesh->faces+i;
        unsigned ia=f->ids[0],ib=f->ids[1],ic=f->ids[2];
        if(lod){ia=mesh->points[ia].pad;ib=mesh->points[ib].pad;ic=mesh->points[ic].pad;}
        const struct Screen *a=screen+ia,*b=screen+ib,*c=screen+ic;
        if(a->clip&b->clip&c->clip&CLIP_EDGES)continue;
        if((a->clip|b->clip|c->clip)&CLIP_GPU_SPAN){
            draw_far_world(mesh,i,i+1,lod,batched);continue;
        }
        if(!near_bridge_deck && collapsed_extent(a,b,c))continue;
        int z=face_bucket(a->depth+b->depth+c->depth);
        if(z>=BUCKETS/2)continue;
        const struct RigidStyle *style;
        if(f->tex==251)style=&wall_styles[city_tex_slot][f->shade&15];
        else{
            style=&road_styles[f->shade&127];
            z=f->tex==252?far_edge_bucket(a,b,c):verge_bucket(z,f->shade&128);
        }
        textured_face(packets+used++,z,a,b,c,f,*style,street_shade,0,0);
    }
}

// Entire pages of layered walls share an atlas. Keep their hot loop small
// enough for the instruction cache. Exceptional clipped spans use the full path.
static void draw_facade_page(const struct Mesh *mesh,int first,int end,int batched){
    const struct RigidStyle *styles=facade_styles[active_building_slot][0];
    for(int i=first;i<end && used<packet_limit;i++){
        const struct Face *f=mesh->faces+i;
        unsigned ia=f->ids[0],ib=f->ids[1],ic=f->ids[2];
        const struct Screen *a=screen+ia,*b=screen+ib,*c=screen+ic;
        unsigned ca=a->clip,cb=b->clip,cc=c->clip;
        if(ca&cb&cc&CLIP_EDGES)continue;
        if((ca|cb|cc)&CLIP_GPU_SPAN){
            draw_far_world(mesh,i,i+1,0,batched);
            continue;
        }
        int shade=f->shade;
        if((shade&64) && screen_area(a,b,c)>0)continue;
        unsigned sum=a->depth+b->depth+c->depth;
        int bucket=face_bucket(sum);
        if(bucket>=BUCKETS/2)continue;
        if(!batched && sum<3*32*UNIT && (shade&0xc0) &&
           (hotel_edge_warps(a,b) || hotel_edge_warps(b,c) || hotel_edge_warps(c,a))){
            support_floor_face=below_car(mesh->points+ia,mesh->points+ib,mesh->points+ic);
            surface_triangle(a,b,c,f->uv,f,2);
            continue;
        }
        if((shade&0xb0) && bucket<1000 && (!(shade&0xc0) || bucket>=8*UNIT)){
            bucket=facade_depth(a,b,c,bucket);
            if(shade&32)bucket=bound(bucket-12,0,BUCKETS/2-1);
        }
        if(bucket<vehicle_floor_bucket && below_car(mesh->points+ia,mesh->points+ib,mesh->points+ic))
            bucket=vehicle_floor_bucket;
        textured_uv(packets+used++,bucket,a,b,c,f->uv,styles[shade&128?16:shade&15],
                    shade&16?street_shade*3/4:street_shade,(shade&80)==16,0);
    }
}

static void render_world_mesh(const struct Mesh *m,const MATRIX *view,const struct MeshBounds *bounds,unsigned capacity,const struct CityCell *terrain,const struct BuildingPage *building,int coarse_building){
    int groups=(m->faces_n+FACES_PER_GROUP-1)/FACES_PER_GROUP;
    configure_view((MATRIX *)view);
    if((unsigned)groups>capacity || groups>MAX_CULL_GROUPS){render_mesh(m,0);return;}
    int offsets[4];
    for(int i=0;i<4;i++){
        int sign=(i&1)?-1:1;
        // Allow for normal quantization over the full signed-short point range.
        offsets[i]=(view->t[2]*frustum_scale[i]*128)+(sign*view->t[i>>1]+28)*4096;
    }
    unsigned char *visible=RENDER_SCRATCH->group_visible;
    unsigned char *use_lod=RENDER_SCRATCH->group_lod;
    unsigned char *blocks=RENDER_SCRATCH->transform_blocks;
    memset(blocks,0,(m->points_n+31)/32);
    int first=m->points_n,last=-1;
    int driving=lower_detail || (!run.on_foot && abs(run.speed)>=8);
    int range=(terrain?((heavy_frames>=6 || (!run.on_foot && abs(run.speed)>=12))?8:lower_detail?12:48):(lower_detail?8:14))*UNIT;
    int x=terrain?cam_x-terrain->x*4096:building?cam_x-building->ref.ox*64:0;
    int y=terrain?cam_y-terrain->y*4096:building?cam_y-building->ref.oy*64:0;
    int far_depth=lower_detail?bound(4*(support_depth+24),600,1000):1000;
    if(building && !building->foliage && lower_detail && !run.on_foot)far_depth=12*UNIT;
    if(terrain && !run.on_foot && far_depth<4*vehicle_floor_bucket)far_depth=4*vehicle_floor_bucket;
    // Streamed neon follows the daytime mesh. Only the boundary group
    // can contain both after per-group LOD reordering.
    int fine_depth=far_depth;
    if(building && !(building->driving_mesh && m==&building->lod)){
        if(building->facade_sort)fine_depth=4000;
        else if(near_bridge_deck || building->hotel_detail)fine_depth=32*UNIT;
    }
    const short *depth_axis=view->m[2];
    int near_x=depth_axis[0]<0,near_y=depth_axis[1]<0,near_z=depth_axis[2]<0;
    int first_group=neon_only?terrain->neon_start/FACES_PER_GROUP:0;
    if(terrain && !night && terrain->neon_start>=0)
        groups=(terrain->neon_start+FACES_PER_GROUP-1)/FACES_PER_GROUP;
    for(int g=first_group;g<groups;g++){
        const struct MeshBounds *b=bounds+g;
        int i=0;
        for(;i<4;i++){
            const struct CullPlane *p=view_planes+i;
            int x=b->axis[0][p->hi[0]];
            int y=b->axis[1][p->hi[1]];
            int z=b->axis[2][p->hi[2]];
            if(offsets[i]+p->n[0]*x+p->n[1]*y+p->n[2]*z<0)break;
        }
        visible[g]=0;
        use_lod[g]=0;
        if(i!=4)continue;
        int count=m->faces_n-g*FACES_PER_GROUP;
        if(count>FACES_PER_GROUP)count=FACES_PER_GROUP;
        if(driving && terrain && terrain->has_lod){
            int dx=x-bound(x,b->axis[0][0],b->axis[0][1]);
            int dy=y-bound(y,b->axis[1][0],b->axis[1][1]);
            if(dx*dx+dy*dy>range*range){
                unsigned batch=terrain->far_count[g];
                count=batch&31;
                use_lod[g]=(batch&0x80)==0;
            }
        }else if(coarse_building){
            // Adjacent face groups must agree on the positions of shared vertices.
            use_lod[g]=1;count=building->far_faces[g];
        }
        int min_z=view->t[2];
        min_z+=(depth_axis[0]*b->axis[0][near_x])>>12;
        min_z+=(depth_axis[1]*b->axis[1][near_y])>>12;
        min_z+=(depth_axis[2]*b->axis[2][near_z])>>12;
        if(min_z>far_depth && count)use_lod[g]|=2;
        if((use_lod[g]&2) && terrain && terrain->has_lod && !neon_only && building_floor_z==-32768 &&
           (terrain->far_count[g]&0x40))use_lod[g]|=8;
        visible[g]=count;
        if(!count)continue;
        // RTPT returns screen positions and unsigned depth for three vertices.
        // Near clipping and facade plane sorting also require camera-space XY.
        int mode=1;
        if(min_z<=fine_depth)mode|=2;
        else use_lod[g]|=4;
        if(use_lod[g]&2)mode|=4;
        for(unsigned block=b->first/32;block<=b->last/32;block++)blocks[block]|=mode;
        if(b->first<first)first=b->first;
        if(b->last>last)last=b->last;
    }
    if(last<first)return;
    for(int at=first;at<=last;){
        unsigned mode=blocks[at/32];
        int end=(at|31)+1;
        while(end<=last && blocks[end/32]==mode)end+=32;
        if(end>last)end=last+1;
        if(mode&4){
            if(mode&2)project_classified(m->points+at,screen+at,end-at,RENDER_SCRATCH->clip_bins);
            else project_batch_classified(m->points+at,screen+at,end-at,RENDER_SCRATCH->clip_bins);
        }else if(mode&2)project(m->points+at,screen+at,end-at);
        else if(mode)project_batch(m->points+at,screen+at,end-at);
        at=end;
    }
    for(int g=first_group;g<groups;){
        if(!visible[g]){g++;continue;}
        int start=g++;
        while(g<groups && use_lod[start]==use_lod[g] && visible[g-1]==FACES_PER_GROUP && visible[g])g++;
        int end=(g-1)*FACES_PER_GROUP+visible[g-1];
        if((use_lod[start]&3)==2 && building && building->facade_only && !near_bridge_deck)
            draw_facade_page(m,start*FACES_PER_GROUP,end,use_lod[start]&4);
        else if(use_lod[start]&8)draw_far_street(m,start*FACES_PER_GROUP,end,use_lod[start]&1,use_lod[start]&4);
        else if(use_lod[start]&2)draw_far_world(m,start*FACES_PER_GROUP,end,use_lod[start]&1,use_lod[start]&4);
        else draw_mesh_faces(m,0,0,start*FACES_PER_GROUP,end,use_lod[start]&1);
    }
}

static void draw_water(void){
    int cx=(cam_x-SEA_X0)>>11,cy=(cam_y-SEA_Y0)>>11;
    int offset=(run.frames>>2)&63;
    MATRIX relative=world_view;
    relative.t[0]=relative.t[1]=relative.t[2]=0;
    configure_view(&relative);
    struct Face faces[2]={
        {{0,1,2},{offset,0,offset+127,0,offset,127},55,128},
        {{1,3,2},{offset+127,0,offset+127,127,offset,127},55,128}
    };
    for(int x=bound(cx-4,0,127);x<=bound(cx+4,0,127);x++){
        for(int y=bound(cy-4,0,127);y<=bound(cy+4,0,127);y++){
            if(!(water_sectors[x][y>>3]&(1<<(y&7))))continue;
            int dx=SEA_X0+2048*x-cam_x,dy=SEA_Y0+2048*y-cam_y,z=SEA_HEIGHT-eye_height;
            int ahead=((dx+1024)*cam_s+(dy+1024)*cam_c)>>12;
            if(ahead < -1500 || abs(((dx+1024)*cam_c-(dy+1024)*cam_s)>>12)>ahead+3200)continue;
            struct Point points[]={{dx,dy,z,0},{dx+2048,dy,z,0},{dx,dy+2048,z,0},{dx+2048,dy+2048,z,0}};
            struct Mesh mesh={points,faces,4,2};
            project(points,screen,4);draw_mesh_faces(&mesh,0,0,0,2,0);
        }
    }
    configure_view(&world_view);
}

#include "land_rows.h"
enum {LAND_SIDE=7};
static struct Screen land_projected[LAND_SIDE*LAND_SIDE];
static struct Face land_faces[2*(LAND_SIDE-1)*(LAND_SIDE-1)];
static int land_face_count,land_prepared;

static void prepare_distant_land(int px,int py){
    static struct Point verts[LAND_SIDE*LAND_SIDE];
    static int last_x,last_y,ready;
    // Shift the existing grid one cell toward the view on each dominant axis.
    int tx=(px>>12)-LAND_SIDE/2+(cam_s>2048)-(cam_s< -2048);
    int ty=(py>>12)-LAND_SIDE/2+(cam_c>2048)-(cam_c< -2048);
    if(!ready || tx!=last_x || ty!=last_y){
        land_face_count=0;last_x=tx;last_y=ty;ready=1;
        for(int j=0;j<LAND_SIDE;j++)for(int i=0;i<LAND_SIDE;i++){
            unsigned row=ty+j-CITY_YMIN,column=tx+i-CITY_XMIN;
            int z=-32768;
            if(row<COUNT(land_rows)){
                const struct LandRow *r=land_rows+row;
                if(column>=r->start && column<r->end)z=land_heights[r->offset+column-r->start];
            }
            verts[j*LAND_SIDE+i]=(struct Point){i*4096,j*4096,z,0};
        }
        for(int j=0;j<LAND_SIDE-1;j++)for(int i=0;i<LAND_SIDE-1;i++){
            int n=j*LAND_SIDE+i;
            for(int k=0;k<2;k++){
                int ids[]={n+k*(LAND_SIDE+1),n+1,n+LAND_SIDE};
                if(verts[ids[0]].z==-32768 || verts[ids[1]].z==-32768 || verts[ids[2]].z==-32768)continue;
                int gx=tx+i-CITY_XMIN,gy=ty+j-CITY_YMIN,span=16;
                int tile=(gy>>4)*GROUND_COLS+(gx>>4);
                if(tx+i>=-4 && tx+i<4 && ty+j>=-4 && ty+j<8){
                    gx=tx+i+4;gy=ty+j+4;span=4;
                    tile=GROUND_CITY_TILES+2*(gy>>2)+(gx>>2);
                }
                int step=64/span,u=(gx&(span-1))*step,v=(gy&(span-1))*step;
                int right=bound(u+step,0,63),top=bound(v+step,0,63);
                land_faces[land_face_count++]=(struct Face){{ids[0],ids[1],ids[2]},{k?right:u,k?top:v,right,v,u,top},52,tile};
            }
        }
    }
    MATRIX m=world_view;
    int x=tx*4096+2048,y=ty*4096+2048;
    for(int j=0;j<3;j++)m.t[j]+=(m.m[j][0]*x+m.m[j][1]*y)>>12;
    configure_view(&m);project(verts,land_projected,LAND_SIDE*LAND_SIDE);
    land_prepared=1;
}

static void distant_land(int px,int py){
    if(!land_prepared)prepare_distant_land(px,py);
    const struct Screen *projected=land_projected;
    for(int i=0;i<land_face_count;i++){
        const struct Face *f=land_faces+i;
        const uint16_t *ids=f->ids;
        const struct Screen *a=projected+ids[0],*b=projected+ids[1],*c=projected+ids[2];
        if(a->depth<NEAR_PLANE && b->depth<NEAR_PLANE && c->depth<NEAR_PLANE)continue;
        if(a->depth>=NEAR_PLANE && b->depth>=NEAR_PLANE && c->depth>=NEAR_PLANE){
            if((a->x<0 && b->x<0 && c->x<0) || (a->x>=320 && b->x>=320 && c->x>=320) ||
               (a->y<0 && b->y<0 && c->y<0) || (a->y>=240 && b->y>=240 && c->y>=240))continue;
            if((unsigned)(a->x|a->y|b->x|b->y|c->x|c->y)<=511){
                if(used<packet_limit)textured_face(packets+used++,BUCKETS-1,a,b,c,f,ground_styles[f->shade],street_shade,0,0);
            }else emit_triangle(a,b,c,f->uv,f,1,0,1);
            continue;
        }
        struct Corner poly[4];int count=0;
        for(int h=0;h<3;h++){
            int prev=(h+2)%3;
            struct Corner a={projected[ids[prev]],f->uv[2*prev],f->uv[2*prev+1]};
            struct Corner b={projected[ids[h]],f->uv[2*h],f->uv[2*h+1]};
            if((a.point.depth>=NEAR_PLANE)!=(b.point.depth>=NEAR_PLANE))poly[count++]=edge_crossing(a,b);
            if(b.point.depth>=NEAR_PLANE)poly[count++]=b;
        }
        for(int h=2;h<count;h++){
            unsigned char uv[]={poly[0].u,poly[0].v,poly[h-1].u,poly[h-1].v,poly[h].u,poly[h].v};
            emit_triangle(&poly[0].point,&poly[h-1].point,&poly[h].point,uv,f,1,0,1);
        }
    }
}

#include "street_palms.h"
static void draw_close_palms(int x,int y){
    // Placements are sorted by world X during export.
    unsigned lo=0,hi=COUNT(street_palms);
    while(lo<hi){
        unsigned mid=lo+(hi-lo)/2;
        if(street_palms[mid].x<x-16*UNIT)lo=mid+1;else hi=mid;
    }
    for(unsigned i=lo;i<COUNT(street_palms);i++){
        const typeof(street_palms[0]) *p=street_palms+i;
        if(p->x>x+16*UNIT)break;
        if(abs(y-p->y)>16*UNIT)continue;
        MATRIX m=world_view;
        for(int r=0;r<3;r++){
            m.t[r]= (world_view.m[r][0]*(p->x-cam_x)+world_view.m[r][1]*(p->y-cam_y)+world_view.m[r][2]*(p->z-eye_height))>>12;
            for(int c=0;c<3;c++)m.m[r][c]=(world_view.m[r][0]*p->basis[0][c]+world_view.m[r][1]*p->basis[1][c]+world_view.m[r][2]*p->basis[2][c])>>12;
        }
        configure_view(&m);render_mesh(&street_palm_mesh,0);
    }
}
#include "building_draw.h"
// Distant bank relief shares the skyline ordering scale. Detailed streamed
// terrain draws in front as soon as it arrives.
static void draw_north_bank(void){
    if(!visible_bounds(-66*UNIT,2514*UNIT,12*UNIT,2596*UNIT,240*UNIT))return;
    MATRIX m=building_view(-24*UNIT,2556*UNIT,0);
    configure_view(&m);
    project_batch(north_bank_points,screen,COUNT(north_bank_points));
    for(unsigned i=0;i<COUNT(north_bank_faces) && used<packet_limit;i++){
        const unsigned char *indices=north_bank_faces[i];
        const struct Screen *a=screen+indices[0],*b=screen+indices[1],*c=screen+indices[2];
        if(a->depth<NEAR_PLANE || b->depth<NEAR_PLANE || c->depth<NEAR_PLANE || outside_view(a,b,c))continue;
        int depth=(a->depth+b->depth+c->depth)/(3*4*UNIT);
        POLY_F3 *poly=(POLY_F3*)&packets[used++].triangle;
        setPolyF3(poly);
        setRGB0(poly,north_bank_color[0]*street_shade>>7,north_bank_color[1]*street_shade>>7,north_bank_color[2]*street_shade>>7);
        __builtin_memcpy(&poly->x0,a,4);__builtin_memcpy(&poly->x1,b,4);__builtin_memcpy(&poly->x2,c,4);
        addPrim(depth_tag(BUCKETS-180+bound(depth,0,SKYLINE_RANGE/4)),poly);
    }
}


static void draw_city_backdrop(int px,int py){
    update_view_planes();
    const struct CityCell *local=cell_at(px>>12,py>>12);
    near_paved_ground=near_bridge_deck=0;
    if(local){
        int row=((py>>9)&7)*8+((px>>9)&7);
        const unsigned short *rows=local->road_rows;
        for(int i=rows[row];i<rows[row+1];i++){
            unsigned material=local->road[rows[129+i]].material;
            if(material<256 || material>=258)near_paved_ground=1;
            if(material==260 || material==261){near_bridge_deck=1;break;}
        }
    }
    diag_step(24,"HORIZON");
    draw_skyline(0);
    draw_north_bank();
    distant_land(px,py);
    configure_view(&world_view);
}
static int draw_city_ground(int px,int py){
    int drawn=0;
    diag_step(25,"CELLS");
    int corridor=detailed(px,py) && py> -34*UNIT && py<123*UNIT;
    for(int i=0;i<9;i++){
        struct CityCell *cell=city_cells+i;
        if(!cell->mesh.faces_n || (!cell->valid && !cell->retired))continue;
        if(abs(cell->x-(px>>12))>2 || abs(cell->y-(py>>12))>2)continue;
        int x=cell->x*4096,y=cell->y*4096,dx=x+2048-cam_x,dy=y+2048-cam_y;
        if(lower_detail){
            int rx=cam_x-bound(cam_x,x,x+4096),ry=cam_y-bound(cam_y,y,y+4096);
            int radius=cell->has_deck?96:68;
            if(rx*rx+ry*ry>radius*radius*UNIT*UNIT)continue;
        }
        // The first road mesh ends partway through the cell south of Y=0.
        // Keep that streamed cell visible for the rest of the block.
        int overlay= corridor && x<84*UNIT && x+4096>8*UNIT && y<128*UNIT && y>=0;
        if(overlay && (!night || cell->neon_start<0))continue;
        int ahead=(dx*cam_s+dy*cam_c)>>12,side=(dx*cam_c-dy*cam_s)>>12;
        if(ahead< -2900 || ahead>8500 || abs(side)>ahead+4800)continue;
        MATRIX m=world_view;
        for(int j=0;j<3;j++)m.t[j]+=(m.m[j][0]*x+m.m[j][1]*y)>>12;
        terrain_floor_x=px-x;terrain_floor_y=py-y;testing_terrain_floor=1;
        neon_only=overlay;
        city_tex_slot=i;render_world_mesh(&cell->mesh,&m,cell->bounds,cell->group_capacity,cell,0,0);testing_terrain_floor=0;neon_only=0;drawn+=!overlay;
    }
    return drawn;
}

static void draw_resident_landmarks(int px,int focus_y){
    resident_landmarks=0;
    int corridor=detailed(px,focus_y) && (focus_y<52*UNIT || cam_c<2800);
    // The hotel also faces the alley outside the detailed road corridor.
    const typeof(landmarks[0]) *hotel=landmarks;
    if(corridor || footprint_distance(px>>6,focus_y>>6,hotel->x0>>6,hotel->y0>>6,hotel->x1>>6,hotel->y1>>6)<32*32){
        int distant=draw_landmark(0);
        for(unsigned i=distant?RESIDENT_HOTEL_BATCHES:0;i<(corridor?COUNT(resident):RESIDENT_HOTEL_BATCHES);i++){
            if(visible_bounds(resident[i].x0,resident[i].y0,resident[i].x1,resident[i].y1,128*64))
                render_resident(i);
        }
    }
    // The next road section starts at Y=44 and is already visible from the starting block.
    if(north_frontages_visible(focus_y) || (run.stream==NORTH_READY && focus_y<=20*UNIT &&
       focus_y> -38*UNIT && cam_c>2048 && abs(cam_x)<115*UNIT)){
        unsigned distant=0;
        int road_only=focus_y<=20*UNIT;
        for(int k=1;!road_only && k<=3;k++){
            // The Tides has a recessed arcade. Keep its resident geometry
            // while the individual entrance bays are visible from the street.
            if(k==3){
                const typeof(landmarks[0]) *l=landmarks+k;
                if(building_detail_distance(l->x0>>6,l->y0>>6,l->x1>>6,l->y1>>6)<72*72){
                    resident_landmarks|=1u<<k;
                    continue;
                }
            }
            unsigned parts=0,loaded=0;
            for(unsigned j=0;j<BUILDING_SLOTS;j++){
                const struct BuildingPage *p=building_pages+j;
                if(p->valid && p->landmark==(1u<<k)){parts=p->parts;loaded++;}
            }
            if((parts && loaded==parts) || draw_landmark(k))distant|=1u<<(k+1);
        }
        for(unsigned i=0;i<COUNT(north_bounds);i++){
            const short *b=north_bounds[i];
            if(road_only && b[0]>=2)continue;
            if(!(distant&(1u<<b[0])) && visible_bounds(b[1],b[2],b[3],b[4],128*64))
                render_mesh(north_meshes+i,b[0]<2 || b[0]>=5);
        }
    }
}

// Keep static terrain packets in place while a parked camera stays still.
// Actors, lights and water stay live. Streamed pages invalidate the snapshot.
static int ground_prepared,ground_cells,ground_reused;
static void prepare_parked_ground(int px,int py){
    static int previous_key[22],previous_frame=-2,packet_count,oversized,cached_buildings;
    static uint32_t ground_order[ORDER_SIZE];
    ground_prepared=ground_reused=0;
    if(run.on_foot || run.speed || packet_limit!=COUNT(packets))return;
    int reserve=1600;
    for(int i=0;i<2;i++){
        const struct TrafficHull *car=traffic_hulls+i;
        if(car->active && abs(car->x-px)+abs(car->y-py)<12*UNIT)reserve=2600;
    }
    int key[]={px,py,cam_x,cam_y,eye_height,cam_s,cam_c,pitch_s,pitch_c,
               support_ceiling,vehicle_floor_bucket,street_shade,run.stream,
               run.city_loads+run.city_reuses,heavy_frames>=6,packet_write_serial,run.heading,
               building_generation,run.city_evictions,lower_detail,minute_of_day/60,reserve};
    _Static_assert(sizeof(key)==sizeof(previous_key),"ground cache inputs");
    int same=!memcmp(key,previous_key,sizeof(key));
    if(same && oversized)return;
    if(same && previous_frame==run.frames-1){
        memcpy(order,ground_order,sizeof(order));
        used=packet_count;
        ground_reused=1;
    }else{
        // Rebuilding terrain can overwrite last frame's car packets, even
        // when the speculative building pass later rewinds to the same offset.
        body_cache_frame=-2;
        memcpy(previous_key,key,sizeof(key));
        int limit=packet_limit;
        // Leave foreground space for a full car, traffic and nearby facades.
        packet_limit=limit/2;
        draw_city_backdrop(px,py);
        ground_cells=draw_city_ground(px,py);
        oversized=(used==packet_limit);
        packet_limit=limit;
        if(oversized){
            used=0;
            ClearOTagR(order,ORDER_SIZE);
            previous_frame=-2;
            return;
        }
        memcpy(ground_order,order,sizeof(order));
        packet_count=used;
        cached_buildings=0;
        configure_view(&world_view);
        draw_resident_landmarks(px,py);
        draw_bridge_rails();
        draw_buildings();
        if(used<limit-reserve){
            cached_buildings=1;
            packet_count=used;
            memcpy(ground_order,order,sizeof(order));
        }else{
            used=packet_count;
            memcpy(order,ground_order,sizeof(order));
        }
    }
    parked_packet_bytes=packet_count*sizeof(*packets);
    previous_frame=run.frames;
    ground_prepared=1+cached_buildings;
    configure_view(&world_view);
}

static void city_render(int px,int py,int frame_limit){
    if(!ground_prepared)ground_cells=draw_city_ground(px,py);
    draw_water();
    if(ground_prepared<2){
        draw_bridge_rails();
        diag_step(26,"FACADES");
        packet_limit=frame_limit;
        draw_buildings();
    }
    diag_step(28,"PROPS");
    run.city_drawn=ground_cells;
}
#include "restart_sites.h"
#include "damage_effects.h"
#include "car_roster.h"
#include "street_people.h"
#include "patrol.h"
#include "trainer.h"
#include "radio.h"
// Render into the hidden buffer, then leave the completed milestone on screen.
static int boot_front;
#include "title_menu.h"
static void boot_page(const char *label, int car) {
    diag_step((label[0]-'0')*10+label[1]-'0',label);
    DrawSync(0);
    ground_prepared=0;
    ClearOTagR(order, ORDER_SIZE);
    if (car) {
        used = 0;
        cam_s = isin(run.heading);
        cam_c = icos(run.heading);
        view_c = 4096;
        place_camera(480, 200, run.x, run.y, chassis_height);
        draw_player_vehicle();
    }
    FntSort(order, hud_packets, 16, 16, label);
    PutDrawEnv(draw + boot_front);
    DrawOTag(order + ORDER_SIZE - 1);
    DrawSync(0);
    VSync(0);
    boot_front ^= 1;
    visible_y=display[boot_front].disp.y;
    PutDispEnv(display + boot_front);
}
static void boot_stage(const char *label) { boot_page(label, 0); }
static void boot_error(const char *label) {
    diag_report(label);
}

#include "story_playback.h"
#include "campaign_play.h"

static void init(void) {
    init_world_styles();
    ResetGraph(0);
    // ResetGraph captures the video standard selected by the BIOS.
    InitGeom();
    // GTE projection distance and optical center in 16.16 screen coordinates.
    int h=170, x=160<<16, y=110<<16;
    setup_lens(h,x,y);
    pad[0][0]=pad[1][0]=0xff; InitPAD(pad[0],34,pad[1],34); StartPAD(); ChangeClearPAD(0);
    for (int i=0;i<2;i++) {
        SetDefDispEnv(display+i,0,i*240,320,240);
        SetDefDrawEnv(draw+i,0,(1-i)*240,320,240);
        setRGB0(draw+i,90,154,181);
        draw[i].isbg=1;
    }
    PutDrawEnv(draw+1);  // Clear the visible buffer to sky blue during CD startup.
    DrawSync(0);
    VSync(0);
    PutDispEnv(display);
    PutDrawEnv(draw);
    SetDispMask(1);
    diag_install();
    FntLoad(960,256);
    struct SaveRecord saved;
    title_menu(&saved);
    boot_stage("01 VIDEO READY - CD INIT");
    north_init();
    boot_stage("02 CD READY - PIXELS");
    if(!CdSearchFile(&movie_file,"\\STORY.BIN;1"))boot_error("ERROR STORY.BIN");
    radio_available=CdSearchFile(&radio_file,"\\RADIO.BIN;1")!=0;
    CdlFILE pixels;
    if(!CdSearchFile(&pixels,"\\PIXELS.BIN;1") || pixels.size!=PIXEL_FILE_BYTES)boot_error("ERROR PIXELS.BIN SIZE OR FILE");
    for(unsigned i=0;i<COUNT(pixel_batches);i++){
        const struct PixelBatch *batch=pixel_batches+i;
        CdlLOC pos;CdIntToPos(CdPosToInt(&pixels.pos)+batch->sector,&pos);
        if(batch->count*2048u>sizeof(north_buffer) || !select_data_location("PIXELS.BIN",&pos) ||
           !diag_read(batch->count,north_buffer,CdlModeSpeed,3) || diag_sync(0,0)!=0)boot_error("ERROR PIXELS.BIN READ");
        for(unsigned j=0;j<batch->uploads;j++){
            const struct PixelUpload *item=pixel_uploads+batch->first+j;
            RECT rect={item->x,item->y,item->w,item->h};
            LoadImage(&rect,north_buffer+item->word);DrawSync(0);
        }
    }
    run.x=28*UNIT; run.y=-28*UNIT; run.heading=135;
    boot_stage("03 TEXTURES READY - CAR TEST");
    boot_page("04 RESIDENT CAR - WORLD INDEX", 1);
    city_init();
    buildings_init();
    if (!city_available) boot_error("ERROR CITY.BIN");
    if (!building_available) boot_error("ERROR BLDFAR.BIN OR BLDNEAR.BIN");
    if (!CdSearchFile(&roster_file,"\\CARS.BIN;1")) boot_error("ERROR CARS.BIN");
    clip_init();
    boot_stage("05 CORE ASSETS READY - ENGINE");
    sound_init();
    combat_init();
    boot_stage("08 SOUND READY - ARRIVALS");
    InterruptCallback(IRQ_SPU,radio_irq);
    has_arrivals=CdSearchFile(&arrival_file,"\\ARRIVALS.BIN;1")!=0;
    if(run.title_row==2)restore_game(saved);
    else if(run.story_step){movie_queue=7;run.x=INTRO_X;run.y=INTRO_Y;chassis_height=INTRO_Z+40;suspension_ready=0;}
    else{
        // Read the starting cell before either chase-camera direction is available.
        for(int pass=0;pass<2;pass++){
            city_tick(pass,run.x,run.y,run.heading,0,-1);
            if(loading_slot>=0)diag_sync(0,0);
        }
    }
    boot_stage("09 STARTING DRIVE");

}

// Stamp the visible framebuffer without touching the scene ordering table or
// its packet arena. A stalled first frame leaves the last number on screen.
static void drive_checkpoint(unsigned number) {
    diag_step(number,drive_steps[number-10]);
    if (run.frames || number>21) return;
    static const unsigned char rows[10][5] = {
        {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
        {7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},{7,5,7,5,7},{7,5,7,1,7}
    };
    uint16_t pixels[16][32] __attribute__((aligned(4)));
    _Static_assert(sizeof(pixels)%64==0, "SDK 0.24 requires whole 16-word GPU DMA blocks");
    RECT area = {16, display[boot_front].disp.y + 38, COUNT(pixels[0]), COUNT(pixels)};
    for (unsigned y=0; y<16; y++) for (unsigned x=0; x<32; x++) {
        unsigned dx=x%12, digit=x<12 ? number/10 : number%10;
        int ink=x<24 && y>=2 && y<12 && dx>=3 && dx<9 &&
            (rows[digit][(y-2)/2] & (4u >> ((dx-3)/2)));
        pixels[y][x]=ink ? 0x7fff : 0;
    }
    LoadImage(&area,(const uint32_t *)pixels);
    DrawSync(0);
}

// The GPU owns the previous ordering table until its draw finishes. Physics
// and camera updates only need CPU data and can run while that draw completes.
static void begin_scene(void){
    DrawSync(0);
    ClearOTagR(order,ORDER_SIZE);
}

static char *format_coordinate(char *out,int position){
    if(position<0)*out++='-';
    unsigned scaled=((unsigned)abs(position)*100+UNIT/2)/UNIT;
    unsigned whole=scaled/100;
    char digits[10];
    int count=0;
    do{digits[count++]='0'+whole%10;whole/=10;}while(whole);
    while(count)*out++=digits[--count];
    *out++='.';*out++='0'+scaled/10%10;*out++='0'+scaled%10;
    return out;
}

int main(void) {
    // Watermark the unused part of the top 16 KiB, leaving live frames untouched.
    uintptr_t sp; __asm__ volatile("move %0,$sp":"=r"(sp));
    extern char _end[];
    uintptr_t bottom=(uintptr_t)_end>0x801fc000?(uintptr_t)_end:0x801fc000;
    for (volatile uint32_t *p=(void *)bottom; (uintptr_t)(p+1)<sp-512; ++p) *p=0xc561b00b;
    for(unsigned i=0;i<COUNT(car_points);i++) body_points[i]=car_points[i];
    init_angles();
    set_vehicle_gears(-1);
    init();
    memcpy(RENDER_SCRATCH->clip_bins,clip_bins,sizeof(clip_bins));
    drive_checkpoint(10);
    HeapUsage usage;
    GetHeapUsage(&usage);
    run.heap_bytes=usage.heap;
    extern uint32_t _gpu_debug_font[];
    TIM_IMAGE font;
    GetTimInfo(_gpu_debug_font,&font);
    run.vram_bytes=PIXEL_VRAM_BYTES+BUILDING_SLOTS*2592+18*2080+2*320*240*2+2*(font.prect->w*font.prect->h+
                                                font.crect->w*font.crect->h);
    int frame=boot_front, previous=0, last_buttons=0;
    unsigned char seen_fire_press=fire_press_count;
    const unsigned refresh_hz=GetVideoMode()==MODE_PAL?50:60;
    unsigned fps=0,sample_frames=0,sample_start=0;
    for (;;) {
        if(movie_queue || (run.story_suit && suit_loaded!=run.story_suit)){
            timing_enabled=0;
            play_story_movies(&frame);
            last_buttons=read_buttons();
            seen_fire_press=fire_press_count;
            clip_input(0,0);
            previous=0;
            sample_start=sample_frames=fps=0;
        }
        drive_checkpoint(11);
        building_eye_z=chassis_height/64;finish_building_read(run.speed && !run.on_foot && !map_open);
        if(arrival_requested<0 && (requested_action<0 || run.stream==NORTH_READING))north_tick();
        int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y;
        int h=run.on_foot?run.player_heading:run.heading;
        if(map_open){px=destinations[destination].x;py=destinations[destination].y;h=destinations[destination].heading;}
        // Neighboring directories overlap by 128 m. Fetch the next directory
        // before the car crosses the boundary, while its current pages still draw.
        int lead=run.on_foot || map_open?0:bound(run.speed*20,-24*UNIT,24*UNIT);
        int rx=(px+((lead*isin(h))>>12))>>13,ry=(py+((lead*icos(h))>>12))>>13;
        int rid=region_id(rx,ry);
        if(rid<0 || !building_starts[rid].count){rx=px>>13;ry=py>>13;}
        rid=region_id(rx,ry);
        int new_region=rid>=0 && building_starts[rid].count && (!region_valid || region_x!=rx || region_y!=ry);
        // Fetch the road we are entering before starting optional CD work.
        int road_lead=run.on_foot || map_open?0:bound(abs(run.speed)*48,32*UNIT,52*UNIT);
        if(run.speed<0)road_lead=-road_lead;
        int ground_id=map_open?-1:next_ground_cell(px,py,h,road_lead,run.on_foot?0:3*UNIT);
        int urgent_ground=ground_id>=0;
        // Hand the staging buffer back immediately when an approaching road needs it.
        if(urgent_ground && building_reading==BUILDING_STARTERS)finish_building_read(0);
        int nearby=nearby_roster_request(px,py);
        if(nearby>=0 && urgent_ground && !detailed(px,py) && !cell_at(px>>12,py>>12))nearby=-1;
        int cold_region=new_region && !run.speed;
        int building_turn=(!urgent_ground || cold_region) && nearby<0 && roster_requested<0 && requested_action<0 && !map_open && !clip_open &&
                          arrival_requested<0 && !roster_reading && !building_reading;
        if(building_turn){
            // Interleave one visible facade with each terrain cell. The ground
            // beneath the player takes precedence over its neighboring cells.
            int ground_ready=detailed(px,py) || cell_at(px>>12,py>>12);
            int near_turn=ground_ready && last_page_city_load!=run.city_loads;
            if(near_turn || new_region)
                request_buildings(px,py,camera_heading,near_turn,rx,ry);
        }
        drive_checkpoint(12);
        if(!urgent_ground || roster_reading || nearby>=0)load_roster_car(nearby);
        if(!roster_reading && !building_reading && arrival_requested<0)city_tick((building_turn && new_region && loading_slot>=0) || (!urgent_ground && !map_open && roster_requested>=0) || requested_action>=0 || clip_open || (map_open && has_arrivals && arrival_fallback!=destination),px,py,h,map_open,ground_id);
        if(!urgent_ground && roster_requested<0 && requested_action<0 && !clip_open && !map_open && !roster_reading && !building_reading && loading_slot<0)
            request_buildings(px,py,camera_heading,1,rx,ry);
        drive_checkpoint(13);
        int buttons=read_buttons();
        timing_enabled=run.frames && !map_open && !clip_open && !trainer_menu && !report_chord(buttons);
        diag_controller(buttons);
        volatile PADTYPE *mouse=(volatile PADTYPE*)pad[1];
        if(run.on_foot && !map_open && !clip_open && !mouse->stat && mouse->type==PAD_ID_MOUSE){
            unsigned held=(uint16_t)~mouse->btn;
            if(held&0x0800)buttons|=PAD_CIRCLE;
            if(run.weapon && (held&0x0c00))buttons|=PAD_R1;
        }
        unsigned char fire_press=fire_press_count;
        int fire_edge=fire_press!=seen_fire_press && run.on_foot;
        seen_fire_press=fire_press;
        int edge=buttons & ~last_buttons;last_buttons=buttons;
        int menu_was_open=trainer_menu;trainer_input(buttons,edge);
        if(menu_was_open || trainer_menu){map_previous=buttons;buttons=edge=0;}
        if((!emergency_vehicle(roster_id) || (buttons&PAD_L2)) && !map_open && !run.on_foot && (edge&PAD_L3))roster_requested=(roster_id+1)%COUNT(car_index);
        clip_input(edge,run.on_foot && !map_open && !menu_was_open && !trainer_menu && !(buttons&(PAD_L1|PAD_L2)));
        int was_map_open=map_open;
        if(!clip_open && !trainer_menu && !menu_was_open)map_input(buttons);
        if(map_open && !was_map_open){
            timing_enabled=0;
            unsigned hits,samples;
            const char *phase=sampled_phase(&hits,&samples);
            if(fps)sprintf(map_frame_stats,"GAME FPS %u   CD ERRORS %d",fps,diag.errors);
            else sprintf(map_frame_stats,"FPS PENDING   CD ERRORS %d",diag.errors);
            sprintf(map_phase_stats,"%s  %u/%u",phase,hits,samples);
        }
        if(clip_open){combat_cancel();cached_action=-1;}
        if(map_open)combat_cancel();
        if(map_open && !clip_open){arrival_tick();}
        else if(arrival_loaded>=0)arrival_loaded=arrival_buffered=-1;
        radio_tick(edge,map_open,urgent_ground);
        drive_checkpoint(22);
        // Menus draw immediately. Gameplay can simulate input, physics and
        // camera while the GPU is still consuming the previous command list.
        if(map_open || trainer_menu)begin_scene();
        clock_tick((buttons&PAD_SELECT)?edge:0,frame);
        drive_checkpoint(14);
        if(map_open || trainer_menu || clip_open || !run.health)foot_tick=VSync(-1);
        if(trainer_menu){
            setRGB0(draw+frame,18,22,40);draw_trainer();
        }else if(map_open){
            draw_city_map();
        }else{
            if(!clip_open && run.health){
                player_input(action>=0 && !(run.weapon && (buttons&PAD_R1))?0:buttons,edge);
                if(run.on_foot){orbit_camera(edge,run.weapon && (buttons&PAD_R1));update_aim(buttons,edge);}
                else {combat_cancel();memset(counter_until,0,sizeof(counter_until));}
            }
            drive_checkpoint(15);
            if(!run.on_foot && engine_hp[run.vehicle_model])drive(buttons);
            else if(!run.on_foot)run.speed=0;
            engine_tick(run.vehicle_model,run.x,run.y,chassis_height-40);
            run.vehicle_health=engine_hp[run.vehicle_model];
            visible_damage=0;
            recover_submerged_vehicle();
            health_tick();
            int heading=run.on_foot?run.player_heading:run.heading;
            if(run.on_foot && (clip_open || (buttons&PAD_R3)))heading=(heading+2048)&4095;
            if(run.on_foot)chase_initialized=0;
            else if(!clip_open)chase_camera(edge);
            heading=(heading+run.orbit_yaw)&4095;
            cam_s=isin(heading); cam_c=icos(heading);
            int distance=480; eye_height=200+run.orbit_pitch; view_s=isin(heading-run.heading); view_c=icos(heading-run.heading);
            static int camera_mode;
            if(!run.on_foot && (edge&PAD_SELECT) && !(buttons&(PAD_L1|PAD_L2)))camera_mode=(camera_mode+1)%3;
            if(!run.on_foot && camera_mode)distance=camera_mode==1?350:610;
            if(!run.on_foot && (buttons&(PAD_L2|PAD_R2)) && !(buttons&PAD_SELECT)){
                int look=(buttons&PAD_L2)?((buttons&PAD_R2)?2048:-1024):1024;
                heading=(heading+look)&4095;cam_s=isin(heading);cam_c=icos(heading);
                view_s=isin(heading-run.heading);view_c=icos(heading-run.heading);
            }
            if (!run.on_foot && (run.buttons & PAD_R3)) {
                // Inspect the damaged side from just outside the body.
                int s=direction_x, c=direction_y;
                if(!s && !c){s=-2896;c=-2896;}
                int heading_s=cam_s, heading_c=cam_c;
                cam_s=(s*heading_c+c*heading_s)>>12;
                cam_c=(c*heading_c-s*heading_s)>>12;
                view_s=s;view_c=c;distance=315;eye_height=95;
            }
            camera_heading=heading;
            int focus_y=run.on_foot?run.player_y:run.y;
            if(run.on_foot){
                if(aiming){
                    int x=run.player_x+(cam_c*28>>12),y=focus_y-(cam_s*28>>12);
                    if(camera_obstacle(x,y,foot_height+96)){x=run.player_x;y=focus_y;}
                    // Orbit the eye around the shoulder as the sight pitches up or down.
                    // Rotating a stationary eye clips the torso against the near plane.
                    int elevation=isin(run.orbit_pitch);
                    int height=bound(96-(elevation*116>>12),24,192);
                    place_camera(140+(abs(elevation)*32>>12),foot_height+height,x,y,foot_height+58);
                    pitch_s=isin(-run.orbit_pitch);pitch_c=icos(-run.orbit_pitch);
                }else place_camera(225,foot_height+100+run.orbit_pitch/2,run.player_x,focus_y,foot_height+58);
            }else place_camera(distance,eye_height+chassis_height-40,run.x,focus_y,chassis_height);
            if(run.on_foot && !run.jump_phase && !clip_open && run.health)fight_input(buttons,edge | (fire_edge && !menu_was_open && !trainer_menu ? PAD_CIRCLE : 0));
            support_ceiling=(run.on_foot?foot_height:chassis_height-40)+16;
            support_depth=(pitch_c*resolved_distance-pitch_s*((run.on_foot?foot_height:chassis_height)-eye_height))>>14;
            if(!run.on_foot){
                // Enclose the car in depth at every chase-camera heading. A long
                // supporting triangle can have its centroid behind the camera
                // while still covering the bonnet or tyres on screen.
                int extent=vehicle_half(run.vehicle_model,1)+vehicle_half(run.vehicle_model,0);
                vehicle_floor_bucket=support_depth+(extent>>2)+8;
            }else vehicle_floor_bucket=support_depth+24;
            view(0);
            land_prepared=0;
            if(run.speed || run.on_foot){
                prepare_distant_land(run.on_foot?run.player_x:run.x,focus_y);
                configure_view(&world_view);
            }
            struct Mesh player={0,player_faces,COUNT(pose_vertex),COUNT(player_faces)};
            enum PlayerProjection player_state=PLAYER_HIDDEN;
            if(run.on_foot){
                view_s=isin(heading-run.player_heading);view_c=icos(heading-run.player_heading);view(2);
                last_actor=-1;
                player.points=fight_pose(buttons);
                player_state=prepare_player_skin(&player);
            }
            diag_step(22,"WAIT GPU");
            begin_scene();
            drive_checkpoint(16);
            used=0;
            if(run.on_foot){
                if(player_state==PLAYER_PROJECTED)draw_player_skin(&player);
                else if(player_state==PLAYER_CLIPPED)draw_mesh_faces(&player,0,0,0,player.faces_n,0);
                run.player_packets=used;
                if(run.weapon && !clip_open && run.health){
                    struct Mesh gun=weapon_meshes[run.weapon-1];
                    struct Point moved[COUNT(chromegun_points)>COUNT(colt45_points)?COUNT(chromegun_points):COUNT(colt45_points)];
                    struct Point hand=player.points[HAND_VERTEX];
                    for(int i=0;i<gun.points_n;i++){
                        struct Point p=gun.points[i];
                        moved[i]=(struct Point){hand.x+p.x,hand.y+((arm_c*p.y-arm_s*p.z)>>12),hand.z+((arm_s*p.y+arm_c*p.z)>>12),0};
                    }
                    gun.points=moved;render_mesh(&gun,0);
                }
                view_s=isin(heading-run.heading);view_c=icos(heading-run.heading);
                configure_view(&world_view);
            }else run.player_packets=0;
            prepare_parked_ground(run.on_foot?run.player_x:run.x,focus_y);
            int frame_limit=packet_limit;
            // A stable first packet lets moving frames reuse the original car body.
            // Parked terrain has its own cached prefix.
            fx_count=visible_signals=run.vehicle_lights=visible_reverse=0;
            int early_car=run.speed && !run.on_foot && !run.vehicle_model && roster_id<0 && !blast_tick[0];
            if(early_car){
                drawing_first_car=1;
                draw_player_vehicle();
                drawing_first_car=0;
                configure_view(&world_view);
            }
            if(!ground_prepared){
                // Submit the distant ground and street silhouettes before traffic
                // can consume the frame's packets during a camera turn.
                draw_city_backdrop(run.on_foot?run.player_x:run.x,focus_y);
            }
            if(ground_prepared<2 && suppressed_skyline_pages)packet_limit=frame_limit-BUILDING_FALLBACK_PACKETS;
            diag_step(35,"STREET ACTORS");
            street_fx(buttons);
            if(!early_car &&
               (!run.on_foot || (abs(run.player_x-run.x)<16*UNIT && abs(run.player_y-run.y)<16*UNIT))){
                int light=street_shade;
                if(blast_tick[run.vehicle_model])street_shade=light/3;
                draw_player_vehicle();
                street_shade=light;
            }
            configure_view(&world_view);
            find_posts(cam_x,cam_y);
            street_people();story_companion();patrol_tick();ambulance_tick();
            configure_view(&world_view);
            if(ground_prepared<2)draw_resident_landmarks(run.on_foot?run.player_x:run.x,focus_y);
            drive_checkpoint(17);
            draw_close_palms(run.on_foot?run.player_x:run.x,focus_y);
            configure_view(&world_view);city_render(run.on_foot?run.player_x:run.x,focus_y,frame_limit);
            {
                int pole_range=(lower_detail || detailed(run.on_foot?run.player_x:run.x,focus_y)?24:48)*UNIT;
                for(unsigned j=0;j<nearby_post_count;j++){
                    unsigned i=nearby_posts[j];const struct Post *p=posts+i;
                    int extent=p->model>=4?13*UNIT:160;
                    if(!visible_bounds(p->x-extent,p->y-extent,p->x+extent,p->y+extent,p->model>=4?48*UNIT:pole_range))continue;
                    MATRIX m=world_view;int dx=p->x-cam_x,dy=p->y-cam_y,dz=p->z-eye_height;
                    int tilt=post_tilt(i),sn=isin(tilt),cs=icos(tilt);
                    int pivot_y=(p->by*p->c-p->bx*p->s)>>12;
                    for(int k=0;k<3;k++){
                        int a=m.m[k][0],b=m.m[k][1],up=m.m[k][2];
                        m.t[k]=(a*dx+b*dy+up*dz)>>12;
                        m.m[k][0]=(a*p->c+b*p->s)>>12;m.m[k][1]=(b*p->c-a*p->s)>>12;
                        if(tilt){
                            int along=m.m[k][1];
                            m.m[k][1]=(along*cs-up*sn)>>12;m.m[k][2]=(along*sn+up*cs)>>12;
                            m.t[k]+=((along-m.m[k][1])*pivot_y+(up-m.m[k][2])*p->bz)>>12;
                        }
                    }
                    configure_view(&m);
                    if(p->model>=4 && !tilt)signal_lights(p,last_clock);
                    render_mesh(signal_meshes+p->model,0);
                }
            }
            drive_checkpoint(18);
            draw_pools();
            drive_checkpoint(19);
            int in_route=detailed(run.on_foot?run.player_x:run.x,focus_y);
            const char *label=in_route?(run.stage==1?"TURN BACK":"OCEAN DRIVE"):"VICE CITY";
            update_wanted();
            const char *objective=run.death_until?"WASTED":VSync(-1)<busted_until?"BUSTED":!in_route?"FREE DRIVE":run.stage==0?"NORTH CHECKPOINT":
                                  run.stage==1?"RETURN TO START":"ROUTE COMPLETE";
            if(run.story_step && !clip_open && race_point<0){
                objective=update_story(px,py);
            }
            char indicator[]="GEAR 1 / FPS: --";
            indicator[5]=run.gear?'0'+run.gear:'R';
            if(fps){indicator[14]='0'+fps/10;indicator[15]='0'+fps%10;}
            if(!clip_open && !map_open)objective=street_race_prompt(edge,safehouse_prompt(edge,objective));
            void *next=FntSort(order,hud_packets,8,8,clip_open?clips[clip_index].package:label);
            next=FntSort(order,next,8,22,clip_open?clips[clip_index].name:run.on_foot?"TOMMY   ON FOOT":indicator);
            if(!clip_open){
                int x=run.on_foot?run.player_x:run.x;
                int y=run.on_foot?run.player_y:run.y;
                char coordinates[48]="X ";
                char *cursor=format_coordinate(coordinates+2,x);
                *cursor++=' ';*cursor++='Y';*cursor++=' ';
                *format_coordinate(cursor,y)=0;
                next=FntSort(order,next,8,32,objective);
                next=FntSort(order,next,8,42,coordinates);
            }
            if(!run.on_foot){
                const char *name=run.radio?stations[run.radio-1].name:"RADIO OFF";
                int banner=run.radio && VSync(-1)<radio_banner_until;
                next=FntSort(order,next,160-4*(int)strlen(name),banner?30:8,name);
                if(banner){
                    struct TextureTile tile=radio_icons[run.radio-1];
                    hud_quad(&radio_logo,tile,tile.u,tile.v,64,148,4,24,24,0xffffff);
                }
            }
            if(!clip_open){fight_hud(minute_of_day);draw_aim();road_view(1);}
            if(clip_open)FntSort(order,next,8,214,clips[clip_index].frames?"D-PAD BROWSE  X PLAY  SELECT BACK":"ORIGINAL RIG REQUIRED  SELECT BACK");
        }
        run.clip_preview=clip_open && loaded_clip==clip_index;

        drive_checkpoint(20);
        vehicle_audio(run.on_foot?buttons:run.buttons,edge,map_open || trainer_menu);
        RECT full={0,0,0,0};
        setTexWindow(&hud_window,&full); addPrim(order,&hud_window);
        run.signal_lights=visible_signals;run.reverse_lights=visible_reverse;run.damage_particles=visible_damage;
        diag_step(36,"DISPLAY WAIT");
        while(pending_display_y>=0)VSync(0);
        int now=VSync(-1);
        unsigned ticks=(unsigned)now-sample_start;
        if(sample_start)sample_frames++;
        if(!sample_start || ticks>=refresh_hz){
            if(sample_frames)fps=(sample_frames*refresh_hz+ticks/2)/ticks;
            sample_start=now;
            sample_frames=0;
        }
        if (previous) {
            int elapsed=now-previous;
            if(!map_open && !trainer_menu && !clip_open){
                // One CD seek cannot change the LOD. Consecutive slow frames
                // lower detail; sustained spare time restores it.
                heavy_frames=bound(heavy_frames+(elapsed>3?2:elapsed<3 && !ground_reused?-1:0),0,12);
                // Accumulate the frame-time error against a fractional VBlank
                // budget. At 60 Hz both two- and three-VBlank frames matter.
                int target=(!run.on_foot && run.speed)?TARGET_DRIVE_FPS:30;
                int error=elapsed*target-(int)refresh_hz;
                if(error>0 || !ground_reused)
                    frame_pressure=bound(frame_pressure+bound(error,-24,24),0,120);
                if(frame_pressure>=96)lower_detail=1;
                else if(frame_pressure==0)lower_detail=0;
            }
            run.vblanks+=elapsed;
            if(elapsed>run.worst)run.worst=elapsed;
        }
        run.trainer_active=trainer_menu;run.map_active=map_open;run.map_zoomed=map_zoom;run.map_center_x=map_x;
        previous=now; run.camera_distance=resolved_distance;run.camera_obstacle=resolved_obstacle;
        drive_checkpoint(21);
        run.frames++;
        if(used>run.max_packets)run.max_packets=used;
        SetDispMask(1);DrawOTagEnv(order+ORDER_SIZE-1,draw+frame);
        pending_display_y=display[frame^1].disp.y;
        drive_checkpoint(23);
        frame^=1;
    }
}
