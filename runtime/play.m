#import <Cocoa/Cocoa.h>
#include <SDL.h>
#include <stdio.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include "libretro.h"
#include "game_state.h"

static SDL_Renderer *renderer;
static SDL_Texture *texture;
static SDL_GameController *pad;
static unsigned analog_device=RETRO_DEVICE_ANALOG,mouse_device=RETRO_DEVICE_MOUSE;
static int mouse_dx,mouse_dy,wheel_ticks,wheel_direction,foot_mode,menu_mode;
static int mouse_look=1;
static const char *retail_directory;
static int save_retail_card(void *card, size_t size, NSMutableData *previous, NSString *path) {
    if (!memcmp(previous.bytes, card, size)) return 1;
    NSData *image = [NSData dataWithBytesNoCopy:card length:size freeWhenDone:NO];
    NSError *error = nil;
    if (![image writeToFile:path options:NSDataWritingAtomic error:&error]) {
        fprintf(stderr, "Memory card write failed: %s\n", error.localizedDescription.UTF8String);
        return 0;
    }
    memcpy(previous.mutableBytes, card, size);
    return 1;
}


static SDL_AudioDeviceID audio;
static unsigned audio_preroll;
static int audio_started;
static unsigned format=SDL_PIXELFORMAT_RGB555,width,height;
static void core_log(enum retro_log_level level,const char *format,...){
    if(level<RETRO_LOG_WARN)return;
    va_list args;
    va_start(args,format);
    vfprintf(stderr,format,args);
    va_end(args);
}
static bool environment(unsigned cmd,void *data){
    switch(cmd){
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback*)data)->log=core_log;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE:{
        struct retro_variable *option=data;
        if(!strcmp(option->key,"pcsx_rearmed_memcard1"))option->value="libretro";
        else if(!strcmp(option->key,"pcsx_rearmed_memcard2"))option->value="disabled";
        else return false;
        return true;
    }
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:{
        const struct retro_controller_info *info=data;
        for(unsigned i=0;i<info[0].num_types;i++){
            const struct retro_controller_description *d=info[0].types+i;
            if(!strcasecmp(d->desc,"analog"))analog_device=d->id;
            if(!strcasecmp(d->desc,"mouse"))mouse_device=d->id;
        }
        return true;
    }
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:{
        enum retro_pixel_format f=*(enum retro_pixel_format*)data;
        format=f==RETRO_PIXEL_FORMAT_XRGB8888?SDL_PIXELFORMAT_ARGB8888:
               f==RETRO_PIXEL_FORMAT_RGB565?SDL_PIXELFORMAT_RGB565:SDL_PIXELFORMAT_RGB555;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:*(const char**)data=retail_directory ? retail_directory : "build/disc";return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:*(bool*)data=true;return true;
    default:return false;
    }
}
static void video(const void *pixels,unsigned w,unsigned h,size_t pitch){
    if(!pixels || !w || !h)return;
    if(w!=width || h!=height){
        SDL_DestroyTexture(texture);
        texture=SDL_CreateTexture(renderer,format,SDL_TEXTUREACCESS_STREAMING,w,h);
        width=w;height=h;
        fprintf(stderr,"Display %ux%u\n",w,h);
    }
    if(!texture)return;
    SDL_UpdateTexture(texture,NULL,pixels,(int)pitch);
    SDL_RenderClear(renderer);SDL_RenderCopy(renderer,texture,NULL,NULL);SDL_RenderPresent(renderer);
    static int frames;
    if(++frames==1){
        const char *pending=getenv("VC_BOOT_PENDING");
        if(pending && unlink(pending)!=0)perror("Clearing player startup marker");
    }
    if(frames==180)fprintf(stderr,"Presented 180 emulator frames\n");
}
static size_t samples(const int16_t *s,size_t n){
    if(audio && (!audio_started || SDL_GetAudioDeviceStatus(audio)==SDL_AUDIO_PLAYING)){
        if(SDL_QueueAudio(audio,s,(unsigned)n*4)<0)return 0;
        if(!audio_started && SDL_GetQueuedAudioSize(audio)>=audio_preroll){
            SDL_PauseAudioDevice(audio,0);audio_started=1;
        }
    }
    return n;
}
static void sample(int16_t l,int16_t r){int16_t pair[]={l,r};samples(pair,1);}
static void poll(void){SDL_PumpEvents();}
static int16_t input(unsigned port,unsigned dev,unsigned index,unsigned id){
    static const SDL_GameControllerButton buttons[]={SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_X,
        SDL_CONTROLLER_BUTTON_BACK,SDL_CONTROLLER_BUTTON_START,SDL_CONTROLLER_BUTTON_DPAD_UP,
        SDL_CONTROLLER_BUTTON_DPAD_DOWN,SDL_CONTROLLER_BUTTON_DPAD_LEFT,SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
        SDL_CONTROLLER_BUTTON_B,SDL_CONTROLLER_BUTTON_Y,SDL_CONTROLLER_BUTTON_LEFTSHOULDER,SDL_CONTROLLER_BUTTON_RIGHTSHOULDER};
    if(port==1 && dev==RETRO_DEVICE_MOUSE){
        if(id==RETRO_DEVICE_ID_MOUSE_LEFT)return !!(SDL_GetMouseState(NULL,NULL)&SDL_BUTTON_LMASK);
        if(id==RETRO_DEVICE_ID_MOUSE_RIGHT)return !!(SDL_GetMouseState(NULL,NULL)&SDL_BUTTON_RMASK);
        if(id==RETRO_DEVICE_ID_MOUSE_X){return mouse_dx>100?100:mouse_dx< -100?-100:mouse_dx;}
        if(id==RETRO_DEVICE_ID_MOUSE_Y){return mouse_dy>100?100:mouse_dy< -100?-100:mouse_dy;}
        return 0;
    }
    if(port)return 0;
    const Uint8 *key=SDL_GetKeyboardState(NULL);
    if(dev==RETRO_DEVICE_ANALOG && id<=1){
        if(index==RETRO_DEVICE_INDEX_ANALOG_LEFT && !menu_mode){
            int k=id?(key[SDL_SCANCODE_S]-key[SDL_SCANCODE_W]):(key[SDL_SCANCODE_D]-key[SDL_SCANCODE_A]);
            if(k && (foot_mode || !id))return k*32767;
        }
        if(pad)return SDL_GameControllerGetAxis(pad,(SDL_GameControllerAxis)((index?SDL_CONTROLLER_AXIS_RIGHTX:SDL_CONTROLLER_AXIS_LEFTX)+id));
        return 0;
    }
    if(dev!=RETRO_DEVICE_JOYPAD || id>15)return 0;
    unsigned mouse=SDL_GetMouseState(NULL,NULL);
    int wheel=wheel_ticks?wheel_direction:0;
    int kb=0;
    if (retail_directory) {
        // Face buttons retain PlayStation positions on a physical pad.
        static const SDL_Scancode keys[16] = {
            SDL_SCANCODE_X, SDL_SCANCODE_Z, SDL_SCANCODE_TAB, SDL_SCANCODE_RETURN,
            SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
            SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_Q, SDL_SCANCODE_E,
            SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN
        };
        kb = key[keys[id]];
#ifdef GTA1_LOW_POLY_CONTROLS
        if (id == RETRO_DEVICE_ID_JOYPAD_SELECT) kb |= key[SDL_SCANCODE_V];
        if (id == RETRO_DEVICE_ID_JOYPAD_X) kb = key[SDL_SCANCODE_F];
#endif
    } else switch(id){
    case RETRO_DEVICE_ID_JOYPAD_B:kb=menu_mode?key[SDL_SCANCODE_RETURN]:foot_mode?key[SDL_SCANCODE_LSHIFT]:key[SDL_SCANCODE_W]||key[SDL_SCANCODE_UP];break;
    case RETRO_DEVICE_ID_JOYPAD_Y:kb=menu_mode?key[SDL_SCANCODE_F]:foot_mode?key[SDL_SCANCODE_SPACE]:(key[SDL_SCANCODE_S]||key[SDL_SCANCODE_DOWN]);break;
    case RETRO_DEVICE_ID_JOYPAD_X:kb=!menu_mode&&(key[SDL_SCANCODE_F]||key[SDL_SCANCODE_RETURN]);break;
    case RETRO_DEVICE_ID_JOYPAD_A:kb=menu_mode?key[SDL_SCANCODE_BACKSPACE]:foot_mode&&(mouse&SDL_BUTTON_LMASK || key[SDL_SCANCODE_LCTRL]);break;
    case RETRO_DEVICE_ID_JOYPAD_R:kb=menu_mode?key[SDL_SCANCODE_E]:foot_mode?(!!(mouse&SDL_BUTTON_RMASK)||key[SDL_SCANCODE_Z]):key[SDL_SCANCODE_SPACE];break;
    case RETRO_DEVICE_ID_JOYPAD_L3:kb=key[SDL_SCANCODE_H]||key[SDL_SCANCODE_CAPSLOCK];break;
    case RETRO_DEVICE_ID_JOYPAD_R3:kb=key[SDL_SCANCODE_HOME];break;
    case RETRO_DEVICE_ID_JOYPAD_L:kb=key[SDL_SCANCODE_LALT];break;
    case RETRO_DEVICE_ID_JOYPAD_START:kb=key[SDL_SCANCODE_ESCAPE]||key[SDL_SCANCODE_M];break;
    case RETRO_DEVICE_ID_JOYPAD_SELECT:kb=key[SDL_SCANCODE_V];break;
    case RETRO_DEVICE_ID_JOYPAD_L2:kb=key[SDL_SCANCODE_Q]||(foot_mode&&wheel>0);break;
    case RETRO_DEVICE_ID_JOYPAD_R2:kb=key[SDL_SCANCODE_E]||(foot_mode&&wheel<0);break;
    case RETRO_DEVICE_ID_JOYPAD_UP:kb=menu_mode?key[SDL_SCANCODE_UP]:!foot_mode&&wheel>0;break;
    case RETRO_DEVICE_ID_JOYPAD_DOWN:kb=menu_mode?key[SDL_SCANCODE_DOWN]:!foot_mode&&(wheel<0||key[SDL_SCANCODE_R]);break;
    case RETRO_DEVICE_ID_JOYPAD_LEFT:kb=key[SDL_SCANCODE_LEFT];break;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT:kb=key[SDL_SCANCODE_RIGHT];break;
    }
    if(kb)return 1;
    if(!pad)return 0;
    if(id==12 || id==13)return SDL_GameControllerGetAxis(pad,id==12?SDL_CONTROLLER_AXIS_TRIGGERLEFT:SDL_CONTROLLER_AXIS_TRIGGERRIGHT)>12000;
    if(id>=14)return SDL_GameControllerGetButton(pad,id==14?SDL_CONTROLLER_BUTTON_LEFTSTICK:SDL_CONTROLLER_BUTTON_RIGHTSTICK);
    return SDL_GameControllerGetButton(pad,buttons[id]);
}
int main(int argc,char **argv){
    retail_directory = getenv("PS1_RETAIL_SAVE_DIR");
    if (retail_directory) mouse_look=0;
    if(argc!=2 || SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO|SDL_INIT_GAMECONTROLLER))return 1;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    const char *title=getenv("VC_WINDOW_TITLE");
    SDL_Window *window=SDL_CreateWindow(title?title:"Vice City PS1 — Ocean Drive",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,720,SDL_WINDOW_RESIZABLE);
    if(!window)return 2;
    renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED);
    if(!renderer)renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    if(!renderer)return 3;
    SDL_RenderSetLogicalSize(renderer,320,240);
    [NSApp activateIgnoringOtherApps:YES];SDL_RaiseWindow(window);
    retro_set_environment(environment);retro_set_video_refresh(video);
    retro_set_audio_sample(sample);retro_set_audio_sample_batch(samples);
    retro_set_input_poll(poll);retro_set_input_state(input);retro_init();
    struct retro_game_info game={.path=argv[1]};
    if(!retro_load_game(&game))return 4;
    // PCSX-ReARMed exposes card 1 through libretro save RAM. The frontend
    // owns persistence, including when the disc runs from a temporary folder.
    NSString *cardDir=[NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Vice City PS1"];
    if (retail_directory) cardDir=[NSString stringWithUTF8String:retail_directory];
    NSString *cardPath=[cardDir stringByAppendingPathComponent:@"slot1.mcd"];
    NSError *cardError=nil;
    [[NSFileManager defaultManager] createDirectoryAtPath:cardDir withIntermediateDirectories:YES attributes:nil error:&cardError];
    if (retail_directory) {
        NSString *lock=[cardDir stringByAppendingPathComponent:@"slot1.lock"];
        if (open(lock.fileSystemRepresentation, O_CREAT | O_RDWR | O_EXLOCK | O_NONBLOCK, 0600) < 0) {
            perror("Opening memory card lock");
            return 5;
        }
    }
    size_t cardSize=retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void *card=retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    NSData *stored=[NSData dataWithContentsOfFile:cardPath];
    if((!stored && [[NSFileManager defaultManager] fileExistsAtPath:cardPath]) || (stored && (!card || stored.length!=cardSize))){
        fprintf(stderr,"Cannot open slot 1 card image. Check %s\n",cardPath.fileSystemRepresentation);
        return 5;
    }
    if(stored)memcpy(card,stored.bytes,cardSize);
    if (retail_directory && (!card || !cardSize)) return 5;
    NSMutableData *previous = retail_directory ? [[NSMutableData alloc] initWithBytes:card length:cardSize] : nil;
    Uint32 cardCheck = 0;
    int savedGeneration=0;
    retro_set_controller_port_device(0,retail_directory ? RETRO_DEVICE_JOYPAD : analog_device);
    retro_set_controller_port_device(1,retail_directory ? RETRO_DEVICE_NONE : mouse_device);
    struct retro_system_av_info av;retro_get_system_av_info(&av);
    SDL_AudioSpec spec={.freq=(int)av.timing.sample_rate,.format=AUDIO_S16SYS,.channels=2,.samples=1024};
    audio=SDL_OpenAudioDevice(NULL,0,&spec,NULL,0);audio_preroll=spec.samples*4u*3;
    double due=SDL_GetPerformanceCounter(),freq=SDL_GetPerformanceFrequency();
    const char *address=retail_directory ? NULL : getenv("VC_STATE_ADDRESS");
    size_t offset=address?(strtoul(address,NULL,16)&0x1fffff):0;
    unsigned char *ram=retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    int running=1,show_position=0; Uint32 last_label=0;
    SDL_SetRelativeMouseMode(mouse_look ? SDL_TRUE : SDL_FALSE);
    while(running){@autoreleasepool{
        SDL_Event e;
        while(SDL_PollEvent(&e)){
            if(!retail_directory && e.type==SDL_KEYDOWN && e.key.keysym.sym==SDLK_F7){mouse_look=!mouse_look;SDL_SetRelativeMouseMode(mouse_look?SDL_TRUE:SDL_FALSE);}
            if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_FOCUS_GAINED && mouse_look)SDL_SetRelativeMouseMode(SDL_TRUE);
            if(e.type==SDL_MOUSEMOTION && mouse_look){mouse_dx+=e.motion.xrel;mouse_dy+=e.motion.yrel;}
            if(e.type==SDL_MOUSEWHEEL){wheel_direction=(e.wheel.y>0)-(e.wheel.y<0);wheel_ticks=8;}
            if(e.type==SDL_QUIT)running=0;
            if(e.type==SDL_KEYDOWN && e.key.keysym.sym==SDLK_F8 && ram && offset &&
               offset+sizeof(struct State)<=retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM)){
                show_position=1;last_label=0;
            }
            if(e.type==SDL_CONTROLLERDEVICEADDED && !pad)pad=SDL_GameControllerOpen(e.cdevice.which);
            if(e.type==SDL_CONTROLLERDEVICEREMOVED && pad && !SDL_GameControllerGetAttached(pad)){SDL_GameControllerClose(pad);pad=NULL;}
        }
        if(!running)break;
        if(ram && offset && offset+sizeof(struct State)<=retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM)){
            struct State state;memcpy(&state,ram+offset,sizeof state);
            foot_mode=state.on_foot;menu_mode=state.title_active||state.map_active||state.clip_preview||state.trainer_active;
        }
        int before=ram&&offset?((struct State*)(ram+offset))->frames:0;
        retro_run();
        if (previous && SDL_GetTicks() - cardCheck >= 1000) {
            save_retail_card(card,cardSize,previous,cardPath);
            cardCheck=SDL_GetTicks();
        }
        if(ram && offset && offset+sizeof(struct State)<=retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM)){
            struct State *state=(struct State*)(ram+offset);
            if(state->save_generation!=savedGeneration && state->save_generation>0){
                NSData *image=card?[NSData dataWithBytes:card length:cardSize]:nil;
                if(!image || ![image writeToFile:cardPath options:NSDataWritingAtomic error:&cardError]){
                    fprintf(stderr,"Could not persist slot 1 card image\n");
                    state->card_result=-1;
                }else savedGeneration=state->save_generation;
            }
        }
        if(ram&&offset && before!=((struct State*)(ram+offset))->frames)mouse_dx=mouse_dy=0;
        if(wheel_ticks)wheel_ticks--;due+=freq/av.timing.fps;
        if(show_position && (!last_label || SDL_GetTicks()-last_label>=250)){
                struct State state;memcpy(&state,ram+offset,sizeof(state));
                char label[256];snprintf(label,sizeof(label),"%s | X %.2f Y %.2f heading %d | contact %d",
                    title?title:"Vice City PS1",state.x/64.,state.y/64.,state.heading,state.solid_kind);
                SDL_SetWindowTitle(window,label);
                if(!last_label)fprintf(stderr,"%s | near %d far %d wheels %d hits %d\n",label,state.building_pages,state.backdrop,state.grounded,state.solid_hits);
                last_label=SDL_GetTicks();
        }
        // Pace the core to the output device if its clock runs slower than the timer.
        // Dropping a batch here cuts the XA music and every mixed effect together.
        Uint32 wait_started=SDL_GetTicks();
        while(audio_started && SDL_GetAudioDeviceStatus(audio)==SDL_AUDIO_PLAYING &&
              SDL_GetQueuedAudioSize(audio)>audio_preroll+8192){
            if(SDL_GetTicks()-wait_started>=250){
                SDL_ClearQueuedAudio(audio);
                due=SDL_GetPerformanceCounter();
                break;
            }
            SDL_Delay(2);
        }
        double delay=(due-SDL_GetPerformanceCounter())*1000/freq;
        if(delay>0)SDL_Delay((Uint32)delay);
        else if(delay< -100)due=SDL_GetPerformanceCounter();
    }}
    int cardOK = !previous || save_retail_card(card,cardSize,previous,cardPath);
    [previous release];
    retro_unload_game();retro_deinit();SDL_Quit();return cardOK ? 0 : 5;
}
