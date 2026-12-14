// Bake five distant views of a spatial page into its existing 32x32 mip.
// Original sector references and near textures stay valid in arrival packs.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <map>

struct Vertex { int16_t x,y,z,pad; };
struct Face { uint16_t v[3]; uint8_t uv[6],tex,shade; };
static_assert(sizeof(Vertex)==8 && sizeof(Face)==14);
struct Point { float x,y,z; };

static int palette_index(const uint8_t *rgb,const uint16_t *palette){
    int best=1,distance=100000;
    for(int i=1;i<16;i++){
        int sum=0;
        for(int j=0;j<3;j++){
            int d=(rgb[j]>>3)-((palette[i]>>(5*j))&31);
            sum+=d*d;
        }
        if(sum<distance){distance=sum;best=i;}
    }
    return best;
}

static bool bake(uint8_t *page,int n,int f,Vertex *box){
    const auto *vertices=reinterpret_cast<const Vertex*>(page+2600);
    const auto *faces=reinterpret_cast<const Face*>(vertices+n);
    // An opaque baked box cannot represent a standalone translucent overlay.
    if(std::all_of(faces,faces+f,[](const Face &face){return face.tex==254 && (face.shade&16);}))return false;
    const auto *palette=reinterpret_cast<const uint16_t*>(page+8);
    double sx=0,sy=0,vertical=0,total=0;
    for(int j=0;j<f;j++){
        const Face &face=faces[j];
        if(face.tex==57 || (face.tex>=32 && face.tex<40))return false; // Ground pages retain their street-level surface.
        const Vertex &a=vertices[face.v[0]],&b=vertices[face.v[1]],&c=vertices[face.v[2]];
        double x=double(b.y-a.y)*(c.z-a.z)-double(b.z-a.z)*(c.y-a.y);
        double y=double(b.z-a.z)*(c.x-a.x)-double(b.x-a.x)*(c.z-a.z);
        double z=double(b.x-a.x)*(c.y-a.y)-double(b.y-a.y)*(c.x-a.x);
        double length=std::hypot(x,y);
        total+=std::hypot(length,z);
        if(length<=std::abs(z))continue;
        double a4=4*std::atan2(y,x);
        sx+=length*std::cos(a4);sy+=length*std::sin(a4);vertical+=length;
    }
    if(vertical<total*.25 || vertical==0)return false;
    float angle=std::atan2(sy,sx)/4,cs=std::cos(angle),sn=std::sin(angle);
    Point lo={1e8f,1e8f,1e8f},hi={-1e8f,-1e8f,-1e8f};
    std::vector<Point> local(n);
    for(int i=0;i<n;i++){
        const Vertex &v=vertices[i];
        Point p={cs*v.x+sn*v.y,cs*v.y-sn*v.x,float(v.z)};
        local[i]=p;
        lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
        hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
    }
    if(hi.x-lo.x<32 || hi.y-lo.y<32 || hi.z-lo.z<192)return false;
    for(int k=0;k<8;k++){
        float u=k&1?hi.x:lo.x,v=k&2?hi.y:lo.y;
        long x=std::lround(u*cs-v*sn),y=std::lround(u*sn+v*cs);
        if(x<-32768 || x>32767 || y<-32768 || y>32767)return false;
        box[k]={int16_t(x),int16_t(y),int16_t(k&4?hi.z:lo.z),0};
    }
    std::array<uint8_t,512> mip{};
    constexpr int scale=4,width=16*scale,height=10*scale;
    for(int side=0;side<5;side++){
        std::array<uint8_t,width*height> samples{};
        std::array<float,width*height> depths;depths.fill(-1e20f);
        for(int j=0;j<f;j++){
            const Face &face=faces[j];
            int solid=face.tex==253?palette_index(face.uv,palette):0;
            float u[3],v[3],d[3];
            for(int k=0;k<3;k++){
                const Point &p=local[face.v[k]];
                float a=(p.x-lo.x)/(hi.x-lo.x),b=(p.y-lo.y)/(hi.y-lo.y);
                u[k]=width*(side<2?b:a);v[k]=height*(1-(side==4?b:(p.z-lo.z)/(hi.z-lo.z)));
                d[k]=side==0?-p.x:side==1?p.x:side==2?-p.y:side==3?p.y:p.z;
            }
            float ax=u[1]-u[0],ay=v[1]-v[0],bx=u[2]-u[0],by=v[2]-v[0],det=ax*by-ay*bx;
            if(std::abs(det)<1e-5f)continue;
            for(int y=std::max(0,int(std::floor(std::min({v[0],v[1],v[2]}))));y<height && y<=std::max({v[0],v[1],v[2]});y++)
            for(int x=std::max(0,int(std::floor(std::min({u[0],u[1],u[2]}))));x<width && x<=std::max({u[0],u[1],u[2]});x++){
                float ex=x+.5f-u[0],ey=y+.5f-v[0];
                float b=(ex*by-ey*bx)/det,c=(ax*ey-ay*ex)/det,a=1-b-c;
                if(std::min({a,b,c})<0)continue;
                float depth=a*d[0]+b*d[1]+c*d[2];
                if(depth<depths[y*width+x])continue;
                int color=solid;
                if(!solid){
                    int tile=face.shade&15;
                    int tu=int(a*face.uv[0]+b*face.uv[2]+c*face.uv[4]);
                    int tv=int(a*face.uv[1]+b*face.uv[3]+c*face.uv[5]);
                    if(face.shade&128){tu&=63;tv&=31;}
                    else{tu=(tu&15)+(tile%4)*16;tv=(tv&15)+(tile/4)*16;}
                    int p=tv*64+tu;color=(page[40+p/2]>>(4*(p%2)))&15;
                    if(!color)continue;
                }
                depths[y*width+x]=depth;
                samples[y*width+x]=color;
            }
        }
        // Resolve visible surface colors before quantizing back to the page
        // palette. One railing or window sample cannot color an entire wall.
        for(int y=0;y<10;y++)for(int x=0;x<16;x++){
            int sum[3]={},count=0;
            for(int v=0;v<scale;v++)for(int u=0;u<scale;u++){
                int sample=samples[(scale*y+v)*width+scale*x+u];
                if(!sample)continue;
                count++;
                for(int c=0;c<3;c++)sum[c]+=(palette[sample]>>(5*c))&31;
            }
            if(count<scale*scale/2)continue;
            uint8_t rgb[3];
            for(int c=0;c<3;c++)rgb[c]=8*((sum[c]+count/2)/count);
            int color=palette_index(rgb,palette);
            int at=((side/2)*10+y)*32+(side%2)*16+x;
            mip[at/2]|=color<<(4*(at%2));
        }
    }
    std::memcpy(page+2088,mip.data(),mip.size());return true;
}

// Store visibility bounds and the compact face count for each group in sector padding.
struct Bounds { int16_t axis[3][2]; uint16_t first,last; };
static_assert(sizeof(Bounds)==16);
static bool pack_groups(uint8_t *page,int n,int f,unsigned offset,unsigned bytes){
    int groups=(f+23)/24;
    if(offset+groups*(sizeof(Bounds)+1)>bytes)return false;
    auto *points=reinterpret_cast<Vertex*>(page+2600);
    auto *faces=reinterpret_cast<Face*>(points+n);
    std::map<std::array<int,3>,int> representatives;
    for(int i=0;i<n;i++){
        auto &p=points[i];
        std::array<int,3> key={(p.x+64)>>7,(p.y+64)>>7,(p.z+32)>>6};
        p.pad=representatives.emplace(key,i).first->second;
    }
    for(int g=0;g<groups;g++){
        Bounds bounds={{{32767,-32768},{32767,-32768},{32767,-32768}},65535,0};
        int first=g*24,keep=first;
        for(int i=first;i<std::min(first+24,f);i++){
            auto &face=faces[i];
            for(uint16_t v:face.v){
                for(uint16_t id:{v,uint16_t(points[v].pad)}){
                    const auto &p=points[id];
                    int16_t xyz[]={p.x,p.y,p.z};
                    for(int axis=0;axis<3;axis++){
                        bounds.axis[axis][0]=std::min(bounds.axis[axis][0],xyz[axis]);
                        bounds.axis[axis][1]=std::max(bounds.axis[axis][1],xyz[axis]);
                    }
                    bounds.first=std::min(bounds.first,id);
                    bounds.last=std::max(bounds.last,id);
                }
            }
            int a=points[face.v[0]].pad,b=points[face.v[1]].pad,c=points[face.v[2]].pad;
            if(a!=b && b!=c && a!=c)std::swap(faces[keep++],face);
        }
        std::memcpy(page+offset+g*sizeof(bounds),&bounds,sizeof(bounds));
        page[offset+groups*sizeof(bounds)+g]=keep-first;
    }
    return true;
}

// The 512-byte mip region can also hold a compact indexed model. Each
// triangle references its original material and UVs in the full mesh.
static bool pack_model_lod(uint8_t *page,int n,int f){
    const auto *points=reinterpret_cast<const Vertex*>(page+2600);
    const auto *faces=reinterpret_cast<const Face*>(points+n);
    for(int j=0;j<f;j++)if(faces[j].tex==57 || (faces[j].tex>=32 && faces[j].tex<40))return false;
    std::array<int,3> lo={32767,32767,32767},hi={-32768,-32768,-32768};
    for(int i=0;i<n;i++){
        int v[]={points[i].x,points[i].y,points[i].z};
        for(int k=0;k<3;k++){lo[k]=std::min(lo[k],v[k]);hi[k]=std::max(hi[k],v[k]);}
    }
    // Protect the edges of facade panels. Overall bounds can survive even
    // when the only remaining base vertex belongs to a different wall.
    std::vector<bool> wall(n,false);
    for(int j=0;j<f;j++){
        const auto &face=faces[j];
        const Vertex &a=points[face.v[0]],&b=points[face.v[1]],&c=points[face.v[2]];
        double nx=double(b.y-a.y)*(c.z-a.z)-double(b.z-a.z)*(c.y-a.y);
        double ny=double(b.z-a.z)*(c.x-a.x)-double(b.x-a.x)*(c.z-a.z);
        double nz=double(b.x-a.x)*(c.y-a.y)-double(b.y-a.y)*(c.x-a.x);
        if(std::hypot(nx,ny)>std::max(std::abs(nz),8.*64*64))
            for(auto v:face.v)wall[v]=true;
    }
    for(int divisions=16;divisions>=2;divisions--){
        std::map<std::array<int,3>,int> groups;
        std::vector<uint16_t> ids,remap(n);
        std::vector<int> error;
        for(int i=0;i<n;i++){
            int v[]={points[i].x,points[i].y,points[i].z},distance=0;
            std::array<int,3> key;
            for(int k=0;k<3;k++){
                int scale=std::max(1,hi[k]-lo[k]);
                int u=(v[k]-lo[k])*divisions;
                key[k]=(u+scale/2)/scale;
                int residual=(u-key[k]*scale)*128/scale;
                distance+=residual*residual;
            }
            auto [it,added]=groups.emplace(key,ids.size());
            int id=it->second;
            if(added){ids.push_back(i);error.push_back(distance);}
            else if(distance<error[id]){ids[id]=i;error[id]=distance;}
            remap[i]=id;
        }
        if(ids.size()>96)continue;
        bool lost_panel=false;
        for(int i=0;i<n && !lost_panel;i++)if(wall[i]){
            const Vertex &v=points[i],&r=points[ids[remap[i]]];
            lost_panel=std::abs(v.z-r.z)>16 || std::hypot(v.x-r.x,v.y-r.y)>48;
        }
        if(lost_panel)continue;
        // Keep the footprint and roof's height. A small tower can otherwise
        // disappear when several trim pieces collapse to a single vertex.
        bool extent_ok=true;
        for(int k=0;k<3;k++){
            int a=32767,b=-32768;
            for(int id:ids){
                int v=k==0?points[id].x:k==1?points[id].y:points[id].z;
                a=std::min(a,v);b=std::max(b,v);
            }
            int tolerance=std::max(8,(hi[k]-lo[k])/24);
            if(a-lo[k]>tolerance || hi[k]-b>tolerance)extent_ok=false;
        }
        if(!extent_ok)continue;
        std::array<uint8_t,512> packed{};
        unsigned cursor=2+ids.size()*2,count=0;
        std::map<std::array<int,4>,bool> seen;
        for(int j=0;j<f;j++){
            int a=remap[faces[j].v[0]],b=remap[faces[j].v[1]],c=remap[faces[j].v[2]];
            if(a==b || b==c || a==c)continue;
            int material=faces[j].tex*256+faces[j].shade;
            std::array<int,4> key=a<=b && a<=c?std::array<int,4>{a,b,c,material}:
                                  b<=c?std::array<int,4>{b,c,a,material}:std::array<int,4>{c,a,b,material};
            if(!seen.emplace(key,true).second)continue;
            if(cursor+5>packed.size()){count=0;break;}
            packed[cursor++]=j&255;packed[cursor++]=j>>8;
            packed[cursor++]=a;packed[cursor++]=b;packed[cursor++]=c;count++;
        }
        if(count<4 || count>96 || count*2>unsigned(f))continue;
        if(((2600+8*n+14*f+3)&~3)+8*ids.size()+14*count>12*2048)continue;
        packed[0]=ids.size();packed[1]=count;
        std::memcpy(packed.data()+2,ids.data(),ids.size()*2);
        std::memcpy(page+2088,packed.data(),512);
        return true;
    }
    return false;
}

int main(){
    FILE *src=std::fopen("build/disc/BLDNEAR.BIN","rb"),*dst=std::fopen("build/disc/building-drive.bin","wb");
    if(!src || !dst)return 1;
    alignas(4) std::array<uint8_t,12*2048> page{};int added=0,models=0;
    while(std::fread(page.data(),1,8,src)==8){
        uint16_t header[4];std::memcpy(header,page.data(),8);
        unsigned end=2600+8*header[0]+14*header[1],existing=header[3]&0x8000?64:0;
        unsigned bytes=(end+existing+2047)&~2047u;
        if(bytes>page.size() || std::fread(page.data()+8,1,bytes-8,src)!=bytes-8)return 2;
        Vertex box[8];
        if(!(header[3]&0x2000) && !existing && header[1]>=64 && end+sizeof(box)<=bytes && bake(page.data(),header[0],header[1],box)){
            header[3]|=0x8000;std::memcpy(page.data(),header,8);
            std::memcpy(page.data()+end,box,sizeof(box));added++;
        }
        if(pack_groups(page.data(),header[0],header[1],end+((header[3]&0x8000)?64:0),bytes)){
            header[3]|=0x4000;std::memcpy(page.data(),header,8);
        }
        if(!(header[3]&0x2000) && header[1]>=48 && pack_model_lod(page.data(),header[0],header[1])){
            header[3]|=0x0800;std::memcpy(page.data(),header,8);models++;
        }
        if(std::fwrite(page.data(),1,bytes,dst)!=bytes)return 3;
    }
    if(std::ferror(src) || std::fclose(dst))return 4;
    std::printf("Packed %d model-shaped LODs\n",models);
    std::printf("Baked %d additional distant building pages\n",added);
}
