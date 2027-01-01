#include "arrivals.h"
_Static_assert(ARRIVAL_READ_SECTORS * 2048u <= sizeof(command_arena), "Arrival pack exceeds CD read buffer");
static CdlFILE arrival_file;
static int has_arrivals,arrival_requested=-1,arrival_loaded=-1,arrival_buffered=-1;
static int arrival_fallback=-1;
static int inflate_arrival(unsigned char *out,unsigned size,const unsigned char *in,unsigned bytes){
    unsigned char *start=out,*end=out+size;
    const unsigned char *limit=in+bytes;
    while(in<limit){
        int token=*in++;unsigned literals=token>>4,length=(token&15)+4;
        if(literals==15){unsigned n;do{if(in>=limit)return 0;n=*in++;literals+=n;}while(n==255);}
        if(literals>(unsigned)(limit-in) || literals>(unsigned)(end-out))return 0;
        __builtin_memcpy(out,in,literals);out+=literals;in+=literals;
        if(in==limit)return out==end;
        if(limit-in<2)return 0;
        unsigned back=in[0]+256u*in[1];in+=2;
        if(!back || back>(unsigned)(out-start))return 0;
        if(length==19){unsigned n;do{if(in>=limit)return 0;n=*in++;length+=n;}while(n==255);}
        if(length>(unsigned)(end-out))return 0;
        if(back>=length){__builtin_memcpy(out,out-back,length);out+=length;}
        else if(back==1){memset(out,out[-1],length);out+=length;}
        else{
            // Each copy doubles the available non-overlapping match prefix.
            while(length>back){
                __builtin_memcpy(out,out-back,back);out+=back;length-=back;back*=2;
            }
            __builtin_memcpy(out,out-back,length);out+=length;
        }
    }
    return out==end;
}
static void leave_arrival(void){
    if(arrival_requested>=0){diag_sync(0,0);arrival_requested=-1;}
    arrival_fallback=arrival_loaded=arrival_buffered=-1;
}
static int arrival_ready(int d){return !has_arrivals || arrival_loaded==d || arrival_fallback==d;}
static void arrival_tick(void){
    if(!has_arrivals || !preview_arrival)return;
    if(arrival_requested>=0){
        int left=diag_sync(1,0);if(left>0)return;
        int request=arrival_requested;arrival_requested=-1;
        if(request!=destination)return;
        if(left<0){arrival_fallback=request;return;}
        arrival_buffered=request;
    }
    if(arrival_fallback==destination)return;
    if(arrival_buffered==destination && travel_pending && arrival_loaded!=destination){
        int request=destination;
        // A rejected bundle falls back to the ordinary terrain stream.
        arrival_fallback=request;
        unsigned char *src=(unsigned char*)packets,*end=src+2048*arrivals[request].count;
        unsigned count=*(unsigned*)src;src+=4;
        for(unsigned i=0;i<count;i++){
            if(end-src<20)return;
            const int *h=(int*)src;int type=h[0],a=h[1],b=h[2];unsigned size=h[3],length=h[4];
            src+=20;if(!length || length>(unsigned)(end-src))return;
            if(type==0){
                region_valid=0;
                if(size>sizeof(region_data) || !inflate_arrival((unsigned char*)region_data,size,src,length))return;
                if(!publish_region(a,b,size))return;
            }else if(type==1){
                settled_x=settled_y=0x7fff;
                int id=city_id(a,b);
                if(id<0 || size!=city_index[id].count*2048u)return;
                int slot=slot_at(a,b);struct CityCell *cell=city_cells+slot;cell->valid=0;
                if(size>sizeof(page_input) || !inflate_arrival((unsigned char*)page_input,size,src,length) || !publish_cell(slot,a,b))return;
            }else if(type==2){
                if((unsigned)a>=BUILDING_SLOTS || (unsigned)b>=region_data[2])return;
                struct BuildingPage *p=building_pages+a;
                if(p->valid){p->valid=0;building_generation++;}
                p->ref=((struct PageRef*)((unsigned char*)region_data+region_data[1]))[b];
                if(p->ref.count>12 || size!=p->ref.count*2048u || !inflate_arrival((unsigned char*)page_input,size,src,length) || !publish_building_page(a))return;
            }else return;
            src+=(length+3)&~3u;
        }
        if(!cell_at(destinations[request].x>>12,destinations[request].y>>12))return;
        arrival_fallback=-1;arrival_loaded=request;
    }
    if(arrival_buffered==destination || arrival_loaded==destination || roster_reading || building_reading || loading_slot>=0 || run.stream==NORTH_READING)return;
    struct RegionEntry e=arrivals[destination];if(!e.count || e.count*2048u>sizeof(command_arena)){arrival_fallback=destination;return;}
    if(start_building_read(&arrival_file,e.sector,e.count,command_arena.cd_words)){
        arrival_fallback=arrival_buffered=-1;
        arrival_requested=destination;
    }
}
