static int restart_floor_pending;
static int stride,foot_pose,idle_clock;
static int jump_ticks,jump_z,jump_v,jump_heading,jump_rate;
static int foot_tick,foot_frac_x,foot_frac_y;
enum {JUMP_LAUNCH=1,JUMP_AIR,JUMP_LAND};

static void reset_foot_motion(void){
    run.jump_phase=run.jump_lift=0;
    foot_frac_x=foot_frac_y=0;
    foot_tick=VSync(-1);
}
static int mesh_foot_floor(const struct Mesh *mesh,const struct MeshBounds *bounds,int u,int v,int base,int feet,int paved){
    int best=-32768;
    for(int first=0;first<mesh->faces_n;first+=FACES_PER_GROUP){
        const struct MeshBounds *g=bounds+first/FACES_PER_GROUP;
        if(u<g->axis[0][0] || u>g->axis[0][1] || v<g->axis[1][0] || v>g->axis[1][1] ||
           base+g->axis[2][0]>feet+96 || base+g->axis[2][1]<feet-2*UNIT)continue;
        int end=first+FACES_PER_GROUP;
        for(int j=first;j<end && j<mesh->faces_n;j++){
            if(paved && mesh->faces[j].tex!=252 && mesh->faces[j].tex!=54)continue;
            const unsigned short *ids=mesh->faces[j].ids;
            const struct Point *a=mesh->points+ids[0],*b=mesh->points+ids[1],*c=mesh->points+ids[2];
            // Cell-local edges fit at full precision. Rounding each edge
            // independently can open a crack between adjacent deck triangles.
            int shift=paved?0:2;
            int bx=(b->x-a->x)>>shift,by=(b->y-a->y)>>shift,cx=(c->x-a->x)>>shift,cy=(c->y-a->y)>>shift;
            int dx=(u-a->x)>>shift,dy=(v-a->y)>>shift,det=bx*cy-by*cx;
            int m=dx*cy-dy*cx,n=bx*dy-by*dx;
            if(det<=0 || m<0 || n<0 || m+n>det)continue;
            int bz=b->z-a->z,cz=c->z-a->z;
            if(abs(by*cz-cy*bz)>(det<<shift) || abs(cx*bz-bx*cz)>(det<<shift))continue;
            while(det>32767){det>>=1;m>>=1;n>>=1;}
            int z=base+a->z+(m*bz+n*cz)/det;
            if(z>best && z<=feet+96 && z>=feet-2*UNIT)best=z;
        }
    }
    return best;
}
// Query original building faces, even when the renderer draws a distant LOD.
static int building_foot_floor(int x,int y,int feet){
    int best=-32768;
    for(int i=0;i<BUILDING_SLOTS;i++){
        const struct BuildingPage *p=building_pages+i;
        if(!p->valid || p->foliage || x<p->ref.x0*UNIT || x>p->ref.x1*UNIT ||
           y<p->ref.y0*UNIT || y>p->ref.y1*UNIT)continue;
        int u=x-p->ref.ox*UNIT,v=y-p->ref.oy*UNIT,base=p->ref.oz*UNIT;
        int z=mesh_foot_floor(&p->mesh,p->bounds,u,v,base,feet,0);
        if(z>best)best=z;
    }
    return best;
}
static struct GroundSample foot_floor(int x,int y,int reference){
    struct GroundSample ground=ground_query(x,y,0,reference);
    if(ground.kind!=3)ground=ground_query(x,y,1,reference);
    int step=run.jump_phase==JUMP_AIR?2:26;
    const struct CityCell *cell=cell_at(x>>12,y>>12);
    struct GroundSample contact=cell?road_contact(cell,x,y,reference,-1):(struct GroundSample){0,0};
    int top=contact.kind?contact.height:building_foot_floor(x,y,reference);
    if(cell && !contact.kind && ground.kind!=3 && (unsigned)cell->mesh.faces_n<=cell->group_capacity*FACES_PER_GROUP){
        int deck=mesh_foot_floor(&cell->mesh,cell->bounds,x&4095,y&4095,0,reference,1);
        if(deck>top)top=deck;
    }
    if(top>reference+step)return (struct GroundSample){top,3};
    if(top!=-32768 && (ground.kind!=3 || abs(top-reference)<=step || top>ground.height+4))return (struct GroundSample){top,SIDEWALK};
    return ground;
}
static int walkable(int x,int y){
    if(traffic_at(x,y,32))return 0;

    for(int i=0;i<4;i++){
        int xx=x+(i==0?15:i==1?-15:0), yy=y+(i==2?15:i==3?-15:0);
        struct GroundSample floor=foot_floor(xx,yy,run.on_foot?foot_height:chassis_height-40);
        if(!floor.kind || floor.kind==3 || (run.on_foot && (floor.height>foot_height+(run.jump_phase==JUMP_AIR?2:26) || (!run.jump_phase && floor.height<foot_height-64))) || camera_grid_obstacle(xx,yy,(run.on_foot?foot_height:floor.height)+50))return 0;
    }
    int dx=x-run.x,dy=y-run.y,s=isin(run.heading),c=icos(run.heading);
    return abs((dx*c-dy*s)>>12)>80 || abs((dy*c+dx*s)>>12)>176;
}
// 0 is the Infernus. Traffic slots initially contain the taxi and Sentinel.

static struct PedBody pulled_drivers[2];
static int thrown_until[STREET_PEDS];

static void pull_pedestrian(void){
    int best=-1,nearest=UNIT*UNIT+1;
    for(int i=0;i<STREET_PEDS;i++){
        struct PedBody *p=ped_bodies+i;
        int dx=p->x-run.player_x,dy=p->y-run.player_y;
        if(!p->active || p->down_until || abs(p->z-foot_height)>48 || abs(dx)>UNIT || abs(dy)>UNIT)continue;
        int d=dx*dx+dy*dy;
        if(d<nearest){best=i;nearest=d;}
    }
    if(best<0)return;
    struct PedBody *p=ped_bodies+best;
    p->angle=run.player_heading;
    p->down_until=thrown_until[best]=run.frames+50;
    flee_steps[best]=48;
    report_crime(40);
}

static void passenger_exit(int state){
    int offset=vehicle_half(run.vehicle_model,0)+32;
    run.passenger_x=run.x+(icos(run.heading)*offset>>12);
    run.passenger_y=run.y-(isin(run.heading)*offset>>12);
    run.passenger_z=chassis_height-40;
    run.story_passenger=state;
}

static void enter_nearest_car(void){
    int best=-1,nearest=UNIT*UNIT+1;
    for(int i=-1;i<2;i++){
        if(i>=0 && !traffic_hulls[i].active)continue;
        if(i==0 && car_objective(run.story_step) && traffic_models[i]==target_owner)continue;
        int owner=i<0?run.vehicle_model:traffic_models[i];
        // Lance's car cannot change owners mid-read: the ambient load belongs
        // to its traffic slot until the Infernus is installed.
        if(i>=0 && run.story_step==12 && owner==run.lance_car && handling_id(owner)!=10)continue;
        if(!engine_hp[owner])continue;
        int x=i<0?run.x:traffic_hulls[i].x,y=i<0?run.y:traffic_hulls[i].y;
        int z=i<0?chassis_height-40:traffic_hulls[i].z;
        int dx=run.player_x-x,dy=run.player_y-y;
        int w=vehicle_half(owner,0),l=vehicle_half(owner,1);
        if(abs(dx)>w+l+UNIT || abs(dy)>w+l+UNIT || abs(z-foot_height)>80)continue;
        int sn=i<0?isin(run.heading):traffic_hulls[i].s;
        int cs=i<0?icos(run.heading):traffic_hulls[i].c;
        int side=abs((dx*cs-dy*sn)>>12)-w,end=abs((dx*sn+dy*cs)>>12)-l;
        if(side<0)side=0;
        if(end<0)end=0;
        int d=side*side+end*end;
        if(d<nearest){nearest=d;best=i;}
    }
    if(nearest>UNIT*UNIT){pull_pedestrian();return;}
    if(best>=0){
        struct TrafficHull target=traffic_hulls[best];
        int angle=impacted_cars[best].angle,previous=run.vehicle_model;
        if(!impacted_cars[best].empty){
            int side=(run.player_x-target.x)*target.c-(run.player_y-target.y)*target.s;
            int angle_out=(angle+(side<0?-1024:1024))&4095;
            int edge=vehicle_half(traffic_models[best],0)+20;
            pulled_drivers[best]=(struct PedBody){.active=1,.x=target.x+(isin(angle_out)*edge>>12),
                .y=target.y+(icos(angle_out)*edge>>12),.z=target.z,.angle=angle_out,.down_until=run.frames+50};
            report_crime(40);
        }
        impacted_cars[best]=(struct TrafficImpact){.active=1,.empty=1,.x=run.x,.y=run.y,.z=chassis_height-40,.angle=run.heading};
        run.vehicle_model=traffic_models[best];traffic_models[best]=previous;
        set_vehicle_gears(roster_id);
        traffic_hulls[best].active=0;
        run.x=target.x;run.y=target.y;run.heading=angle;run.speed=0;
        chassis_height=target.z+40;suspension_ready=0;suspension(run.x,run.y,0,NULL);
    }
    run.on_foot=0;play_sound(2,SND_CLOSE,0x2400);
}
// Distance in 1/256 of a world unit. Preserve both axes below one unit.
static int move_foot(int angle,int amount,int sprint){
    foot_frac_x+=amount*isin(angle)/4096;
    foot_frac_y+=amount*icos(angle)/4096;
    int dx=foot_frac_x/256,dy=foot_frac_y/256;
    if((dx || dy) && !walkable(run.player_x+dx,run.player_y+dy)){
        foot_frac_x=foot_frac_y=0;return 0;
    }
    struct PedBody *p=pedestrian_at(run.player_x+dx,run.player_y+dy,foot_height);
    if(p && (dx || dy)){
        int side=(p->x-run.player_x)*icos(angle)-(p->y-run.player_y)*isin(angle);
        int shove=side<0?-12:12;
        int ox=dx+(icos(angle)*shove>>12),oy=dy-(isin(angle)*shove>>12);
        int nx=p->x+ox,ny=p->y+oy;
        struct PedBody *other=pedestrian_at(nx,ny,foot_height);
        if(!walkable(nx,ny) || (other && other!=p)){
            foot_frac_x=foot_frac_y=0;return 0;
        }
        p->offset_x+=ox;p->offset_y+=oy;p->x=nx;p->y=ny;
        if(sprint){p->angle=angle;p->down_until=run.frames+50;}
    }
    run.player_x+=dx;run.player_y+=dy;
    foot_frac_x-=dx*256;foot_frac_y-=dy*256;return 1;
}
static void step_jump(void){
    int phase=run.jump_phase;
    if(phase==JUMP_LAUNCH){
        foot_pose=ANIM_LAUNCH+jump_ticks*FRAMES_LAUNCH/TICKS_LAUNCH;
        if(++jump_ticks<TICKS_LAUNCH)return;
        int x=run.player_x+(isin(jump_heading)*15>>12),y=run.player_y+(icos(jump_heading)*15>>12);
        if(camera_grid_obstacle(x,y,foot_height+100)){run.jump_phase=0;return;}
        run.jump_phase=JUMP_AIR;jump_ticks=0;jump_z=foot_height*256;
        // reVC CPed::FinishLaunchCB: upward impulse 8.5 / 70 kg,
        // 50 simulation steps/s, converted to NTSC VBlanks.
        jump_v=1658;
    }else if(phase==JUMP_AIR){
        move_foot(jump_heading,jump_rate,0);
        struct GroundSample floor=foot_floor(run.player_x,run.player_y,foot_height);
        int ground=floor.kind && floor.kind!=3?floor.height:foot_height-run.jump_lift;
        jump_v-=91; // reVC gravity 0.008 per 50 Hz step squared.
        int next=jump_z+jump_v;
        if(jump_v>0 && camera_grid_obstacle(run.player_x,run.player_y,next/256+105)){
            next=jump_z;jump_v=0;
        }
        jump_z=next;
        foot_height=jump_z/256;
        run.jump_lift=foot_height-ground;
        foot_pose=ANIM_GLIDE+bound(jump_ticks++*FRAMES_GLIDE/TICKS_GLIDE,0,FRAMES_GLIDE-1);
        if(jump_v<=0 && foot_height<=ground){
            foot_height=ground;run.jump_lift=0;run.jump_phase=JUMP_LAND;jump_ticks=0;
            play_sound(4,SND_STEP1,0x2800);
        }
    }else{
        foot_pose=ANIM_LAND+jump_ticks*FRAMES_LAND/TICKS_LAND;
        if(++jump_ticks>=TICKS_LAND)run.jump_phase=0;
    }
}
static void player_input(int buttons,int edge){
    if(restart_floor_pending){
        foot_tick=VSync(-1);
        if(missing_ground_cell(run.player_x,run.player_y)>=0)return;
        restart_floor_pending=0;
    }
    if(edge&PAD_TRIANGLE){
        if(!run.on_foot && abs(run.speed)<=2){
            for(int side=-1;side<=1;side+=2){
                int x=run.x+side*(icos(run.heading)*110>>12);
                int y=run.y-side*(isin(run.heading)*110>>12);
                if(!walkable(x,y) || pedestrian_at(x,y,chassis_height-40))continue;
                if(run.story_passenger==2)passenger_exit(1);
                run.on_foot=1;run.player_x=x;run.player_y=y;
                run.player_heading=run.heading;run.speed=0;stride=0;idle_clock=0;
                foot_height=chassis_height-40;reset_foot_motion();
                play_sound(2,SND_OPEN,0x2400);
                break;
            }
        }else if(run.on_foot && !run.jump_phase){
            enter_nearest_car();
        }
    }
    if(!run.on_foot)return;
    int now=VSync(-1),ticks=bound(now-foot_tick,0,12);
    foot_tick=now;
    if(run.jump_phase){
        for(int t=0;t<ticks && run.jump_phase;t++)step_jump();
        return;
    }
    int strafe=run.weapon && (buttons&PAD_R1);
    if(!strafe)run.player_heading=(run.player_heading+70*(!!(buttons&PAD_RIGHT)-!!(buttons&PAD_LEFT)))&4095;
    int direction=!!(buttons&PAD_UP)-!!(buttons&PAD_DOWN),strength=128;
    int move_heading=run.player_heading;
    if(strafe && (buttons&(PAD_LEFT|PAD_RIGHT))){
        move_heading+=buttons&PAD_LEFT?-1024:1024;direction=1;
    }
    volatile PADTYPE *p=(volatile PADTYPE*)pad[0];
    if(!p->stat && (p->type==PAD_ID_ANALOG || p->type==PAD_ID_ANALOG_STICK)){
        int lx=p->ls_x-128,ly=128-p->ls_y;
        int stick=bound(root_int(lx*lx+ly*ly),0,128);
        if(stick>20){
            int heading=run.player_heading+run.orbit_yaw,angle=0;
            // The maximizing direction lies in the stick's own quadrant.
            // Include heading zero first for a tie across the wraparound.
            int first=lx<0?(ly<0?2048:3072):(ly<0?1024:0);
            int best=ly*4096;
            for(int h=first;h<=first+1024 && h<4096;h+=64){
                int dot=lx*isin(h)+ly*icos(h);
                if(dot>best){best=dot;angle=h;}
            }
            move_heading=(heading+angle)&4095;
            if(!strafe){run.player_heading=move_heading;run.orbit_yaw=(heading-move_heading)&4095;}
            direction=1;strength=stick;
        }
    }
    int back=direction<0,fast=(buttons&PAD_CROSS)!=0 && !strafe;
    if((edge&PAD_SQUARE) && (buttons&PAD_SQUARE) && !strafe){
        jump_heading=run.player_heading;
        jump_rate=fast && direction>0?2321:1365; // reVC run/standing launch: 0.17/0.10 m per 50 Hz step.
        run.jump_phase=JUMP_LAUNCH;jump_ticks=0;foot_pose=ANIM_LAUNCH;
        return;
    }
    int rate=back?RATE_BACK:fast?RATE_RUN:RATE_WALK;
    int travel=back?TRAVEL_BACK:fast?TRAVEL_RUN:TRAVEL_WALK;
    int first=back?ANIM_BACK:fast?ANIM_RUN:ANIM_WALK;
    int count=back?FRAMES_BACK:fast?FRAMES_RUN:FRAMES_WALK;
    int distance=0,amount=direction*rate*strength/128;
    // Bound each sweep by the 15-unit collision radius, including rounding.
    int limit=abs(amount)<=14*256/12?12:abs(amount)<=14*256/6?6:2;
    for(int left=ticks;amount && left>0;){
        int step=left>limit?limit:left;
        int old_x=foot_frac_x,old_y=foot_frac_y;
        if(!move_foot(move_heading,amount*step,fast && direction>0)){
            if(step<=2)break;
            // Finish the approach to a curb or pedestrian in the original short steps.
            foot_frac_x=old_x;foot_frac_y=old_y;limit=2;continue;
        }
        left-=step;
        distance+=abs(amount)*step;
    }
    idle_clock=(idle_clock+ticks)%150;
    foot_pose=ANIM_IDLE+idle_clock*FRAMES_IDLE/150;
    if(distance){
        int previous=stride;
        stride=(stride+distance*16/travel)&4095;
        foot_pose=first+stride*count/4096;
        idle_clock=0;
        if((stride^previous)&2048){
            if(stride<2048)play_sound(4,SND_STEP1,0x2800);
            else play_sound(4,SND_STEP2,0x2800);
            run.steps++;
        }
    }
    struct GroundSample floor=foot_floor(run.player_x,run.player_y,foot_height);
    if(floor.kind && floor.kind!=3)foot_height=floor.height;
}
