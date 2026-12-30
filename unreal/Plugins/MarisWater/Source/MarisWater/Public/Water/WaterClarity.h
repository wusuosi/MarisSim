#pragma once
#include "WaterField.h"
#include <array>

namespace MarisWater
{
// A continuous, positive optical density field in metres. Sample on a coarse
// angular grid and integrate along each ray once per view. Query at the real
// surface depth so the background never leaks through silhouettes.
struct Clarity
{
    static constexpr int Steps=40;
    using Ray=std::array<float,Steps+1>;
    std::vector<Ray> grid;
    int stride=0, pitch=1;
    float step=1;
    bool active=false;
    static float mix(float a,float b,float u) { return a+(b-a)*u; }

    // Seeded value noise with smooth joins, independent of the pixel grid.
    static float noise(V p,uint32_t seed)
    {
        float x=std::floor(p.x), y=std::floor(p.y), z=std::floor(p.z);
        auto fade=[](float t){ return t*t*(3-2*t); };
        float u=fade(p.x-x), v=fade(p.y-y), w=fade(p.z-z);
        constexpr uint32_t X=0x8da6b343u, Y=0xd8163841u, Z=0xcb1ab31fu;
        uint32_t id=seed+uint32_t(int(x))*X+uint32_t(int(y))*Y+uint32_t(int(z))*Z;
        auto row=[&](uint32_t k){return mix(uniform(k),uniform(k+X),u);};
        return 2*mix(mix(row(id),row(id+Y),v),mix(row(id+Z),row(id+Z+Y),v),w)-1;
    }
    static float density(const Field& field,V position)
    {
        const auto& s=field.cfg;
        V p=(position-field.drift)*(1/s.patchM);
        // Tilt the layers to break alignment with the pool. Fine eddies move
        // a little relative to the larger suspended masses.
        V q{.89f*p.x+.45f*p.y, .89f*p.y-.45f*p.x, 1.32f*p.z+.27f*p.y};
        float roll=noise(q*1.46f+V{.028f*field.time,0,0},s.seed^0x2ac78f3du);
        q=q+V{.29f*roll,-.24f*roll,.36f*roll};
        float coarse=noise(q,s.seed);
        V warp{.31f*coarse,.035f*field.time,-.28f*coarse};
        float fine=noise(q*2.63f+warp,s.seed^0x79b38619u);
        float a=std::max(0.f,1+1.92f*(coarse+.44f*fine));
        // The squared term makes denser streaks rarer than clear pockets.
        float factor=std::min(4.5f,.085f+.59f*a*a);
        return mix(1.f,factor,s.patchiness);
    }

    template<class Camera,class Parallel>
    void build(const Field& field,const Camera& camera,Parallel parallel)
    {
        active=field.cfg.enabled && field.cfg.patchiness>0;
        if (!active) return;
        pitch=std::clamp(int(std::min(camera.fx,camera.fy)/40),2,12);
        stride=(camera.width+pitch-1)/pitch+1;
        int rows=(camera.height+pitch-1)/pitch+1;
        grid.resize(stride*rows);
        step=field.cfg.patchM*.21f;
        const Pose& view=camera.pose;
        parallel(rows,[&](int y){
            V vertical=view.up*((camera.cy-y*pitch)/camera.fy);
            for (int x=0;x<stride;++x)
            {
                V d=view.f+vertical+view.right*((x*pitch-camera.cx)/camera.fx);
                d=d*(step/d.length());
                Ray& ray=grid[y*stride+x];
                ray[0]=0;
                for (int j=0;j<Steps;++j)
                    ray[j+1]=ray[j]+step*density(field,view.p+d*(j+.5f));
            }
        });
    }
    // Cumulative effective distance. Beyond the resolved volume continue
    // at the nominal density, with no jump in transmittance.
    float integral(float x,float y,float distance) const
    {
        if (!active || distance<=0) return distance;
        float u=x/pitch,v=y/pitch;
        int i=int(u),j=int(v);
        float f=std::min(float(Steps),distance/step);
        int k=std::min(Steps-1,int(f));
        auto sample=[&](int id){ const Ray& r=grid[id]; return mix(r[k],r[k+1],f-k); };
        auto line=[&](int id){return mix(sample(id),sample(id+1),u-i);};
        int id=j*stride+i;
        return mix(line(id),line(id+stride),v-j)+std::max(0.f,distance-step*Steps);
    }
};
}
