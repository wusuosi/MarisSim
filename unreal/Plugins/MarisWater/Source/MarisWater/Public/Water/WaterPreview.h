#pragma once
#include "WaterOptics.h"

namespace MarisWater
{
// For the four optical lab maps. Bounds are in metres, including the mat.
struct Bounds
{
    V low{-3,-1.5f,-1.34f}, high{3,1.5f,0};
    bool contains(V p) const
    {
        return p.x>=low.x && p.x<=high.x && p.y>=low.y && p.y<=high.y
            && p.z>=low.z && p.z<=high.z;
    }
    bool interval(V p,V d,float& begin,float& end) const
    {
        auto axis=[&](float v,float a,float lo,float hi){
            if (std::abs(a)<1e-6f) return v>=lo && v<=hi;
            float t=(lo-v)/a,u=(hi-v)/a;
            begin=std::max(begin,std::min(t,u));
            end=std::min(end,std::max(t,u));
            return end>begin;
        };
        return axis(p.x,d.x,low.x,high.x) && axis(p.y,d.y,low.y,high.y)
            && axis(p.z,d.z,low.z,high.z);
    }
};

struct Preview
{
    int level=0, source=0;
    float strength=.8f;
    V emitter{-.45f,-.26f,-1.16f};
    bool paused=false;
    Settings settings;

    Preview() { preset(0); }

    void preset(int index)
    {
        level=std::clamp(index,0,4);
        // First entry is the measured-look lab preset, in display values.
        // The remaining entries follow the four generic water presets.
        static constexpr float ranges[]={3.25f,12,6.5f,3,1.25f};
        static constexpr V tints[]={{21.f/255,39.f/255,32.f/255},{.035f,.26f,.34f},
            {.045f,.24f,.20f},{.14f,.20f,.095f},{.21f,.14f,.054f}};
        static constexpr float load[]={.05f,0,.15f,.5f,1};
        static constexpr float particles[]={.07f,.07f,.29f,.59f,.88f};
        settings.enabled=true;
        settings.visibility=ranges[level];
        settings.tint=tints[level];
        settings.sediment=load[level];
        settings.snow=particles[level];
        settings.caustics=level==0?.12f:.55f;
        settings.patchiness=level==0?.18f:.85f;
        settings.patchM=level==0?.92f:1.6f;
        settings.flow=level==0?V{.009f,.016f,0}:V{};
    }

    void apply(Field& world) const
    {
        auto lf=world.cfg.lf, hf=world.cfg.hf;
        world.cfg=settings;
        world.cfg.lf=lf;
        world.cfg.hf=hf;
        if (!source || strength<=0) return;
        bool gas=source!=3;
        float width=source==2?.42f:(gas?0.f:.14f);
        V delta{0,width,0};
        world.cfg.sources.push_back({emitter-delta,emitter+delta,strength,
            gas?(source==1?.055f:.11f):.18f,gas});
    }
};

struct Packed { float x,y,z,w; };
static_assert(sizeof(Packed)==16);

// Sparse screen tiles hold only projected fragments. Simulation and sensor
// inputs are never culled. The buffer is independent of world dimensions.
struct ViewPacket
{
    static constexpr int X=48,Y=27,Steps=12,CloudLimit=10,PointLimit=18;
    // Separate budgets keep lens-filling volumes from starving the particle pass.
    static constexpr int VisitLimit=65536;
    static constexpr int Profile=(X+1)*(Y+1)*Steps/4;
    static constexpr int Tiles=X*Y;
    static constexpr int MaxEntries=Profile+Tiles+Tiles*(2*CloudLimit+PointLimit);
    static_assert(MaxEntries*sizeof(Packed)<=2*1024*1024);
    struct Tile
    {
        int clouds=0,points=0;
        Packed cloud[2*CloudLimit],point[PointLimit];
    };
    std::vector<Packed> data;
    int dropped=0,visits=0;
    float farM=0;

    template<class Parallel>
    void build(const Field& f,const Lens& l,const Bounds& box,Parallel parallel)
    {
        const auto& cfg=f.cfg;
        farM=std::clamp(3*cfg.visibility,8.f,80.f);
        dropped=visits=0;
        data.resize(Profile+Tiles);
        // A low-frequency density profile per angular grid node. Sample only
        // the wet interval, so looking through glass from air works too.
        parallel(Y+1,[&](int y){
            for (int x=0;x<=X;++x)
            {
                V ray=l.pose.f+l.pose.right*((l.width*float(x)/X-.5f-l.cx)/l.fx)
                              +l.pose.up*((l.cy+.5f-l.height*float(y)/Y)/l.fy);
                ray=ray*(1/ray.length());
                float a=0,b=farM;
                bool wet=box.interval(l.pose.p,ray,a,b);
                float dz=(b-a)/Steps;
                float sum=0;
                for (int j=0;j<Steps/4;++j)
                {
                    float values[4];
                    for (int k=0;k<4;++k)
                    {
                        V p=l.pose.p+ray*(a+(4*j+k+.5f)*dz);
                        sum+=wet && cfg.patchiness>0?Clarity::density(f,p):1;
                        values[k]=sum;
                    }
                    data[(y*(X+1)+x)*(Steps/4)+j]={values[0],values[1],values[2],values[3]};
                }
            }
        });
        std::vector<Tile> bins(Tiles);
        int remaining=VisitLimit;
        auto emit=[&](float x0,float y0,float x1,float y1,auto fn)
        {
            if (x1<0 || y1<0 || x0>=1 || y0>=1) return;
            int left=int(sat(x0)*X),right=std::min(X-1,int(sat(x1)*X));
            int top=int(sat(y0)*Y),bottom=std::min(Y-1,int(sat(y1)*Y));
            int count=(right-left+1)*(bottom-top+1);
            if (count>remaining) { dropped+=count; return; }
            remaining-=count;
            visits+=count;
            for (int y=top;y<=bottom;++y)
                for (int x=left;x<=right;++x) fn(bins[y*X+x]);
        };
        // Recent, compact packets have priority over fading ones. Hard caps
        // bound both the number of expensive intersections and fragment cost.
        for (size_t i=f.packetCount();i>0;--i)
        {
            const auto c=f.opticalPacket(i-1);
            V p=l.pose.local(c.p);
            float r=c.radius;
            if (p.x+r<=0 || p.x-r>farM) continue;
            float u=.5f,v=.5f,dx=1,dy=1;
            if (p.x>r+.001f)
            {
                u=(l.cx+.5f+l.fx*p.y/p.x)/l.width;
                v=(l.cy+.5f-l.fy*p.z/p.x)/l.height;
                dx=l.fx*r*(1+std::abs(p.y/p.x))/(l.width*(p.x-r));
                dy=l.fy*r*(1+std::abs(p.z/p.x))/(l.height*(p.x-r));
            }
            emit(u-dx,v-dy,u+dx,v+dy,[&](Tile& t){
                if (t.clouds>=CloudLimit) { ++dropped; return; }
                int k=2*t.clouds++;
                t.cloud[k]={p.x,p.y,p.z,r};
                t.cloud[k+1]={c.density,c.gas?1.f:0.f,0,0};
            });
        }
        remaining=VisitLimit;
        auto point=[&](const Particle& t){
            if (!box.contains(t.p)) return;
            V p=l.pose.local(t.p);
            if (p.x<.055f || p.x>std::min(farM,10.f)) return;
            float radius=l.fx*t.radius/p.x;
            if (!t.gas) radius+=std::max(0.f,1/p.x-1.25f)*l.fx*.004f;
            if (p.x>2 && radius<.38f) return;
            radius=std::clamp(radius,.85f,48.f);
            float u=(l.cx+.5f+l.fx*p.y/p.x)/l.width;
            float v=(l.cy+.5f-l.fy*p.z/p.x)/l.height;
            float dx=radius/l.width,dy=radius/l.height;
            emit(u-dx,v-dy,u+dx,v+dy,[&](Tile& b){
                if (b.points>=PointLimit) { ++dropped; return; }
                b.point[b.points++]={u,v,p.x,t.gas?radius:-radius};
            });
        };
        for (auto it=f.tracers.rbegin();it!=f.tracers.rend();++it) point(*it);
        snowParticles(f,l,point);
        size_t total=Profile+Tiles;
        for (const auto& b:bins) total+=2*b.clouds+b.points;
        data.reserve(total);
        for (int i=0;i<Tiles;++i)
        {
            const Tile& b=bins[i];
            data[Profile+i]={float(data.size()),float(b.clouds),float(b.points),0};
            data.insert(data.end(),b.cloud,b.cloud+2*b.clouds);
            data.insert(data.end(),b.point,b.point+b.points);
        }
    }
};
}
