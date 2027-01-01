/* North-up road atlas registered to the hotel-local world coordinates. */
static POLY_FT4 map_quads[64];
static TILE map_background,map_destination,map_label,map_controls,map_performance;
static char map_frame_stats[48],map_phase_stats[48];
static POLY_F3 map_marker;
static TILE story_marker,house_markers[COUNT(safehouses)];
static int map_coord(int value,int axis){
    // Return 1/256 texel units so the HUD scrolls smoothly at driving speed.
    int origin=axis?3415:2897;
    return (origin*64+(axis?-value:value))*2048/4500;
}
static int player_map(int axis){
    return map_coord(axis?(run.on_foot?run.player_y:run.y):(run.on_foot?run.player_x:run.x),axis);
}
static int preview_arrival,map_open,map_zoom,map_x,map_y,map_previous;

static int arrival_ready(int destination);
static int save_game(void);
static void leave_arrival(void);
static void map_input(int buttons){
    int edge=buttons & ~map_previous;
    map_previous=buttons;
    if(travel_pending){
        const struct Destination *d=destinations+destination;
        if(arrival_ready(destination) && cell_at(d->x>>12,d->y>>12)){
            run.x=d->x;run.y=d->y;run.heading=d->heading;run.speed=0;run.gear=1;
            leave_arrival();
            run.on_foot=0;chassis_height=d->height+40;suspension_ready=0;map_open=0;travel_pending=0;
        }else if(edge&PAD_START){leave_arrival();travel_pending=0;map_open=0;}
        return;
    }
    if(edge & PAD_START){
        if(map_open)leave_arrival();
        map_open=!map_open;
        if(map_open){run.card_result=0;preview_arrival=0;map_zoom=0;map_x=256;map_y=256;}
    }
    if(!map_open)return;
    if(edge&PAD_CIRCLE){
        run.card_result=save_game()?1:-1;return;
    }
    if(edge&PAD_R1){destination=(destination+1)%COUNT(destinations);preview_arrival=1;}
    if(edge&PAD_SQUARE){preview_arrival=1;travel_pending=1;return;}
    if(edge & PAD_CROSS){
        map_zoom=!map_zoom;
        if(map_zoom){map_x=player_map(0)>>8;map_y=player_map(1)>>8;}
    }
    if(map_zoom){
        map_x=bound(map_x+3*(!!(buttons&PAD_RIGHT)-!!(buttons&PAD_LEFT)),0,511);
        map_y=bound(map_y+3*(!!(buttons&PAD_DOWN)-!!(buttons&PAD_UP)),0,511);
    }else{map_x=256;map_y=256;}
}

static void map_panel(TILE *p,int x,int y,int w,int h,int r,int g,int b){
    setTile(p);setXY0(p,x,y);setWH(p,w,h);setRGB0(p,r,g,b);addPrim(order,p);
}

static POLY_F4 radar_ring[32];
static TILE north_badge;
static unsigned char north_text[64] __attribute__((aligned(4)));

struct RadarPoint {int axis[2];};
static struct RadarPoint radar_outline[16];
static int radar_ready;

static void radar_trim(int cx,int cy,int sn,int cs){
    int nx=cx-(sn*30>>12),ny=cy-(cs*30>>12);
    FntSort(order,north_text,nx-3,ny-4,"N");
    map_panel(&north_badge,nx-5,ny-5,11,10,46,24,44);
    if(!radar_ready){
        for(int j=0;j<16;j++){
            radar_outline[j]=(struct RadarPoint){{icos(j*256)*31/256,isin(j*256)*31/256}};
        }
    }
    for(int i=0;i<32;i++){
        POLY_F4 *p=radar_ring+i;
        if(!radar_ready){
            int a=i*128,b=a+128;
            setPolyF4(p);setRGB0(p,238,155,218);
            setXY4(p,cx+(icos(a)*32>>12),cy+(isin(a)*32>>12),
                     cx+(icos(b)*32>>12),cy+(isin(b)*32>>12),
                     cx+(icos(a)*29>>12),cy+(isin(a)*29>>12),
                     cx+(icos(b)*29>>12),cy+(isin(b)*29>>12));
        }
        if(!radar_ready || i==0)addPrim(order,p);
    }
    setaddr(order,radar_ring+31);
    radar_ready=1;
}

static int clip_radar(const struct RadarPoint *src,int n,struct RadarPoint *dst,int axis,int edge,int sign){
    int count=0;
    for(int j=0;j<n;j++){
        struct RadarPoint a=src[j?j-1:n-1],b=src[j];
        int da=a.axis[axis]-edge,db=b.axis[axis]-edge;
        if((da<0 && db>0) || (da>0 && db<0)){
            struct RadarPoint cut;
            cut.axis[axis]=edge;
            cut.axis[1-axis]=(da*b.axis[1-axis]-db*a.axis[1-axis])/(da-db);
            dst[count++]=cut;
        }
        if(db*sign>=0)dst[count++]=b;
    }
    return count;
}

static void radar_tile(int tile_id,int l,int t,int size,int cx,int cy,int sn,int cs,unsigned *used){
    struct RadarPoint a[24],b[24];
    int lx=(l-cx)*16,ty=(t-cy)*16;
    int n=16;
    if(lx<=-496 && lx+size*16>=496 && ty<=-496 && ty+size*16>=496)
        memcpy(a,radar_outline,sizeof(radar_outline));
    else{
        n=clip_radar(radar_outline,16,b,0,lx,1);
        n=clip_radar(b,n,a,0,lx+size*16,-1);
        n=clip_radar(a,n,b,1,ty,1);
        n=clip_radar(b,n,a,1,ty+size*16,-1);
    }
    const struct TextureTile *tile=map_tiles+tile_id;
    for(int j=0;j<n;j++){
        int dx=a[j].axis[0],dy=a[j].axis[1];
        b[j].axis[0]=cx+((cs*dx+sn*dy+32768)>>16);
        b[j].axis[1]=cy+((cs*dy-sn*dx+32768)>>16);
        a[j].axis[0]=tile->u+bound((dx-lx)*4/size,0,63);
        a[j].axis[1]=tile->v+bound((dy-ty)*4/size,0,63);
    }
    for(int j=2;j<n;j++){
        POLY_FT3 *p=(POLY_FT3*)&map_quads[(*used)++];
        setPolyFT3(p);setRGB0(p,128,128,128);
        setXY3(p,b[0].axis[0],b[0].axis[1],b[j-1].axis[0],b[j-1].axis[1],b[j].axis[0],b[j].axis[1]);
        setUV3(p,a[0].axis[0],a[0].axis[1],a[j-1].axis[0],a[j-1].axis[1],a[j].axis[0],a[j].axis[1]);
        p->tpage=tile->page;p->clut=radar_cluts[tile_id];addPrim(order,p);
    }
}

static void road_view(int hud){
    int x=hud?9:0,y=hud?167:0,w=hud?62:320,h=hud?62:240;
    unsigned strip=0;
    int heading=run.on_foot?run.player_heading:run.heading;
    int sine=isin(heading),cosine=icos(heading);
    if(hud)radar_trim(x+31,y+31,sine,cosine);
    int span=hud?1240:map_zoom?960:272;
    int cx=hud?player_map(0):map_x*256,cy=hud?player_map(1):map_y*256;
    int left=x+w/2-(cx*span>>17),top=y+h/2-(cy*span>>17);
    int mx=hud?x+w/2:left+(player_map(0)*span>>17);
    int my=hud?y+h/2:top+(player_map(1)*span>>17);
    if(mx>=x+4 && mx<x+w-4 && my>=y+4 && my<y+h-4){
        int sn=hud?0:sine,cs=hud?4096:cosine;
        setPolyF3(&map_marker);setRGB0(&map_marker,255,185,63);
        setXY3(&map_marker,mx+(sn*5>>12),my-(cs*5>>12),
               mx+((cs*3-sn*3)>>12),my+((sn*3+cs*3)>>12),
               mx-((cs*3+sn*3)>>12),my+((cs*3-sn*3)>>12));
        addPrim(order,&map_marker);
    }
    if(!hud){
        for(unsigned i=0;i<COUNT(safehouses);i++){
            int sx=left+(map_coord(safehouses[i].x,0)*span>>17);
            int sy=top+(map_coord(safehouses[i].y,1)*span>>17);
            if(sx>=x+2 && sx<x+w-2 && sy>=y+2 && sy<y+h-2)
                map_panel(house_markers+i,sx-1,sy-1,3,3,45,210,run.safehouses_owned&(1u<<i)?240:65);
        }
    }
    if(race_point>=0 || (run.story_step>0 && run.story_step<=(int)COUNT(mission_stops))){
        const struct MissionStop *goal=mission_stops+(run.story_step>0?run.story_step-1:0);
        const int *gate=race_point>=0?race_points[street_races[race_index].start+race_point]:0;
        int pickup=run.story_step==31 || run.story_step==11 || ((run.story_step==6 || run.story_step>=13) && run.story_passenger==1);
        int dx=left+(map_coord(gate?gate[0]:pickup?run.passenger_x:goal->x,0)*span>>17);
        int dy=top+(map_coord(gate?gate[1]:pickup?run.passenger_y:goal->y,1)*span>>17);
        if(hud){
            int a=dx-mx,b=dy-my;
            dx=(a*cosine+b*sine)>>12;dy=(b*cosine-a*sine)>>12;
            int limit=abs(dx)+abs(dy);
            if(limit>25){dx=dx*25/limit;dy=dy*25/limit;}
            dx+=mx;dy+=my;
        }
        if(dx>=x+2 && dx<x+w-2 && dy>=y+2 && dy<y+h-2)
            map_panel(&story_marker,dx-2,dy-2,5,5,255,80,180);
    }
    static int last_left,last_top,last_heading;
    static unsigned cached_strip;
    if(hud && cached_strip && left==last_left && top==last_top && heading==last_heading){
        setaddr(map_quads,getaddr(order));
        setaddr(order,map_quads+cached_strip-1);
        return;
    }
    cached_strip=0;
    if(!hud){
        int dx=left+(map_coord(destinations[destination].x,0)*span>>17);
        int dy=top+(map_coord(destinations[destination].y,1)*span>>17);
        if(dx>=2 && dx<318 && dy>=2 && dy<238)
            map_panel(&map_destination,dx-2,dy-2,4,4,75,185,218);
    }
    for(int i=0;i<64;i++){
        int l=left+(i%8)*span/8,t=top+(i/8)*span/8;
        int r=l+span/8,b=t+span/8;
        if(l>=x+w || r<=x || t>=y+h || b<=y)continue;
        int x0=bound(l,x,x+w),x1=bound(r,x,x+w);
        int y0=bound(t,y,y+h),y1=bound(b,y,y+h);
        const struct TextureTile *tile=map_tiles+i;
        if(hud){
            radar_tile(i,l,t,r-l,mx,my,sine,cosine,&strip);
            continue;
        }
        int u0=tile->u+(x0-l)*64/(r-l),u1=tile->u+(x1-l-1)*64/(r-l);
        int v0=tile->v+(y0-t)*64/(b-t),v1=tile->v+(y1-t-1)*64/(b-t);
        POLY_FT4 *p=map_quads+i;
        setPolyFT4(p);setRGB0(p,128,128,128);
        setXY4(p,x0,y0,x1,y0,x0,y1,x1,y1);
        setUV4(p,u0,v0,u1,v0,u0,v1,u1,v1);
        p->tpage=tile->page;p->clut=tile->clut;addPrim(order,p);
    }
    if(hud){last_left=left;last_top=top;last_heading=heading;cached_strip=strip;}
    if(!hud)map_panel(&map_background,x,y,w,h,255,255,255);
}

static void draw_city_map(void){
    // The ordering table draws the last inserted primitive first.
    void *next=FntSort(order,hud_packets,6,6,travel_pending?"LOADING STREET":destinations[destination].name);
    next=FntSort(order,next,6,188,map_frame_stats);
    next=FntSort(order,next,6,201,map_phase_stats);
    map_panel(&map_performance,3,185,310,28,28,28,28);
    FntSort(order,next,6,222,run.card_result>0?"GAME SAVED":run.card_result<0?"SAVE FAILED - CHECK CARD":map_zoom?"D-PAD PAN   X OVERVIEW   START BACK":"X ZOOM  R1 PLACE  SQ GO  O SAVE");
    map_panel(&map_label,3,3,6+8*strlen(travel_pending?"LOADING STREET":destinations[destination].name),13,28,28,28);
    map_panel(&map_controls,3,219,6+8*strlen(map_zoom?"D-PAD PAN   X OVERVIEW   START BACK":"X ZOOM  R1 PLACE  SQ GO  O SAVE"),14,28,28,28);
    road_view(0);
}
