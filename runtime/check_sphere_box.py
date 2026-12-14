"""Compare fixed-point contacts with the local reVC Collision.cpp implementation."""
from pathlib import Path
import subprocess
import tempfile

runtime = Path(__file__).resolve().parent
source = (runtime.parent / ".deps/revc/src/collision/Collision.cpp").read_text()
damage = (runtime / "damage.h").read_text()


def function(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}", start) + 2]


harness = r"""
#include <cassert>
#include <cmath>
#include <cstdio>
#include <algorithm>
struct V {
    float x, y, z;
    V operator+(V b) const { return {x+b.x,y+b.y,z+b.z}; }
    V operator-(V b) const { return {x-b.x,y-b.y,z-b.z}; }
    V operator*(float f) const { return {x*f,y*f,z*f}; }
    float MagnitudeSqr() const { return x*x+y*y+z*z; }
};
using CVector = V;
struct CSphere { V center; float radius; int surface, piece; };
struct CBox { V min, max; int surface, piece; };
using CColSphere = CSphere;
using CColBox = CBox;
struct CColPoint { V normal,point; float depth; int surfaceA,pieceA,surfaceB,pieceB; };
struct CCollision {
    static bool TestSphereBox(const CSphere&,const CBox&);
    static bool ProcessSphereBox(const CSphere&,const CBox&,CColPoint&,float&);
};
#define Sqrt std::sqrt
static int bound(int n,int lo,int hi) { return std::clamp(n,lo,hi); }
"""
harness += function(damage, "static int root_int")
for name in ("TestSphereBox", "ProcessSphereBox"):
    harness += "\nbool\n" + function(source, "CCollision::" + name + "(")
harness += r"""
#include "sphere_box.h"
int main() {
    short lo[]={-18,-18,-62}, hi[]={18,18,62};
    CBox box={{-18/64.f,-18/64.f,-62/64.f},{18/64.f,18/64.f,62/64.f}};
    unsigned cases=0;
    for(int x=-48;x<=48;x+=2) for(int y=-48;y<=48;y+=3)
    for(int z=-92;z<=92;z+=2) for(int limit : {0, 25, 900, 100000}) {
        int p[]={x,y,z}, min_sq=limit;
        CSphere sphere={{x/64.f,y/64.f,z/64.f},30/64.f};
        assert(test_sphere_box(p,30,lo,hi)==CCollision::TestSphereBox(sphere,box));
        float min_ref=limit/4096.f;
        SphereBoxContact hit{};
        CColPoint ref{};
        bool result=process_sphere_box(p,30,lo,hi,&hit,&min_sq);
        assert(result==CCollision::ProcessSphereBox(sphere,box,ref,min_ref));
        assert(min_sq==min_ref*4096);
        cases++;
        if (!result) continue;
        assert(std::abs(hit.depth-ref.depth*64)<1.001f);
        if (!x && !y && !z) {
            assert(hit.normal[0]==4096);
            continue;
        }
        float normals[]={ref.normal.x,ref.normal.y,ref.normal.z};
        float points[]={ref.point.x,ref.point.y,ref.point.z};
        for(int k=0;k<3;k++) {
            assert(std::abs(hit.normal[k]/4096.f-normals[k])<0.012f);
            assert(std::abs(hit.point[k]-points[k]*64)<1.5f);
        }
    }
    std::printf("%u sphere/box cases passed\n",cases);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / "compare.cpp"
    cpp.write_text(harness)
    exe = cpp.with_suffix("")
    subprocess.run(["c++", "-std=c++17", "-O2", "-I", str(runtime), str(cpp),
                    "-o", str(exe)], check=True)
    subprocess.run([exe], check=True)
