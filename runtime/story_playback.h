// Two half-second CD buffers share the draw arena while gameplay is paused.
#include "story_movies.h"
static CdlFILE movie_file;
static unsigned movie_queue;
static int suit_loaded;
enum { MOVIE_FRAME_BYTES=8192, MOVIE_CHUNK=4*MOVIE_FRAME_BYTES, MOVIE_AUDIO_OFFSET=256+128*80*5/8, MOVIE_AUDIO=1344 };
_Static_assert(sizeof(command_arena)>=2*MOVIE_CHUNK+256*160*2,"Movie workspace");

static int movie_chunk(int sector,int slot){
    unsigned char *chunk=(unsigned char*)&command_arena+slot*MOVIE_CHUNK;
    CdlLOC pos;
    CdIntToPos(CdPosToInt(&movie_file.pos)+sector,&pos);
    if(!select_data_location("STORY.BIN",&pos) || !diag_read(16,(uint32_t*)chunk,CdlModeSpeed,3) ||
       diag_sync(0,0)!=0)return 0;
    unsigned char *staging=(unsigned char*)command_arena.cd_words+2*MOVIE_CHUNK;
    for(int i=0;i<4;i++){
        unsigned char *audio=chunk+i*MOVIE_FRAME_BYTES+MOVIE_AUDIO_OFFSET;
        if(!slot && !i)audio[1]=4;
        if(slot && i==3)audio[MOVIE_AUDIO-15]=3;
        memcpy(staging+i*MOVIE_AUDIO,audio,MOVIE_AUDIO);
    }
    SpuSetTransferStartAddr(RADIO_BASE+slot*4*MOVIE_AUDIO);
    SpuWrite((uint32_t*)staging,4*MOVIE_AUDIO);
    while(DMA_CHCR(DMA_SPU)&(1u<<24)){}
    SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
    return 1;
}

static void play_story_movies(int *front){
    DrawSync(0);
    diag_sync(0,0);
    finish_building_read();
    if(loading_slot>=0)city_tick(1,run.x,run.y,run.heading,0,-1);
    radio_stop();radio_reading=0;
    if(run.story_suit && !suit_loaded){
        CdlLOC pos;CdIntToPos(CdPosToInt(&movie_file.pos)+movie_file.size/2048-4,&pos);
        if(!select_data_location("STORY.BIN",&pos) || !diag_read(4,command_arena.cd_words,CdlModeSpeed,3) ||
           diag_sync(0,0)!=0)boot_error("ERROR STORY SUIT READ");
        RECT dest=suit_destination;
        LoadImage(&dest,command_arena.cd_words);DrawSync(0);suit_loaded=1;
    }
    short volumes[24][2];
    for(int voice=0;voice<24;voice++){
        volumes[voice][0]=SPU_CH_VOL_L(voice);volumes[voice][1]=SPU_CH_VOL_R(voice);
        if(voice!=RADIO_VOICE)SpuSetVoiceVolume(voice,0,0);
    }
    int previous=read_buttons();
    int hz=GetVideoMode()==MODE_PAL?50:60;
    for(unsigned id=0;id<COUNT(movies);id++){
        if(!(movie_queue&(1u<<id)))continue;
        int sector=movies[id].sector,count=movies[id].frames;
        if(!movie_chunk(sector,0) || (count>4 && !movie_chunk(sector+16,1)))boot_error("ERROR STORY.BIN READ");
        run.story_movie_frame=0;run.story_movie=id+1;
        int start=VSync(-1);
        play_sound(RADIO_VOICE,RADIO_BASE,18816,0x3000);
        for(int i=0;i<count;i++){
            unsigned char *src=(unsigned char*)&command_arena+(i%8)*MOVIE_FRAME_BYTES;
            uint16_t *palette=(uint16_t*)src;
            uint32_t *dst=command_arena.cd_words+2*MOVIE_CHUNK/4;
            for(int y=0;y<80;y++){
                const unsigned char *row=src+256+y*80;
                const uint16_t *colors=palette+32*(y/20);
                for(int x=0;x<128;x++){
                    int bit=x*5,byte=bit>>3;
                    unsigned pair=row[byte]|((unsigned)row[byte+1]<<8);
                    unsigned pixel=colors[(pair>>(bit&7))&31];
                    dst[256*y+x]=dst[256*y+128+x]=pixel|(pixel<<16);
                }
            }
            int back=*front^1;
            RECT window={32,display[back].disp.y+40,256,160};
            if(i<2){DRAWENV black=draw[*front];setRGB0(&black,0,0,0);PutDrawEnv(&black);DrawSync(0);}
            LoadImage(&window,dst);DrawSync(0);
            while(VSync(-1)<start+i*hz/8)VSync(0);
            PutDispEnv(display+back);*front=back;
            visible_y=display[back].disp.y;diag_step(30,"STORY PLAYBACK");
            run.story_movie_frame=i+1;
            int buttons=read_buttons(),skip=buttons&~previous&(PAD_START|PAD_CROSS);
            previous=buttons;
            if(skip)break;
            if(i>=4 && !(i%4) && i+4<count && !movie_chunk(sector+(i+4)*4,((i+4)/4)&1))boot_error("ERROR STORY.BIN READ");
            if(i+1==count)while(VSync(-1)<start+count*hz/8)VSync(0);
        }
        SpuSetKey(0,1u<<RADIO_VOICE);
    }
    for(int voice=0;voice<24;voice++)
        if(voice!=RADIO_VOICE)SpuSetVoiceVolume(voice,volumes[voice][0],volumes[voice][1]);
    movie_queue=0;run.story_movie=run.story_movie_frame=0;
    foot_tick=VSync(-1);run.frames+=2;
}
