/* Fatal report path must work inside a BIOS event or a VBlank callback.
 * It uses the font in main RAM and programmed GPU I/O, never SDK queues. */
#include <hwregs_c.h>
#include <psxcd.h>

static struct {
    volatile unsigned age, step, history, previous, stack, gpu, dma;
    volatile int lba, count, result, errors, failed_lba;
    const char *volatile asset;
    const char *volatile failed_asset;
    const char *volatile operation;
    volatile int reporting;
} diag;
static const uint8_t *report_font;
static unsigned report_font_stride;
static const char *const drive_steps[] = {
    "MEMORY ACCOUNTING","WORLD STREAM","ROSTER AND CITY","INPUT AND RADIO",
    "ORDER TABLE AND INPUT","PHYSICS AND CAMERA","CAR AND RESIDENT WORLD",
    "TERRAIN AND POSTS","PLAYER AND FX","HUD","AUDIO AND VSYNC",
    "SUBMIT GPU LIST","WAIT GPU","PRESENT FRAME"
};

static void diag_step(unsigned step, const char *operation) {
    unsigned sp;
    __asm__ volatile("move %0,$sp" : "=r"(sp));
    diag.stack=sp;
    diag.previous=diag.history;
    diag.history=(diag.history<<8)|step;
    diag.step=step;
    diag.operation=operation;
    diag.age=0;
}

// The interrupt samples the active checkpoint even while the main thread is blocked.
static volatile uint8_t timing_samples[128];
static volatile unsigned timing_write;
static volatile int timing_enabled;
static int report_chord(int buttons) {
    const int chord=PAD_START|PAD_SELECT|PAD_L1|PAD_R1;
    return (buttons & chord)==chord;
}

static unsigned report_y;
static unsigned visible_y;

static void report_command(uint32_t command) {
    while (!(GPU_GP1 & (1u<<26))) {}
    GPU_GP0=command;
}

// Each line replaces a 304x8 rectangle. The debug TIM uses palette entry 15 for white.
static void report_line(int line, const char *s) {
    static char text[38];
    for (unsigned i=0;i<sizeof(text);i++) {
        char ch=*s ? *s++ : ' ';
        text[i]=ch>='a' && ch<='z' ? ch-'a'+'A' : ch;
    }
    report_command(0xa0000000);
    GPU_GP0=((report_y+12+line*12)<<16)|8;
    GPU_GP0=(8<<16)|304;
    for (unsigned y=0;y<8;y++) for (unsigned col=0;col<sizeof(text);col++) {
        unsigned glyph=(unsigned)(text[col]-'!');
        for (unsigned x=0;x<4;x++) {
            unsigned bits=glyph<64 ? report_font[((glyph/16)*8+y)*report_font_stride+(glyph%16)*4+x] : 0;
            while (!(GPU_GP1 & (1u<<28))) {} // Ready for a VRAM data word.
            GPU_GP0=((bits&15)==15 ? 0x7fff : 0) | ((bits>>4)==15 ? 0x7fff0000 : 0);
        }
    }
}
static void report_values(int line, const char *label, unsigned a, unsigned b) {
    static const char hex[]="0123456789ABCDEF";
    char text[39];
    unsigned n=0;
    while (*label && n<18) text[n++]=*label++;
    for (int field=0;field<2;field++) {
        unsigned v=field ? b : a;
        text[n++]=' ';
        for (int shift=28;shift>=0;shift-=4) text[n++]=hex[(v>>shift)&15];
    }
    text[n]=0;
    report_line(line,text);
}

static const char *sampled_phase(unsigned *hits,unsigned *samples) {
    unsigned counts[37]={0},total=0,hot=0;
    for(unsigned i=0;i<COUNT(timing_samples);i++){
        unsigned step=timing_samples[i];
        if(step && step<COUNT(counts)){counts[step]++;total++;}
    }
    for(unsigned i=1;i<COUNT(counts);i++)if(counts[i]>counts[hot])hot=i;
    const char *label="NO FRAME SAMPLES";
    if(hot>=11 && hot<=23)label=drive_steps[hot-10];
    if(hot==24)label="HORIZON";
    if(hot==25)label="GROUND";
    if(hot==26)label="FACADES";
    if(hot==28)label="PROPS";
    if(hot==35)label="STREET ACTORS";
    if(hot==36)label="DISPLAY WAIT";
    *hits=counts[hot];
    *samples=total;
    return label;
}

static __attribute__((noreturn)) void diag_report(const char *reason) {
    unsigned cause,pc,bad;
    __asm__ volatile("mfc0 %0,$13\n\tmfc0 %1,$14\n\tmfc0 %2,$8\n\tnop" :
                     "=r"(cause),"=r"(pc),"=r"(bad));
    IRQ_MASK=0;
    if (diag.reporting) for (;;) {}
    diag.reporting=1;
    diag.gpu=GPU_GP1;
    diag.dma=DMA_CHCR(2);
    DMA_CHCR(2)=0;
    GPU_GP1=0x04000000; // Disable GPU DMA, discard a partial command.
    GPU_GP1=0x01000000;
    report_y=visible_y ? 0 : 240;
    report_command(0xe6000000);
    report_command(0x02000000); GPU_GP0=report_y<<16; GPU_GP0=(240<<16)|320;
    report_line(0,"OCEAN DRIVE HARDWARE REPORT");
    report_line(1,reason);
    GPU_GP1=0x05000000 | (report_y<<10); // Reveal only after the heading and reason exist.
    GPU_GP1=0x03000000;
    report_line(2,diag.operation ? diag.operation : "STARTUP");
    report_values(3,"FRAME / STEP HEX",run.frames,diag.step);
    report_values(4,"PC / CAUSE",pc,cause);
    report_values(5,"BADADDR / MAIN SP",bad,diag.stack);
    report_values(6,"GPU / DMA2",diag.gpu,diag.dma);
    report_values(7,"TRACE / PREVIOUS",diag.history,diag.previous);
    report_line(8,diag.asset ? diag.asset : "NO CD REQUEST");
    report_values(9,"CD LBA / SECTORS",diag.lba,diag.count);
    report_values(10,"RESULT / ERRORS",diag.result,diag.errors);
    report_line(11,diag.failed_asset ? diag.failed_asset : "NO CD ERROR RECORDED");
    report_values(12,"FAIL LBA / PACKETS",diag.failed_lba,used);
    report_line(13,"BUILD " __DATE__ " " __TIME__);
    report_values(14,"WORLD X / Y",run.x,run.y);
    report_values(15,"CITY / BUILD PAGES",run.city_loads,run.building_pages);
    report_values(16,"HEAP / VRAM BYTES",run.heap_bytes,run.vram_bytes);
    unsigned hits,samples;
    const char *phase=sampled_phase(&hits,&samples);
    report_values(17,phase,hits,samples);
    report_line(18,"TAKE A PHOTO THEN RESET");
    for (;;) {}
}

// Scan out only complete frames. The CPU can build the next ordering table
// while the finished back buffer waits for vertical blank.
static volatile int pending_display_y=-1;
static unsigned presentation_tick;
static int read_buttons(void);
static volatile unsigned char preview_select_count,preview_play_count,fire_press_count;
static void diag_vblank(void) {
    // Preserve short button presses between gameplay frames.
    static unsigned short previous;
    unsigned short held=read_buttons(),pressed=held & ~previous;
    previous=held;
    if(pressed&PAD_CIRCLE)fire_press_count++;
    if(!(held&(PAD_L1|PAD_L2))){
        if(pressed&PAD_SELECT)preview_select_count++;
        if(pressed&PAD_CROSS)preview_play_count++;
    }
    if(timing_enabled)timing_samples[timing_write++ & 127]=diag.step;
    if(presentation_tick<2)presentation_tick++;
    // The flip can become eligible during simulation or streaming. Use the
    // same queue, DMA and GPU readiness conditions as the blocking DrawSync.
    unsigned gpu=GPU_GP1;
    if(pending_display_y>=0 && presentation_tick>=2 && !DrawSync(1) &&
       !(DMA_CHCR(DMA_GPU)&(1u<<24)) && (gpu&(1u<<26)) &&
       (!(gpu&(3u<<29)) || (gpu&(1u<<28)))){
        visible_y=pending_display_y;
        GPU_GP1=0x05000000u|(visible_y<<10);
        presentation_tick=0;
        pending_display_y=-1;
    }
    if (++diag.age>=900) diag_report("NO PROGRESS - VBLANK WATCHDOG");
}
static void diag_exception(void) { diag_report("CPU EXCEPTION"); }
static void diag_install(void) {
    extern uint32_t _gpu_debug_font[];
    TIM_IMAGE font;
    GetTimInfo(_gpu_debug_font,&font);
    report_font=(const uint8_t *)font.paddr;
    report_font_stride=font.prect->w*2;
    int event=OpenEvent(HwCPU,0x1000,EvMdINTR,diag_exception);
    if (event!=-1) EnableEvent(event);
    VSyncCallback(diag_vblank);
}

static void diag_location(const char *asset,const CdlLOC *pos) {
    diag.asset=asset;
    diag.lba=CdPosToInt(pos);
    diag.count=0;
}
static void diag_cd_error(void) {
    diag.errors++;
    diag.failed_asset=diag.asset;
    diag.failed_lba=diag.lba;
}
static unsigned packet_write_serial,parked_packet_bytes;
static void fence_packet_write(uint32_t *dst,unsigned bytes){
    uintptr_t address=(uintptr_t)dst,base=(uintptr_t)packets;
    if(address<base+sizeof(command_arena) && address+bytes>base){
        if(address<base+parked_packet_bytes)packet_write_serial++;
        if(address<base+body_cache_end*sizeof(*packets))body_cache_frame=-2;
        if(address<base+used*sizeof(*packets))DrawSync(0);
    }
}
static int diag_read(int sectors,uint32_t *dst,int mode,int attempts) {
    fence_packet_write(dst,(unsigned)sectors*2048);
    diag.count=sectors;
    int ok=CdReadRetry(sectors,dst,mode,attempts);
    diag.result=ok ? sectors : -1;
    if (!ok) diag_cd_error();
    return ok;
}
static int diag_sync(int mode,uint8_t *result) {
    int remaining=CdReadSync(mode,result);
    diag.result=remaining;
    if (remaining<0) diag_cd_error();
    return remaining;
}


// Collect a report for a visual or audio failure while the game still advances.
static void diag_controller(int buttons) {
    static unsigned held_since;
    if (!report_chord(buttons)) { held_since=0; return; }
    unsigned now=VSync(-1);
    if (!held_since) held_since=now;
    if (now-held_since>=120) diag_report("CONTROLLER REQUEST");
}
