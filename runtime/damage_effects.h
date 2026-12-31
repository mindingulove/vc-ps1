// World-space ground decals and engine effects use flat PS1 GPU primitives.
struct Pool {int x,y,z,born;};
static struct Pool pools[12];
static unsigned next_pool;
static void blood_pool(int x,int y,int z){
    pools[next_pool]=(struct Pool){x,y,z+2,run.vblanks+1};
    next_pool=(next_pool+1)%COUNT(pools);
    run.blood_pools++;
}

// Recover the vehicle at the last fully supported road position if it sinks
// below the water. Keep the camera above the world and reset spring velocity.
static void recover_submerged_vehicle(void){
    static int safe_x,safe_y,safe_heading,safe_height,have_safe;
    if(run.on_foot)return;
    if(run.grounded==4 && chassis_height>SEA_HEIGHT+32 && abs(run.body_roll)<180){
        safe_x=run.x;safe_y=run.y;safe_heading=run.heading;safe_height=chassis_height;have_safe=1;
    }
    if(!have_safe || chassis_height>=SEA_HEIGHT-32)return;
    run.x=safe_x;run.y=safe_y;run.heading=safe_heading;run.speed=0;
    run.body_roll=run.body_pitch=run.roll_velocity=0;
    memset(supports,0,sizeof(supports));suspension_ready=0;chassis_height=safe_height;
    suspension(run.x,run.y,0,NULL);chase_initialized=0;
}

static void health_tick(void){
    if(run.health>0)return;
    // Hold the occupied car in view for the opening flash before cutting
    // to the fallen driver. Players who escaped keep their on-foot camera.
    int stamp=blast_tick[run.vehicle_model];
    if(!run.on_foot && stamp && run.vblanks+1-stamp<42)return;
    if(!run.death_until){
        combat_cancel();clip_open=0;
        if(!run.on_foot){
            run.player_x=run.x+(icos(run.heading)*110>>12);
            run.player_y=run.y-(isin(run.heading)*110>>12);
            run.player_heading=run.heading;foot_height=surface_at(run.player_x,run.player_y).height;
        }
        run.on_foot=1;run.speed=0;
        blood_pool(run.player_x,run.player_y,foot_height);
        run.death_until=run.vblanks+180;
    }else if(run.vblanks>=run.death_until){
        restart_at(hospitals,run.player_x,run.player_y);
        run.health=100;run.death_until=0;run.weapon=0;
        counter_until[0]=counter_until[1]=0;
    }
}

static void blast(int x,int y,int z,int model){
    blast_tick[model]=run.vblanks+1;run.explosions++;
    int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y;
    int dx=px-x,dy=py-y,dz=(run.on_foot?foot_height:chassis_height-40)-z;
    if(abs(dx)<6*UNIT && abs(dy)<6*UNIT && abs(dz)<3*UNIT){
        int distance=root_int(dx*dx+dy*dy+dz*dz);
        if(!god_mode)run.health=bound(run.health-bound(130-distance/3,0,100),0,100);
        play_sound(3,SND_BUMP,0x3600);
    }
    for(int i=0;i<STREET_PEDS;i++){
        struct PedBody *p=ped_bodies+i;
        dx=p->x-x;dy=p->y-y;
        if(p->active && abs(dx)<4*UNIT && abs(dy)<4*UNIT && abs(p->z-z)<2*UNIT && dx*dx+dy*dy<16*UNIT*UNIT){
            p->damage=100;p->down_until=run.frames+50;
        }
    }
}

static void engine_tick(int model,int x,int y,int z){
    if(engine_hp[model]>15 || blast_tick[model])return;
    if(!ignition_tick[model])ignition_tick[model]=run.vblanks+150;
    if(run.vblanks>=ignition_tick[model]){
        engine_hp[model]=0;
        blast(x,y,z,model);
    }
}

static void draw_pools(void){
    static int marked[STREET_PEDS];
    for(int i=0;i<STREET_PEDS;i++){
        const struct PedBody *p=ped_bodies+i;
        if(p->active && p->damage>=100 && !hood_rides[i].start){
            if(!marked[i])blood_pool(p->x,p->y,p->z);
            marked[i]=1;
        }else marked[i]=0;
    }
    MATRIX local=world_view;local.t[0]=local.t[1]=local.t[2]=0;
    configure_view(&local);
    static const signed char rim[8][2]={{39,0},{24,21},{0,24},{-30,22},{-42,0},{-29,-15},{0,-24},{28,-19}};
    for(unsigned i=0;i<COUNT(pools);i++){
        const struct Pool *p=pools+i;
        int x=p->x-cam_x,y=p->y-cam_y,age=run.vblanks+1-p->born;
        if(!p->born || age>1800 || abs(x)>48*UNIT || abs(y)>48*UNIT)continue;
        int scale=bound(16+age,16,64);
        struct Point pts[8];struct Screen v[8];
        for(int j=0;j<8;j++)pts[j]=(struct Point){x+rim[j][0]*scale/64,y+rim[j][1]*scale/64,p->z-eye_height,0};
        project(pts,v,8);
        for(int j=1;j<7 && used<packet_limit;j++){
            if(v[0].depth<NEAR_PLANE || v[j].depth<NEAR_PLANE || v[j+1].depth<NEAR_PLANE)continue;
            POLY_F3 *tri=(POLY_F3*)&packets[used++].triangle;
            setPolyF3(tri);setRGB0(tri,71,7,12);
            setXY3(tri,v[0].x,v[0].y,v[j].x,v[j].y,v[j+1].x,v[j+1].y);
            addPrim(depth_tag(bound((v[0].depth+v[j].depth+v[j+1].depth)/12-5,1,BUCKETS/2-1)),tri);
        }
    }
    configure_view(&world_view);
}

static void engine_effects(int model,int height){
    if(engine_hp[model]>55)return;
    int now=run.vblanks,elapsed=blast_tick[model]?now+1-blast_tick[model]:-1;
    if(elapsed>540)return;
    int burst=elapsed>=0 && elapsed<68;
    int id=handling_id(model);
    int engine_y=car_specs[id].length*2/3;
    if(rear_engine[id])engine_y=-engine_y;
    for(int i=0;i<(burst?9:5);i++){
        int age=(now+11*i)%54;
        int radius=burst?84+elapsed:12+age/2;
        int a=(i*701+now*5)&4095;
        int spread=burst?40+elapsed*2:age/3;
        struct Point point={isin(a)*spread>>12,(burst?engine_y/4:engine_y)+(icos(a)*spread>>12),height+age*2+(burst?elapsed:0),0};
        if(burst){
            int flash=bound(180-elapsed*8,0,180);
            int heat=bound(205-elapsed*2-age,30,205);
            visible_damage+=fx_draw(point,radius,245,bound(heat+flash,0,245),10+flash);
            continue;
        }
        struct Screen v;project(&point,&v,1);
        if(v.depth<NEAR_PLANE || v.depth>=8192 || v.x< -48 || v.x>368 || v.y< -48 || v.y>288)continue;
        int w=bound(radius*170/v.depth,1,50);
        int fire=ignition_tick[model] && elapsed<0 && i<2;
        int shade=engine_hp[model]>25?103-age/2:46-age/2;
        if(used>=packet_limit)break;
        POLY_F4 *q=(POLY_F4*)&packets[used++].triangle;
        setPolyF4(q);setRGB0(q,fire?245:shade,fire?75+age*2:shade,fire?10:shade+3);
        setXY4(q,v.x-w,v.y-w/3,v.x+w/4,v.y-w,v.x-w/4,v.y+w,v.x+w,v.y+w/3);
        addPrim(depth_tag(bound(v.depth/4-8,1,BUCKETS/2-1)),q);
        visible_damage++;
    }
}
