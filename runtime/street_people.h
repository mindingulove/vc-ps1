#include "route_actors.h"
#include "drivers.h"
#include "story_passenger.h"
static int passenger_depart;
static void draw_occupant(int owner,const MATRIX *car,int z_offset,int mercedes){
    int id=handling_id(owner);
    if(!driver_seats[id].valid || car->t[2]>24*UNIT || car->t[2]<-2*UNIT)return;
    MATRIX seat=*car;
    for(int i=0;i<3;i++)
        seat.t[i]+=(seat.m[i][0]*(mercedes?-driver_seats[id].x:driver_seats[id].x)+seat.m[i][1]*driver_seats[id].y+
                    seat.m[i][2]*(driver_seats[id].z+z_offset))>>12;
    configure_view(&seat);
    struct Mesh mesh={driver_points,owner==run.vehicle_model?driver_faces:npc_driver_faces,COUNT(driver_points),COUNT(driver_faces)};
    if(mercedes==2)mesh.faces=npc_driver_faces;
    if(!run.on_foot && abs(run.speed)>=12 && car->t[2]>4*UNIT)
        mesh=(struct Mesh){moving_driver_points,owner==run.vehicle_model && mercedes!=2?moving_driver_faces:moving_npc_driver_faces,
                           COUNT(moving_driver_points),COUNT(moving_driver_faces)};
    if(mercedes==1)mesh=(struct Mesh){mercedes_seated_points,mercedes_seated_faces,COUNT(mercedes_seated_points),COUNT(mercedes_seated_faces)};
    project_batch(mesh.points,screen,mesh.points_n);
    if(projected_depth_safe(screen,mesh.points_n,NEAR_PLANE))
        draw_rigid_faces(&mesh,0,mesh.faces_n,0,0,0);
    else{
        project(mesh.points,screen,mesh.points_n);
        draw_mesh_faces(&mesh,0,0,0,mesh.faces_n,0);
    }
    configure_view((MATRIX*)car);
}
static void draw_seated_driver(int owner,const MATRIX *car,int z_offset){
    draw_occupant(owner,car,z_offset,0);
}
static void draw_player_occupants(int owner,const MATRIX *car,int z_offset){
    if(!run.on_foot)draw_seated_driver(owner,car,z_offset);
    if(run.story_passenger==2)draw_occupant(owner,car,z_offset,run.story_step>=12?2:1);
}
static void story_companion(void){
    int state=run.story_passenger;
    if(state!=1 && state!=3)return;
    int x=run.passenger_x,y=run.passenger_y;
    if(state==1 && !run.on_foot && abs(x-run.x)<8*UNIT && abs(y-run.y)<8*UNIT &&
       abs(chassis_height-40-run.passenger_z)<4*UNIT && abs(run.speed)<12 && driver_seats[handling_id(run.vehicle_model)].valid &&
       (run.story_step<12 || run.vehicle_model==run.lance_car)){
        run.story_passenger=2;return;
    }
    if(state==3){
        int elapsed=run.frames-passenger_depart;
        if(elapsed>120){run.story_passenger=0;return;}

    }
    if(abs(x-cam_x)>40*UNIT || abs(y-cam_y)>40*UNIT)return;
    struct GroundSample ground=ground_query(x,y,1,run.passenger_z);
    int z=ground.kind && abs(ground.height-run.passenger_z)<3*UNIT?ground.height:run.passenger_z;
    MATRIX m=world_view;
    for(int i=0;i<3;i++)m.t[i]+=(m.m[i][0]*x+m.m[i][1]*y+m.m[i][2]*z)>>12;
    if(m.t[2]<-UNIT)return;
    configure_view(&m);
    struct Mesh person={mercedes_standing_points,mercedes_standing_faces,COUNT(mercedes_standing_points),COUNT(mercedes_standing_faces)};
    if(run.story_step>=12){
        const struct StreetModel *male=street_models+3;
        person=(struct Mesh){male->points,male->faces,male->np,male->nf};
    }
    render_mesh(&person,0);configure_view(&world_view);
}
static const struct Wheel *rear_track_wheel(int side){
    if(!run.vehicle_model)return wheels+2*side;
    const struct Wheel *axle=traffic_wheels[1][run.vehicle_model-1];
    return (axle[0].x>0)==side?axle:axle+1;
}
// Rebuild from the rest pose when an impact or a mesh change invalidates the cached dent.


_Static_assert(COUNT(bfybe_poses[0])<=COUNT(damaged_near) && COUNT(bmybe_poses[0])<=COUNT(damaged_near),"falling pedestrian capacity");
_Static_assert(COUNT(taxi_near_poses[0])<=COUNT(sentinel_near_poses[0]),"near car capacity");
_Static_assert(COUNT(sentinel_poses[0])<=COUNT(taxi_poses[0]),"far car capacity");
_Static_assert(COUNT(bfybe_punch)==COUNT(bfybe_poses[0]) && COUNT(bmybe_punch)==COUNT(bmybe_poses[0]),"combat pose vertex order");

static const struct Point *traffic_points(int i,int close,const struct StreetModel *model){
    static int revision,last_lod;
    const struct TrafficImpact *p=impacted_cars+i;
    if(!p->depth)return model->points;
    struct Point *dst=damaged_near;
    if(last_actor!=i || revision!=p->version || last_lod!=close){
        const int cx=p->side*62/4096,cy=p->along*145/4096;
        for(int k=0;k<model->np;k++){
            dst[k]=model->points[k];
            int dx=dst[k].x-cx,dy=dst[k].y-cy,dz=dst[k].z-44;
            if(dst[k].z<26 || dx*dx+dy*dy+dz*dz>=110*110)continue;
            int crush=p->depth*(110-root_int(dx*dx+dy*dy+dz*dz))/110;
            dst[k].x-=(p->side*crush)>>12;dst[k].y-=(p->along*crush)>>12;
            dst[k].z+=crush/4;
        }
        last_actor=i;revision=p->version;last_lod=close;
    }
    return dst;
}
static void roll_struck_car(struct TrafficImpact *p,int i){
    int owner=traffic_models[i];
    if(!p->vx && !p->vy)return;
    int x=p->x+p->vx,y=p->y+p->vy,s=isin(p->angle),c=icos(p->angle);
    if(traffic_pair_contact(i,x,y,p->z,p->angle,roster_ids[owner]) || traffic_overlaps_player(owner,x,y,p->z,p->angle)){p->vx=p->vy=0;return;}
    for(int j=0;j<4;j++){
        int side=(j&1)?58:-58,end=(j&2)?139:-139;
        struct GroundSample g=surface_at(x+((c*side+s*end)>>12),y+((c*end-s*side)>>12));
        if(g.kind==3 || (g.kind && abs(g.height-p->z)>64)){p->vx=p->vy=0;return;}
    }
    p->x=x;p->y=y;
    struct GroundSample g=surface_at(x,y);if(g.kind)p->z=g.height;
    p->vx=p->vx*9/10;p->vy=p->vy*9/10;
}
static void draw_roster_lod(int owner,const MATRIX *view){
    struct TrafficLod *low=traffic_lod+owner;
    struct Mesh mesh={low->points,low->faces,low->np,low->nf};
    int animate_wheels=view->t[2]<30*UNIT || crash_damage[owner].missing;
    rolling.layout=animate_wheels && low->wheels[0].count?low->wheels:0;
    configure_view((MATRIX*)view);
    if(rolling.layout)project_wheels(mesh.points,project_batch);
    else project_batch(mesh.points,screen,mesh.points_n);
    if(projected_depth_safe(screen,mesh.points_n,NEAR_PLANE))draw_rigid_faces(&mesh,0,mesh.faces_n,0,0,2);
    else{
        if(rolling.layout)project_wheels(mesh.points,project);
        else project(mesh.points,screen,mesh.points_n);
        roster_drawing=1;draw_mesh_faces(&mesh,0,0,0,mesh.faces_n,0);roster_drawing=0;
    }
    rolling.layout=0;
}
// A close pass can still be several metres from the chase camera.
static inline int beside_player(int dx,int dy,int z,int radius){
    if(abs(dx)>radius || abs(dy)>radius)return 0;
    return dx*dx+dy*dy<=radius*radius && abs(z-(run.on_foot?foot_height:chassis_height-40))<4*UNIT;
}
static int submitted_car(int slot,int before){
    if(used>before)return 1<<slot;
    // A full command buffer can leave an on-screen car entirely undrawn.
    if(used>=packet_limit)traffic_hulls[slot].active=0;
    return 0;
}
#include "ped_falls.h"
// Keep the fall in chassis space until the body clears the fender.
static void ride_hood(int index,struct PedBody *p){
    struct HoodRide *ride=hood_rides+index;
    int age=run.frames-ride->start,side=ride->side;
    int s=isin(run.heading),c=icos(run.heading);
    int width=vehicle_half(run.vehicle_model,0),length=vehicle_half(run.vehicle_model,1);
    int along=length-bound(age,0,8)*length/16;
    if(age>8)side+=(side<0?-1:1)*(age-8)*8;
    int x=run.x+((s*along+c*side)>>12),y=run.y+((c*along-s*side)>>12);
    if(ride->owner!=run.vehicle_model || abs(x-p->x)+abs(y-p->y)>5*UNIT){
        ride->start=0;
    }else{
        p->x=x;p->y=y;p->angle=run.heading;
        if(abs(side)<=width+28){
            int lift=bound(age*12,0,60)-bound((abs(side)-width)*2,0,56);
            p->z=chassis_height-40+lift+((roll_q12*side+pitch_q12*along)>>12);
            return;
        }
        ride->start=0;
    }
    struct GroundSample floor=foot_floor(p->x,p->y,p->z);
    if(floor.kind && floor.kind!=3)p->z=floor.height;
}
static void apply_fall(struct Mesh *mesh,int male,int thrown,int phase){
    phase=(phase*3+3)/4;
    int frame=(phase-1)>>8,weight=phase-frame*256;
    const signed char (*tracks)[6][3]=male?bmybe_fall:bfybe_fall;
    const unsigned char *map=male?bmybe_fall_map:bfybe_fall_map;
    for(int i=0;i<mesh->points_n;i++){
        const signed char *next=tracks[map[i]][thrown*3+frame];
        struct Point v=mesh->points[i];
        if(frame){
            const signed char *prev=tracks[map[i]][thrown*3+frame-1];
            v.x=prev[0];v.y=prev[1];v.z=prev[2];
        }
        v.x+=(next[0]-v.x)*weight>>8;
        v.y+=(next[1]-v.y)*weight>>8;
        v.z+=(next[2]-v.z)*weight>>8;
        damaged_near[i]=v;
    }
    mesh->points=damaged_near;last_actor=-1;
}

// reVC CPed::ChooseAttackAI faces its objective, shuffles into range,
// and chooses a punch inside 1.4 metres. Contact uses the retail move clock.
static int fight_ped(int slot,struct PedBody *p,int now,int *x,int *y,int *z,int *angle,int *pose){
    int dx=run.player_x-p->x,dy=run.player_y-p->y;
    if(!run.on_foot || !run.health || flee_steps[slot] || abs(dx)+abs(dy)>12*UNIT || abs(foot_height-p->z)>UNIT){
        counter_until[slot]=0;
        return 0;
    }
    *x=p->x;*y=p->y;*z=p->z;
    *angle=p->angle=aim_angle(dx,dy);
    int distance=root_int(dx*dx+dy*dy);
    if(!punch_start[slot] && distance>89){
        int nx=*x+dx*7/distance,ny=*y+dy*7/distance;
        struct GroundSample floor=foot_floor(nx,ny,*z);
        if(floor.kind && floor.kind!=3 && abs(floor.height-*z)<=26 && !camera_obstacle(nx,ny,*z+60)){
            *x=nx;*y=ny;*z=floor.height;
        }
        return 0;
    }
    *pose=0;
    if(!punch_start[slot]){
        if(run.frames<counter_until[slot])return 0;
        punch_start[slot]=now;punch_hit[slot]=0;
    }
    int t=now-punch_start[slot];
    if(t>=PED_HIT_START && !punch_hit[slot]){
        punch_hit[slot]=1;
        if(distance<=89 && !run.jump_phase && clear_attack_path(-dx,-dy,distance,p->z-foot_height)){
            fight_random=fight_random*1664525u+1013904223u;
            int damage=3*(1+PED_HIT_DAMAGE*(2+(fight_random>>31)));
            if(!god_mode)run.health=bound(run.health-damage,0,100);
            play_sound(7,SND_JAB,0x2300);
        }
    }
    if(t>=2*PED_HIT_END){
        punch_start[slot]=0;counter_until[slot]=run.frames+8;
        return 0;
    }
    return t<PED_HIT_START?t*256/PED_HIT_START:bound((2*PED_HIT_END-t)*256/PED_HIT_END,0,256);
}

static unsigned traffic_sprite_mask;
static int draw_traffic_sprite(int owner,int model,int side,int forward){
    if(fx_count>=COUNT(fx_packets))return 0;
    const struct TrafficBounds *box=traffic_bounds+model;
    int distance=root_int(side*side+forward*forward);
    if(!distance)return 0;
    int width=4*(box->width*abs(forward)+box->length*abs(side))/distance;
    int height=bound(dynamics[model].height,48,220);
    struct Point anchors[]={{0,4*box->center,height,0},{0,4*box->center,0,0}};
    struct Screen ends[2];project(anchors,ends,2);
    if(ends[0].depth<NEAR_PLANE || ends[1].depth<NEAR_PLANE)return 0;
    int w=bound(width*170/ends[1].depth,1,319),x=ends[1].x;
    int top=ends[0].y,bottom=ends[1].y;
    if(x+w<0 || x-w>=320 || bottom<0 || top>=240 || top>=bottom)return 0;
    int view=abs(side)*2<abs(forward)?(forward<0?0:1):
             abs(forward)*2<abs(side)?2:forward<0?3:4;
    const struct TextureTile *tile=traffic_tiles;
    int u=tile->u+16*(view%3),v=tile->v+16*(view/3);
    int left=u+(side<0?15:0),right=u+(side<0?0:15);
    struct FxSprite *packet=fx_packets+fx_count++;
    POLY_FT4 *q=&packet->quad;
    int paint=owner<0?paint_pairs[paint_spans[model][0]][0]:traffic_paint[owner];
    if(owner>=0 && ambient_request[owner]>=0)
        paint=paint_pairs[paint_spans[model][0]+paint_counter[model]][0];
    const unsigned char *rgb=retail_palette[paint];
    setPolyFT4(q);
    setRGB0(q,street_shade*(48+rgb[0]*3/4)>>8,street_shade*(48+rgb[1]*3/4)>>8,street_shade*(48+rgb[2]*3/4)>>8);
    setXY4(q,x-w,top,x+w,top,x-w,bottom,x+w,bottom);
    setUV4(q,left,v,right,v,left,v+15,right,v+15);
    q->tpage=tile->page;q->clut=tile->clut;
    submit_sprite(packet,bound(ends[1].depth/4,1,BUCKETS/2-1));
    return 1;
}

static unsigned ped_sprite_mask;

static int draw_ped_sprite(int model,int pose,int side,int forward){
    // Match the bake's bottom-center origin and eight world units per texel.
    static const struct Point anchors[]={{0,0,128,0},{0,0,0,0}};
    struct Screen ends[2];
    project(anchors,ends,2);
    if(ends[0].depth<NEAR_PLANE || ends[1].depth<NEAR_PLANE)return 0;
    int top_w=(48*170+ends[0].depth/2)/ends[0].depth;
    int foot_w=(48*170+ends[1].depth/2)/ends[1].depth;
    // Keep a torso texel between the transparent margins at long range.
    if(top_w<2)top_w=2;
    if(foot_w<2)foot_w=2;
    int tl=ends[0].x-top_w,tr=ends[0].x+top_w;
    int bl=ends[1].x-foot_w,br=ends[1].x+foot_w;
    int top=ends[0].y,bottom=ends[1].y;
    if((tr<0 && br<0) || (tl>=320 && bl>=320) || bottom<0 || top>=240 || top>=bottom)return 0;
    int view=abs(side)>abs(forward)?(side>0?1:3):(forward>=0?0:2);
    const struct TextureTile *tile=ped_tiles+model;
    int u=tile->u+12*(view+4*(pose&1)),v=tile->v+16*(pose>>1);
    struct FxSprite *packet=fx_packets+fx_count++;
    POLY_FT4 *p=&packet->quad;
    setPolyFT4(p);setRGB0(p,street_shade,street_shade,street_shade);
    setXY4(p,tl,top,tr,top,bl,bottom,br,bottom);
    setUV4(p,u,v,u+11,v,u,v+15,u+11,v+15);
    p->tpage=tile->page;p->clut=tile->clut;
    submit_sprite(packet,bound((ends[0].depth+ends[1].depth)/8,1,BUCKETS/2-1));
    return 1;
}

static void street_people(void){
    static unsigned retry_full[2];
    int visible=0,near_mask=0;
    unsigned previous_traffic=traffic_sprite_mask;traffic_sprite_mask=0;
    unsigned previous_sprites=ped_sprite_mask;
    ped_sprite_mask=0;
    memset(ambient_travel,0,sizeof(ambient_travel));
    int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y;
    int routes=!detailed(px,py);
    int was_active[]={traffic_hulls[0].active,traffic_hulls[1].active};
    for(int k=0;k<2;k++)traffic_hulls[k].active=0;
    static int last_routes;
    if(routes!=last_routes){
        if(run.story_step==12)run.lance_car=-1;
        target_owner=-1;
        memset(impacted_cars,0,sizeof(impacted_cars));
        for(int k=0;k<STREET_PEDS;k++)if(!ped_bodies[k].down_until){
            ped_bodies[k]=(struct PedBody){0};flee_steps[k]=0;
        }
        for(unsigned k=0;k<COUNT(walkers);k++)walkers[k].active=0;
        was_active[0]=was_active[1]=0;
        memset(counter_until,0,sizeof(counter_until));
        last_routes=routes;
    }
    road_volume[0]=road_volume[1]=0;
    if(run.story_step==12 && run.lance_car<0){
        const struct MissionStop *car=mission_stops+11;
        if(abs(px-car->x)<75*UNIT && abs(py-car->y)<75*UNIT){
            int owner=traffic_models[0];
            impacted_cars[0]=(struct TrafficImpact){.active=1,.empty=1,.x=car->x,.y=car->y,.z=car->z};
            ambient_request[owner]=10;run.lance_car=owner;
        }
    }
    if(car_objective(run.story_step)){
        const struct MissionStop *stop=mission_stops+run.story_step-1;
        if((target_step!=run.story_step || target_owner<0) &&
           abs(stop->x-px)<75*UNIT && abs(stop->y-py)<75*UNIT){
            const char *model=run.story_step==16?"admiral":run.story_step==17?"sentinel":"spand";
            for(unsigned id=0;id<COUNT(car_index);id++)if(!strcmp(model,car_index[id].name)){
                target_owner=traffic_models[0];target_step=run.story_step;
                impacted_cars[0]=(struct TrafficImpact){.active=1,.empty=1,.x=stop->x,.y=stop->y,.z=stop->z,.angle=1024};
                ambient_request[target_owner]=id;
                break;
            }
        }
    }
    update_routes(px,py,routes?0:4);

    static int last_x[2],last_y[2],wheel_angle[2],local_tick[2];
    int clock=VSync(-1);
    for(int k=0;k<STREET_PEDS;k++)ped_bodies[k].active=0;
    for(int i=0;i<2+STREET_PEDS+2;i++){
        int driver=i>=2+STREET_PEDS;
        int index=driver?i-2-STREET_PEDS:i>=2?i-2:i;
        if(driver && !pulled_drivers[index].active)continue;
        int variant=index&1;
        int x=park_x[variant],y=park_y[variant],angle=120,pose=0;
        if(!routes && i<4 && py<32*UNIT){
            // Southern block has its own sidewalk and traffic before the northern page arrives.
            y=(-16+index*23)*UNIT;
            if(i<2){
                y+=(((local_tick[index]+1)+index*17*UNIT)%(56*UNIT))-12*UNIT;
                angle=index?2168:120;
                if(index)y=28*UNIT-y;
            }
            x=28*UNIT+(y+28*UNIT)/5+(i<2?(index?-4:4):(index?10:-14))*UNIT;
        }
        if(i>=2){
            int t=(clock+index*512)&1023;
            y+=(t<512?t:1023-t)-256;
            x+=230+(t<512?t:1023-t)/5;
            pose=(t>>4)&3;
            if(t>=512)angle+=2048;
        }
        int z,reversing=0;
        if(driver)z=pulled_drivers[index].z;
        else if((i==2 || i==3) && run.story_step==20){
            const int *point=factory_workers[(riot_hits>=2?2:0)+index];
            x=point[0];y=point[1];z=point[2];pose=0;
        }else if(i==3 && mission_actor(run.story_step)){
            const struct MissionStop *stop=mission_stops+run.story_step-1;
            x=stop->x+3*UNIT;y=stop->y+UNIT;z=stop->z;pose=0;
        }else if(i==3 && (run.story_step==10 || run.story_step==26 || run.story_step==30)){
            const struct MissionStop *alley=mission_stops+run.story_step-1;
            x=alley->x;y=alley->y;z=alley->z;pose=0;
        }else if(routes || i>=4){
            const struct RouteActor *a=walkers+i;if(!a->active && !(i<2 && impacted_cars[i].active) && !(i>=2 && ped_bodies[index].down_until))continue;
            x=a->x;y=a->y;z=a->z;angle=a->angle;pose=i<2?0:((clock>>3)&3);
        }else z=surface_at(x,y).height;
        if(i<2 && !impacted_cars[i].active &&
           (!was_active[i] || abs(x-last_x[i])+abs(y-last_y[i])>8*UNIT)){
            int dx=x-px,dy=y-py;
            if(abs(dx)<32*UNIT && abs(dy)<32*UNIT && dx*dx+dy*dy<32*UNIT*32*UNIT){
                if(routes){
                    struct RouteActor *a=walkers+i;
                    if(!spawn_route(a,i,px,py)){a->active=0;continue;}
                    x=a->x;y=a->y;z=a->z;angle=a->angle;
                }else{
                    if(py<32*UNIT)local_tick[i]+=4*UNIT;
                    continue;
                }
            }
        }
        if(i<2 && !routes && !impacted_cars[i].active){
            if(traffic_overlaps_player(traffic_models[i],x,y,z,angle)){
                if(!last_x[i] && !last_y[i])continue;
                x=last_x[i];y=last_y[i];z=surface_at(x,y).height;
            }else if(py<32*UNIT)local_tick[i]+=car_specs[handling_id(traffic_models[i])].top/4+3;
        }
        if(i<2){
            struct TrafficImpact *impact=impacted_cars+i;
            if(impact->active){roll_struck_car(impact,i);x=impact->x;y=impact->y;z=impact->z;angle=impact->angle;}
            else impact->angle=angle;
            int dx=x-last_x[i],dy=y-last_y[i];
            if(abs(dx)+abs(dy)<4*64){
                int forward=(dx*isin(angle)+dy*icos(angle))>>12;
                reversing=forward<0;
                wheel_angle[i]=(wheel_angle[i]+roll_delta(forward,traffic_models[i]==2?22:23))&4095;
            }
            int distance=abs(x-px)+abs(y-py);
            road_volume[i]=engine_hp[traffic_models[i]]?bound(0x1000-distance*2,0,0x1000):0;
            road_pitch[i]=175+bound(abs(dx)+abs(dy),0,64)*2;
            last_x[i]=x;last_y[i]=y;
            engine_tick(traffic_models[i],x,y,z);
            traffic_hulls[i]=(struct TrafficHull){1,x,y,z,isin(angle),icos(angle)};
        }
        int fall=0,thrown=0,punch_weight=0;
        if(i>=2){
            struct PedBody *p=driver?pulled_drivers+index:ped_bodies+index;
            if(driver && run.frames>=p->down_until){
                if(abs(p->x-px)>110*UNIT || abs(p->y-py)>110*UNIT){p->active=0;continue;}
                int nx=p->x+(isin(p->angle)*9>>12),ny=p->y+(icos(p->angle)*9>>12);
                struct GroundSample ground=ground_query(nx,ny,1,p->z);
                if(ground.kind && ground.kind!=3 && abs(ground.height-p->z)<32){
                    p->x=nx;p->y=ny;p->z=ground.height;
                }else p->angle=(p->angle+512)&4095;
                x=p->x;y=p->y;z=p->z;pose=(run.frames>>1)&3;angle=p->angle;
            }else if(p->damage>=100 && (abs(px-p->x)>110*64 || abs(py-p->y)>110*64)){
                if(!driver){hood_rides[index].start=0;walkers[i].active=0;}
                *p=(struct PedBody){0};continue;
            }
            if(!driver && hood_rides[index].start)ride_hood(index,p);
            if(p->down_until && (!driver || run.frames<p->down_until)){
                int remaining=p->down_until-run.frames;
                if(p->damage>=100 && remaining<9)remaining=9;
                if(remaining<=8 && abs(run.x-p->x)<512 && abs(run.y-p->y)<512){
                    int dx=p->x-run.x,dy=p->y-run.y,s=isin(run.heading),c=icos(run.heading);
                    if(abs((dx*c-dy*s)>>12)<vehicle_half(run.vehicle_model,0)+16 &&
                       abs((dx*s+dy*c)>>12)<vehicle_half(run.vehicle_model,1)+16){
                        remaining=9;p->down_until=run.frames+9;
                    }
                }
                if(remaining>0){
                    thrown=driver || thrown_until[index]==p->down_until;
                    fall=bound((50-remaining)*64,0,1024);
                    if(remaining<8)fall=remaining*128;
                    int lift=0;
                    if((driver || thrown_until[index]==p->down_until) && remaining>38){
                        int t=50-remaining,travel=remaining-37;
                        int nx=p->x+(isin(p->angle)*travel>>12),ny=p->y+(icos(p->angle)*travel>>12);
                        struct GroundSample ground=foot_floor(nx,ny,p->z);
                        if(ground.kind && ground.kind!=3 && abs(ground.height-p->z)<=26){
                            p->x=nx;p->y=ny;p->z=ground.height;
                        }
                        lift=t*(12-t)/2;
                    }
                    x=p->x;y=p->y;z=p->z+lift;angle=p->angle;pose=0;p->active=1;
                }else {p->down_until=0;p->offset_x=p->x-x;p->offset_y=p->y-y;}
            }
            if(!p->down_until){
                if(!flee_steps[index] && (abs(x+p->offset_x-p->x)>8*64 || abs(y+p->offset_y-p->y)>8*64))p->offset_x=p->offset_y=0;
                if((abs(x-run.x)>5*64 || abs(y-run.y)>5*64) &&
                   (!run.on_foot || abs(p->x-run.player_x)>96 || abs(p->y-run.player_y)>96)){
                    p->offset_x-=bound(p->offset_x,-6,6);p->offset_y-=bound(p->offset_y,-6,6);
                }
                int route_x=x,route_y=y;
                x+=p->offset_x;y+=p->offset_y;
                if(!driver && i==3 && (run.story_step==26 || run.story_step==30))flee_steps[index]=2;
                if(!driver && counter_until[index])punch_weight=fight_ped(index,p,clock,&x,&y,&z,&angle,&pose);
                else if(flee_steps[index]){
                    int dx=p->x-px,dy=p->y-py;
                    angle=(dx || dy)?aim_angle(dx,dy):p->angle;
                    int nx=p->x+(isin(angle)*12>>12),ny=p->y+(icos(angle)*12>>12);
                    struct GroundSample escape=ground_query(nx,ny,1,p->z);
                    x=p->x;y=p->y;
                    if(escape.kind && escape.kind!=3 && abs(escape.height-p->z)<32){
                        x=nx;y=ny;z=escape.height;
                    }
                    pose=(run.frames>>1)&3;
                    flee_steps[index]--;
                }
                // Vehicle movement resolves bumper impacts. Moving a walker
                // beyond the bumper here lets the car push them indefinitely.
                if(abs(run.speed)<12)clear_car(&x,&y,z,run.x,run.y,chassis_height-40,isin(run.heading),icos(run.heading));
                for(int j=0;j<2;j++){
                    const struct TrafficHull *car=traffic_hulls+j;
                    if(car->active)clear_car(&x,&y,z,car->x,car->y,car->z,car->s,car->c);
                }
                p->offset_x=x-route_x;p->offset_y=y-route_y;
                struct GroundSample foot=ground_query(x,y,1,z);
                if(foot.kind && foot.kind!=3 && abs(foot.height-z)<2*UNIT)z=foot.height;
                p->x=x;p->y=y;p->z=z;p->active=1;
            }
        }
        int dx=x-cam_x,dy=y-cam_y;
        int ahead=(dx*cam_s+dy*cam_c)>>12,lateral=(dx*cam_c-dy*cam_s)>>12;
        int extent=i<2?vehicle_half(traffic_models[i],0)+vehicle_half(traffic_models[i],1):110;
        if(ahead< -extent || ahead>(i<2?128:96)*UNIT+extent || abs(lateral)>ahead+2*extent)continue;

        MATRIX m=world_view;
        int s=isin(angle),c=icos(angle);
        for(int j=0;j<3;j++){
            int a=m.m[j][0],b=m.m[j][1];
            m.t[j]+=(a*x+b*y+m.m[j][2]*z)>>12;
            m.m[j][0]=(a*c-b*s)>>12;m.m[j][1]=(a*s+b*c)>>12;
        }
        configure_view(&m);
        if(i<2){
            int owner=traffic_models[i],pending=ambient_request[owner];
            int range=(!run.on_foot && abs(run.speed)>=12?32:45)-
                      ((previous_traffic&(1u<<i))?6:0);
            range*=UNIT;
            // While the replacement streams, its owner still has a resident 3D mesh.
            if(dx*dx+dy*dy>=range*range && !beside_player(x-px,y-py,z,6*UNIT)){
                int side=(dx*c-dy*s)>>12,forward=(dx*s+dy*c)>>12;
                if(draw_traffic_sprite(owner,pending>=0?pending:handling_id(owner),side,forward)){
                    traffic_sprite_mask|=1u<<i;visible|=1<<i;continue;
                }
            }
        }
        if(i>=2 && !fall && !punch_weight && m.t[2]>2*UNIT && fx_count<COUNT(fx_packets)){
            int slot=i-2;
            int range=(!run.on_foot && abs(run.speed)>=12?14:20)-
                      ((previous_sprites&(1u<<slot))?2:0);
            range*=UNIT;
            if(dx*dx+dy*dy>=range*range){
                int side=(dx*c-dy*s)>>12,forward=(dx*s+dy*c)>>12;
                if(draw_ped_sprite(driver?0:variant,pose,side,forward)){
                    ped_sprite_mask|=1u<<slot;
                    visible|=1<<(2+index);
                }
                continue;
            }
        }
        if(i<2 && roster_ids[traffic_models[i]]>=0){
            int owner=traffic_models[i];
            for(int r=0;r<3;r++)m.t[r]+=m.m[r][2]*roster_lift[roster_ids[owner]]>>12;
            configure_view(&m);engine_effects(owner,16);
            if(!impacted_cars[i].empty && engine_hp[owner])draw_seated_driver(owner,&m,0);
            if(engine_hp[owner])car_lights(owner,(-dx*s-dy*c)>>12,0,reversing,0);
            int before=used;
            int reserve=i==0?traffic_lod[traffic_models[1]].nf:0;
            int full_fits=roster_meshes[owner].faces_n<=packet_limit-used-reserve;
            if(!full_fits)retry_full[i]=run.frames+8;
            if(!was_active[i] && full_fits)retry_full[i]=0;
            int was_near=was_active[i] && (run.traffic_near&(1<<i));
            int range=(!run.on_foot && abs(run.speed)>=12?8:lower_detail?12:20)+(was_near?3:0);
            if(traffic_lod[owner].np && (!full_fits || (int)(retry_full[i]-run.frames)>0 || (m.t[2]>range*UNIT &&
               !beside_player(x-px,y-py,z,6*UNIT)))){
                rolling=(struct WheelPose){0,m,wheel_angle[i],wheel_angle[i],0,0,owner};
                draw_roster_lod(owner,&m);
                visible|=submitted_car(i,before);continue;
            }
            const struct Wheel *layout=roster_wheels[roster_ids[owner]];
            if(layout[0].count){
                int offsets[4],sum=0;
                const struct Dynamics *t=dynamics+roster_ids[owner];
                for(int k=0;k<4;k++){
                    int wx=x+((layout[k].x*c+layout[k].y*s)>>12);
                    int wy=y+((layout[k].y*c-layout[k].x*s)>>12);
                    struct GroundSample g=ground_query(wx,wy,1,z);
                    offsets[k]=g.kind?bound(g.height-z,-t->droop,t->bump):-t->droop;
                    sum+=offsets[k];
                }
                for(int r=0;r<3;r++)m.t[r]+=m.m[r][2]*(sum/4)>>12;
                for(int k=0;k<4;k++)ambient_travel[k]=offsets[k]-sum/4;
            }
            if(layout[0].count)rolling=(struct WheelPose){layout,m,wheel_angle[i],wheel_angle[i],0,0,traffic_models[i]};
            roster_drawing=1;render_mesh(&roster_meshes[owner],0);roster_drawing=0;rolling.layout=0;memset(ambient_travel,0,sizeof(ambient_travel));
            int drawn=submitted_car(i,before);near_mask|=drawn;visible|=drawn;continue;
        }
        if(i<2 && !traffic_models[i]){
            for(int r=0;r<3;r++)m.t[r]+=m.m[r][2]*40>>12;
            configure_view(&m);
            traffic_eye[0]=(-dx*c+dy*s)>>12;traffic_eye[1]=(-dx*s-dy*c)>>12;traffic_eye[2]=eye_height-z-40;
            if(!impacted_cars[i].empty && engine_hp[0])draw_seated_driver(0,&m,0);
            engine_effects(0,16);
            if(engine_hp[0])car_lights(0,traffic_eye[1],0,reversing,0);
            traffic_eye[0]=(-dx*c+dy*s)>>12;traffic_eye[1]=(-dx*s-dy*c)>>12;traffic_eye[2]=eye_height-z-40;
            struct Mesh parked={body_points,car_faces,COUNT(car_points),COUNT(car_faces)};
            rolling=(struct WheelPose){wheels,m,wheel_angle[i],wheel_angle[i],0,0,traffic_models[i]};
            int before=used;render_mesh(&parked,0);rolling.layout=0;visible|=submitted_car(i,before);continue;
        }
        if(i<2)index=traffic_models[i]-1;
        int detail_range=(!run.on_foot && (lower_detail || abs(run.speed)>=8)?(lower_detail?8:12):24)*UNIT;
        if(i<2 && was_active[i] && (run.traffic_near&(1<<i)))detail_range+=3*UNIT;
        int close=i<2 && (dx*dx+dy*dy<detail_range*detail_range || beside_player(x-px,y-py,z,4*UNIT));
        if(close){
            near_mask|=1<<i;
            traffic_eye[0]=(-dx*c+dy*s)>>12;traffic_eye[1]=(-dx*s-dy*c)>>12;traffic_eye[2]=eye_height-z;
            traffic_groups=index?sentinel_groups:taxi_groups;
            traffic_group_count=index?COUNT(sentinel_groups):COUNT(taxi_groups);
        }
        const struct StreetModel *actor=street_models+(driver?2:i<2?index:2+variant)+(close?4:0);
        struct Mesh mesh={actor->points+pose*actor->np,actor->faces,actor->np,actor->nf};
        if(punch_weight){
            const signed char (*contact)[3]=variant?bmybe_punch:bfybe_punch;
            for(int n=0;n<mesh.points_n;n++){
                struct Point v=mesh.points[n];
                v.x+=(contact[n][0]-v.x)*punch_weight>>8;
                v.y+=(contact[n][1]-v.y)*punch_weight>>8;
                v.z+=(contact[n][2]-v.z)*punch_weight>>8;
                damaged_near[n]=v;
            }
            mesh.points=damaged_near;last_actor=-1;
        }
        if(fall)apply_fall(&mesh,!driver && variant,thrown,fall);
        if(i<2){
            if(!impacted_cars[i].empty && engine_hp[index+1])draw_seated_driver(index+1,&m,roster_lift[handling_id(index+1)]);
            engine_effects(index+1,52);
            if(engine_hp[index+1])car_lights(index+1,(-dx*s-dy*c)>>12,0,reversing,traffic_wheels[close][index][0].z);
            mesh.points=traffic_points(i,close,actor);
        }
        if(i<2)rolling=(struct WheelPose){traffic_wheels[close][index],m,wheel_angle[i],wheel_angle[i],0,0,traffic_models[i]};
        int before=used;
        rigid_actor=!close;traffic_mesh=close;render_mesh(&mesh,0);rigid_actor=traffic_mesh=0;rolling.layout=0;
        visible|=i<2?submitted_car(i,before):1<<(2+index);
    }
    run.actor_mask=visible;run.traffic_near=near_mask;
}

static void draw_player_vehicle(void){
    view(1);
    int dx=cam_x-run.x,dy=cam_y-run.y,c=icos(run.heading),s=isin(run.heading);
    traffic_eye[0]=(dx*c-dy*s)>>12;traffic_eye[1]=(dx*s+dy*c)>>12;traffic_eye[2]=eye_height-chassis_height;
    if(roster_id>=0){
        for(int r=0;r<3;r++)car_view.t[r]+=car_view.m[r][2]*(roster_lift[roster_id]-40)>>12;
        configure_view(&car_view);
        draw_player_occupants(run.vehicle_model,&car_view,0);
        engine_effects(run.vehicle_model,16);
        if(engine_hp[run.vehicle_model])car_lights(run.vehicle_model,traffic_eye[1],run.speed>=0 && (run.buttons&PAD_SQUARE),run.speed<0,0);
        configure_view(&car_view);
        const struct Wheel *layout=roster_wheels[roster_id];
        if(layout[0].count)rolling=(struct WheelPose){layout,car_view,run.front_roll,run.rear_roll,wheel_steer,1,run.vehicle_model};
        roster_drawing=1;render_mesh(&roster_meshes[run.vehicle_model],0);roster_drawing=0;rolling.layout=0;return;
    }
    if(!run.vehicle_model){
        engine_effects(0,16);
        if(engine_hp[0])car_lights(0,traffic_eye[1],!run.on_foot && run.speed>=0 && (run.buttons&PAD_SQUARE),!run.on_foot && run.speed<0,0);
        // Lamp sprites use a separate arena but also link into the ordering table.
        if(fx_count)drawing_first_car=0;
        rolling=(struct WheelPose){wheels,car_view,run.front_roll,run.rear_roll,wheel_steer,1,run.vehicle_model};
        render_mesh(&hero,0);
        rolling.layout=0;
        draw_player_occupants(0,&car_view,0);
        return;
    }
    int k=run.vehicle_model-1;
    const struct StreetModel *model=street_models+4+k;
    MATRIX m=car_view;
    for(int r=0;r<3;r++)m.t[r]-=m.m[r][2]*40>>12;
    configure_view(&m);
    traffic_eye[2]+=40;
    draw_player_occupants(k+1,&m,roster_lift[handling_id(k+1)]);
    engine_effects(k+1,52);
    if(engine_hp[k+1])car_lights(k+1,traffic_eye[1],!run.on_foot && run.speed>=0 && (run.buttons&PAD_SQUARE),!run.on_foot && run.speed<0,traffic_wheels[1][k][0].z);
    traffic_groups=k?sentinel_groups:taxi_groups;traffic_group_count=k?COUNT(sentinel_groups):COUNT(taxi_groups);
    struct Mesh car={model->points,model->faces,model->np,model->nf};
    const struct CornerDamage *corners=crash_damage[k+1].corner;
    if(corners[0].crush || corners[1].crush || corners[2].crush || corners[3].crush){
        memcpy(damaged_near,model->points,model->np*sizeof(*damaged_near));
        for(int i=0;i<traffic_wheels[1][k][0].first;i++)
            damaged_near[i].y+=zone_shift(k+1,damaged_near[i].x,damaged_near[i].y);
        car.points=damaged_near;last_actor=-1;
    }
    rolling=(struct WheelPose){traffic_wheels[1][k],m,run.front_roll,run.rear_roll,wheel_steer,1,run.vehicle_model};
    traffic_mesh=1;render_mesh(&car,0);traffic_mesh=0;rolling.layout=0;
}
