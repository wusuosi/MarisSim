#pragma once
#include "WaterOptics.h"

namespace MarisWater
{
// Residual response of the lab camera on the existing fixed-EV UE final
// colour stream. All RGB below is display-referred, in 8-bit code values.
// This does not invert the UE tone curve or claim measured spectral constants.
struct LabCamera
{
    Field water;
    Clarity clarity;
    std::vector<V> exposed, horizontal;

    LabCamera()
    {
        auto& s=water.cfg;
        s.enabled=true;
        s.visibility=3.25f;
        s.patchM=.92f;
        s.patchiness=.18f;
        s.flow={.009f,.016f,0};
        s.caustics=.12f;
        s.tint={21.f/255,39.f/255,32.f/255};
    }

    static float smooth(float x)
    {
        x=sat(x);
        return x*x*(3-2*x);
    }
    static bool inside(V p)
    {
        return std::abs(p.x)<3 && std::abs(p.y)<1.5f && p.z<0 && p.z>-1.34f;
    }
    static float exitAt(float p,float v,float extent)
    {
        return (extent-(v<0?-p:p))/std::max(std::abs(v),1.e-6f);
    }
    // Reflect a ray about the perturbed air/water interface. Only the
    // reflected light is resampled, never the camera projection itself.
    template<class Read>
    static float reflection(const Lens& lens,V d,V p,float time,Read read)
    {
        float a=std::sin(8*p.x+4*p.y+time*1.6f);
        float b=std::sin(13*p.y-3*p.x+.84f*a-time*1.2f);
        float c=std::sin(21*p.x+14*p.y+1.6f*b+.86f*time);
        V normal{.038f*a+.016f*c,.049f*b+.012f*c,1};
        V r=d-normal*(2*d.dot(normal)/normal.dot(normal));
        float reach=std::min(exitAt(p.x,r.x,3),exitAt(p.y,r.y,1.5f));
        V q=p+r*reach-lens.pose.p;
        float z=std::max(.001f,lens.pose.f.dot(q));
        float x=std::clamp(lens.cx+lens.fx*lens.pose.right.dot(q)/z,0.f,float(lens.width-1));
        float y=std::clamp(lens.cy-lens.fy*lens.pose.up.dot(q)/z,0.f,float(lens.height-1));
        int i=int(x),j=int(y);
        auto line=[&](int row) {
            int k=row*lens.width;
            return Clarity::mix(read(k+i).y,read(k+std::min(i+1,lens.width-1)).y,x-i);
        };
        float echo=Clarity::mix(line(j),line(std::min(j+1,lens.height-1)),y-j);
        float crest=1/(1+28*(a+b+.3f*c)*(a+b+.3f*c));
        return (std::min(160.f,echo)-45)*.15f+3.2f*(a+b+.4f*c)+12*crest;
    }

    // Read and write may share storage. Both parallel passes complete before
    // the first output byte is written. Air and out-of-pool views bypass it.
    template<class Read,class Write,class Parallel>
    void render(const Lens& lens,float seconds,Read read,Write write,Parallel parallel)
    {
        const V eye=lens.pose.p;
        if (!inside(eye)) return;
        const int w=lens.width,h=lens.height;
        const auto& cfg=water.cfg;
        water.time=seconds;
        water.drift=cfg.flow*seconds;
        clarity.build(water,lens,parallel);
        exposed.resize(w*h);
        horizontal.resize(w*h);
        const float k=2.995732f/cfg.visibility;
        const V centre{0,0,-.8f};
        parallel(h,[&](int y){
            V row=lens.pose.f+lens.pose.up*((lens.cy-y)/lens.fy);
            for (int x=0;x<w;++x)
            {
                int i=y*w+x;
                V u=read(i);
                V ray=row+lens.pose.right*((x-lens.cx)/lens.fx);
                float norm=ray.length();
                V d=ray*(1/norm);
                // Bound the water path at glass (not at the room behind it).
                float wall=std::min(exitAt(eye.x,d.x,3),exitAt(eye.y,d.y,1.5f));
                float vertical=exitAt(eye.z+.67f,d.z,.67f);
                float far=std::min(wall,vertical);
                V p=eye+d*far;
                float floor=d.z<0 ? smooth((wall-vertical)*3) : 0;
                float top=d.z>0 ? smooth((wall-vertical)*3) : 0;
                // No depth in the recorded LDR stream. Bright neutral returns
                // inside the central work volume can lie well before the glass.
                float along=std::clamp((centre-eye).dot(d),0.f,far);
                V delta=eye+d*along-centre;
                float neutral=smooth((std::min({u.x,u.y,u.z})-166)/58)
                    *(1-smooth((std::abs(u.z-u.x)-9)/27));
                float nearWeight=neutral*(1-smooth((delta.dot(delta)-.08f)/.19f));
                float length=Clarity::mix(far,std::min(far,std::max(.1f,along)),nearWeight);
                float tau=k*clarity.integral(float(x),float(y),length);
                float t=std::exp(-tau);
                float window=smooth((d.y-.34f)*1.55f);
                float sun=smooth((-d.y-.35f)*1.55f);
                float grazing=smooth((std::abs(d.y)-.52f)*2);
                float mat=floor*(1-nearWeight);
                float wallLight=(1-mat)*(1-nearWeight);
                // In Play 2 the window side is shaded. A thin, grazing
                // sightline through the tank sees mainly scattered light.
                float shade=window*wallLight*(1-top)*smooth((2.5f-std::abs(p.x))*.62f);
                // Bare glass and metal remain more visible than the shaded
                // surfaces behind them. Fade this correction at panel edges.
                shade*=.56f+.44f*smooth((u.y-28)/73);
                float facing=smooth((std::abs(d.y)-.64f)*2.8f);
                float strip=smooth((u.z-u.x-9)*.036f)*smooth((u.y-75)*.016f);
                float fill=std::max(0.f,1-.18f*p.x*p.x);
                float aperture=std::max(.35f,1-.48f*(norm-1));
                float load=tau-k*length;
                float ambient=(1-.37f*mat-.31f*shade+.10f*sun+.08f*d.z)
                    *(1+.17f*load);
                V scatter=cfg.tint*(255*(1-t)*ambient)+V{5,6,4}*t;
                float level=.26f*u.x+.6f*u.y+.14f*u.z;
                float l=level/255;
                // Preserve small differences in the shoulder of the original
                // tone curve. A single global scale loses these highlights.
                float shoulder=smooth((level-236)/20);
                float diffuse=l*(.49f+.51f*l)*(.75f+.45f*shoulder);
                float side=(1.20f+.83f*grazing+3.28f*sun*facing*fill)*(1-.78f*shade);
                side*=1+.88f*strip+.28f*mat;
                side*=1-.7f*top;
                float illumination=Clarity::mix(side,1,nearWeight);
                float warm=1+.075f*sun-.06f*window;
                float gain=diffuse*t*illumination*warm;
                // Softly compress very bright short paths at the glass.
                gain=gain/(1+.88f*gain*(1-nearWeight));
                V sample=eye+d*length;
                float texture=.44f*eddy(sample*1.75f,seconds*.53f)
                    +.63f*Clarity::noise((sample-water.drift)*6.5f,cfg.seed);
                gain*=1+cfg.caustics*texture;
                V direct=V{136,147,118}*gain;
                direct=direct+V{u.x-level,u.y-level,u.z-level}*(.28f*t);
                float mirror=0;
                if (top>0) mirror=top*reflection(lens,d,p,seconds,read);
                V color=scatter+direct+V{.83f,1,.89f}*mirror;
                // Indirect floor bounce and small variations in the fill.
                float bounce=(1-nearWeight)*(2.6f*texture+mat*(1+2*sun)+top*3);
                // A dark rubber mat has a narrow code range. Keep the
                // recorded texture, attenuating sub-pixel detail in the distance.
                float black=1-smooth(level/18);
                float relief=std::min(3.f,level)-1;
                bounce+=mat*black*relief*(1.6f+4*sat(1.45f-length));
                // The glass has a second, weaker interface. Sample the same
                // view at a shallow offset, only along the side panels.
                float glass=wallLight*(1-top)*smooth((vertical-wall)*4);
                if (glass>0)
                {
                    float offset=3.7f*(1-std::abs(d.z))*lens.fy/415;
                    int j=std::min(h-1,y+int(offset));
                    float ghost=Clarity::mix(read(j*w+x).y,read(std::min(h-1,j+1)*w+x).y,wrap(offset));
                    float edge=std::clamp(ghost-u.y,-96.f,96.f);
                    bounce+=glass*(.055f*edge+1.7f*texture);
                }
                exposed[i]=(color+V{1,1,.8f}*bounce)*aperture;
            }
        });
        // Small separable optical PSF. Replicate edges, then add a low
        // amplitude shared luminance readout noise keyed by simulation time.
        auto filter=[](const V* v,int i,int step,int a,int b) {
            return v[i]*.46f+(v[i-std::min(a,1)*step]+v[i+std::min(b,1)*step])*.23f
                +(v[i-std::min(a,2)*step]+v[i+std::min(b,2)*step])*.04f;
        };
        parallel(h,[&](int y){
            for (int x=0;x<w;++x)
                horizontal[y*w+x]=filter(exposed.data(),y*w+x,1,x,w-1-x);
        });
        uint32_t key=hash32(cfg.seed+uint32_t(std::fmod(seconds,3600.f)*30));
        parallel(h,[&](int y){
            for (int x=0;x<w;++x)
            {
                int i=y*w+x;
                V color=filter(horizontal.data(),i,w,y,h-1-y);
                float grain=(uniform(key+i)+uniform(key+i+uint32_t(w*h))-1)*1.9f;
                auto code=[&](float v){return uint8_t(std::clamp(v+grain+.5f,0.f,255.f));};
                write(i,code(color.x),code(color.y),code(color.z));
            }
        });
    }
};
}
