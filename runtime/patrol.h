#include "patrol_mesh.h"
static int patrol_active,patrol_x,patrol_y,patrol_z,patrol_heading,arrest_start,busted_until;
static void draw_responder(const struct Mesh *mesh){
    project_batch(mesh->points,screen,mesh->points_n);
    if(projected_depth_safe(screen,mesh->points_n,NEAR_PLANE)){
        draw_rigid_faces(mesh,0,mesh->faces_n,0,0,3);
    }else{
        project(mesh->points,screen,mesh->points_n);
        traffic_mesh=2;
        draw_mesh_faces(mesh,0,0,0,mesh->faces_n,0);
        traffic_mesh=0;
    }
}
static void patrol_tick(void){
    police_volume=0;traffic_hulls[2].active=0;
    run.police_beacons=run.siren_volume=0;
    if(!run.wanted || !run.health){patrol_active=arrest_start=0;return;}
    int x=run.on_foot?run.player_x:run.x,y=run.on_foot?run.player_y:run.y;
    int z=run.on_foot?foot_height:chassis_height-40;
    int now=VSync(-1);
    if(!patrol_active){
        patrol_vx=patrol_vy=0;
        int heading=run.on_foot?run.player_heading:run.heading;
        for(int i=0;i<8;i++){
            int angle=heading+i*512;
            int px=x-(isin(angle)*24*UNIT>>12),py=y-(icos(angle)*24*UNIT>>12);
            struct GroundSample floor=ground_query(px,py,1,z);
            if(floor.kind!=ASPHALT || abs(floor.height-z)>100)continue;
            patrol_x=px;patrol_y=py;patrol_z=floor.height;patrol_heading=angle;patrol_active=1;break;
        }
        if(!patrol_active)return;
    }
    int dx=x-patrol_x,dy=y-patrol_y;
    if(abs(dx)>120*UNIT || abs(dy)>120*UNIT){patrol_active=arrest_start=0;return;}
    int pushed=patrol_vx || patrol_vy;
    if(pushed){
        int nx=patrol_x+patrol_vx,ny=patrol_y+patrol_vy;
        struct GroundSample floor=ground_query(nx,ny,1,patrol_z);
        if(floor.kind && floor.kind!=3 && abs(floor.height-patrol_z)<32 && !wall_at(nx,ny,floor.height+40)){
            patrol_x=nx;patrol_y=ny;patrol_z=floor.height;
        }
        patrol_vx=patrol_vx*7/8;patrol_vy=patrol_vy*7/8;
        dx=x-patrol_x;dy=y-patrol_y;
    }
    int close=abs(dx)<3*UNIT && abs(dy)<3*UNIT && abs(z-patrol_z)<UNIT;
    if(!run.on_foot && hull_overlaps_player(car_specs[25].width+40,car_specs[25].length+40,patrol_x,patrol_y,patrol_z,patrol_heading))close=1;
    if(!pushed && close && (run.on_foot || abs(run.speed)<5)){
        if(!arrest_start)arrest_start=now;
        if(now-arrest_start>=90){
            busted_until=now+180;crime_points=run.wanted=0;
            run.money=run.money>100?run.money-100:0;
            confiscate_guns();
            restart_at(police_stations,x,y);arrest_start=patrol_active=0;return;
        }
    }else arrest_start=0;
    if(!pushed && !close){
        int side=(dx*icos(patrol_heading)-dy*isin(patrol_heading))>>12;
        int forward=(dx*isin(patrol_heading)+dy*icos(patrol_heading))>>12;
        int turn=bound(side/4,-100,100);
        if(forward<0 && abs(turn)<60)turn=side<0?-100:100;
        int next_heading=(patrol_heading+turn)&4095;
        int speed=23+run.wanted*5;
        int nx=patrol_x+(isin(next_heading)*speed>>12),ny=patrol_y+(icos(next_heading)*speed>>12);
        struct GroundSample floor=ground_query(nx,ny,1,patrol_z);
        if(floor.kind && floor.kind!=3 && abs(floor.height-patrol_z)<32 &&
           !hull_overlaps_player(car_specs[25].width,car_specs[25].length,nx,ny,floor.height,next_heading)){
            patrol_heading=next_heading;
            patrol_x=nx;patrol_y=ny;patrol_z=floor.height;
        }
    }
    MATRIX m=building_view(patrol_x,patrol_y,patrol_z+patrol_ground_lift);
    int s=isin(patrol_heading),c=icos(patrol_heading);
    for(int i=0;i<3;i++){
        int a=m.m[i][0],b=m.m[i][1];
        m.m[i][0]=(a*c-b*s)>>12;m.m[i][1]=(a*s+b*c)>>12;
    }
    configure_view(&m);
    static const struct Mesh mesh={patrol_points,patrol_faces,COUNT(patrol_points),COUNT(patrol_faces)};
    draw_responder(&mesh);
    int red=(now>>3)&1;
    police_volume=0;traffic_hulls[2].active=0;
    run.police_beacons=fx_draw((struct Point){-27,0,61,0},red?32:12,red?200:75,12,8);
    run.police_beacons+=fx_draw((struct Point){27,0,61,0},red?12:32,8,24,red?75:200);
    traffic_hulls[2]=(struct TrafficHull){1,patrol_x,patrol_y,patrol_z,s,c};
    police_volume=run.siren_volume=bound(0x2600-(abs(dx)+abs(dy))*2,0,0x2600);
}

#include "ambulance_mesh.h"
static void ambulance_tick(void){
    static int active,x,y,z,heading,attended;
    medical_volume=0;traffic_hulls[3].active=0;
    const struct PedBody *p=0;
    for(int i=0;i<2;i++){
        if(ped_bodies[i].active && ped_bodies[i].damage>=100){p=ped_bodies+i;break;}
    }
    if(!p){active=attended=0;return;}
    if(!active){
        for(int i=0;i<8;i++){
            int angle=i*512;
            int nx=p->x-(isin(angle)*20*UNIT>>12),ny=p->y-(icos(angle)*20*UNIT>>12);
            struct GroundSample g=ground_query(nx,ny,1,p->z);
            if(g.kind!=ASPHALT || abs(g.height-p->z)>100)continue;
            x=nx;y=ny;z=g.height;heading=angle;active=1;break;
        }
        if(!active)return;
    }
    int dx=p->x-x,dy=p->y-y;
    if(abs(dx)+abs(dy)<5*UNIT)attended=1;
    if(!attended){
        int side=(dx*icos(heading)-dy*isin(heading))>>12;
        heading=(heading+bound(side/3,-96,96))&4095;
        int nx=x+(isin(heading)*24>>12),ny=y+(icos(heading)*24>>12);
        struct GroundSample g=ground_query(nx,ny,1,z);
        if(g.kind && g.kind!=3 && abs(g.height-z)<32){x=nx;y=ny;z=g.height;}
    }
    MATRIX m=building_view(x,y,z+ambulance_ground_lift);
    int sn=isin(heading),cs=icos(heading);
    for(int i=0;i<3;i++){
        int a=m.m[i][0],b=m.m[i][1];
        m.m[i][0]=(a*cs-b*sn)>>12;m.m[i][1]=(a*sn+b*cs)>>12;
    }
    traffic_hulls[3]=(struct TrafficHull){1,x,y,z,sn,cs};
    int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y;
    medical_volume=bound(0x2600-2*(abs(x-px)+abs(y-py)),0,0x2600);
    configure_view(&m);
    static const struct Mesh mesh={ambulance_points,ambulance_faces,COUNT(ambulance_points),COUNT(ambulance_faces)};
    draw_responder(&mesh);
    fx_draw((struct Point){(VSync(-1)&8)?30:-30,15,85,0},14,128,10,10);
}
