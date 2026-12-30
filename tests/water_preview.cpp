// Standalone CPU contract for the same per-view buffers consumed by WaterPS.
#include "Water/WaterPreview.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace MarisWater;
struct Parallel
{
    template<typename F> void operator()(int n,F f) const
    {
#pragma omp parallel for schedule(static) num_threads(6)
        for (int y=0;y<n;y++) f(y);
    }
};

static void validate(const ViewPacket& packet)
{
    using P=ViewPacket;
    assert(packet.visits<=2*P::VisitLimit);
    assert(packet.data.size()<=P::MaxEntries);
    size_t offset=P::Profile+P::Tiles;
    for (int i=0;i<P::Tiles;++i)
    {
        const Packed tile=packet.data[P::Profile+i];
        assert(tile.x==offset && tile.y>=0 && tile.y<=P::CloudLimit && tile.z>=0 && tile.z<=P::PointLimit);
        offset+=2*int(tile.y)+int(tile.z);
    }
    assert(offset==packet.data.size());
    for (auto v:packet.data) assert(std::isfinite(v.x+v.y+v.z+v.w));
}

static void check(const Lens& lens)
{
    Bounds lab;
    float a=0,b=100;
    assert(lab.interval({0,0,1},{0,0,-1},a,b) && a==1 && std::abs(b-2.34f)<1e-5f);
    a=0; b=.5f;
    assert(!lab.interval({0,0,1},{0,0,-1},a,b)); // occluder in air
    a=0; b=50;
    assert(!lab.interval({0,2,-.6f},{1,0,0},a,b));
    a=0; b=50;
    assert(lab.interval(lens.pose.p,lens.pose.f,a,b) && a==0 && std::abs(b-4.8f)<1e-5f);

    Preview ui;
    Field f;
    f.cfg.lf.noise=.25f;
    f.cfg.hf.extinction=.35f;
    ui.settings.snow=0;
    ui.settings.patchiness=0;
    ui.apply(f);
    assert(f.cfg.enabled && f.cfg.lf.noise==.25f && f.cfg.hf.extinction==.35f);
    ViewPacket p;
    p.build(f,lens,lab,Parallel{});
    validate(p);
    assert(p.data.size()==p.Profile+p.Tiles);
    for (int i=0;i<p.Profile;++i)
    {
        Packed v=p.data[i];
        assert(v.x==4*(i%3)+1 && v.y==v.x+1 && v.z==v.x+2 && v.w==v.x+3);
    }
    ui.source=1;
    ui.emitter={-.4f,-.3f,-.6f};
    ui.settings.patchiness=.85f;
    ui.apply(f);
    assert(f.cfg.sources.size()==1 && f.cfg.sources[0].gas);
    f.advance(1.f/30);
    p.build(f,lens,lab,Parallel{});
    validate(p);
    assert(f.tick==1 && f.clouds.size()==1 && f.clouds[0].p.z>-.6f && p.visits>0);
    assert(p.data[0].x!=p.data[1000].x);
    auto side=[](const ViewPacket& packet){
        int sum=0,count=0;
        for (int i=0;i<packet.Tiles;++i)
            if (packet.data[packet.Profile+i].y>0) { sum+=i%packet.X; ++count; }
        assert(count);
        return float(sum)/count;
    };
    assert(side(p)<p.X/2);
    Lens moved=lens;
    moved.pose.p.y=-.6f;
    ViewPacket other;
    other.build(f,moved,lab,Parallel{});
    assert(side(other)>p.X/2);
    other.build(f,lens,lab,Parallel{});
    assert(f.tick==1 && p.data.size()==other.data.size());
    assert(!std::memcmp(p.data.data(),other.data.data(),p.data.size()*sizeof(Packed)));
    ui.source=0;
    ui.apply(f);
    assert(f.cfg.sources.empty() && !f.clouds.empty());
    f.advance(7);
    assert(f.tracers.empty() && f.clouds.empty());
    ui.source=3;
    ui.apply(f);
    f.advance(.21f);
    assert(!f.clouds.empty() && !f.clouds[0].gas);
    f.reset();
    assert(!f.tick && !f.serial && f.clouds.empty() && f.tracers.empty());
}

static void bench(const Field& f,const Lens& lens,Bounds box,int frames,int span)
{
    std::vector<double> ms;
    int bytes=0,dropped=0,visits=0;
    for (int i=-5;i<frames;++i)
    {
        using Clock=std::chrono::steady_clock;
        auto start=Clock::now();
        ViewPacket p;
        p.build(f,lens,box,Parallel{});
        auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        if (i>=0) ms.push_back(elapsed);
        validate(p);
        bytes=int(p.data.size()*sizeof(Packed));
        dropped=p.dropped;
        visits=p.visits;
    }
    std::sort(ms.begin(),ms.end());
    if (span==0) assert(dropped>0 && visits>ViewPacket::VisitLimit);
    std::printf("span_m=%d frames=%d clouds=%zu particles=%zu visits=%d clipped=%d bytes=%d p50_ms=%.3f p95_ms=%.3f\n",
        span,frames,f.clouds.size(),f.tracers.size(),visits,dropped,bytes,ms[frames/2],ms[(frames*95-1)/100]);
}

int main(int argc,char**)
{
    const Lens lens{{{-1.8f,0,-.6f}},1920,1080,960,960,959.5f,539.5f,1};
    check(lens);
    Field f;
    Preview ui;
    ui.preset(4); ui.source=2; ui.strength=1;
    ui.apply(f);
    for (int i=0;i<150;++i) f.advance(1.f/30);
    int frames=argc>1?200:2;
    for (int span:{6,1000,10000})
    {
        Bounds box;
        box.low.x=-.5f*span; box.high.x=.5f*span;
        box.low.y=-.25f*span; box.high.y=.25f*span;
        bench(f,lens,box,frames,span);
    }
    // Put the maximum number of tracers and clouds against a tiny lens.
    // Keep both simulation arrays intact when the visual caps engage.
    const V point=lens.pose.p+V{.06f,0,0};
    f.clouds.assign(f.MaxClouds,{point,{},.2f,1,0,0,0,true});
    f.tracers.assign(f.MaxTracers,{point,point,.04f,0,true});
    bench(f,{{lens.pose.p},64,64,128,128,31.5f,31.5f,1},{},frames,0);
    assert(f.tick==150 && f.clouds.size()==f.MaxClouds && f.tracers.size()==f.MaxTracers);
}
