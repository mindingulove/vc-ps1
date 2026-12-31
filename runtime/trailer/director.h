// NTSC VBlank cue times. Distances and eye offsets use 64 units per metre.
struct TrailerShot {
    short end, x,y, travel, yaw, pan, boom, eye, pitch, minute, subject;
};
enum { SCENERY, CAR, TOMMY, BOAT, BIKE };
static const struct TrailerShot trailer_shots[]={
    {300, 50,-46,  2,  390, 140,  32, 75,-550,  402,SCENERY},
    {504,385,-100, 12, -830, 140, 895,130,  55,  466,BOAT},
    {666, 30,-22, 10, -880, 180,  30, 75,-180,  735,SCENERY},
    {840, 385,-100,  3, 1460, 180, 410,175,  26, 1082,BOAT},
    {990, 27,-34, 17,-1100, 180, 380, 45, -12,  993,CAR},
    {1140,385,-100,20, -390, 280, 805,125,  45,  855,BOAT},
    {1270,28,-28, 23, 1350, 560, 520, 82,  30,  994,CAR},
    {1400,22, 10,  1, -960, 280, 250, 65,-120,  660,TOMMY},
    {1510,48, -9,  8,  430, 270, 120, 70,-125, 1075,SCENERY},
    {1660,28,-24, 25,  -90, 240, 540,138,  95,  955,CAR},
    {1855,30, -4, 20, 1450, 510, 430, 62,  20, 1210,CAR},
    {2160,42,  2,  0, 1150, 670, 225, 70, -48, 1063,TOMMY},
    {2340,29,-18, 19, -520, 580, 405, 86,  24, 1190,CAR},
    {2540,25,  3, 13, -760, 210,  56, 94,-115, 1240,SCENERY},
    {2700,37, 11,  6, -630, 320,  40, 66,-240,  820,SCENERY},
    {2830,28,-34, 24,  230,-250, 455,108,  65, 1068,CAR},
    {3080,47,-45,  7, 1080, 415, 155, 40, -45, 1078,BIKE},
    {3260,50,-46,  2,  390, 250,  32, 75,-495, 1050,SCENERY},
    {3500,28,-23, 21, 1840, 470, 540, 93,  28, 1150,CAR},
    {3900,32, 12,  5, -850, 140,  64,108,-100, 1215,SCENERY},
};
static volatile int trailer_time;
static int trailer_start, trailer_local, trailer_length;
static const struct TrailerShot *shot;
static void trailer_position(void){
    int now=VSync(-1);
    if(!trailer_start)trailer_start=now;
    trailer_time=(now-trailer_start)%3900;
    int i=0;
    while(trailer_time>=trailer_shots[i].end)i++;
    shot=trailer_shots+i;
    int start=i?trailer_shots[i-1].end:0;
    trailer_local=trailer_time-start;trailer_length=shot->end-start;
    int along=shot->travel*64*trailer_local/trailer_length;
    run.x=shot->x*64+along/5;run.y=shot->y*64+along;
    run.heading=135;run.speed=0;run.on_foot=shot->subject==TOMMY;
    run.player_x=run.x;run.player_y=run.y;run.player_heading=1850;
    minute_of_day=shot->minute;
}
static void trailer_camera(void){
    if(shot->subject==CAR){
        // The director positions the car directly. Measure distance from this
        // shot's starting mark so seeks and camera cuts never spin the tyres.
        int along=shot->travel*64*trailer_local/trailer_length;
        int forward=((along/5)*isin(run.heading)+along*icos(run.heading))>>12;
        int phase=roll_delta(forward,dynamics[handling_id(run.vehicle_model)].radius)&4095;
        run.front_roll=phase;
        run.rear_roll=phase;
    }
    camera_heading=shot->yaw+shot->pan*trailer_local/trailer_length;
    cam_s=isin(camera_heading);cam_c=icos(camera_heading);
    view_s=isin(camera_heading-run.heading);view_c=icos(camera_heading-run.heading);
    resolved_distance=shot->boom;
    cam_x=run.x-(cam_s*shot->boom>>12);cam_y=run.y-(cam_c*shot->boom>>12);
    eye_height=(shot->subject==BOAT?SEA_HEIGHT:surface_at(run.x,run.y).height)+shot->eye;
    pitch_s=isin(shot->pitch);pitch_c=icos(shot->pitch);
}


#include "props.h"
static void boot_error(const char *label);
static void trailer_bike_pixels(void){
    CdlFILE file;
    const int bytes=BIKE_PIXELS_W*32*2;
    if(!CdSearchFile(&file,"\\BIKE.BIN;1") || file.size!=bytes ||
       !select_data_location("BIKE.BIN",&file.pos) ||
       !diag_read((bytes+2047)/2048,north_buffer,CdlModeSpeed,3) || diag_sync(0,0)!=0)
        boot_error("ERROR BIKE TEXTURES");
    RECT rect={0,480,BIKE_PIXELS_W,32};
    LoadImage(&rect,north_buffer);DrawSync(0);
}
static void trailer_bike_part(const struct Mesh *mesh,MATRIX *matrix){
    configure_view(matrix);
    project(mesh->points,screen,mesh->points_n);
    for(int i=0;i<mesh->faces_n && used<packet_limit;i++){
        const struct Face *f=mesh->faces+i;
        const struct Screen *a=screen+f->ids[0],*b=screen+f->ids[1],*c=screen+f->ids[2];
        if(a->depth<NEAR_PLANE || b->depth<NEAR_PLANE || c->depth<NEAR_PLANE)continue;
        int bucket=bound((a->depth+b->depth+c->depth)/12,1,BUCKETS-1);
        struct RigidStyle style={0xe2000000u,getTPage(2,0,64*f->tex,256),0};
        textured_face(packets+used++,bucket,a,b,c,f,style,street_shade,0,0);
    }
}
static void trailer_wheel(const struct Mesh *mesh,struct Point axle,const MATRIX *bike,int spin){
    MATRIX wheel=*bike;
    int sn=isin(spin),cs=icos(spin);
    for(int r=0;r<3;r++){
        int y=bike->m[r][1],z=bike->m[r][2];
        wheel.t[r]+=(bike->m[r][0]*axle.x+y*axle.y+z*axle.z)>>12;
        wheel.m[r][1]=(y*cs+z*sn)>>12;
        wheel.m[r][2]=(z*cs-y*sn)>>12;
    }
    trailer_bike_part(mesh,&wheel);
}
static void trailer_prop(void){
    if(shot->subject!=BOAT && shot->subject!=BIKE)return;
    int bike=shot->subject==BIKE;
    int origin=bike?surface_at(run.x,run.y).height+((BIKE_RADIUS_Q8+2)/4)-bike_wheel_rear_axle.z:SEA_HEIGHT+24;
    MATRIX transform=world_view;
    for(int r=0;r<3;r++)
        transform.t[r]=(transform.m[r][0]*(run.x-cam_x)+transform.m[r][1]*(run.y-cam_y)+transform.m[r][2]*(origin-eye_height))>>12;
    if(bike){
        static const struct Mesh body={bike_body_v,bike_body_f,COUNT(bike_body_v),COUNT(bike_body_f)};
        static const struct Mesh front={bike_wheel_front_v,bike_wheel_front_f,COUNT(bike_wheel_front_v),COUNT(bike_wheel_front_f)};
        static const struct Mesh rear={bike_wheel_rear_v,bike_wheel_rear_f,COUNT(bike_wheel_rear_v),COUNT(bike_wheel_rear_f)};
        // Travel advances one metre sideways per five forward. Rotate about the axle
        // by travelled arc length / rolling radius, as in reVC CBike::PreRender.
        int distance=(run.y-shot->y*64)*1044/1024;
        int spin=-distance*2608/BIKE_RADIUS_Q8;
        for(int r=0;r<3;r++){
            int x=transform.m[r][0],y=transform.m[r][1];
            transform.m[r][0]=(4017*x-803*y)>>12;
            transform.m[r][1]=(803*x+4017*y)>>12;
        }
        trailer_bike_part(&body,&transform);
        trailer_wheel(&front,bike_wheel_front_axle,&transform,spin);
        trailer_wheel(&rear,bike_wheel_rear_axle,&transform,spin);
        int blend=(4096-icos(trailer_local*4096/trailer_length))/32;
        // Exported animation previews normalize root translation. Restore the
        // fore-aft and vertical offsets from the right hand to the actual grips.
        int hand[3];
        for(int j=0;j<3;j++)hand[j]=rider_ride[HAND_VERTEX][j]+
            ((rider_fwd[HAND_VERTEX][j]-rider_ride[HAND_VERTEX][j])*blend>>8);
        for(unsigned i=0;i<COUNT(rider_ride);i++){
            int v[3];
            for(int j=0;j<3;j++)
                v[j]=rider_ride[i][j]+((rider_fwd[i][j]-rider_ride[i][j])*blend>>8);
            preview_points[i]=(struct Point){v[0]+bike_seat.x,v[1]+bike_grips.y-hand[1],v[2]+bike_grips.z-hand[2],0};
        }
        configure_view(&transform);
        last_actor=-1;
        struct Mesh rider={preview_points,player_faces,COUNT(rider_ride),COUNT(player_faces)};
        render_mesh(&rider,0);
    }else{
        configure_view(&transform);
        render_mesh(&rio_mesh,0);
    }
    configure_view(&world_view);
}
static void trailer_color(int frame){
    if(shot->minute>=1170)setRGB0(draw+frame,38,31,66);
    else if(shot->minute>980 || shot->minute<490)setRGB0(draw+frame,226,139,124);
}
static void trailer_card(int frame){
    if(trailer_time<3500 && trailer_time>=120)return;
    DrawSync(0);
    RECT area=draw[frame].clip;
    while (!(GPU_GP1 & (1u<<26))) {}
    GPU_GP0=0x02120709;GPU_GP0=(area.y<<16)|area.x;GPU_GP0=(area.h<<16)|area.w;
    if(trailer_time>=3500){
        // Use one short aligned DMA row at a time to keep the cinematic within PS1 RAM.
        static const unsigned short palette[]={0x0821,0x7fff,0x5d9e,0x734a};
        unsigned short row[256] __attribute__((aligned(4)));
        area.x+=32;area.y+=40;area.w=256;area.h=1;
        _Static_assert(TITLE_RUN_BYTES<=sizeof(preview_buffer),"title scratch size");
        if(!inflate_arrival((unsigned char *)preview_buffer,TITLE_RUN_BYTES,title_packed,sizeof(title_packed)))return;
        const unsigned char *next=(const unsigned char *)preview_buffer;
        int left=0,ink=0;
        for(int y=0;y<160;y++,area.y++){
            for(int x=0;x<256;x++){
                if(!left){ink=*next&3;left=1+(*next++>>2);}
                row[x]=palette[ink];left--;
            }
            LoadImage(&area,(unsigned int*)row);DrawSync(0);
        }
    }
}

// Four SPU voices play a new electric-piano progression and a fifth takes the melody.
static void trailer_music(void){
    static const unsigned char wave[32] __attribute__((aligned(4)))={
        0,4,0x10,0x32,0x54,0x65,0x76,0x77,0x67,0x66,0x56,0x45,0x34,0x23,0x12,0x01,
        0,3,0xf0,0xde,0xbc,0xab,0x9a,0x99,0xa9,0xaa,0xba,0xcb,0xdc,0xed,0xfe,0x0f
    };
    static const short chords[][4]={{147,220,349,440},{117,175,294,392},{131,196,330,392},{110,165,262,330}};
    static const short melody[]={523,0,494,440,0,392,440,0,349,392,0,440,330,294,0,392};
    static int last=-1,ready;
    if(!ready){
        SpuSetTransferStartAddr(RADIO_BASE);SpuWrite((const uint32_t *)wave,sizeof(wave));SpuIsTransferCompleted(SPU_TRANSFER_WAIT);ready=1;
    }
    int beat=trailer_time/24, bar=(beat/8)%4;
    if(beat!=last){
        for(int i=0;i<4;i++)play_sound(19+i,RADIO_BASE,chords[bar][i]*56,0x740);
        int note=melody[beat%16];
        if(note && trailer_time>620)play_sound(23,RADIO_BASE,note*56,0xb00);
        else SpuSetKey(0,1u<<23);
        last=beat;
    }
    int fade=bound(3900-trailer_time,0,90);
    for(int i=0;i<5;i++){
        int vol=(i==4?0xb00:0x740)*(36-trailer_time%24)/36*fade/90;
        SpuSetVoiceVolume(19+i,vol*(i%2?3:4)/4,vol*(i%2?4:3)/4);
    }
}

static void trailer_sky(void){
    static POLY_G4 sky;
    static POLY_G4 water;
    int dusk=shot->minute>980 || shot->minute<490;
    int dark=shot->minute>=1170;
    int horizon=bound(110-170*pitch_s/pitch_c,0,240);
    uint32_t *back=order+ORDER_SIZE-1;
    if(shot->subject==BOAT){
        // Distant wavelets stay close to the horizon. Foreground streaks
        // spread with depth and drift as the camera tracks the Rio.
        for(int i=0;i<54 && used<packet_limit;i++){
            TILE *glint=(TILE *)(packets+used++);
            int layer=1+(i*31%114);
            int y=horizon+1+layer*layer*(238-horizon)/(114*114);
            int x=(i*83+trailer_local*layer/256)%352-16;
            int warm=dusk && abs(x-(225-50*trailer_local/trailer_length))<12+layer/4;
            setTile(glint);setXY0(glint,x,y);setWH(glint,2+layer/12,1+layer/96);
            setRGB0(glint,warm?209:65,warm?159:137,warm?120:150);
            addPrim(back,glint);
        }
        setPolyG4(&water);setXY4(&water,0,horizon,320,horizon,0,240,320,240);
        setRGB0(&water,dusk?135:109,dusk?139:176,dusk?158:191);
        setRGB1(&water,water.r0,water.g0,water.b0);
        setRGB2(&water,26,88,111);setRGB3(&water,26,88,111);addPrim(back,&water);
    }
    if(dusk && !dark){
        int x=225-50*trailer_local/trailer_length,y=shot==trailer_shots?65:horizon-33;
        for(int i=0;i<24 && used<packet_limit;i++){
            POLY_F3 *f=(POLY_F3 *)(packets+used++);
            int a=i*4096/24,b=(i+1)*4096/24;
            setPolyF3(f);setRGB0(f,255,226,155);
            setXY3(f,x,y,x+(icos(a)*21>>12),y+(isin(a)*21>>12),x+(icos(b)*21>>12),y+(isin(b)*21>>12));
            addPrim(back,f);
        }
    }
    int bottom=shot->subject==BOAT?horizon:240;
    setPolyG4(&sky);setXY4(&sky,0,0,320,0,0,bottom,320,bottom);
    int top=dark?0x321b30:dusk?0x81588a:0xb47950;
    int low=dark?0x705948:dusk?0x85bfdc:0xf7d8ac;
    if(shot->subject==BOAT){
        top=dusk?0x8f646c:0xc28c5a;
        low=dusk?0xa3c2f5:0xe8ddc5;
    }
    if(trailer_time>=3080 && trailer_time<3260){
        top=trailer_time<3170?0x9f169e:0xb69e15;
        low=trailer_time<3170?0x916ded:0xeddf5a;
    }
    setRGB0(&sky,top&255,top>>8&255,top>>16);setRGB1(&sky,sky.r0,sky.g0,sky.b0);
    setRGB2(&sky,low&255,low>>8&255,low>>16);setRGB3(&sky,sky.r2,sky.g2,sky.b2);
    addPrim(back,&sky);
}
