// Two half-second CD buffers share the draw arena while gameplay is paused.
#include "story_movies.h"
#include <psxpress.h>
static CdlFILE movie_file;
static unsigned movie_queue;
static int suit_loaded;
enum { MOVIE_FRAME_BYTES=8192, MOVIE_CHUNK=4*MOVIE_FRAME_BYTES, MOVIE_AUDIO_OFFSET=8192-1344, MOVIE_AUDIO=1344 };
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

// Each setup command takes exactly 32 parameter words. Wait for both the
// input channel and the decoder before issuing the next command.
static int movie_table(uint32_t command,const void *table,int use_dma){
    unsigned start=VSync(-1);
    MDEC0=command;
    if(use_dma){
        DecDCTinRaw((const uint32_t *)table,32);
        while(DMA_CHCR(DMA_MDEC_IN)&(1u<<24)){
            if((unsigned)VSync(-1)-start>=8)return 0;
        }
    }else{
        // A table command stays busy until all its parameters arrive. A
        // backend that only accepts parameters via DMA needs the other path.
        while(!(MDEC1&(1u<<29))){
            if((unsigned)VSync(-1)-start>=2)return 0;
        }
        for(int i=0;i<32;i++){
            while(MDEC1&(1u<<30)){
                if((unsigned)VSync(-1)-start>=8)return 0;
            }
            uint32_t word;
            __builtin_memcpy(&word,(const unsigned char *)table+4*i,4);
            MDEC0=word;
        }
    }
    return DecDCTinSync(0)==0;
}

static int init_movie_decoder(void){
    // Standard PlayStation inverse DCT scale matrix in signed Q14.
    static const short scale[8][8] __attribute__((aligned(4)))={
        {23170,23170,23170,23170,23170,23170,23170,23170},
        {32138,27245,18204,6392,-6392,-18204,-27245,-32138},
        {30273,12539,-12539,-30273,-30273,-12539,12539,30273},
        {27245,-6392,-32138,-18204,18204,32138,6392,-27245},
        {23170,-23170,-23170,23170,23170,-23170,-23170,23170},
        {18204,-32138,6392,27245,-27245,-6392,32138,-18204},
        {12539,-30273,30273,-12539,-12539,30273,-30273,12539},
        {6392,-18204,27245,-32138,32138,-27245,18204,-6392}
    };
    static const unsigned char quant[128] __attribute__((aligned(4)))={
#define MOVIE_Q 2,16,16,19,16,19,22,22,22,22,22,22,26,24,26,27,27,27,26,26,26,26,27,27,27,29,29,29,34,34,34,29,29,29,27,27,29,29,32,32,34,34,37,38,37,35,35,34,35,38,38,40,40,40,48,48,46,46,56,56,58,69,69,83
        MOVIE_Q,MOVIE_Q
#undef MOVIE_Q
    };
    for(int use_dma=0;use_dma<=1;use_dma++){
        diag_step(use_dma?34:31,use_dma?"MOVIE TABLE DMA":"MOVIE TABLE CPU");
        DecDCTReset(1); // Reset hardware only. Submit the two tables ourselves.
        if(movie_table(0x60000000,scale,use_dma) && movie_table(0x40000001,quant,use_dma))return 1;
    }
    return 0;
}

static int play_movie(unsigned id,int *front){
    int sector=movies[id].sector,count=movies[id].frames;
    diag_step(32,"STORY MOVIE READ");
    if(!movie_chunk(sector,0) || (count>4 && !movie_chunk(sector+16,1)))boot_error("ERROR STORY.BIN READ");
    run.story_movie_frame=0;run.story_movie=id+1;
    int previous=read_buttons();
    int hz=GetVideoMode()==MODE_PAL?50:60;
    int start=VSync(-1);
    play_sound(RADIO_VOICE,RADIO_BASE,18816,0x3000);
    for(int i=0;i<count;i++){
        unsigned char *src=(unsigned char*)&command_arena+(i%8)*MOVIE_FRAME_BYTES;
        uint32_t *picture=command_arena.cd_words+2*MOVIE_CHUNK/4;
        uint32_t header=*(const uint32_t *)src;
        unsigned words=header&65535,format=header>>16;
        if(!words || (words&31))boot_error("ERROR STORY FRAME");
        const uint32_t *input=(const uint32_t *)src;
        if(format==0x3815){
            unsigned bytes=((const uint16_t *)src)[2];
            uint32_t *raw=picture+128*160/2;
            if(words>8192 || bytes>MOVIE_AUDIO_OFFSET-8 ||
               !inflate_arrival((unsigned char *)(raw+1),words*4,src+8,bytes))
                boot_error("ERROR MOVIE DATA");
            raw[0]=words;input=raw;
        }else if(format!=0x3800 || words>(MOVIE_AUDIO_OFFSET-4)/4)boot_error("ERROR MOVIE FORMAT");
        int back=*front^1;
        if(i<2){DRAWENV black=draw[*front];setRGB0(&black,0,0,0);PutDrawEnv(&black);DrawSync(0);}
        DecDCTin(input,DECDCT_MODE_16BPP);
        for(int half=0;half<256;half+=128){
            DecDCTout(picture,128*160/2);
            if(DecDCToutSync(0)<0)return 0;
            for(int x=0;x<128;x+=16){
                RECT window={32+half+x,display[back].disp.y+40,16,160};
                LoadImage(&window,picture+x*160/2);DrawSync(0);
            }
        }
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
    return 1;
}

// If a decoder fault persists, the player can restart this cutscene or
// continue the mission. Completed movies in the queue stay completed.
static int retry_movie(int *front){
    boot_front=*front;
    boot_page("MOVIE DECODER TIMEOUT\nX RETRY   START SKIP",0);
    *front=boot_front;
    int previous=read_buttons();
    for(;;){
        diag_step(33,"MOVIE RETRY OR SKIP");
        VSync(0);
        int buttons=read_buttons(),edge=buttons&~previous;
        if(edge&(PAD_CROSS|PAD_START))return (edge&PAD_CROSS)!=0;
        previous=buttons;
    }
}

static void play_story_movies(int *front){
    DrawSync(0);
    diag_sync(0,0);
    finish_building_read(0);
    if(loading_slot>=0)city_tick(1,run.x,run.y,run.heading,0,-1);
    radio_stop();radio_reading=0;
    if(run.story_suit && suit_loaded!=run.story_suit){
        CdlLOC pos;CdIntToPos(CdPosToInt(&movie_file.pos)+movie_file.size/2048-(run.story_suit==2?4:8),&pos);
        if(!select_data_location("STORY.BIN",&pos) || !diag_read(4,command_arena.cd_words,CdlModeSpeed,3) ||
           diag_sync(0,0)!=0)boot_error("ERROR STORY SUIT READ");
        RECT dest=suit_destination;
        LoadImage(&dest,command_arena.cd_words);DrawSync(0);suit_loaded=run.story_suit;
    }
    if(movie_queue){
        short volumes[24][2];
        for(int voice=0;voice<24;voice++){
            volumes[voice][0]=SPU_CH_VOL_L(voice);volumes[voice][1]=SPU_CH_VOL_R(voice);
            if(voice!=RADIO_VOICE)SpuSetVoiceVolume(voice,0,0);
        }
        while(movie_queue){
            int ready=init_movie_decoder();
            for(unsigned id=0;ready && id<COUNT(movies);id++){
                if(!(movie_queue&(1u<<id)))continue;
                ready=play_movie(id,front);
                SpuSetKey(0,1u<<RADIO_VOICE);
                if(ready)movie_queue&=~(1u<<id);
            }
            if(ready)break;
            DecDCTReset(1);
            if(!retry_movie(front))break;
        }
        for(int voice=0;voice<24;voice++)
            if(voice!=RADIO_VOICE)SpuSetVoiceVolume(voice,volumes[voice][0],volumes[voice][1]);
    }
    movie_queue=0;run.story_movie=run.story_movie_frame=0;
    foot_tick=VSync(-1);run.frames+=2;
}
