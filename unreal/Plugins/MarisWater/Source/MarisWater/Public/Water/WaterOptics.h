#pragma once
#include "WaterClarity.h"

namespace MarisWater
{
struct Lens
{
    Pose pose;
    int width=0, height=0;
    float fx=0,fy=0,cx=0,cy=0,exposure=1;
};
struct Sample { V radiance; float depth; };
inline float waterLength(float z,float dz,float length,float surface)
{
    if (z<surface) return dz>0 ? std::min(length,(surface-z)/dz) : length;
    return dz<0 ? std::max(0.f,length-(surface-z)/dz) : 0.f;
}
// Integral of a compact parabolic profile clipped at both ends of the water segment.
inline float chord(V ray,V center,float r,float start,float end)
{
    float t=ray.dot(center);
    if (t+r<=start || t-r>=end) return 0;
    V d=center-ray*t;
    float h2=r*r-d.dot(d);
    if (h2<=0) return 0;
    float h=std::sqrt(h2);
    float a=std::max(-h,start-t), b=std::min(h,end-t);
    return std::max(0.f,(b-a)*(h2-(a*a+a*b+b*b)/3)/(r*r));
}
// Advect fine structure at the density-weighted intercept. Never sample in screen space.
inline float eddy(V d,float time)
{
    float a=std::sin(d.x*5+d.z*4+.74f*time);
    float b=std::sin(d.y*6-d.x*3+1.3f*a-time);
    float c=std::sin(d.z*9+d.y*4+2*b+.51f*time);
    float fine=std::sin(19*d.y-21*d.z+3*a+4*c-.7f*time);
    return .36f*a+.29f*b+.23f*c+.12f*fine;
}
inline float lightAt(const Lamp& l,V p)
{
    V d=p-l.p;
    float r2=d.dot(d)+.00001f;
    float alignment=l.axis.dot(d)/std::sqrt(r2);
    return l.power*sat((alignment-l.cosAngle)/(1-l.cosAngle)*1.8f)/(.09f+r2);
}
inline float display(float x) { return std::sqrt(std::max(0.f,x)/(1+std::max(0.f,x))); }
inline float wrap(float x) { return x-std::floor(x); }

template<class Draw>
inline void snowParticles(const Field& world,const Lens& lens,Draw draw)
{
    const auto& cfg=world.cfg;
    // Periodic 8 m cells in world space. Camera motion cannot drag the particles.
    for (int i=0;i<int(cfg.snow*12500);++i)
    {
        uint32_t k=hash32(i+cfg.seed);
        float a=uniform(k+3),phase=uniform(k+4)*6.28f;
        float size=a<.82f?.00065f:(a<.988f?.0023f:.006f);
        float speed=cfg.settling*(.45f+size*180);
        V p=world.drift+V{8*uniform(k),8*uniform(k+1),8*uniform(k+2)-speed*world.time};
        p=p+V{.015f*std::sin(phase+world.time),.02f*std::cos(phase+world.time),0};
        V delta=p-lens.pose.p;
        p=lens.pose.p+V{8*wrap(delta.x/8+.5f)-4,8*wrap(delta.y/8+.5f)-4,8*wrap(delta.z/8+.5f)-4};
        V jet=world.vortex(p);
        draw({p+jet*.09f,p-(world.cfg.flow+V{0,0,-speed})*world.lastDt,size*cfg.size,phase,false});
    }
}

struct Optics
{
    static constexpr int Tile=32;
    std::vector<std::vector<int>> bins;
    Clarity clarity;
    Lens previous;
    uint32_t lastTick=0;
    void bin(const Field& world,const Lens& lens)
    {
        int nx=(lens.width+Tile-1)/Tile, ny=(lens.height+Tile-1)/Tile;
        bins.resize(nx*ny);
        for (auto& b:bins) b.clear();
        for (int i=0;i<int(world.packetCount());++i)
        {
            const auto& c=world.opticalPacket(i);
            V p=lens.pose.local(c.p);
            float r=c.radius;
            if (p.x+r<=0) continue;
            int x0=0,x1=nx-1,y0=0,y1=ny-1;
            if (p.x>r+.001f)
            {
                float x=lens.cx+lens.fx*p.y/p.x, y=lens.cy-lens.fy*p.z/p.x;
                float dx=lens.fx*r*(1+std::abs(p.y/p.x))/(p.x-r);
                float dy=lens.fy*r*(1+std::abs(p.z/p.x))/(p.x-r);
                auto cell=[](float v,int n){ return int(std::clamp(v/Tile,0.f,float(n-1))); };
                if (x+dx<0 || y+dy<0 || x-dx>=lens.width || y-dy>=lens.height) continue;
                x0=cell(x-dx,nx); x1=cell(x+dx,nx);
                y0=cell(y-dy,ny); y1=cell(y+dy,ny);
            }
            for (int y=y0;y<=y1;++y)
                for (int x=x0;x<=x1;++x) bins[y*nx+x].push_back(i);
        }
    }
    // Planar output: display RGB, no-medium reference RGB, axial metres, two optical depth maps.
    template<class Read,class Parallel>
    void render(const Field& world,const Lens& lens,float* out,Read read,Parallel parallel)
    {
        const Settings& cfg=world.cfg;
        const int w=lens.width,h=lens.height,n=w*h,nx=(w+Tile-1)/Tile;
        bin(world,lens);
        clarity.build(world,lens,parallel);
        const Pose& view=lens.pose;
        const float k=2.995732f/cfg.visibility; // 5% green-channel linear transmission
        struct Transfer
        {
            V direct{1,1,1}, scatter;
            float mud=0, gas=0, blur=0;
        };
        // Reuse smooth transport over a 2x2 footprint, never downsample RGB
        // or depth. Re-evaluate around geometry edges and the water plane.
        constexpr int TilesPerJob=5;
        int jobsX=(nx+TilesPerJob-1)/TilesPerJob;
        parallel(((h+Tile-1)/Tile)*jobsX,[&](int job){
            int ty=job/jobsX;
            int first=job%jobsX*TilesPerJob;
            for (int tx=first;tx<std::min(nx,first+TilesPerJob);++tx)
            {
                const auto& list=bins[ty*nx+tx];
                auto transport=[&](float x,float y,float depth)
                {
                    V dir=view.f+view.right*((x-lens.cx)/lens.fx)+view.up*((lens.cy-y)/lens.fy);
                    float len=dir.length();
                    dir=dir*(1/len);
                    float far=depth*len;
                    float path=waterLength(view.p.z,dir.z,far,cfg.surface);
                    if (!cfg.enabled || path<=0)
                    {
                        return Transfer{};
                    }
                    float start=view.p.z>=cfg.surface?far-path:0;
                    float before=clarity.integral(x,y,start);
                    float effective=clarity.integral(x,y,start+path)-before;
                    float mud=0, gas=0, moment=0;
                    for (int id:list)
                    {
                        const Cloud& c=world.opticalPacket(id);
                        V center=c.p-view.p;
                        float column=chord(dir,center,c.radius,start,start+path)*c.density;
                        if (c.gas) gas+=column;
                        else if (column>0)
                        {
                            float t=std::clamp(dir.dot(center),start,start+path);
                            mud+=column;
                            moment+=column*t;
                        }
                    }
                    if (mud>0)
                    {
                        V slice=view.p+dir*(moment/mud)-world.drift;
                        float roll=eddy(slice*2.6f,world.time);
                        mud*=3.7f*std::max(.06f,1+1.65f*roll);
                    }
                    gas*=1.35f;

                    float haze=0;
                    for (const Lamp& lamp:world.lamps)
                    {
                        // Quadrature biased to the near field, where inverse-square scattering peaks.
                        float limit=std::min(path,4.f);
                        float sum=0;
                        for (float a:{.09f,.31f,.68f})
                            sum+=lightAt(lamp,view.p+dir*(start+a*limit));
                        float lit=path<=4 ? effective : clarity.integral(x,y,start+limit)-before;
                        haze+=sum*.04f*(1-std::exp(-k*lit-mud-gas));
                    }
                    float optical=k*effective;
                    float green=std::exp(-optical);
                    float red=std::exp(-optical*(1+1.15f*sat((path-.45f)*.7f)));
                    float blue=std::exp(-optical*(.84f+sat(cfg.tint.x-cfg.tint.z)*3));
                    float focus=1;
                    if (cfg.caustics>0 && far<80 && view.p.z+dir.z*far<cfg.surface)
                    {
                        V p=view.p+dir*far;
                        float a=std::sin(7*p.x+3*p.y+world.time);
                        float b=std::sin(6*p.y-2*p.x-.75f*world.time+1.4f*a);
                        float ridge=1/(1+55*(a+b)*(a+b));
                        focus+=cfg.caustics*green*green*(ridge-.13f);
                    }
                    float tm=std::exp(-mud), tg=std::exp(-gas);
                    V tr{red,green,blue};
                    V veil{cfg.tint.x*(1-red),cfg.tint.y*(1-green),cfg.tint.z*(1-blue)};
                    if (clarity.active)
                    {
                        // Denser suspended matter scatters more ambient light.
                        float load=std::clamp(effective/path-1.f,-1.f,1.5f);
                        veil=veil*(1+.28f*load);
                    }
                    V earth{.28f,.195f,.09f};
                    float white=.95f*(1-tg)+haze;
                    V scatter=veil*(tm*tg)+earth*((1-tm)*tg)+V{white,white,white};
                    return Transfer{tr*(tm*tg*focus),scatter,mud,gas,.64f*sat((optical+mud-1)*.6f)};
                };
                for (int y=ty*Tile;y<std::min(h,ty*Tile+Tile);y+=2)
                for (int x=tx*Tile;x<std::min(w,tx*Tile+Tile);x+=2)
                {
                    int i=y*w+x;
                    int dx=int(x+1<w),dy=int(y+1<h);
                    Sample px[4]={read(i),read(i+dx),read(i+dy*w),read(i+dy*w+dx)};
                    float lo=px[0].depth,hi=lo;
                    V avg{};
                    for (auto& v:px)
                    {
                        lo=std::min(lo,v.depth);
                        hi=std::max(hi,v.depth);
                        avg=avg+v.radiance*.25f;
                    }
                    float z=view.p.z+lo*(view.f.z+view.right.z*((x-lens.cx)/lens.fx)
                                               +view.up.z*((lens.cy-y)/lens.fy));
                    float planeMargin=(hi-lo)+hi*(1/lens.fx+1/lens.fy);
                    bool smooth=hi-lo<.015f*lo && std::abs(z-cfg.surface)>planeMargin;
                    Transfer block;
                    if (smooth) block=transport(x+.5f*dx,y+.5f*dy,(lo+hi)*.5f);
                    for (int row=0;row<=dy;++row)
                    for (int col=0;col<=dx;++col)
                    {
                        int j=i+row*w+col;
                        auto& sample=px[row*2+col];
                        const auto t=smooth?block:transport(x+col,y+row,sample.depth);
                        V rgb=sample.radiance*lens.exposure;
                        out[j+3*n]=display(rgb.x); out[j+4*n]=display(rgb.y); out[j+5*n]=display(rgb.z);
                        out[j+6*n]=sample.depth;
                        out[j+7*n]=t.mud; out[j+8*n]=t.gas;
                        if (smooth && t.blur>0) rgb=rgb*(1-t.blur)+avg*(lens.exposure*t.blur);
                        out[j]=display(rgb.x*t.direct.x+t.scatter.x);
                        out[j+n]=display(rgb.y*t.direct.y+t.scatter.y);
                        out[j+2*n]=display(rgb.z*t.direct.z+t.scatter.z);
                    }
                }
            }
        });
        if (cfg.enabled) particles(world,lens,out);
        previous=lens; lastTick=world.tick;
    }

    void particles(const Field& world,const Lens& lens,float* out)
    {
        int w=lens.width,h=lens.height,n=w*h;
        const auto& cfg=world.cfg;
        bool history=lastTick>0 && lastTick+1==world.tick;
        auto draw=[&](const Particle& t)
        {
            V p=lens.pose.local(t.p);
            if (p.x<.055f || t.p.z>=cfg.surface) return;
            float u=lens.cx+lens.fx*p.y/p.x,v=lens.cy-lens.fy*p.z/p.x;
            if (u< -70 || v< -70 || u>w+70 || v>h+70) return;
            float dist=p.length();
            float column=dist;
            if (clarity.active)
            {
                float px=std::clamp(u,0.f,float(w-1)),py=std::clamp(v,0.f,float(h-1));
                float start=dist-waterLength(lens.pose.p.z,(t.p.z-lens.pose.p.z)/dist,dist,cfg.surface);
                column=clarity.integral(px,py,dist)-clarity.integral(px,py,start);
            }
            float tr=std::exp(-2.995732f*column/cfg.visibility);
            if (tr<.01f) return;
            float blur=t.gas?0.f:std::max(0.f,1/p.x-1.25f)*lens.fx*.004f;
            float r=std::clamp(lens.fx*t.radius/p.x+blur,.78f,48.f);
            float dx=0,dy=0;
            if (history)
            {
                V q=previous.pose.local(t.previous);
                if (q.x>.055f)
                {
                    float shutter=std::min(.6f,.007f/world.lastDt);
                    dx=std::clamp((previous.cx+previous.fx*q.y/q.x-u)*shutter,-10.f,10.f);
                    dy=std::clamp((previous.cy-previous.fy*q.z/q.x-v)*shutter,-10.f,10.f);
                }
            }
            float stretch=dx*dx+dy*dy;
            float light=0;
            for (auto& l:world.lamps) light+=lightAt(l,t.p);
            float extent=r+std::sqrt(stretch)+1;
            float squash=t.gas ? 1+.33f*sat(t.radius*110) : 1+.23f*std::sin(t.phase+world.time);
            for (int y=std::max(0,int(v-extent));y<=std::min(h-1,int(v+extent));++y)
            for (int x=std::max(0,int(u-extent));x<=std::min(w-1,int(u+extent));++x)
            {
                int i=y*w+x;
                if (out[i+6*n]<=p.x) continue;
                float a=sat(((x-u)*dx+(y-v)*dy)/(stretch+.0001f));
                float xx=(x-u-a*dx)/r, yy=(y-v-a*dy)*squash/r;
                float d=xx*xx+yy*yy;
                if (!t.gas && r>1.8f && blur<.5f) d*=1+.26f*std::sin(6*xx+4*yy+t.phase);
                if (d>=1) continue;
                float weight=tr/(1+stretch*.05f);
                if (t.gas)
                {
                    float ring=sat(1-std::abs(d-.76f)*4.5f);
                    float glint=sat(1-10*((xx+.35f)*(xx+.35f)+(yy+.5f)*(yy+.5f)));
                    float reflection=sat(.08f+ring*.85f+glint+(.8f-sat(r*.34f)));
                    int j=std::clamp(int(y-yy*r*.41f),0,h-1)*w+std::clamp(int(x-xx*r*.41f),0,w-1);
                    if (out[j+6*n]<p.x) j=i;
                    for (int c=0;c<3;++c)
                    {
                        float& dst=out[i+c*n];
                        float src=out[j+c*n];
                        dst+=weight*(src+(1-src)*reflection-dst);
                    }
                }
                else
                {
                    float opacity=weight*sat((1-d)*1.55f)*(.44f+.45f*sat(light))/(1+.15f*blur);
                    float value=sat((t.phase<2?.05f:.74f)+light*.64f);
                    for (int c=0;c<3;++c) out[i+c*n]+=opacity*(value-out[i+c*n]);
                }
            }
        };
        snowParticles(world,lens,draw);
        for (const auto& t:world.tracers) draw(t);
    }
};
}
