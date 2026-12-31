// Clip placed exterior geometry into 64 metre cells and bake collision layers.
#include "meshoptimizer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <tuple>
#include <vector>
using namespace std;
struct P {float x,y,z;};
struct Tri {P p[3];uint8_t r,g,b,kind;};
struct V {int16_t x,y,z,pad;};
struct F {uint16_t a,b,c,rgb;};
struct Ground {int16_t low=-32768,high=-32768;uint8_t blocked=0,pad=0;};
struct Placed {Tri t;unsigned source,image;};
struct Ref {float uv[6];unsigned image;};
struct RoadTri {int16_t v[3][3];uint16_t material;};
struct Cell {vector<Placed> tris;vector<RoadTri> roads;map<uint16_t,uint16_t> wall_masks;array<Ground,1024> grid;};
using Key=pair<int,int>;
map<Key,Cell> cells;
set<unsigned> road_images,coastal_images,bridge_images,pavement_details;
static P mix(P a,P b,float t){return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t};}
float axis(P p,int i){return i?p.y:p.x;}
vector<P> clip(vector<P> pts,int dim,float line,int sign){
    vector<P> result;if(pts.empty())return result;
    P a=pts.back();float da=(axis(a,dim)-line)*sign;
    for(P b:pts){float db=(axis(b,dim)-line)*sign;
        if((da<0)!=(db<0))result.push_back(mix(a,b,da/(da-db)));
        if(db>=0)result.push_back(b);
        a=b;da=db;
    }return result;
}
void distribute(Tri t,unsigned source,unsigned image){
    // Bridge meshes retain their original triangles. The renderer subdivides the deck near the camera.
    if(!t.kind && road_images.count(image) && !coastal_images.count(image)){
        int longest=0;float length=0;
        for(int i=0;i<3;i++){
            P a=t.p[i],b=t.p[(i+1)%3];float d=(a.x-b.x)*(a.x-b.x)+(a.y-b.y)*(a.y-b.y)+(a.z-b.z)*(a.z-b.z);
            if(d>length){longest=i;length=d;}
        }
        if(length>24*24){
            int a=longest,b=(a+1)%3;Tri left=t,right=t;
            left.p[b]=right.p[a]=mix(t.p[a],t.p[b],.5f);
            distribute(left,source,image);distribute(right,source,image);return;
        }
    }
    auto [a,b,c]=t.p;
    int x0=floor(min({a.x,b.x,c.x})/64),x1=floor(max({a.x,b.x,c.x})/64);
    int y0=floor(min({a.y,b.y,c.y})/64),y1=floor(max({a.y,b.y,c.y})/64);
    for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++){
        vector<P> poly={a,b,c};
        if(x0!=x1){poly=clip(poly,0,x*64,1);poly=clip(poly,0,x*64+64,-1);}
        if(y0!=y1){poly=clip(poly,1,y*64,1);poly=clip(poly,1,y*64+64,-1);}
        for(size_t i=2;i<poly.size();i++){
            Tri v=t;v.p[0]=poly[0];v.p[1]=poly[i-1];v.p[2]=poly[i];cells[{x,y}].tris.push_back({v,source,image});
        }
    }
}
void ground(Tri t,bool walls){
    if(walls && t.r)return; // These trunk boxes have exact runtime contacts.
    auto [a,b,c]=t.p;float dx=b.x-a.x,dy=b.y-a.y,ex=c.x-a.x,ey=c.y-a.y;
    float det=dx*ey-ex*dy,nx=dy*(c.z-a.z)-(b.z-a.z)*ey,ny=(b.z-a.z)*ex-dx*(c.z-a.z);
    bool steep=det*det<.6f*(nx*nx+ny*ny);
    // Placed COL faces wind clockwise on top. A ceiling cannot support a wheel.
    if(walls!=steep || (!walls && det>=-.0001f))return;
    // The reVC vertical-line query tests the original COL triangle at each wheel.
    // Retain driveable road and pavement for precise height and surface changes.
    if(!walls && (t.kind==2 || t.kind==6)){
        for(int y=floor(min({a.y,b.y,c.y})/64);y<=floor(max({a.y,b.y,c.y})/64);y++)
        for(int x=floor(min({a.x,b.x,c.x})/64);x<=floor(max({a.x,b.x,c.x})/64);x++){
            auto it=cells.find({x,y});if(it==cells.end())continue;
            vector<P> poly={a,b,c};
            for(int axis=0;axis<2;axis++){
                float start=(axis?y:x)*64;
                poly=clip(poly,axis,start,1);poly=clip(poly,axis,start+64,-1);
            }
            for(size_t k=2;k<poly.size();k++){
                RoadTri tri={};int i=0;
                for(P p:{poly[0],poly[k-1],poly[k]}){
                    tri.v[i][0]=lround((p.x-64*x)*8);
                    tri.v[i][1]=lround((p.y-64*y)*8);
                    tri.v[i++][2]=lround(p.z*64);
                }
                int area=(tri.v[1][0]-tri.v[0][0])*(tri.v[2][1]-tri.v[0][1])-(tri.v[1][1]-tri.v[0][1])*(tri.v[2][0]-tri.v[0][0]);
                if(area){tri.material=t.kind-1;it->second.roads.push_back(tri);}
            }
        }
    }
    int pad=walls?1:0;
    for(int j=floor(min({a.y,b.y,c.y})/2)-pad;j<=floor(max({a.y,b.y,c.y})/2)+pad;j++)
    for(int i=floor(min({a.x,b.x,c.x})/2)-pad;i<=floor(max({a.x,b.x,c.x})/2)+pad;i++){
        float x=i*2+1,y=j*2+1;
        auto it=cells.find({i>>5,j>>5});if(it==cells.end())continue;
        auto &g=it->second.grid[(j&31)*32+(i&31)];
        if(!walls){
            float u=((x-a.x)*ey-(y-a.y)*ex)/det,v=(dx*(y-a.y)-dy*(x-a.x))/det;
            if(u<0 || v<0 || u+v>1)continue;
            float z=a.z+u*(b.z-a.z)+v*(c.z-a.z);if(z< -3.65f || z>500)continue;
            int16_t h=lround(z*64);
            if(g.low==-32768 || h<g.low)g.low=h;
            if(g.high==-32768 || h>g.high)g.high=h;
        }else{
            for(int k=0;k<2;k++){
                int h=k?g.high:g.low;if(h==-32768)continue;float z=h/64.f+.8f;P seg[3];int count=0;
                for(int e=0;e<3;e++){P p=t.p[e],q=t.p[(e+1)%3];
                    if((p.z<z)!=(q.z<z))seg[count++]=mix(p,q,(z-p.z)/(q.z-p.z));}
                if(count!=2)continue;
                P p=seg[0],q=seg[1];float vx=q.x-p.x,vy=q.y-p.y;
                float s=clamp(((x-p.x)*vx+(y-p.y)*vy)/max(.001f,vx*vx+vy*vy),0.f,1.f);
                if(hypot(x-p.x-vx*s,y-p.y-vy*s)<1.55f){
                    g.blocked|=1<<k;
                    for(int sub=0;sub<4;sub++){
                        float cx=x+(sub&1)-.5f,cy=y+(sub>>1)-.5f;
                        float q=clamp(((cx-p.x)*vx+(cy-p.y)*vy)/max(.001f,vx*vx+vy*vy),0.f,1.f);
                        if(hypot(cx-p.x-vx*q,cy-p.y-vy*q)>.90f)continue;
                        unsigned mask=0;
                        for(int sy=0;sy<4;sy++)for(int sx=0;sx<4;sx++){
                            float fx=cx+(sx-1.5f)*.25f,fy=cy+(sy-1.5f)*.25f;
                            float at=clamp(((fx-p.x)*vx+(fy-p.y)*vy)/max(.001f,vx*vx+vy*vy),0.f,1.f);
                            if(hypot(fx-p.x-vx*at,fy-p.y-vy*at)<=.178f)mask|=1u<<(sy*4+sx);
                        }
                        if(mask){
                            g.pad|=1<<(4*k+sub);
                            unsigned tile=(j&31)*32+(i&31);
                            it->second.wall_masks[(tile*2+k)*4+sub]|=mask;
                        }
                    }
                }
            }
        }
    }
}
void write_cell(Key key,Cell &cell){
    map<tuple<int,int,int>,unsigned> verts;
    vector<P> pos;vector<array<int,4>> cols;vector<unsigned> idx;
    map<unsigned,vector<unsigned>> groups;
    map<unsigned,vector<const Placed*>> originals;
    for(const auto &item:cell.tris){
        auto t=item.t;
        unsigned ids[3];int j=0;
        for(auto p:t.p){
            int x=lround((p.x-key.first*64)*64),y=lround((p.y-key.second*64)*64),z=lround(p.z*64);
            auto [it,ins]=verts.emplace(make_tuple(x,y,z),pos.size());
            if(ins){pos.push_back({x/64.f,y/64.f,z/64.f});cols.push_back({});}
            unsigned i=it->second;ids[j++]=i;cols[i][0]+=t.r;cols[i][1]+=t.g;cols[i][2]+=t.b;cols[i][3]++;
        }
        if(ids[0]==ids[1] || ids[1]==ids[2] || ids[2]==ids[0])continue;
        unsigned key=item.image | (t.kind?0x80000000u:0);
        auto &group=groups[key];group.insert(group.end(),ids,ids+3);
        originals[key].push_back(&item);
    }
    vector<unsigned> reduced,source_ids;
    struct Candidate {array<unsigned,3> v;unsigned source;float area;bool keep;};
    vector<Candidate> candidates;
    auto normal=[](P a,P b,P c){return P{(b.y-a.y)*(c.z-a.z)-(b.z-a.z)*(c.y-a.y),(b.z-a.z)*(c.x-a.x)-(b.x-a.x)*(c.z-a.z),(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x)};};
    auto dot=[](P a,P b){return a.x*b.x+a.y*b.y+a.z*b.z;};
    for(auto &[key_id,group]:groups){
        unsigned material=key_id & 0x7fffffffu;bool intact=(key_id>>31)!=0 || bridge_images.count(material) || coastal_images.count(material) || pavement_details.count(material);
        vector<unsigned> result(group.size());
        size_t target=max<size_t>(3,group.size()*300/max<size_t>(300,cell.tris.size()));
        vector<unsigned char> lock(pos.size());
        for(size_t i=0;i<pos.size();i++)lock[i]=pos[i].x==0 || pos[i].y==0 || pos[i].x==64 || pos[i].y==64;
        size_t count=group.size();
        if(intact || road_images.count(material))result=group;
        else count=meshopt_simplifyWithAttributes(result.data(),group.data(),group.size(),&pos[0].x,pos.size(),sizeof(P),nullptr,0,nullptr,0,lock.data(),target,.008f,0,nullptr);
        for(size_t i=0;i<count;i+=3){
            P a=pos[result[i]],b=pos[result[i+1]],c=pos[result[i+2]],n=normal(a,b,c);
            float area=sqrt(dot(n,n));if(area<.0001f)continue;
            P mid={(a.x+b.x+c.x)/3+key.first*64,(a.y+b.y+c.y)/3+key.second*64,(a.z+b.z+c.z)/3};
            float best=1e30f;unsigned source=0;
            if(intact || road_images.count(material))source=originals[key_id][i/3]->source;
            else for(auto t:originals[key_id]){
                auto [u,v,w]=t->t.p;P m=normal(u,v,w);
                float length=sqrt(dot(m,m));if(length<.0001f)continue;
                P d={mid.x-(u.x+v.x+w.x)/3,mid.y-(u.y+v.y+w.y)/3,mid.z-(u.z+v.z+w.z)/3};
                float cost=dot(d,d)+400*(1-clamp(dot(n,m)/(area*length),-1.f,1.f))+20*fabs(dot(d,m))/length;
                if(cost<best){best=cost;source=t->source;}
            }
            candidates.push_back({{result[i],result[i+1],result[i+2]},source,road_images.count(material)?area+10000:area,intact || road_images.count(material)!=0});
        }
    }
    if(candidates.size()>300){
        stable_sort(candidates.begin(),candidates.end(),[](auto &a,auto &b){return a.keep!=b.keep?a.keep>b.keep:a.area>b.area;});
        size_t keep=300;while(keep<candidates.size() && candidates[keep].keep)keep++;
        candidates.resize(keep);
    }
    for(auto &c:candidates){reduced.insert(reduced.end(),c.v.begin(),c.v.end());source_ids.push_back(c.source);}
    vector<V> points;vector<F> faces;map<unsigned,unsigned> remap;
    for(size_t i=0;i+2<reduced.size();i+=3){
        unsigned a=reduced[i],b=reduced[i+1],c=reduced[i+2];if(a==b||b==c||a==c)continue;
        F face={};int rgb[3]={};unsigned short ids[3];int j=0;
        for(unsigned v:{a,b,c}){
            auto [it,ins]=remap.emplace(v,points.size());
            if(ins){auto p=pos[v];points.push_back({(short)lround(p.x*64),(short)lround(p.y*64),(short)lround(p.z*64),0});}
            ids[j++]=it->second;for(int ch=0;ch<3;ch++)rgb[ch]+=cols[v][ch]/cols[v][3];
        }
        auto p=pos[a],q=pos[b],r=pos[c];float nx=(q.y-p.y)*(r.z-p.z)-(q.z-p.z)*(r.y-p.y),ny=(q.z-p.z)*(r.x-p.x)-(q.x-p.x)*(r.z-p.z),nz=(q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x);
        float light=.68f+.32f*fabs((nx*.35f-ny*.45f+nz*.8f)/max(.01f,sqrt(nx*nx+ny*ny+nz*nz)));
        int color=0;for(int k=0;k<3;k++)color|=clamp(int(rgb[k]*light/24),0,31)<<(k*5);
        if(nz*nz>nx*nx+ny*ny)color|=0x8000;
        faces.push_back({ids[0],ids[1],ids[2],(uint16_t)color});
    }
    char path[128];snprintf(path,sizeof(path),"build/world/cells/%d_%d.bin",key.first,key.second);
    FILE *f=fopen(path,"wb");uint32_t header[]={uint32_t(points.size()),uint32_t(faces.size())};fwrite(header,4,2,f);
    fwrite(cell.grid.data(),sizeof(Ground),1024,f);fwrite(points.data(),8,points.size(),f);fwrite(faces.data(),8,faces.size(),f);fclose(f);
    snprintf(path,sizeof(path),"build/world/cells/%d_%d.road",key.first,key.second);
    f=fopen(path,"wb");fwrite(cell.roads.data(),sizeof(RoadTri),cell.roads.size(),f);fclose(f);
    snprintf(path,sizeof(path),"build/world/cells/%d_%d.wall",key.first,key.second);
    f=fopen(path,"wb");
    for(auto [key_id,mask]:cell.wall_masks){uint16_t pair[]={key_id,mask};fwrite(pair,2,2,f);}
    fclose(f);
    snprintf(path,sizeof(path),"build/world/cells/%d_%d.src",key.first,key.second);
    f=fopen(path,"wb");fwrite(source_ids.data(),4,source_ids.size(),f);fclose(f);
}
int main(){
    filesystem::create_directories("build/world/cells");Tri t;
    auto read=[&](const char *path,auto fn){FILE *f=fopen(path,"rb");if(!f)exit(1);while(fread(&t,sizeof t,1,f))fn(t);fclose(f);};
    FILE *refs=fopen("build/world/city-material.raw","rb");if(!refs)return 1;
    FILE *ids=fopen("build/world/road-ids.txt","r");if(!ids)return 1;
    unsigned image,slot;while(fscanf(ids,"%u %u",&image,&slot)==2)road_images.insert(image);fclose(ids);
    FILE *coast=fopen("build/world/coastal-ids.txt","r");if(!coast)return 1;
    while(fscanf(coast,"%u",&image)==1)coastal_images.insert(image);fclose(coast);
    FILE *bridges=fopen("build/world/bridge-material-ids.txt","r");if(!bridges)return 1;
    while(fscanf(bridges,"%u",&image)==1)bridge_images.insert(image);fclose(bridges);
    FILE *details=fopen("build/world/pavement-detail-ids.txt","r");if(!details)return 1;
    while(fscanf(details,"%u",&image)==1)pavement_details.insert(image);fclose(details);
    unsigned serial=0;
    read("build/world/city-mesh.raw",[&](Tri t){Ref r;if(!fread(&r,sizeof r,1,refs))exit(1);if(t.kind!=2)distribute(t,serial,r.image);serial++;});
    fclose(refs);
    for(bool walls:{false,true})read("build/world/city-col.raw",[&](Tri t){ground(t,walls);});
    for(auto &[key,cell]:cells)write_cell(key,cell);
    printf("%zu exterior cells\n",cells.size());
}
