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

static bool bake(uint8_t *page,int n,int f,Vertex *box,bool shell=false){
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
    if(!shell && (vertical<total*.25 || vertical==0))return false;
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
    if(!shell && (hi.x-lo.x<32 || hi.y-lo.y<32 || hi.z-lo.z<192))return false;
    // Give planar meshes a coordinate basis even on a zero-thickness axis.
    hi.x=std::max(hi.x,lo.x+4);hi.y=std::max(hi.y,lo.y+4);hi.z=std::max(hi.z,lo.z+4);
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

// Check both face orientation and physical error. A long, narrow panel can
// collapse even when the page as a whole retains exactly the same bounds.
using Normal = std::array<double,3>;
static Normal normal(const Vertex &a,const Vertex &b,const Vertex &c){
    return {double(b.y-a.y)*(c.z-a.z)-double(b.z-a.z)*(c.y-a.y),
            double(b.z-a.z)*(c.x-a.x)-double(b.x-a.x)*(c.z-a.z),
            double(b.x-a.x)*(c.y-a.y)-double(b.y-a.y)*(c.x-a.x)};
}
static double dot(const Normal &a,const Normal &b){
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
static bool preserves_face(const Face &f,const Vertex *points,const int mapped[3]){
    Normal a=normal(points[f.v[0]],points[f.v[1]],points[f.v[2]]);
    Normal b=normal(points[mapped[0]],points[mapped[1]],points[mapped[2]]);
    double aa=dot(a,a),bb=dot(b,b),ab=dot(a,b);
    if(aa==0)return bb==0;
    if(bb==0)return aa<256.*256.; // less than 0.032 square metres
    return ab>0 && ab*ab>=.85*aa*bb && bb>=.49*aa && bb<=1.69*aa;
}

// Projecting an interior wall onto a bounding box can move it across an
// alley. Only use a box if substantial walls lie on its four outer planes.
static bool faithful_box(const Vertex *p,const Face *faces,int n,const Vertex box[8]){
    double dx=box[1].x-box[0].x,dy=box[1].y-box[0].y;
    double ex=box[2].x-box[0].x,ey=box[2].y-box[0].y;
    double w=std::hypot(dx,dy),h=std::hypot(ex,ey);
    if(w<1 || h<1)return false;
    double supported[4]={},inside=0,total=0;
    for(int i=0;i<n;i++){
        const auto &f=faces[i];
        const auto &a=p[f.v[0]],&b=p[f.v[1]],&c=p[f.v[2]];
        auto norm=normal(a,b,c);
        double area=std::hypot(norm[0],norm[1]);
        if(area<=std::abs(norm[2]))continue;
        total+=area;
        double x=(int(a.x)+b.x+c.x)/3.-box[0].x,y=(int(a.y)+b.y+c.y)/3.-box[0].y;
        double u=(x*dx+y*dy)/w,v=(x*ex+y*ey)/h;
        std::array<double,4> gaps={std::abs(u),std::abs(w-u),std::abs(v),std::abs(h-v)};
        int side=std::min_element(gaps.begin(),gaps.end())-gaps.begin();
        if(gaps[side]>std::clamp(.04*(side<2?w:h),32.,128.))inside+=area;
        else supported[side]+=area;
    }
    return total>0 && inside<=.12*total && *std::min_element(supported,supported+4)>.005*total;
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
    // Restore original endpoints if a merge would fold or erase a face. Repeat
    // because undoing one endpoint can change a neighboring triangle.
    bool changed;
    do{
        changed=false;
        for(int i=0;i<f;i++){
            auto &face=faces[i];
            int m[3];
            for(int k=0;k<3;k++)m[k]=points[face.v[k]].pad;
            if(preserves_face(face,points,m))continue;
            for(auto v:face.v)if(points[v].pad!=v){points[v].pad=v;changed=true;}
        }
    }while(changed);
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

// Compare the projected mesh from above and from four street directions.
static bool same_silhouette(const Vertex *points,const Face *faces,int f,const std::vector<int> &map){
    constexpr int size=32;
    using Pixel=std::array<double,2>;
    std::vector<Pixel> xy(map.size());
    for(int view=0;view<5;view++){
        Pixel low={1e9,1e9},high={-1e9,-1e9};
        for(unsigned i=0;i<xy.size();i++){
            const auto &p=points[i];
            xy[i]={double(view==1?p.y:view==2?p.x+p.y:view==3?p.x-p.y:p.x),
                   double(view==4?p.y:p.z)};
            for(int k=0;k<2;k++){low[k]=std::min(low[k],xy[i][k]);high[k]=std::max(high[k],xy[i][k]);}
        }
        if(high[0]==low[0] || high[1]==low[1])continue;
        for(auto &p:xy)for(int k=0;k<2;k++)p[k]=(p[k]-low[k])*size/(high[k]-low[k]);
        std::array<unsigned char,size*size> mask{};
        for(int j=0;j<f;j++)for(int pass=0;pass<2;pass++){
            const auto &v=faces[j].v;
            auto a=xy[pass?map[v[0]]:v[0]],b=xy[pass?map[v[1]]:v[1]],c=xy[pass?map[v[2]]:v[2]];
            double bx=b[0]-a[0],by=b[1]-a[1],cx=c[0]-a[0],cy=c[1]-a[1],det=bx*cy-by*cx;
            if(std::abs(det)<1e-9)continue;
            for(int y=int(std::min({a[1],b[1],c[1]}));y<size && y<=std::max({a[1],b[1],c[1]});y++)
            for(int x=int(std::min({a[0],b[0],c[0]}));x<size && x<=std::max({a[0],b[0],c[0]});x++){
                double dx=x+.5-a[0],dy=y+.5-a[1],u=(dx*cy-dy*cx)/det,w=(dy*bx-dx*by)/det;
                if(u>=0 && w>=0 && u+w<=1)mask[y*size+x]|=1<<pass;
            }
        }
        int occupied=0,changed=0,interior=0;
        for(int y=0;y<size;y++)for(int x=0;x<size;x++){
            int at=y*size+x,m=mask[at];
            occupied+=bool(m&1);
            if(m!=1 && m!=2)continue;
            changed++;
            // Ignore one-pixel sampling differences at a roofline. A new
            // expanse of wall or sky contains pixels away from this edge.
            bool boundary=false;
            for(int v=std::max(0,y-1);v<=std::min(size-1,y+1);v++)
                for(int u=std::max(0,x-1);u<=std::min(size-1,x+1);u++)
                    boundary|=(mask[v*size+u]&(3-m))!=0;
            interior+=!boundary;
        }
        if(interior>std::max(1,occupied/100) || changed>std::max(3,occupied/10))return false;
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
        std::vector<int> representatives(n);
        for(int i=0;i<n;i++)representatives[i]=ids[remap[i]];
        if(!same_silhouette(points,faces,f,representatives))continue;
        packed[0]=ids.size();packed[1]=count;
        std::memcpy(packed.data()+2,ids.data(),ids.size()*2);
        std::memcpy(page+2088,packed.data(),512);
        return true;
    }
    return false;
}

int main(){
    FILE *src=std::fopen("build/disc/BLDNEAR.BIN","rb"),*dst=std::fopen("build/disc/building-drive.bin","wb");
    FILE *views=std::fopen("build/disc/page-drive-views.raw","wb");
    if(!src || !dst || !views)return 1;
    alignas(4) std::array<uint8_t,12*2048> page{};int added=0,models=0,pages=0,discarded=0;
    unsigned max_geometry=0;
    while(std::fread(page.data(),1,8,src)==8){
        uint16_t header[4];std::memcpy(header,page.data(),8);
        unsigned end=2600+8*header[0]+14*header[1],existing=header[3]&0x8000?64:0;
        unsigned bytes=(end+existing+2047)&~2047u;
        if(bytes>page.size() || std::fread(page.data()+8,1,bytes-8,src)!=bytes-8)return 2;
        const auto *points=reinterpret_cast<const Vertex*>(page.data()+2600);
        const auto *faces=reinterpret_cast<const Face*>(points+header[0]);
        for(unsigned j=0;j<header[1];j++)
            for(auto index:faces[j].v)if(index>=header[0])return 5;
        Vertex box[8];
        // The low mesh keeps the placed geometry. Its five projections can
        // also describe open walls and terrain that cannot use a solid box.
        alignas(4) auto copy=page;
        std::array<uint8_t,576> view{};
        if(header[1]>=90 && !(header[3]&0x2000) && bake(copy.data(),header[0],header[1],box,true)){
            std::memcpy(view.data(),box,64);
            std::memcpy(view.data()+64,copy.data()+2088,512);
        }
        if(std::fwrite(view.data(),1,view.size(),views)!=view.size())return 3;
        if(!(header[3]&0x2000) && !existing && header[1]>=64 && end+sizeof(box)<=bytes && bake(page.data(),header[0],header[1],box)){
            header[3]|=0x8000;std::memcpy(page.data(),header,8);
            std::memcpy(page.data()+end,box,sizeof(box));added++;
        }
        pages++;
        if(header[3]&0x8000){
            std::memcpy(box,page.data()+end,sizeof(box));
            if(!faithful_box(points,faces,header[1],box)){
                header[3]&=~0x8000;
                std::memcpy(page.data(),header,8);
                discarded++;
            }
        }
        if(pack_groups(page.data(),header[0],header[1],end+((header[3]&0x8000)?64:0),bytes)){
            header[3]|=0x4000;std::memcpy(page.data(),header,8);
        }
        if(!(header[3]&0x2000) && header[1]>=48 && pack_model_lod(page.data(),header[0],header[1])){
            header[3]|=0x0800;std::memcpy(page.data(),header,8);models++;
        }
        unsigned geometry=(end-2600+3)&~3u;
        if(header[3]&0x0800)geometry+=8*page[2088]+14*page[2089];
        max_geometry=std::max(max_geometry,geometry);
        if(std::fwrite(page.data(),1,bytes,dst)!=bytes)return 3;
    }
    if(std::ferror(src) || std::fclose(dst) || std::fclose(views))return 4;
    FILE *limits=std::fopen("build/disc/building_geometry.h","w");
    if(!limits)return 6;
    std::fprintf(limits,"#define BUILDING_GEOMETRY_WORDS %u\n",(max_geometry+3)/4);
    if(std::fclose(limits))return 6;
    std::printf("Scanned %d pages; replaced %d unsupported box proxies with mesh LODs\n",pages,discarded);
    std::printf("Packed %d model-shaped LODs\n",models);
    std::printf("Baked %d additional distant building pages\n",added);
}
