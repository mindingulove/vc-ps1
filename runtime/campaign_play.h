static const char *update_story(int x,int y){
    int step=run.story_step;
    if(step>(int)COUNT(mission_stops))return "MALL SHOOTOUT PASSED";
    const struct MissionStop *goal=mission_stops+step-1;
    int courier_escaped=step==30 && ped_bodies[1].active && ped_bodies[1].damage<100 &&
        (abs(x-ped_bodies[1].x)>90*UNIT || abs(y-ped_bodies[1].y)>90*UNIT);
    if(courier_escaped || run.death_until || VSync(-1)<busted_until ||
       ((step==13 || step==14) && run.lance_car>=0 && !engine_hp[run.lance_car]) ||
       ((step==16 || step==17) && ped_bodies[1].damage>=100)){
        run.story_step=step<=2?1:step<=6?3:step<=14?7:step<=17?15:step<=23?18:step<=27?24:28;
        run.story_passenger=0;run.lance_car=-1;target_owner=-1;
        return "MISSION FAILED";
    }

    int z=run.on_foot?foot_height:chassis_height-40;
    int radius=12*UNIT,gx=goal->x,gy=goal->y,gz=goal->z;
    if(step==6 && run.story_passenger!=2)return "PICK UP MERCEDES";
    if(step==10 || step==26 || step==30){
        struct PedBody *target=ped_bodies+1;
        if(target->damage<100)return goal->text;
        run.passenger_x=target->x;run.passenger_y=target->y;run.passenger_z=target->z;
        run.story_step++;
        if(step==26 && crime_points<101)report_crime(101-crime_points);
        return mission_stops[step].text;
    }
    if(step==11 || step==31){
        gx=run.passenger_x;gy=run.passenger_y;gz=run.passenger_z;radius=2*UNIT;
    }
    if((step==8 || step==11 || step==25 || step==29 || step==31) && !run.on_foot)return goal->text;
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
    if(step==27){
        if(run.wanted && (run.on_foot || abs(run.speed)>=12 ||
           abs(x-gx)>3*UNIT || abs(y-gy)>3*UNIT || abs(z-gz)>3*UNIT))return goal->text;
        crime_points=run.wanted=0;
    }
    if(step!=27 && step!=12 && !car_objective(step) && (abs(x-gx)>=radius || abs(y-gy)>=radius || abs(z-gz)>=6*UNIT))return goal->text;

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
    case 25:case 29:case 9:{
        const struct MissionStop *spawn=mission_stops+step;
        ped_bodies[1]=(struct PedBody){.x=spawn->x,.y=spawn->y,.z=spawn->z};
        counter_until[1]=flee_steps[1]=0;hood_rides[1].start=0;
        break;
    }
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
    case 27:run.money+=SWINE_REWARD;break;
    case 32:run.money+=MALL_REWARD;break;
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

// Sunshine Autos checkpoint trials. Entry buys one attempt at the selected course.
static const char *street_race_prompt(int edge,const char *objective){
    static char message[48];
    static const char *const names[]={"TERMINAL VELOCITY","OCEAN DRIVE","BORDER RUN",
        "CAPITAL CRUISE","TOUR!","VICE CITY ENDURANCE"};
    if(race_point<0){
        if(!run.on_foot || run.death_until || VSync(-1)<busted_until ||
           abs(run.player_x-race_garage[0])>5*UNIT || abs(run.player_y-race_garage[1])>5*UNIT ||
           abs(foot_height-race_garage[2])>4*UNIT || (run.story_step && run.story_step<=32))return objective;
        if(edge&PAD_R3)race_index=(race_index+1)%COUNT(street_races);
        int fee=street_races[race_index].fee;
        if(!(edge&PAD_L3)){
            sprintf(message,"R3 NEXT L3 %s $%d",names[race_index],fee);
            return message;
        }
        if(run.money<fee)return "INSUFFICIENT ENTRY MONEY";
        run.money-=fee;race_point=0;
    }
    const struct StreetRace *race=street_races+race_index;
    const int *gate=race_points[race->start+race_point];
    int now=VSync(-1);
    if(run.death_until || now<busted_until || (race_point && (run.on_foot || now>=race_limit))){
        race_point=-1;return "RACE LOST";
    }
    if(!run.on_foot && abs(run.x-gate[0])<6*UNIT && abs(run.y-gate[1])<6*UNIT &&
       abs(chassis_height-40-gate[2])<6*UNIT && (race_point || abs(run.speed)<12)){
        if(++race_point==race->count){
            race_point=-1;run.money+=race->prize;return "RACE WON";
        }
        if(race_point==1){
            int metres=0;
            for(int i=1;i<race->count;i++){
                const int *a=race_points[race->start+i-1],*b=race_points[race->start+i];
                int dx=abs(a[0]-b[0]),dy=abs(a[1]-b[1]);
                metres+=(dx>dy?dx+dy/2:dy+dx/2)/UNIT;
            }
            race_limit=now+60*(20+metres/14);
        }
    }
    if(!race_point)return "STOP YOUR CAR AT THE START";
    sprintf(message,"GATE %d/%d   %d SEC",race_point,race->count-1,(race_limit-now+59)/60);
    return message;
}
