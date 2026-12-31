#include "patrol_mesh.h"
#include "ambulance_mesh.h"
struct Responder {
    struct RouteActor road;
    int speed,last_tick,retry,depart_after,pass_offset;
};
static struct Responder patrol,medical;
static const struct PedBody *assigned_patient;
static int arrest_start,busted_until,medical_cooldown,patrol_cooldown,block_pursuit;

static int range_to(int x,int y,int tx,int ty){
    int dx=(x-tx)/8,dy=(y-ty)/8;
    if(abs(dx)>1600 || abs(dy)>1600)return 201*UNIT;
    return root_int(dx*dx+dy*dy)*8;
}

static int responder_clear(int slot,int x,int y,int z,int radius){
    for(int i=0;i<4;i++){
        const struct TrafficHull *h=traffic_hulls+i;
        if(i==slot || !h->active || abs(h->z-z)>2*UNIT)continue;
        if(range_to(x,y,h->x,h->y)<radius)return 0;
    }
    return 1;
}

static void lane_position(struct RouteActor *a,int along){
    int lane=route_lane(a->lane_start,a->lane_end,along,a->length);
    a->along=along;
    a->x=a->ax+(a->dx*along+a->dy*lane)/a->length;
    a->y=a->ay+(a->dy*along-a->dx*lane)/a->length;
    a->z=a->az+a->dz*along/a->length;
}

// A nearby parallel road can be disconnected inside the streamed cells.
// Start at the vehicle link nearest the call and visit its reachable links.
static int response_roads(unsigned *links,int capacity,int tx,int ty,int tz){
    int closest=0x7fffffff,count=0;
    for(int i=0;i<9;i++){
        const struct CityCell *cell=city_cells+i;
        if(!cell->valid)continue;
        for(int j=0;j<cell->count;j++){
            const struct RouteNode *n=cell->nodes+j;
            if((n->type&3)!=1)continue;
            int x=cell->x*4096+n->x,y=cell->y*4096+n->y;
            for(int k=0;k<n->count;k++){
                int ex,ey;
                const struct RouteNode *end=route_node(n->links[k],&ex,&ey);
                if(!end || (end->type&3)!=1)continue;
                int dx=ex-x,dy=ey-y,len=root_int(dx*dx+dy*dy);
                if(len<UNIT)continue;
                int along=bound(((tx-x)*dx+(ty-y)*dy)/len,0,len);
                int height=n->z+(end->z-n->z)*along/len;
                if(abs(tz-height)>6*UNIT)continue;
                int distance=range_to(x+dx*along/len,y+dy*along/len,tx,ty);
                if(distance<closest){
                    closest=distance;links[0]=city_id(cell->x,cell->y)*256+j;count=1;
                }
            }
        }
    }
    unsigned visited[9][8]={{0}};
    for(int i=0;i<count;i++){
        int x,y;
        const struct RouteNode *n=route_node(links[i],&x,&y);
        unsigned index=links[i]&255;
        visited[slot_at(x>>12,y>>12)][index>>5]|=1u<<(index&31);
        for(int k=0;k<n->count && count<capacity;k++){
            unsigned id=n->links[k];
            int ex,ey;
            const struct RouteNode *end=route_node(id,&ex,&ey);
            if(!end || (end->type&3)!=1)continue;
            unsigned bit=1u<<(id&31);
            unsigned *word=&visited[slot_at(ex>>12,ey>>12)][(id&255)>>5];
            if(*word&bit)continue;
            *word|=bit;links[count++]=id;
        }
    }
    return count;
}

// reVC generates traffic on vehicle links and tests a 10 m sphere before
// publishing it. Prefer 110 m in view. A police car may enter at 40 m offscreen.
static int dispatch(struct Responder *r,int slot,int tx,int ty,int tz,int now){
    if(now<r->retry)return 0;
    r->retry=now+30;
    int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y;
    int best=0x7fffffff;
    unsigned links[256];
    int count=response_roads(links,COUNT(links),tx,ty,tz);
    for(int i=0;i<count;i++){
        int x,y,id=links[i];
        const struct RouteNode *n=route_node(id,&x,&y);
        for(int k=0;k<n->count;k++){
            int ex,ey;
            const struct RouteNode *end=route_node(n->links[k],&ex,&ey);
            if(!end || (end->type&3)!=1)continue;
            int dx=ex-x,dy=ey-y;
            if(abs(dx)>150*UNIT || abs(dy)>150*UNIT)continue;
            int len=root_int(dx*dx+dy*dy);
            if(len<UNIT)continue;
            for(int along=0;along<len;along+=10*UNIT){
                int lane=route_lane(lane_offset(n),lane_offset(end),along,len);
                int bx=x+(dx*along+dy*lane)/len,by=y+(dy*along-dx*lane)/len;
                int bz=n->z+(end->z-n->z)*along/len;
                int d=range_to(bx,by,px,py);
                if(d<40*UNIT || d>120*UNIT || abs(bz-tz)>6*UNIT)continue;
                int ahead=((bx-cam_x)*cam_s+(by-cam_y)*cam_c)>>12;
                int side=((bx-cam_x)*cam_c-(by-cam_y)*cam_s)>>12;
                int on_screen=ahead+6*UNIT>abs(side);
                if(d<100*UNIT && (on_screen || (slot==3 && d<60*UNIT)))continue;
                int towards=((tx-bx)*dx+(ty-by)*dy)/len;
                if(towards<=0)continue;
                int score=abs(d-110*UNIT)+abs(d-towards);
                if(slot==3 && d<100*UNIT)score+=160*UNIT;
                if(score>=best || !responder_clear(slot,bx,by,bz,10*UNIT) ||
                   hull_overlaps_player(10*UNIT,10*UNIT,bx,by,bz,0))continue;
                struct GroundSample g=ground_query(bx,by,1,bz);
                if(g.kind!=ASPHALT || abs(g.height-bz)>2*UNIT || wall_at(bx,by,g.height+40))continue;
                if(!follow_link(&r->road,id,-1,k))continue;
                lane_position(&r->road,along);
                r->road.z=g.height;best=score;
            }
        }
    }
    if(best==0x7fffffff)return 0;
    r->road.active=1;r->pass_offset=0;r->speed=0;r->depart_after=0;r->last_tick=now;
    return 1;
}

// Search the resident directed road graph. Carry the first hop through the
// queue so a bend or a side street can lead toward a target around a block.
static int response_turn(struct RouteActor *a,int tx,int ty){
    struct Hop {unsigned id;int first;} queue[128];
    queue[0]=(struct Hop){a->to,-1};
    int best=0x7fffffff,choice=-1,count=1;
    for(int i=0;i<count;i++){
        int x,y;
        const struct RouteNode *n=route_node(queue[i].id,&x,&y);
        if(!n)continue;
        for(int k=0;k<n->count;k++){
            unsigned id=n->links[k];
            if(!i && id==(unsigned)a->from && n->count>1)continue;
            int ex,ey;
            const struct RouteNode *end=route_node(id,&ex,&ey);
            if(!end || (end->type&3)!=1)continue;
            int first=i?queue[i].first:k;
            int d=range_to(ex,ey,tx,ty);
            if(d<best){choice=first;best=d;}
            int seen=0;
            for(int v=0;v<count;v++)if(queue[v].id==id){seen=1;break;}
            if(!seen && count<(int)COUNT(queue))queue[count++]=(struct Hop){id,first};
        }
    }
    return choice>=0 && follow_link(a,a->to,-1,choice);
}

static int traffic_clearance(int slot,const struct RouteActor *a,int model){
    for(int i=0;i<4;i++){
        const struct TrafficHull *h=traffic_hulls+i;
        if(i==slot || !h->active || abs(h->z-a->z)>2*UNIT ||
           abs(h->x-a->x)>18*UNIT || abs(h->y-a->y)>18*UNIT)continue;
        int w=i<2?vehicle_half(traffic_models[i],0):car_specs[i==2?25:15].width;
        int l=i<2?vehicle_half(traffic_models[i],1):car_specs[i==2?25:15].length;
        if(vehicle_boxes_overlap(a->x-h->x,a->y-h->y,car_specs[model].width+12,
           car_specs[model].length+12,a->angle,w,l,aim_angle(h->s,h->c)))return 0;
    }
    return 1;
}

static int passing_lane(const struct Responder *r,int slot,int sn,int cs){
    const struct RouteActor *a=&r->road;
    int goal=-4*UNIT,blocked=0;
    for(int i=0;i<4;i++){
        const struct TrafficHull *h=traffic_hulls+i;
        if(i==slot || !h->active || abs(h->z-a->z)>2*UNIT)continue;
        int dx=h->x-a->x,dy=h->y-a->y;
        int ahead=(dx*sn+dy*cs)>>12,side=((dx*cs-dy*sn)>>12)+r->pass_offset;
        if(ahead< -7*UNIT || ahead>32*UNIT)continue;
        if(abs(side-goal)<2*UNIT)return 0;
        if(abs(side)<2*UNIT && ahead<20*UNIT && (ahead>0 || r->pass_offset))blocked=1;
    }
    if(!blocked)return 0;
    for(int ahead=0;ahead<=12*UNIT;ahead+=6*UNIT){
        int side=goal-r->pass_offset;
        int x=a->x+((side*cs+ahead*sn)>>12),y=a->y+((ahead*cs-side*sn)>>12);
        struct GroundSample g=ground_query(x,y,1,a->z);
        if(g.kind!=ASPHALT || abs(g.height-a->z)>2*UNIT || wall_at(x,y,g.height+40))return 0;
    }
    return goal;
}

static void advance_responder(struct Responder *r,int slot,int tx,int ty,int cruise,int now){
    struct RouteActor *a=&r->road;
    int dt=bound(now-r->last_tick,1,5);r->last_tick=now;
    int model=slot==2?25:15,stop=(slot==2?8:20)*UNIT;
    int gap=range_to(a->x,a->y,tx,ty)-stop;
    if(r->depart_after)gap=40*UNIT;
    int desired=bound(gap/12,0,cruise);
    // Begin slowing before the body reaches a queued car in the same lane.
    int sn=isin(a->angle),cs=icos(a->angle);
    int passing=!r->depart_after?passing_lane(r,slot,sn,cs):0;
    int goal=passing;
    // Close the last few metres toward a stationary player at the curb.
    // Staying on the lane centre can carry the patrol straight past the call.
    if(slot==2 && !passing && !r->depart_after && gap<16*UNIT){
        int dx=tx-a->x,dy=ty-a->y;
        int side=(dx*cs-dy*sn)>>12;
        int target=bound(r->pass_offset+side,-8*UNIT,8*UNIT);
        int shift=bound(target-r->pass_offset,-7*dt,7*dt);
        int x=a->x+(shift*cs>>12),y=a->y-(shift*sn>>12);
        struct GroundSample g=ground_query(x,y,1,a->z);
        if(g.kind==ASPHALT && abs(g.height-a->z)<2*UNIT && !wall_at(x,y,g.height+40))
            goal=target;
    }
    int offset=r->pass_offset+bound(goal-r->pass_offset,-7*dt,7*dt);
    for(int i=0;i<4;i++){
        const struct TrafficHull *h=traffic_hulls+i;
        if(i==slot || !h->active || abs(h->z-a->z)>2*UNIT)continue;
        int dx=h->x-a->x,dy=h->y-a->y;
        int ahead=(dx*sn+dy*cs)>>12,side=(dx*cs-dy*sn)>>12;
        if(ahead>0 && ahead<16*UNIT && abs(side)<3*UNIT){
            int follow=bound((ahead-6*UNIT)/12,0,desired);
            if(passing && follow<6)follow=bound(6,0,desired);
            desired=follow;
        }
    }
    int speed=r->speed+bound(desired-r->speed,-3*dt,dt);
    if(!speed){r->speed=0;return;}
    struct RouteActor next=*a;
    int step=a->along+speed*dt;
    if(step>=a->length){
        step-=a->length;
        int ok=r->depart_after?follow_link(&next,a->to,a->from,0):response_turn(&next,tx,ty);
        if(!ok){r->speed=0;return;}
    }
    lane_position(&next,bound(step,0,next.length-1));
    next.x+=next.dy*offset/next.length;
    next.y-=next.dx*offset/next.length;
    // Adjacent links have different lane normals. Turn across their join
    // at driving speed even when the lane centres are several metres apart.
    int travel=range_to(a->x,a->y,next.x,next.y),limit=speed*dt;
    if(travel>limit && travel>0){
        next.x=a->x+(next.x-a->x)*limit/travel;
        next.y=a->y+(next.y-a->y)*limit/travel;
    }
    struct GroundSample g=ground_query(next.x,next.y,1,next.z);
    if(g.kind!=ASPHALT || abs(g.height-next.z)>2*UNIT ||
       wall_at(next.x,next.y,g.height+40) ||
       hull_overlaps_player(car_specs[model].width+16,car_specs[model].length+32,next.x,next.y,g.height,next.angle) ||
       !traffic_clearance(slot,&next,model)){
        r->speed=0;return;
    }
    next.z=g.height;*a=next;r->speed=speed;r->pass_offset=offset;
}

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
static void show_responder(struct Responder *r,int slot,int px,int py,int now){
    static const struct Mesh police={patrol_points,patrol_faces,COUNT(patrol_points),COUNT(patrol_faces)};
    static const struct Mesh ambulance={ambulance_points,ambulance_faces,COUNT(ambulance_points),COUNT(ambulance_faces)};
    struct RouteActor *a=&r->road;
    int sn=isin(a->angle),cs=icos(a->angle),dx=a->x-cam_x,dy=a->y-cam_y;
    int d=range_to(a->x,a->y,px,py);
    int level=bound((120*UNIT-d)*0x2600/(120*UNIT),0,0x2600);
    traffic_hulls[slot]=(struct TrafficHull){1,a->x,a->y,a->z,sn,cs};
    responder_pitch[slot-2]=175+r->speed*3;
    responder_volume[slot-2]=level/2;
    int lit=!r->depart_after;
    if(slot==2)police_volume=run.siren_volume=lit?level:0;
    else medical_volume=lit?level:0;
    int sprite=d>45*UNIT;
    int lift=sprite?0:slot==2?patrol_ground_lift:ambulance_ground_lift;
    MATRIX m=building_view(a->x,a->y,a->z+lift);
    for(int i=0;i<3;i++){
        int x=m.m[i][0],y=m.m[i][1];
        m.m[i][0]=(x*cs-y*sn)>>12;m.m[i][1]=(x*sn+y*cs)>>12;
    }
    configure_view(&m);
    if(sprite){
        draw_traffic_sprite(-1,slot==2?25:15,(dx*cs-dy*sn)>>12,(dx*sn+dy*cs)>>12);
        return;
    }
    if(m.t[2]<-4*UNIT)return;
    draw_responder(slot==2?&police:&ambulance);
    if(!lit)return;
    if(slot==2){
        int red=(now>>3)&1;
        run.police_beacons=fx_draw((struct Point){-27,0,61,0},red?32:12,red?200:75,12,8);
        run.police_beacons+=fx_draw((struct Point){27,0,61,0},red?12:32,8,24,red?75:200);
    }else fx_draw((struct Point){(now&8)?30:-30,15,85,0},14,128,10,10);
}

static int retire_responder(struct Responder *r,int px,int py,int now){
    if(!r->road.active)return 1;
    int dx=r->road.x-cam_x,dy=r->road.y-cam_y;
    int d=range_to(r->road.x,r->road.y,px,py);
    if(d>150*UNIT || (r->depart_after && now>=r->depart_after && d>40*UNIT &&
       ((dx*cam_s+dy*cam_c)>>12)<-5*UNIT)){
        r->road.active=0;return 1;
    }
    return 0;
}

static void patrol_tick(void){
    responder_volume[0]=police_volume=run.police_beacons=run.siren_volume=0;traffic_hulls[2].active=0;
    int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y;
    int z=run.on_foot?foot_height:chassis_height-40,now=VSync(-1);
    struct RouteActor *a=&patrol.road;
    if(retire_responder(&patrol,px,py,now)){
        arrest_start=0;
        int wait=run.wanted>=4?0:run.wanted==3?300:480;
        if(run.wanted<2 || !run.health || now<patrol_cooldown+wait || !dispatch(&patrol,2,px,py,z,now))return;
        patrol_cooldown=now;patrol_vx=patrol_vy=0;
        // reVC chooses block versus direct pursuit once when assigning a car.
        block_pursuit=(jitter()+8)%4 < bound(5-run.wanted,1,3);
    }
    if(run.wanted && run.health)patrol.depart_after=0;
    else if(!patrol.depart_after)patrol.depart_after=now+120;
    if(patrol_vx || patrol_vy){
        int x=a->x+patrol_vx,y=a->y+patrol_vy;
        struct GroundSample g=ground_query(x,y,1,a->z);
        if(g.kind && g.kind!=3 && abs(g.height-a->z)<32 && !wall_at(x,y,g.height+40)){
            a->ax+=x-a->x;a->ay+=y-a->y;a->x=x;a->y=y;a->z=g.height;
        }
        patrol_vx=patrol_vx*7/8;patrol_vy=patrol_vy*7/8;patrol.last_tick=now;
    }else{
        int target_x=px,target_y=py;
        if(block_pursuit && !run.on_foot && abs(run.speed)>5){
            int lead=bound(run.speed*16,-12*UNIT,12*UNIT);
            target_x+=isin(run.heading)*lead>>12;target_y+=icos(run.heading)*lead>>12;
        }
        static const unsigned char high_speed[]={90,120,125,130};
        int cruise=run.wanted<2?25:run.wanted==2?34:car_specs[25].top*high_speed[bound(run.wanted-3,0,3)]/100;
        advance_responder(&patrol,2,target_x,target_y,cruise,now);
    }
    int close=abs(z-a->z)<2*UNIT && range_to(a->x,a->y,px,py)<10*UNIT;
    if(!patrol.depart_after && close && (run.on_foot || abs(run.speed)<5)){
        if(!arrest_start)arrest_start=now;
        if(now-arrest_start>=90){
            busted_until=now+180;crime_points=run.wanted=0;
            run.money=run.money>100?run.money-100:0;
            confiscate_guns();restart_at(police_stations,px,py);
            arrest_start=a->active=0;return;
        }
    }else arrest_start=0;
    show_responder(&patrol,2,px,py,now);
}

static void ambulance_tick(void){
    responder_volume[1]=medical_volume=0;traffic_hulls[3].active=0;
    int px=run.on_foot?run.player_x:run.x,py=run.on_foot?run.player_y:run.y,now=VSync(-1);
    const struct PedBody *patient=0;
    int nearest=201*UNIT,accidents=0;
    for(int i=0;i<STREET_PEDS+(int)COUNT(pulled_drivers);i++){
        const struct PedBody *p=i<STREET_PEDS?ped_bodies+i:pulled_drivers+(i-STREET_PEDS);
        if(!p->active || p->damage<100)continue;
        accidents++;
        int d=range_to(p->x,p->y,px,py);
        if(d<nearest){nearest=d;patient=p;}
    }
    if(retire_responder(&medical,px,py,now)){
        if(accidents<2 || nearest>30*UNIT || run.wanted>3 || now<medical_cooldown+1800 ||
           !dispatch(&medical,3,patient->x,patient->y,patient->z,now))return;
        medical_cooldown=now;assigned_patient=patient;
    }
    patient=assigned_patient;
    if((!patient->active || patient->damage<100) && !medical.depart_after)medical.depart_after=now+120;
    advance_responder(&medical,3,patient->x,patient->y,25,now);
    show_responder(&medical,3,px,py,now);
}
