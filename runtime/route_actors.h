struct RouteActor { int active,from,to,x,y,z,angle,length,along,dx,dy,dz,ax,ay,az,lane_start,lane_end; };
static struct RouteActor walkers[2+STREET_PEDS];
// Check the live body after a shunt. Its old route position can be metres away.
static int traffic_pair_contact(int i,int x,int y,int z,int angle,int model){
    int j=1-i,other_owner=traffic_models[j];
    const struct TrafficImpact *impact=impacted_cars+j;
    const struct RouteActor *route=walkers+j;
    if(!impact->active && !route->active)return 0;
    int ox=impact->active?impact->x:route->x,oy=impact->active?impact->y:route->y;
    int oz=impact->active?impact->z:route->z,oh=impact->active?impact->angle:route->angle;
    if(abs(z-oz)>=110)return 0;
    int other=ambient_request[other_owner];
    if(other<0)other=roster_ids[other_owner];
    static const struct TrafficBounds fallback={20,49,0};
    const struct TrafficBounds *a=model<0?&fallback:traffic_bounds+model;
    const struct TrafficBounds *b=other<0?&fallback:traffic_bounds+other;
    int dx=x-ox+((a->center*isin(angle)-b->center*isin(oh))>>10);
    int dy=y-oy+((a->center*icos(angle)-b->center*icos(oh))>>10);
    return vehicle_boxes_overlap(dx,dy,4*a->width,4*a->length,angle,4*b->width,4*b->length,oh);
}
static const struct RouteNode *route_node(unsigned id,int *x,int *y){
    int tile=id>>8,index=id&255;
    if(tile>=CITY_W*CITY_H)return 0;
    int tx=tile%CITY_W+CITY_XMIN,ty=tile/CITY_W+CITY_YMIN;
    struct CityCell *c=cell_at(tx,ty);
    if(!c || index>=c->count)return 0;
    const struct RouteNode *n=c->nodes+index;
    *x=tx*4096+n->x;*y=ty*4096+n->y;return n;
}
static int lane_offset(const struct RouteNode *n){
    // Half the median width, plus the distance to the first lane centre.
    return 145+(n->type>>2)*16;
}
static int route_lane(int start,int end,int along,int length){
    return start+(end-start)*along/length;
}
static int follow_link(struct RouteActor *a,int from,int prev,int seed){
    int x,y,ex,ey;const struct RouteNode *n=route_node(from,&x,&y);
    if(!n || !n->count)return 0;
    for(int j=0;j<=n->count;j++){
        int next=n->links[(j+seed)%n->count];
        if(j<n->count && next==prev)continue;
        if(j==n->count){if(prev<0)break;next=prev;}
        const struct RouteNode *b=route_node(next,&ex,&ey);if(!b)continue;
        int dx=ex-x,dy=ey-y;
        int length=root_int((unsigned)(dx*dx+dy*dy));if(length<4)continue;
        a->from=from;a->to=next;a->along=0;a->length=length;
        a->lane_start=lane_offset(n);a->lane_end=lane_offset(b);
        a->dx=dx;a->dy=dy;a->dz=b->z-n->z;a->ax=x;a->ay=y;a->az=n->z;
        int best=-2147483647;
        for(int h=0;h<4096;h+=64){
            int dot=dx*isin(h)+dy*icos(h);if(dot>best){best=dot;a->angle=h;}
        }
        return 1;
    }
    return 0;
}
static int spawn_route(struct RouteActor *a,int i,int px,int py){
    if(i<2){
        int model=a->active?roster_ids[traffic_models[i]]:road_cars[ambient_sequence%COUNT(road_cars)];
        int sn=isin(run.heading),cs=icos(run.heading);
        int tx=px+((sn*92*UNIT)>>12),ty=py+((cs*92*UNIT)>>12);
        int best=0x7fffffff,found=0;
        for(int slot=0;slot<9;slot++){
            struct CityCell *cell=city_cells+slot;
            if(!cell->valid)continue;
            for(int j=0;j<cell->count;j++){
                const struct RouteNode *n=cell->nodes+j;
                if((n->type&3)!=1)continue;
                int x=cell->x*4096+n->x,y=cell->y*4096+n->y;
                for(int k=0;k<n->count;k++){
                    int ex,ey;
                    const struct RouteNode *end=route_node(n->links[k],&ex,&ey);
                    if(!end)continue;
                    int dx=ex-x,dy=ey-y;
                    if(abs(dx)>160*UNIT || abs(dy)>160*UNIT)continue;
                    int len=root_int(dx*dx+dy*dy);
                    if(len<UNIT)continue;
                    int forward=(dx*sn+dy*cs)>>12;
                    if((i?-forward:forward)<len/2)continue;
                    int along=bound(((tx-x)*dx+(ty-y)*dy)/len,0,len-1);
                    int lane=route_lane(lane_offset(n),lane_offset(end),along,len);
                    int bx=x+(dx*along+dy*lane)/len,by=y+(dy*along-dx*lane)/len;
                    int ahead=((bx-px)*sn+(by-py)*cs)>>12;
                    int side=((bx-px)*cs-(by-py)*sn)>>12;
                    int z=n->z+(end->z-n->z)*along/len;
                    if(ahead<40*UNIT || ahead>105*UNIT || abs(side)>16*UNIT ||
                       abs(z-(run.on_foot?foot_height:chassis_height-40))>6*UNIT)continue;
                    int score=abs(ahead-92*UNIT)+2*abs(side);
                    if(score>=best)continue;
                    int id=city_id(cell->x,cell->y)*256+j;
                    struct RouteActor candidate={.active=a->active};
                    if(!follow_link(&candidate,id,-1,k))continue;
                    if(traffic_pair_contact(i,bx,by,z,candidate.angle,model))continue;
                    *a=candidate;
                    a->along=along;a->x=bx;a->y=by;a->z=z;
                    best=score;found=1;
                }
            }
        }
        return found;
    }
    // Spread sidewalk starts in front of, beside and behind the player.
    static const signed char anchors[STREET_PEDS][2]={{0,0},{48,0},{14,-8},{-10,9},{28,10},{-24,-8}};
    int ahead=anchors[i-2][0]*UNIT, side=anchors[i-2][1]*UNIT;
    int offset_x=(cam_s*ahead+cam_c*side)>>12,offset_y=(cam_c*ahead-cam_s*side)>>12;
    int best=110*UNIT,chosen=-1;
    for(int s=0;s<9;s++){
        struct CityCell *c=city_cells+s;if(!c->valid)continue;
        for(int j=0;j<c->count;j++){
            const struct RouteNode *n=c->nodes+j;if((n->type&3)!=0 || !n->count)continue;
            int id=city_id(c->x,c->y)*256+j;
            int occupied=0;
            for(unsigned k=2;k<COUNT(walkers);k++)
                if(k!=(unsigned)i && walkers[k].active && walkers[k].from==id)occupied=1;
            if(occupied)continue;
            int dx=c->x*4096+n->x-px,dy=c->y*4096+n->y-py;
            int distance=abs(dx)+abs(dy);
            int d=abs(dx-offset_x)+abs(dy-offset_y);
            if(distance<5*UNIT || distance>110*UNIT || d>=best)continue;
            int nx,ny;for(int k=0;k<n->count;k++)if(route_node(n->links[k],&nx,&ny)){best=d;chosen=id;break;}
        }
    }
    return chosen>=0 && follow_link(a,chosen,-1,i);
}
// Resolve a walking capsule against an oriented vehicle footprint.
static int clear_car(int *x,int *y,int z,int cx,int cy,int cz,int sn,int cs){
    int dx=*x-cx,dy=*y-cy;
    if(abs(dx)>235 || abs(dy)>235 || abs(z-cz)>80)return 0;
    int side=(dx*cs-dy*sn)>>12,along=(dx*sn+dy*cs)>>12;
    int side_gap=90-abs(side),end_gap=195-abs(along);
    if(side_gap<=0 || end_gap<=0)return 0;
    int width=0,length=0;
    if(side_gap<end_gap)width=(side<0?-1:1)*(side_gap+2);
    else length=(along<0?-1:1)*(end_gap+2);
    *x+=(width*cs+length*sn)>>12;
    *y+=(length*cs-width*sn)>>12;
    return 1;
}

static int signal_stop(const struct RouteActor *a,int sn,int cs,int now){
    for(unsigned j=0;j<nearby_post_count;j++){
        unsigned idx=nearby_posts[j];const struct Post *p=posts+idx;
        if(p->model<4 || (fallen_posts[idx>>3]&(1<<(idx&7))) || abs(a->z-p->z-p->bz)>100)continue;
        if(abs(cs*p->c-sn*p->s)<3000*4096)continue;
        int dx=p->x-a->x,dy=p->y-a->y;
        if(abs(dx)>12*UNIT || abs(dy)>12*UNIT)continue;
        int ahead=(dx*sn+dy*cs)>>12,side=(dx*cs-dy*sn)>>12;
        if(ahead>2*UNIT && ahead<7*UNIT && abs(side)<8*UNIT && signal_phase(p,now)!=2)return 1;
    }
    return 0;
}

static void update_routes(int px,int py,int first){
    static int last;
    int now=VSync(-1),dt=bound(now-last,1,5);last=now;
    for(int i=first;i<(int)COUNT(walkers);i++){
        struct RouteActor *a=walkers+i;
        if(i==0 && target_owner==traffic_models[0] && target_step==run.story_step)continue;
        if(i==0 && run.story_step==12 && impacted_cars[i].active && traffic_models[i]==run.lance_car)continue;
        if(i<2 && impacted_cars[i].active){
            if(abs(impacted_cars[i].x-px)<110*64 && abs(impacted_cars[i].y-py)<110*64)continue;
            impacted_cars[i]=(struct TrafficImpact){0};a->active=0;
        }
        if(i<2 && !engine_hp[traffic_models[i]] && a->active && abs(a->x-px)<110*64 && abs(a->y-py)<110*64)continue;
        if(i>=2 && (ped_bodies[i-2].down_until || counter_until[i-2]))continue;
        if(a->active && (abs(a->x-px)>110*64 || abs(a->y-py)>110*64))a->active=0;
        int spawning=!a->active;
        if(spawning){a->active=spawn_route(a,i,px,py);if(!a->active)continue;}
        if(spawning && i<2){
            ambient_request[traffic_models[i]]=road_cars[ambient_sequence%COUNT(road_cars)];
            ambient_sequence++;
            continue;
        }
        if(i<2 && ambient_request[traffic_models[i]]>=0)continue;
        struct RouteActor previous=*a;
        int speed=i<2?3+car_specs[handling_id(traffic_models[i])].top/9:2;
        int dx=px-a->x,dy=py-a->y,s=isin(a->angle),c=icos(a->angle);
        int ahead=(dx*s+dy*c)>>12,side=(dx*c-dy*s)>>12;
        if(ahead>0 && ahead<410 && abs(side)<(i<2?128:48))speed=0;
        // Test the actual offset lane, including side approaches and reversals.
        // The path node itself sits on the road center and can miss the player.
        if(i<2){
            int step=bound(a->along+dt*speed,0,a->length);
            int lane=route_lane(a->lane_start,a->lane_end,step,a->length);
            int bx=a->ax+a->dx*step/a->length+(c*lane>>12);
            int by=a->ay+a->dy*step/a->length-(s*lane>>12);
            int fx=px-bx,fy=py-by;
            if(signal_stop(a,s,c,now))speed=0;
            for(int j=0;j<STREET_PEDS;j++){
                const struct PedBody *p=ped_bodies+j;
                int x=p->x,y=p->y;
                if(p->active && clear_car(&x,&y,p->z,bx,by,a->az,s,c))speed=0;
            }
            if(run.on_foot && abs(a->az-foot_height)<80){
                int side=(fx*c-fy*s)>>12,along=(fy*c+fx*s)>>12;
                if(abs(side)<94 && abs(along)<176){
                    if(spawning){a->active=0;continue;}
                    speed=0;
                }
            }
        }
        a->along+=dt*speed;
        if(a->along>=a->length){
            if(!follow_link(a,a->to,a->from,run.frames+i)){a->active=0;continue;}
        }
        a->x=a->ax+a->dx*a->along/a->length;a->y=a->ay+a->dy*a->along/a->length;
        a->z=a->az+a->dz*a->along/a->length;
        if(i<2){
            int lane=route_lane(a->lane_start,a->lane_end,a->along,a->length);
            a->x+=icos(a->angle)*lane>>12;a->y-=isin(a->angle)*lane>>12;
        }
        if(i<2 && traffic_pair_contact(i,a->x,a->y,a->z,a->angle,roster_ids[traffic_models[i]])){
            *a=previous;
            continue;
        }
        struct GroundSample ground=ground_query(a->x,a->y,1,a->z);
        if(ground.kind && abs(ground.height-a->z)<3*64)a->z=ground.height;
        if(i<2 && traffic_overlaps_player(traffic_models[i],a->x,a->y,a->z,a->angle)){
            if(!previous.along)a->active=0;
            else *a=previous;
            continue;
        }
        if(i>=2){
            int x=a->x,y=a->y;
            int blocked=clear_car(&x,&y,a->z,run.x,run.y,chassis_height-40,isin(run.heading),icos(run.heading));
            for(int j=0;j<2;j++){
                const struct RouteActor *car=walkers+j;
                if(impacted_cars[j].active){
                    const struct TrafficImpact *v=impacted_cars+j;
                    blocked|=clear_car(&x,&y,a->z,v->x,v->y,v->z,isin(v->angle),icos(v->angle));
                }else if(car->active)
                    blocked|=clear_car(&x,&y,a->z,car->x,car->y,car->z,isin(car->angle),icos(car->angle));
            }
            if(blocked){*a=previous;if(spawning)a->active=0;continue;}
        }
        if(speed){run.path_moves|=1<<i;run.path_distance[i<2?0:1]+=dt*speed;}
    }
}
