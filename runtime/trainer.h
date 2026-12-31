#include "trainer_names.h"
enum { TRAINER_PAGE_SIZE=7 };
static int trainer_menu,trainer_row,trainer_car,trainer_loading=-1,trainer_repaired;

static void trainer_repair(void){
    int owner=run.vehicle_model;reset_tyre_motion();
    run.body_roll=run.roll_velocity=run.body_pitch=run.body_lift=0;run.wheel_mask=15;
    crash_damage[owner]=(struct VehicleDamage){0};
    engine_hp[owner]=run.vehicle_health=100;
    ignition_tick[owner]=blast_tick[owner]=0;
    dent_imported(owner,0,0,0,0,0,0,0);
    memcpy(body_points,car_points,sizeof(body_points));
    run.dented=peak_depth=0;last_contact=-100;
}

static void trainer_input(int buttons,int edge){
    if((buttons&PAD_L1) && (edge&PAD_START) && !map_open && !clip_open){
        trainer_menu=trainer_menu?0:1;trainer_repaired=0;return;
    }
    if(!trainer_menu)return;
    if(trainer_loading>=0){
        if(roster_id!=trainer_loading || roster_requested>=0)return;
        if(run.on_foot){
            run.x=run.player_x;run.y=run.player_y;run.heading=run.player_heading;
            chassis_height=foot_height+40;run.on_foot=0;
        }
        run.speed=0;run.gear=1;suspension_ready=0;trainer_repair();
        trainer_menu=0;trainer_loading=-1;return;
    }
    if(edge&PAD_CIRCLE){trainer_menu=trainer_menu==2?1:0;return;}
    int delta=!!(edge&PAD_DOWN)-!!(edge&PAD_UP);
    if(trainer_menu==2){
        int pages=(COUNT(trainer_cars)+TRAINER_PAGE_SIZE-1)/TRAINER_PAGE_SIZE;
        int page=trainer_car/TRAINER_PAGE_SIZE;
        int step=!!(edge&(PAD_RIGHT|PAD_R1))-!!(edge&(PAD_LEFT|PAD_L1));
        if(step)page=(page+step+pages)%pages;
        int first=page*TRAINER_PAGE_SIZE,n=bound(COUNT(trainer_cars)-first,1,TRAINER_PAGE_SIZE);
        trainer_car=first+(bound(trainer_car%TRAINER_PAGE_SIZE,0,n-1)+delta+n)%n;
        if(edge&PAD_CROSS)roster_requested=trainer_loading=trainer_cars[trainer_car].id;
        return;
    }
    trainer_row=(trainer_row+delta+7)%7;
    if(!(edge&PAD_CROSS))return;
    switch(trainer_row){
        case 0:trainer_menu=2;break;
        case 1:trainer_repair();trainer_repaired=1;break;
        case 2:
            police_disabled=!police_disabled;
            if(police_disabled){crime_points=run.wanted=patrol.road.active=arrest_start=0;}
            break;
        case 4:give_gun(1);break;
        case 5:give_gun(2);break;
        case 6:
            unlimited_ammo=!unlimited_ammo;
            if(unlimited_ammo)for(int w=1;w<=2;w++){
                int capacity=attacks[w+1].capacity;
                if((owned_guns&(1<<w)) && total_ammo[w]<capacity){
                    total_ammo[w]=clip_ammo[w]=capacity;reload_until[w]=0;
                }
            }
            break;
        case 3:god_mode=!god_mode;if(god_mode){run.health=100;run.death_until=0;}break;
    }
}

static void draw_trainer(void){
    char line[56];
    void *next=FntSort(order,hud_packets,16,16,trainer_menu==2?"SPAWN CAR":"TRAINER");
    int first=trainer_car/TRAINER_PAGE_SIZE*TRAINER_PAGE_SIZE;
    int count=trainer_menu==2?bound(COUNT(trainer_cars)-first,1,TRAINER_PAGE_SIZE):7;
    const char *options[]={"SPAWN CAR",trainer_repaired?"REPAIR CAR  OK":"REPAIR CAR",
                           police_disabled?"POLICE  OFF":"POLICE  ON",god_mode?"GOD MODE  ON":"GOD MODE  OFF",
                           "GIVE COLT .45","GIVE SHOTGUN",unlimited_ammo?"UNLIMITED AMMO  ON":"UNLIMITED AMMO  OFF"};
    for(int i=0;i<count;i++){
        int selected=trainer_menu==2?first+i==trainer_car:i==trainer_row;
        sprintf(line,"%c %s",selected?'>':' ',trainer_menu==2?trainer_cars[first+i].name:options[i]);
        next=FntSort(order,next,16,43+i*16,line);
    }
    if(trainer_menu==2){
        sprintf(line,"PAGE %d/%d   LEFT/RIGHT",first/TRAINER_PAGE_SIZE+1,(int)(COUNT(trainer_cars)+TRAINER_PAGE_SIZE-1)/TRAINER_PAGE_SIZE);
        next=FntSort(order,next,16,169,line);
    }
    FntSort(order,next,16,200,trainer_loading>=0?"LOADING CAR":"X SELECT   O BACK");
}
