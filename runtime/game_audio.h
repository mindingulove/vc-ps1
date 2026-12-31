#include <psxspu.h>
#include "sounds.h"

static void play_sound(int channel,int address,int rate,int volume){
    SpuSetKey(0,1u<<channel);
    SpuSetVoiceVolume(channel,volume,volume);
    SpuSetVoicePitch(channel,getSPUSampleRate(rate));
    SpuSetVoiceStartAddr(channel,address);
    SPU_CH_ADSR1(channel)=0x00ff;
    SPU_CH_ADSR2(channel)=0;
    SpuSetKey(1,1u<<channel);
}
#include "vehicle_audio.h"
static int road_volume[2],road_pitch[2];
static int responder_pitch[2],responder_volume[2];
static int police_volume,medical_volume,player_siren,siren_owner=-1;
static void motor_voice(int voice,int sample,int volume,int pitch){
    static int playing[24]; // Sample index plus one, zero while silent.
    if(!volume){
        if(playing[voice])SpuSetKey(0,1u<<voice);
        playing[voice]=0;
        return;
    }
    const struct EngineSample *s=vehicle_samples+sample;
    int rate=s->rate*pitch/256;
    if(playing[voice]!=sample+1){
        play_sound(voice,s->address,rate,volume);
        playing[voice]=sample+1;
    }else{
        SpuSetVoicePitch(voice,getSPUSampleRate(rate));
        SpuSetVoiceVolume(voice,volume,volume);
    }
}
static int emergency_vehicle(int id){return id==25 || id==15 || id==6;}
static void sound_init(void){
    CdlFILE file;
    enum { sectors = (SOUND_BYTES + 2047) / 2048 };
    _Static_assert(sectors * 2048 <= sizeof(command_arena), "Sound bank exceeds startup buffer");
    if (!CdSearchFile(&file, "\\SOUNDS.BIN;1") || file.size != SOUND_BYTES ||
        !select_data_location("SOUNDS.BIN",&file.pos) || !diag_read(sectors, command_arena.cd_words, CdlModeSpeed, 3) ||
        diag_sync(0, 0) != 0) boot_error("ERROR SOUNDS.BIN");
    SpuInit();
    SpuSetTransferMode(SPU_TRANSFER_BY_DMA);
    SpuSetTransferStartAddr(0x1040);
    SpuWrite(command_arena.cd_words,SOUND_BYTES);
    SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
    SpuSetCommonMasterVolume(0x3fff,0x3fff);
    play_sound(0,SND_ENGINE,0x1500);
}
static int tyres_skidding(void){
    return !run.on_foot && run.grounded>=2 && abs(run.speed)>12 &&
           ((run.buttons&PAD_R1) || run.sliding_wheels);
}
static int grass_skid_wheels(void);
static void vehicle_audio(int buttons,int edge,int paused){
    static int hits,horn,last_gear,throttle,started,cruising;
    int driving=!run.on_foot && !paused && engine_hp[run.vehicle_model];
    int speed=abs(run.speed);
    int skid_volume=!paused && tyres_skidding()?bound(speed*68,0x380,0x1200):0;
    int grass_volume=skid_volume?skid_volume*grass_skid_wheels()/4:0;
    motor_voice(18,LOOSE_SKID_SAMPLE,grass_volume,bound(145+speed/2,145,195));
    motor_voice(16,SKID_SAMPLE,skid_volume-grass_volume,
                bound(175+speed/2,175,218));
    int gas=driving && (buttons&PAD_CROSS);
    int id=roster_ids[run.vehicle_model];
    if(id<0 && run.vehicle_model)id=handling_id(run.vehicle_model);
    // A quiet octave-up layer follows reverse road speed. Both voices read
    // the same loop in SPU RAM, so changing gear needs no CD transfer.
    int backing=driving && run.speed< -1;
    int whine=backing?bound((speed-1)*65,0,0xb00):0;
    motor_voice(17,vehicle_sample_ids[id>=0?id:10],whine,395+bound(speed,0,50)*5);
    int emergency=emergency_vehicle(id);
    if(!driving || id!=siren_owner)player_siren=0;
    if(driving && emergency && !(buttons&PAD_L2) && (edge&PAD_L3))player_siren=!player_siren;
    siren_owner=id;
    int pv=paused?0:police_volume, av=paused?0:medical_volume;
    for(int i=0;i<2;i++)
        motor_voice(14+i,vehicle_sample_ids[handling_id(traffic_models[i])],paused?0:road_volume[i],road_pitch[i]);
    motor_voice(10,vehicle_sample_ids[25],paused?0:responder_volume[0],responder_pitch[0]);
    motor_voice(11,vehicle_sample_ids[15],paused?0:responder_volume[1],responder_pitch[1]);
    motor_voice(9,POLICE_SAMPLE,player_siren && id!=15?0x2700:pv,256);
    motor_voice(12,AMBULANCE_SAMPLE,player_siren && id==15?0x2700:av,256);
    motor_voice(13,vehicle_sample_ids[id>=0?id:10],driving && id>=0?(gas?0x2200:0x1700):0,
                150+abs(run.speed)*5/(run.gear>0?run.gear:1)+(gas?60:0));
    int now=VSync(-1);
    if(id>=0){gas=0;SpuSetKey(0,(1u<<5)|(1u<<6));}
    if(gas && (!throttle || run.gear!=last_gear)){
        play_sound(5,SND_ACCEL,0x2100);started=now;cruising=0;
    }else if(gas && !cruising && now-started>=205){
        play_sound(5,SND_CRUISE,0x2000);cruising=1;
    }else if(!gas && throttle){
        SpuSetKey(0,1u<<5);
        if(driving && id<0 && abs(run.speed)>5)play_sound(6,SND_LIFT,0x1900);
    }
    if(!driving)SpuSetKey(0,(1u<<5)|(1u<<6));
    if(gas)SpuSetKey(0,1u<<6);
    int idle_volume=!driving || id>=0?0:gas?0x480:0x1500;
    SpuSetVoiceVolume(0,idle_volume,idle_volume);
    SpuSetVoicePitch(0,2045+abs(run.speed)*4);
    last_gear=run.gear;throttle=gas;
    if(driving && !emergency && (edge&PAD_L3)){play_sound(1,SND_HORN,0x2800);horn=1;}
    if(horn && (!driving || !(buttons&PAD_L3))){SpuSetKey(0,2);horn=0;}
    if(hits!=run.hits){play_sound(3,SND_BUMP,0x3000);hits=run.hits;}
}
