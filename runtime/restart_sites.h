struct RestartSite {int x,y,z,heading;};
static const struct RestartSite hospitals[]={{17718,126624,90,-1024},{-20797,19264,-19,-3230},{-66519,155731,26,-46},{-70519,51520,154,-3140}};
static const struct RestartSite police_stations[]={{18704,114060,39,-1980},{11657,51564,64,-3675},{-56074,130291,51,-1513},{-69668,37958,32,-3733}};
static void restart_at(const struct RestartSite *sites,int x,int y){
    int nearest=0,best=0x7fffffff;
    for(int i=0;i<4;i++){
        int dx=(sites[i].x-x)/64,dy=(sites[i].y-y)/64,d=dx*dx+dy*dy;
        if(d<best){nearest=i;best=d;}
    }
    reset_foot_motion();run.on_foot=1;run.speed=0;run.weapon=0;
    run.player_x=sites[nearest].x;run.player_y=sites[nearest].y;
    run.player_heading=sites[nearest].heading&4095;foot_height=sites[nearest].z;
    restart_floor_pending=1;
}
