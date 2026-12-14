static const char *update_story(int x,int y){
    int step=run.story_step;
    if(step>(int)COUNT(mission_stops))return "BACK ALLEY BRAWL PASSED";
    const struct MissionStop *goal=mission_stops+step-1;
    if(run.death_until || VSync(-1)<busted_until ||
       (step>=13 && run.lance_car>=0 && !engine_hp[run.lance_car])){
        run.story_step=step<=2?1:step<=6?3:7;
        run.story_passenger=0;run.lance_car=-1;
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
    if(step>=13 && run.story_passenger!=2)return "PICK UP LANCE";
    if(step>=13 && run.vehicle_model!=run.lance_car)return "RETURN TO LANCES CAR";
    if((step==6 || step>=13) && (run.on_foot || abs(run.speed)>=12))return goal->text;
    if(step!=12 && (abs(x-gx)>=radius || abs(y-gy)>=radius || abs(z-gz)>=6*UNIT))return goal->text;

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
    case 14:run.story_passenger=0;run.money+=BRAWL_REWARD;break;
    }
    return goal->text;
}
