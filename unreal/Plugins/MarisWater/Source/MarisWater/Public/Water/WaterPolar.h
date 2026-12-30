// preview-only: display-domain approximation for interactive water inspection.
// Excluded from S5 acceptance, CleanIQ, SceneGT and paired denoising exports.
#pragma once
#include "WaterField.h"
namespace MarisWater
{
struct Fan
{
    Pose pose;
    int rows, beams;
    float nearM, farM, horizontalRad, verticalRad;
    bool high;
};

// Separate receiver-domain approximation. Never feeds synthetic energy back
// into the native pressure, direct, GT or multipath buffers.
struct ClearPath { bool operator()(const Cloud&) const { return true; } };
template<class Parallel,class Visible=ClearPath>
void polar(const Field& world,const Fan& fan,const float* raw,float* layers,Parallel parallel,Visible clearPath={})
{
    int rows=fan.rows, beams=fan.beams, n=rows*beams;
    float* mud=layers+n;
    float* gas=layers+2*n;
    float* shadow=layers+3*n;
    std::fill_n(layers,4*n,0.f);
    const Settings& cfg=world.cfg;
    if (!cfg.enabled || fan.farM<=fan.nearM)
    {
        std::copy_n(raw,n,layers);
        return;
    }
    const auto& profile=fan.high?cfg.hf:cfg.lf;
    float dr=(fan.farM-fan.nearM)/rows;
    float da=fan.horizontalRad/beams;
    float decay=std::exp(-dr/profile.decay);
    struct Patch { V p; float radius, strength, range; bool gas; };
    std::vector<Patch> patches;
    for (const Cloud& c:world.clouds)
    {
        V p=fan.pose.local(c.p);
        float r=p.length();
        if (p.x+c.radius<=0 || r-c.radius>fan.farM) continue;
        float el=std::atan2(std::abs(p.z),std::hypot(p.x,p.y));
        float edge=std::max(0.f,el-.5f*fan.verticalRad);
        float dz=r*std::sin(edge);
        if (dz>=c.radius || !clearPath(c)) continue;
        float radius=std::sqrt(c.radius*c.radius-dz*dz);
        float amp=c.density*radius/c.radius;
        patches.push_back({p,radius,amp,r,c.gas});
    }
    // Assign contiguous sets of beams to workers. Each beam integrates only
    // the intervals touched by clouds, then sweeps range once, near to far.
    parallel((beams+31)/32,[&](int block){
        for (int b=block*32;b<std::min(beams,block*32+32);++b)
        {
            float angle=(b+.5f)*da-.5f*fan.horizontalRad;
            float cs=std::cos(angle),sn=std::sin(angle);
            float attenuation=0,tail=0;
            for (const Patch& c:patches)
            {
                float lateral=c.p.y*cs-c.p.x*sn;
                float h2=c.radius*c.radius-lateral*lateral;
                if (h2<=0 || (c.p.x*cs+c.p.y*sn<0 && c.range>c.radius)) continue;
                float half=std::sqrt(h2);
                float amp=c.strength*h2/(c.radius*c.radius);
                float start=(c.range-half-fan.nearM)/dr,end=(c.range+half-fan.nearM)/dr;
                if (start<0)
                {
                    float span=std::max(0.f,std::min(fan.nearM,c.range+half)-std::max(0.f,c.range-half));
                    attenuation+=span*amp*(c.gas?profile.bubbleLoss:profile.siltLoss)*(2.f/3);
                }
                for (int j=std::max(0,int(start));j<std::min(rows,int(end)+1);++j)
                {
                    float d=(fan.nearM+(j+.5f)*dr-c.range)/half;
                    (c.gas?gas:mud)[j*beams+b]+=amp*sat(1-d*d);
                }
            }
            for (int j=0;j<rows;++j)
            {
                int i=j*beams+b;
                float r=fan.nearM+(j+.5f)*dr;
                float visible=std::exp(-attenuation);
                shadow[i]=1-visible;
                float through=std::exp(-profile.extinction*cfg.sediment*r);
                float random=uniform(uint32_t(i)^hash32(world.tick+cfg.seed));
                float speckle=random*random;
                float noise=cfg.sediment*profile.noise*speckle*(1-r/fan.farM);
                float echo=profile.silt*mud[i]*(.4f+.6f*speckle)
                          +profile.bubbles*gas[i]*(.45f+.85f*random);
                layers[i]=sat(visible*(raw[i]*through+noise+echo)+tail);
                tail=decay*tail+(1-decay)*profile.tail*visible*gas[i];
                attenuation+=dr*(profile.siltLoss*mud[i]+profile.bubbleLoss*gas[i]);
            }
        }
    });
}
}
