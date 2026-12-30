#pragma once
// Metres, X forward, Y right, Z up. No dependency on engine time or global RNG.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include <iterator>
#include "MediumProfile.h"

namespace MarisWater
{
struct V
{
    float x=0, y=0, z=0;
    V operator+(V b) const { return {x+b.x, y+b.y, z+b.z}; }
    V operator-(V b) const { return {x-b.x, y-b.y, z-b.z}; }
    V operator*(float k) const { return {x*k, y*k, z*k}; }
    float dot(V b) const { return x*b.x+y*b.y+z*b.z; }
    float length() const { return std::sqrt(dot(*this)); }
};
struct Pose
{
    V p, f{1,0,0}, right{0,1,0}, up{0,0,1};
    V local(V world) const
    {
        V d=world-p;
        return {d.dot(f), d.dot(right), d.dot(up)};
    }
};
inline float sat(float v) { return std::clamp(v,0.f,1.f); }
inline uint32_t hash32(uint32_t v)
{
    v ^= v>>16; v *= 0x7feb352du; v ^= v>>15; v *= 0x846ca68bu;
    return v^(v>>16);
}
inline float uniform(uint32_t v) { return (hash32(v)>>8)*(1.f/16777216); }

struct Response
{
    float noise=0, extinction=0, silt=0, bubbles=0, siltLoss=0, bubbleLoss=0, tail=0, decay=1;
};
struct Source
{
    V start, end;
    float rate=0, radius=.12f;
    bool gas=true;
};
// Group boundary of the generated source profile. Each group retains its
// internal volume ratios. Only the visible group follows the size control.
static_assert(std::size(Profile::GasRadius)==4 && Profile::GasRadius[1]<50.e-6f &&
              Profile::GasRadius[2]*.1f>=50.e-6f && Profile::GasRadius[3]*5.f<=.1f);
inline constexpr float MicroShare=Profile::GasShare[0]+Profile::GasShare[1];
inline constexpr float LargeShare=Profile::GasShare[2]+Profile::GasShare[3];
static_assert(MicroShare>0 && LargeShare>0);

struct GasSettings
{
    float microShare=MicroShare;
    float microDecay=.58f, largeDecay=.58f;
};
struct GasPopulation
{
    // Keep both fractions. Inferring the minority by subtraction each
    // step loses it once the other population approaches unity.
    float microShare, largeShare, microDecay, largeDecay;
    GasPopulation(const GasSettings& s={})
        : microShare(s.microShare), largeShare(1-s.microShare),
          microDecay(s.microDecay), largeDecay(s.largeDecay) {}
    // Return the surviving volume fraction. Diffusion of the packet itself
    // is accounted for once, separately, in Field::advance.
    float advance(float dt)
    {
        if (microDecay==largeDecay) return std::exp(-dt*largeDecay);
        float small=microShare*std::exp(-dt*microDecay);
        float large=largeShare*std::exp(-dt*largeDecay);
        float total=small+large;
        microShare=small/total;
        largeShare=large/total;
        return total;
    }
};
struct Settings
{
    bool enabled=false;
    uint32_t seed=17;
    float patchiness=0, patchM=1.6f;
    float visibility=12, sediment=0, snow=0, size=1, settling=.025f;
    float surface=0, wake=0, bed=0, caustics=0, gasSize=1;
    GasSettings gas;
    V tint{.055f,.29f,.33f}, flow;
    std::vector<Source> sources;
    Response lf, hf;
};
struct Jet { V p, velocity; float power; };
struct Bed { V p; float strength; };
struct Lamp { V p, axis; float cosAngle, power; };
struct Cloud
{
    V p, velocity;
    float radius, density, age, floor;
    uint32_t key;
    bool gas;
    GasPopulation population{};
    float gasSize=1;
};
struct Particle
{
    V p, previous;
    float radius, phase;
    bool gas;
};

// The simulation thread publishes this frame once after advection. Positions
// and velocities are still in MarisWater metres (Y right). Tracers carry
// no mass. The two spectra contain absolute number densities per metre.
template<size_t N>
struct Spectrum
{
    // Own all three arrays. The bridge borrows them only after publication.
    float radius[N]{}, width[N]{};
    float density[N]{};
    void populate(double volume, const float (&r)[N], const float (&da)[N], const float (&share)[N])
    {
        for (size_t i=0;i<N;++i) set(i,volume*share[i],r[i],da[i]);
    }
    void set(size_t i,double volume,float r,float da)
    {
        radius[i]=r;
        width[i]=da;
        density[i]=float(volume/(4.188790204786391*r*r*r*da));
    }
};
struct Packet
{
    V p, velocity;
    float radius, temperatureC, salinityPsu, pressurePa, sedimentMgL, gasFraction;
    uint32_t key;
    Spectrum<std::size(Profile::SandRadius)> sand;
    Spectrum<std::size(Profile::GasRadius)> gas;
    // Preserve the optical calibration at the reference packet loading.
    float opticalDensity() const
    {
        return sedimentMgL/Profile::SandMgL+gasFraction/Profile::GasFraction;
    }
};
struct MediumFrame
{
    double timestampSec=0;
    float surfaceZ=0;
    uint32_t tick=0;
    bool published=false;
    std::vector<Packet> packets;
    bool matches(double seconds, uint32_t step) const
    {
        return published && step==tick && std::abs(timestampSec-seconds)<=1.e-9;
    }
};

// Each emission is a Lagrangian packet. Graphics samples are tracers, not an
// additional mass source. Cap work even when many vehicles overlap.
struct Field
{
    static constexpr int MaxClouds=384;
    static constexpr int MaxTracers=16384;
    Settings cfg;
    std::vector<Cloud> clouds;
    std::vector<Particle> tracers;
    std::vector<Jet> jets;
    std::vector<Bed> beds;
    std::vector<Lamp> lamps;
    float time=0, untilEmission=0, lastDt=0;
    uint32_t serial=0, tick=0, dropped=0;
    V drift;

    MediumFrame frame;

    // Called between simulation and sensor capture, never per sensor.
    void publish(double seconds,float temperatureC=Profile::Temperature,float salinityPsu=Profile::Salinity)
    {
        frame.timestampSec=seconds;
        frame.surfaceZ=cfg.surface;
        frame.tick=tick;
        frame.published=true;
        frame.packets.clear();
        if (!cfg.enabled) return;
        frame.packets.reserve(clouds.size());
        for (const Cloud& c:clouds)
        {
            Packet q{};
            q.key=c.key;
            q.p=c.p;
            q.velocity=flowAt(c);
            q.radius=c.radius;
            q.temperatureC=temperatureC;
            q.salinityPsu=salinityPsu;
            q.pressurePa=Profile::Pressure+1025.f*9.80665f*(cfg.surface-c.p.z-Profile::Depth);
            if (c.gas)
            {
                q.gasFraction=Profile::GasFraction*c.density;
                const auto& pop=c.population;
                for (size_t i=0;i<std::size(Profile::GasRadius);++i)
                {
                    const bool micro=i<2;
                    const float scale=micro ? 1.f : c.gasSize;
                    const double group=micro ? pop.microShare : pop.largeShare;
                    const double share=group/(micro ? MicroShare : LargeShare)*Profile::GasShare[i];
                    q.gas.set(i,q.gasFraction*share,Profile::GasRadius[i]*scale,Profile::GasWidth[i]*scale);
                }
            }
            else
            {
                q.sedimentMgL=Profile::SandMgL*c.density;
                q.sand.populate(q.sedimentMgL*.001/2650.,Profile::SandRadius,Profile::SandWidth,Profile::SandShare);
            }
            frame.packets.push_back(q);
        }
    }
    // Editor preview can render without a simulation clock. Session optics
    // consume the very same frozen packet centres, supports and loads as FLS.
    Cloud opticalPacket(size_t i) const
    {
        if (!frame.published) return clouds[i];
        const auto& p=frame.packets[i];
        return {p.p,p.velocity,p.radius,p.opticalDensity(),0,0,p.key,p.gasFraction>0};
    }
    size_t packetCount() const { return frame.published ? frame.packets.size() : clouds.size(); }
    V flowAt(const Cloud& c) const
    {
        float phase=uniform(c.key)*6.283185f+c.age*3;
        V roll{.034f*std::cos(phase),.043f*std::sin(phase),c.gas ? .20f : -cfg.settling*2};
        return cfg.flow+c.velocity+roll+vortex(c.p);
    }

    void reset()
    {
        frame={};
        clouds.clear(); tracers.clear(); tracerVelocity.clear(); life.clear(); beginInputs();
        serial=tick=dropped=0; time=untilEmission=lastDt=0; drift={};
    }
    void beginInputs() { jets.clear(); beds.clear(); lamps.clear(); }
    void emit(V p, V velocity, float radius, float density, bool gas)
    {
        if (density<=0 || p.z>=cfg.surface) return;
        if (clouds.size()>=MaxClouds)
        {
            // Recycle the weakest packet instead of growing the simulation.
            auto it=std::min_element(clouds.begin(),clouds.end(),
                [](const Cloud& a,const Cloud& b){ return a.density<b.density; });
            ++dropped;
            if (it->density>density) return;
            clouds.erase(it);
        }
        uint32_t key=hash32(++serial+cfg.seed);
        clouds.push_back({p,velocity,radius,density,0,p.z-radius,key,gas,cfg.gas,cfg.gasSize});
        // Optical tracers represent only the resolved part of the source.
        if (gas && cfg.gas.microShare==1) return;
        float visible=gas ? density*(1-cfg.gas.microShare)/LargeShare : density;
        int count=int(1+std::min(1.f,visible)*42);
        for (int i=0;i<count && tracers.size()<MaxTracers;++i)
        {
            uint32_t k=hash32(key+i);
            V offset{uniform(k)-.5f,uniform(k+1)-.5f,uniform(k+2)-.5f};
            float u=uniform(k+3);
            float r=gas ? (Profile::GasRadius[2]+(Profile::GasRadius[3]-Profile::GasRadius[2])*u*u*u*u)*cfg.gasSize : (.0005f+.003f*u)*cfg.size;
            V pos=p+offset*radius;
            tracers.push_back({pos,pos,r,uniform(k+4)*6.283185f,gas});
            tracerVelocity.push_back(velocity); life.push_back(0);
        }
    }
    void release()
    {
        for (const Source& src:cfg.sources)
        {
            if (src.rate<=0) continue;
            int n=std::clamp(int((src.end-src.start).length()/(src.radius*1.6f))+1,1,20);
            for (int i=0;i<n;++i)
            {
                float u=(i+.15f+.7f*uniform(serial+cfg.seed))/n;
                V p=src.start+(src.end-src.start)*u;
                V impulse{};
                if (!src.gas)
                {
                    float spin=uniform(serial+cfg.seed+7)*6.283185f;
                    impulse=V{std::cos(spin),std::sin(spin),.62f+std::cos(3*spin)}*src.radius;
                }
                emit(p,impulse,src.radius,src.rate,src.gas);
            }
        }
        for (const Bed& b:beds)
            emit(b.p+V{0,0,.18f},{0,0,.38f},.18f,cfg.bed*b.strength,false);
        for (const Jet& j:jets)
            emit(j.p,j.velocity,.095f,cfg.wake*j.power,true);
    }
    V vortex(V p) const
    {
        V out{};
        for (const Jet& j:jets)
        {
            V d=p-j.p;
            float q=d.dot(d);
            if (q>.36f) continue;
            float w=(1-q/.36f)*j.power;
            V a=j.velocity;
            V spin{a.y*d.z-a.z*d.y,a.z*d.x-a.x*d.z,a.x*d.y-a.y*d.x};
            out=out+(spin*4.f-d*2.f+a*.45f)*(w*w);
        }
        return out;
    }
    void advance(float dt)
    {
        if (!cfg.enabled) return;
        frame.published=false;
        ++tick; lastDt=dt;
        for (auto& t:tracers) t.previous=t.p;
        while (dt>1e-6f)
        {
            if (untilEmission<=1e-6f) { release(); untilEmission=.2f; }
            float step=std::min({dt,.05f,untilEmission});
            dt-=step; untilEmission-=step; time+=step;
            drift=drift+cfg.flow*step;
            for (Cloud& c:clouds)
            {
                c.age+=step;
                c.p=c.p+flowAt(c)*step;
                c.velocity=c.velocity*std::exp(-step*2.2f);
                float old=c.radius;
                c.radius+=step*(c.gas?.014f:.055f);
                float ratio=old/c.radius;
                float survival=c.gas ? c.population.advance(step) : std::exp(-step*.16f);
                c.density*=ratio*ratio*ratio*survival;
            }
            clouds.erase(std::remove_if(clouds.begin(),clouds.end(),[&](const Cloud& c){
                return c.density<.006f || c.p.z>=cfg.surface || (!c.gas && c.p.z<c.floor);
            }),clouds.end());

            for (size_t i=0;i<tracers.size();)
            {
                auto& t=tracers[i];
                auto& v=tracerVelocity[i];
                float f=t.phase+time*6, w=t.gas?t.radius*11:.012f;
                float vz=t.gas?.052f+std::min(.38f,32*t.radius):-cfg.settling*(.6f+500*t.radius);
                V vel=cfg.flow+v+vortex(t.p)+V{w*std::sin(f),w*std::cos(f),vz};
                t.p=t.p+vel*step;
                v=v*std::exp(-step*2.2f);
                if (t.p.z>=cfg.surface || (life[i]+=step)>6.f)
                {
                    t=tracers.back(); v=tracerVelocity.back(); life[i]=life.back();
                    tracers.pop_back(); tracerVelocity.pop_back(); life.pop_back();
                }
                else ++i;
            }
        }
    }
private:
    std::vector<V> tracerVelocity;
    std::vector<float> life;
};
}
