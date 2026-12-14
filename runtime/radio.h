#include "radio_stream.h"
static CdlFILE radio_file;
static int radio_available,radio_banner_until;
static POLY_FT4 radio_logo;
enum { RADIO_BASE=0x50000, RADIO_VOICE=8, RADIO_BYTES=16384, RADIO_SLOTS=4,
       RADIO_STEP=4096, RADIO_STEPS=RADIO_BYTES/RADIO_STEP };
// On-foot animation reads and driving radio refills share the CD staging buffer.
#define radio_input preview_buffer
_Static_assert(sizeof(preview_buffer)>=RADIO_BYTES,"radio staging capacity");
static int radio_position[COUNT(stations)];
static int playing_station=-1,radio_reading,radio_next,radio_origin;
static volatile int radio_steps,radio_uploaded,radio_running;
static void radio_irq(void){
    SPU_CTRL &= ~(1<<6);
    if(!radio_running)return;
    radio_steps++;
    if(radio_steps/RADIO_STEPS>=radio_uploaded){
        SpuSetKey(0,1u<<RADIO_VOICE);
        radio_running=0;
        run.radio_underruns++;
        return;
    }
    run.radio_chunks++;
    SpuSetIRQAddr(RADIO_BASE+((radio_steps+1)%(RADIO_SLOTS*RADIO_STEPS))*RADIO_STEP);
    SPU_CTRL |= 1<<6;
}
static int radio_needs_read(void){
    return playing_station>=0 && radio_uploaded-radio_steps/RADIO_STEPS<RADIO_SLOTS;
}
// Reserve the drive for one short refill. Existing world reads finish normally.
static int select_data_location(const char *asset,const CdlLOC *pos){
    if(radio_reading || (!run.on_foot && !map_open && radio_needs_read() && strcmp(asset,"CITY.BIN")))return 0;
    diag_location(asset,pos);
    int ok=CdControl(CdlSetloc,pos,0);
    if (!ok) diag_cd_error();
    return ok;
}
static void radio_stop(void){
    SPU_CTRL &= ~(1<<6);
    radio_running=0;
    SpuSetKey(0,1u<<RADIO_VOICE);
    if(playing_station>=0){
        int sectors=stations[playing_station].sectors;
        radio_position[playing_station]=(radio_origin+radio_steps*(RADIO_STEP/2048))%sectors;
        radio_position[playing_station]&=~(RADIO_BYTES/2048-1);
    }
    playing_station=-1;
}
static void radio_tick(int edge,int map,int urgent_ground){
    int now=VSync(-1);
    if(!run.on_foot && !map && (edge&(PAD_UP|PAD_DOWN))){
        run.radio=(run.radio+((edge&PAD_UP)?1:COUNT(stations)))%(COUNT(stations)+1);
        radio_banner_until=now+240;
    }
    int station=radio_available && !run.on_foot?run.radio-1:-1;
    if(playing_station>=0 && (station!=playing_station || (!radio_running && radio_steps)))radio_stop();
    if(radio_reading){
        int left=diag_sync(1,0);
        if(left>0)return;
        radio_reading=0;
        if(left==0 && playing_station>=0){
            int slot=radio_uploaded%RADIO_SLOTS;
            uint8_t *block=(uint8_t*)radio_input;
            if(slot==0)block[1]=4;
            if(slot==RADIO_SLOTS-1)block[RADIO_BYTES-15]=3;
            SpuSetTransferStartAddr(RADIO_BASE+slot*RADIO_BYTES);
            SpuWrite(radio_input,RADIO_BYTES);
            SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
            radio_uploaded++;
            radio_next=(radio_next+RADIO_BYTES/2048)%stations[station].sectors;
            if(!radio_running && radio_uploaded==2){
                radio_running=1;
                SpuSetIRQAddr(RADIO_BASE+RADIO_STEP);
                play_sound(RADIO_VOICE,RADIO_BASE,18900,0x2400);
                SPU_CTRL |= 1<<6;
            }
        }
    }
    if(station<0)return;
    if(playing_station<0){
        playing_station=station;
        radio_origin=radio_next=radio_position[station];
        radio_steps=radio_uploaded=0;
    }
    // Yield after the active refill so a tyre waiting at a cell boundary
    // can acquire the drive on the next update.
    if(urgent_ground || !radio_needs_read() || roster_reading || building_reading || loading_slot>=0 || arrival_requested>=0 ||
       run.stream==NORTH_READING || requested_action>=0 || clip_open)return;
    CdlLOC pos;
    CdIntToPos(CdPosToInt(&radio_file.pos)+stations[station].sector+radio_next,&pos);
    diag_location("RADIO.BIN",&pos);
    if(CdControl(CdlSetloc,&pos,0) && diag_read(RADIO_BYTES/2048,radio_input,CdlModeSpeed,1)){
        radio_reading=1;action=loaded_clip=cached_action=-1;
    }
}
