static const char *update_story(int x,int y){
    int step=run.story_step;
    if(step>(int)COUNT(mission_stops))return "RIOT PASSED";
    const struct MissionStop *goal=mission_stops+step-1;
    if(run.death_until || VSync(-1)<busted_until ||
       ((step==13 || step==14) && run.lance_car>=0 && !engine_hp[run.lance_car]) ||
       ((step==16 || step==17) && ped_bodies[1].damage>=100)){
        run.story_step=step<=2?1:step<=6?3:step<=14?7:step<=17?15:18;
        run.story_passenger=0;run.lance_car=-1;target_owner=-1;
        return "MISSION FAILED";
    }

    int z=run.on_foot?foot_height:chassis_height-40;
    int radius=12*UNIT,gx=goal->x,gy=goal->y,gz=goal->z;
    if(step==6 && run.story_passenger!=2)return "PICK UP MERCEDES";
    if(step==10){
        struct PedBody *chef=ped_bodies+1;
        if(chef->damage<100)return goal->text;
        run.passenger_x=chef->x;run.passenger_y=chef->y;run.passenger_z=chef->z;
        run.story_step++;
        return "PICK UP THE PHONE";
    }
    if(step==11){
        gx=run.passenger_x;gy=run.passenger_y;gz=run.passenger_z;radius=2*UNIT;
    }
    if((step==8 || step==11) && !run.on_foot)return goal->text;
    if(step==12 && (run.on_foot || run.lance_car!=run.vehicle_model || handling_id(run.vehicle_model)!=10))return goal->text;
    if((step==13 || step==14) && run.story_passenger!=2)return "PICK UP LANCE";
    if((step==13 || step==14) && run.vehicle_model!=run.lance_car)return "RETURN TO LANCES CAR";
    if((step==6 || step==13 || step==14) && (run.on_foot || abs(run.speed)>=12))return goal->text;
    if(car_objective(step)){
        if(target_step!=step || target_owner<0 || ambient_request[target_owner]>=0 ||
           engine_hp[target_owner]>(step<=17?60:0))return goal->text;
    }
    if(step==19 && !run.on_foot)return goal->text;
    if(step==20){
        int pair=(!!ped_bodies[0].damage)+(!!ped_bodies[1].damage);
        int deaths=(ped_bodies[0].damage>=100)+(ped_bodies[1].damage>=100);
        if(riot_hits+pair<4 && riot_deaths+deaths<3){
            if(pair==2 && !riot_hits){
                riot_hits=2;riot_deaths=deaths;
                for(int i=0;i<2;i++){
                    ped_bodies[i]=(struct PedBody){0};counter_until[i]=flee_steps[i]=hood_rides[i].start=0;
                }
            }
            return goal->text;
        }
    }
    if(step!=12 && !car_objective(step) && (abs(x-gx)>=radius || abs(y-gy)>=radius || abs(z-gz)>=6*UNIT))return goal->text;

    run.story_step++;
    switch(step){
    case 2:movie_queue|=1u<<3;break;
    case 3:movie_queue|=1u<<4;break;
    case 4:run.story_suit=1;break;
    case 5:
        movie_queue|=1u<<5;
        run.story_passenger=1;run.passenger_x=gx+2*UNIT;
        run.passenger_y=gy;run.passenger_z=gz;
        break;
    case 6:passenger_exit(3);passenger_depart=run.frames;run.money+=PARTY_REWARD;break;
    case 7:movie_queue|=1u<<6;run.story_passenger=0;break;
    case 8:movie_queue|=1u<<7;break;
    case 9:
        ped_bodies[1]=(struct PedBody){.x=gx,.y=gy,.z=gz};
        counter_until[1]=flee_steps[1]=0;hood_rides[1].start=0;
        break;
    case 11:movie_queue|=1u<<8;run.lance_car=-1;break;
    case 12:run.story_passenger=2;break;
    case 15:case 16:case 19:
        if(step==15)movie_queue|=1u<<9;
        if(step==19)run.story_suit=2;
        ped_bodies[1]=(struct PedBody){0};counter_until[1]=flee_steps[1]=0;
        hood_rides[1].start=0;target_owner=-1;riot_hits=riot_deaths=0;
        if(step==19){ped_bodies[0]=(struct PedBody){0};counter_until[0]=flee_steps[0]=hood_rides[0].start=0;}
        break;
    case 18:movie_queue|=1u<<10;break;
    case 17:run.money+=JURY_REWARD;target_owner=-1;break;
    case 23:run.money+=RIOT_REWARD;target_owner=-1;break;
    case 14:run.story_passenger=0;run.money+=BRAWL_REWARD;break;
    }
    return goal->text;
}


static const char *safehouse_prompt(int edge,const char *objective){
    if(!run.on_foot || run.death_until || VSync(-1)<busted_until)return objective;
    for(unsigned i=0;i<COUNT(safehouses);i++){
        const struct Safehouse *home=safehouses+i;
        if(abs(run.player_x-home->x)>2*UNIT || abs(run.player_y-home->y)>2*UNIT ||
           abs(foot_height-home->z)>3*UNIT)continue;
        if(run.safehouses_owned&(1u<<i)){
            if(edge&PAD_L3)return save_game()?"GAME SAVED":"CARD SAVE FAILED";
            return "SAFEHOUSE - L3 TO SAVE";
        }
        static char price[44];
        if(run.money>=home->price && (edge&PAD_L3)){
            run.money-=home->price;run.safehouses_owned|=1u<<i;
            return "SAFEHOUSE PURCHASED";
        }
        sprintf(price,run.money>=home->price?"L3 BUY SAFEHOUSE $%d":"SAFEHOUSE COSTS $%d",home->price);
        return price;
    }
    return objective;
}
