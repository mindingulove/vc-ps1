// Orthographic color and silhouette of the complete planar building for distant views.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>
using namespace std;
struct P{float x,y,z;};struct T{P v[3];float uv[3][2];uint32_t img;uint8_t rgb[4];};
static_assert(sizeof(T)==68);
struct Out{float xyz[8][3];};
int main(){
    FILE *f=fopen("build/world/near-building.raw","rb"),*counts=fopen("build/world/building-counts.txt","r"),
         *tex=fopen("build/world/building-textures.raw","rb"),*out=fopen("build/world/building-views.raw","wb");
    if(!f||!counts||!tex||!out)return 1;
    fseek(tex,0,SEEK_END);vector<unsigned char> textures(ftell(tex));rewind(tex);fread(textures.data(),1,textures.size(),tex);
    FILE *ids=fopen("build/world/building-view-ids.txt","w");if(!ids)return 1;
    int placement=-1,n,objects=0;while(fscanf(counts,"%d",&n)==1){
        placement++;vector<T> src(n);if(fread(src.data(),sizeof(T),n,f)!=(size_t)n)return 2;
        double sx=0,sy=0,vertical=0,total=0;float low=1e8,high=-1e8;
        for(auto &t:src){
            auto [a,b,c]=t.v;float x=(b.y-a.y)*(c.z-a.z)-(b.z-a.z)*(c.y-a.y),y=(b.z-a.z)*(c.x-a.x)-(b.x-a.x)*(c.z-a.z),z=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
            float h=hypot(x,y),area=hypot(h,z);total+=area;
            if(h>fabs(z)*1.4f && h>.02f){
                float theta=atan2(y,x);sx+=h*cos(4*theta);sy+=h*sin(4*theta);vertical+=h;
                low=min({low,a.z,b.z,c.z});high=max({high,a.z,b.z,c.z});
            }
        }
        if(high-low<2.5f || vertical<25 || vertical<total*.05)continue;
        float angle=atan2(sy,sx)/4,cs=cos(angle),sn=sin(angle);
        float x0=1e8,x1=-1e8,y0=1e8,y1=-1e8;
        for(auto &t:src)for(auto &p:t.v){float x=p.x*cs+p.y*sn,y=-p.x*sn+p.y*cs;p.x=x;p.y=y;}
        for(auto &t:src){
            if(max({t.v[0].z,t.v[1].z,t.v[2].z})<low+1.2f)continue;
            for(auto &p:t.v){x0=min(x0,p.x);x1=max(x1,p.x);y0=min(y0,p.y);y1=max(y1,p.y);}
        }
        if(x1-x0<1 || y1-y0<1 || max(x1-x0,y1-y0)>260)continue;
        fprintf(ids,"%d\n",placement);
        Out box;
        for(int k=0;k<8;k++){
            float u=k&1?x1:x0,v=k&2?y1:y0;
            box.xyz[k][0]=u*cs-v*sn;box.xyz[k][1]=u*sn+v*cs;box.xyz[k][2]=k&4?high:low;
        }
        fwrite(&box,sizeof(box),1,out);objects++;
        for(int face=0;face<5;face++){
            array<float,1024> depth;depth.fill(-1e20f);uint8_t rgba[1024][4]={};
            for(auto &t:src){
                float u[3],v[3],d[3];
                for(int k=0;k<3;k++){
                    P p=t.v[k];float a=(p.x-x0)/(x1-x0),b=(p.y-y0)/(y1-y0),z=(p.z-low)/(high-low);
                    u[k]=32*(face<2?b:a);v[k]=32*(1-(face==4?b:z));
                    d[k]=face==0?-p.x:face==1?p.x:face==2?-p.y:face==3?p.y:p.z;
                }
                float ax=u[1]-u[0],ay=v[1]-v[0],bx=u[2]-u[0],by=v[2]-v[0],det=ax*by-ay*bx;
                if(fabs(det)<.0001f)continue;
                for(int y=max(0,(int)floor(min({v[0],v[1],v[2]})));y<=min(31,(int)floor(max({v[0],v[1],v[2]})));y++)
                for(int x=max(0,(int)floor(min({u[0],u[1],u[2]})));x<=min(31,(int)floor(max({u[0],u[1],u[2]})));x++){
                    float ex=x+.5f-u[0],ey=y+.5f-v[0],b=(ex*by-ey*bx)/det,c=(ax*ey-ay*ex)/det,a=1-b-c;
                    if(min({a,b,c})<-.0001f)continue;
                    float hit=a*d[0]+b*d[1]+c*d[2];int i=y*32+x;if(hit<depth[i])continue;
                    float s=a*t.uv[0][0]+b*t.uv[1][0]+c*t.uv[2][0],w=1-(a*t.uv[0][1]+b*t.uv[1][1]+c*t.uv[2][1]);
                    const uint8_t *col=&textures[(t.img*4096+(((int)floor(w*64)&63)*64)+((int)floor(s*64)&63))*4];
                    if(col[3]<96)continue;
                    depth[i]=hit;for(int j=0;j<3;j++)rgba[i][j]=col[j]*t.rgb[j]/255;
                    rgba[i][3]=255;
                }
            }
            fwrite(rgba,sizeof(rgba),1,out);
        }
    }printf("%d complete building silhouettes\n",objects);
}
