// Use a named, single-block PS1 memory-card file. Sector 0 holds the title,
// sectors 1-3 hold the icon area. Alternate records keep the last valid save.
#define CARD_FILE "bu00:BASLUS-VCPS100001"
struct SaveRecord {
    unsigned version,generation;
    int x,y,z,heading,health,money,story_step;
    int on_foot,player_x,player_y,player_heading,foot_z,model,clock,weapon,guns,ammo[3],clips[3];
    unsigned reserved[7],checksum;
};
_Static_assert(sizeof(struct SaveRecord)==128,"Memory card sector size");

static unsigned save_checksum(const struct SaveRecord *record){
    const unsigned char *data=(const unsigned char*)record;
    unsigned sum=2166136261u;
    for(unsigned i=0;i<sizeof(*record)-4;i++)sum=(sum^data[i])*16777619u;
    return sum;
}
static int read_save(int fd,struct SaveRecord *latest){
    struct SaveRecord candidate;
    int slot=-1;
    for(int i=0;i<2;i++){
        if(lseek(fd,512+128*i,0)<0 || read(fd,&candidate,128)!=128)continue;
        if(candidate.version!=1 || candidate.checksum!=save_checksum(&candidate) ||
           !candidate.generation || candidate.story_step<0 || candidate.story_step>(int)COUNT(mission_stops)+1)continue;
        if(slot<0 || candidate.generation>latest->generation){*latest=candidate;slot=i;}
    }
    return slot;
}
static int save_game(void){
    int fd=open(CARD_FILE,3);
    if(fd<0){
        fd=open(CARD_FILE,0x10200); // create one 8 KiB block
        if(fd<0)return 0;
        close(fd);fd=open(CARD_FILE,3);
        if(fd<0)return 0;
        unsigned char header[512]={ 'S','C',0x11,1 };
        memcpy(header+4,"Vice City PS1",13);
        header[98]=0x1f;header[99]=0x7c;
        memset(header+128,0x11,128);
        if(write(fd,header,sizeof(header))!=sizeof(header)){close(fd);return 0;}
    }
    struct SaveRecord record={0};
    int slot=read_save(fd,&record);
    record.version=1;record.generation++;
    record.story_step=run.story_step;record.health=run.health;record.money=run.money;
    record.x=run.x;record.y=run.y;record.z=chassis_height-40;record.heading=run.heading;
    record.on_foot=run.on_foot;record.player_x=run.player_x;record.player_y=run.player_y;
    record.player_heading=run.player_heading;record.foot_z=foot_height;record.model=roster_id;
    record.clock=minute_of_day;record.weapon=run.weapon;record.guns=owned_guns;
    memcpy(record.ammo,total_ammo,sizeof(record.ammo));memcpy(record.clips,clip_ammo,sizeof(record.clips));
    record.reserved[0]=1|(run.safehouses_owned<<1);record.reserved[1]=run.story_suit;record.reserved[2]=run.story_passenger;
    record.reserved[3]=run.passenger_x;record.reserved[4]=run.passenger_y;record.reserved[5]=run.passenger_z;
    record.reserved[6]=run.lance_car==run.vehicle_model;
    record.checksum=save_checksum(&record);
    int ok=lseek(fd,slot==0?640:512,0)>=0 && write(fd,&record,128)==128;
    close(fd);
    if(ok)run.save_generation++;
    return ok;
}
static int load_game(struct SaveRecord *record){
    int fd=open(CARD_FILE,1);
    if(fd<0)return 0;
    int slot=read_save(fd,record);close(fd);
    return slot>=0;
}
static void restore_game(struct SaveRecord record){
    run.safehouses_owned=(record.reserved[0]>>1)&127;
    run.story_suit=record.reserved[0]?record.reserved[1]:record.story_step>=5;
    run.story_passenger=record.reserved[0]?record.reserved[2]:record.story_step==6?1:0;
    run.passenger_x=record.reserved[0]?(int)record.reserved[3]:mission_stops[4].x+2*UNIT;
    run.passenger_y=record.reserved[0]?(int)record.reserved[4]:mission_stops[4].y;
    run.passenger_z=record.reserved[0]?(int)record.reserved[5]:mission_stops[4].z;
    if(run.story_passenger==3)run.story_passenger=0;
    if((record.story_step==13 || record.story_step==14) && !record.reserved[6]){
        record.story_step=12;run.story_passenger=0;
    }
    if(record.story_step==26 || record.story_step==30)record.story_step--;
    if(record.story_step==27)report_crime(101);
    if(record.story_step==12)run.lance_car=-1;
    if(record.story_step==13 || record.story_step==14)run.lance_car=run.vehicle_model;
    run.story_step=record.story_step;run.money=record.money;run.health=record.health;
    run.x=record.x;run.y=record.y;run.heading=record.heading;
    chassis_height=record.z+40;suspension_ready=0;
    run.on_foot=record.on_foot;run.player_x=record.player_x;run.player_y=record.player_y;
    run.player_heading=record.player_heading;foot_height=record.foot_z;
    if(record.model>=0 && (unsigned)record.model<COUNT(car_index))roster_requested=record.model;
    minute_of_day=record.clock;run.weapon=record.weapon;owned_guns=record.guns;
    memcpy(total_ammo,record.ammo,sizeof(record.ammo));memcpy(clip_ammo,record.clips,sizeof(record.clips));
}
static void title_menu(struct SaveRecord *record){
    diag_step(0,"TITLE CARD INIT");
    InitCARD(1);StartCARD();_bu_init();ChangeClearPAD(0);
    const char *items[]={"NEW GAME","FREE ROAM","LOAD GAME"};
    run.title_active=1;
    int previous=read_buttons();
    while(run.title_active){
        diag_step(0,"TITLE MENU");
        int buttons=read_buttons(),edge=buttons&~previous;previous=buttons;
        if(edge&(PAD_UP|PAD_DOWN)){
            run.title_row=(run.title_row+((edge&PAD_UP)?2:1))%3;run.card_result=0;
        }
        if(edge&(PAD_CROSS|PAD_START)){
            if(run.title_row!=2){run.story_step=run.title_row==0;run.title_active=0;}
            else if(load_game(record))run.title_active=0;
            else run.card_result=-1;
        }
        DrawSync(0);ClearOTagR(order,ORDER_SIZE);
        void *next=FntSort(order,hud_packets,80,48,"VICE CITY");
        for(int i=0;i<3;i++){
            next=FntSort(order,next,88,97+18*i,items[i]);
            if(i==run.title_row)next=FntSort(order,next,72,97+18*i,">");
        }
        FntSort(order,next,28,192,run.card_result<0?"NO VALID SAVE ON CARD 1":"D-PAD SELECT   CROSS CONFIRM");
        setRGB0(draw+boot_front,25,25,54);
        PutDrawEnv(draw+boot_front);DrawOTag(order+ORDER_SIZE-1);DrawSync(0);VSync(0);
        boot_front^=1;PutDispEnv(display+boot_front);
    }
    run.card_result=0;
}
