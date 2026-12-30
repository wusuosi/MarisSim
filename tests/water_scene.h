#pragma once
// Stand-alone sensor kernel checks. Never loads UE, acoustic libraries or captured data.
#include "WaterOptics.h"
#include "WaterPolar.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <numeric>
using namespace MarisWater;

struct Threads
{
    template<class F> void operator()(int n,F fn) const
    {
        #pragma omp parallel for schedule(dynamic,1) num_threads(8)
        for (int i=0;i<n;++i) fn(i);
    }
};
struct Scene
{
    int w,h,n;
    static constexpr int m=512*512;
    Field field;
    Optics optics;
    Lens lens;
    Fan fan;
    std::vector<Sample> surface;
    std::vector<float> image,raw,sonar;
    Scene(int width,int height,const Settings& s,bool paired=false):
        w(width),h(height),n(w*h),lens{{{0,0,-2}},w,h,w*.5f,w*.5f,w*.5f-.5f,h*.5f-.5f,1},
        fan{lens.pose,512,512,.1f,10,2.268928f,.349066f,false},
        surface(n),image(9*n),raw(m),sonar(4*m)
    {
        field.cfg=s;
        auto target=[paired](float slope){
            return paired ? std::abs(std::abs(4*slope)-1.24f)<.72f : std::abs(4*slope+.75f)<.87f;
        };
        for (int y=0;y<h;++y) for (int x=0;x<w;++x)
        {
            // Synthetic pool with measured grid, coloured posts and a checker target.
            V d{1,(x-lens.cx)/lens.fx,(lens.cy-y)/lens.fy};
            float depth=std::min({6.f,2/std::abs(d.z),3.4f/std::abs(d.y)});
            V p=d*depth;
            auto seam=[](float f){return std::abs(f-std::round(f))<.022f;};
            bool line=depth==6 ? seam(p.y*2)||seam(p.z*2) :
                seam(p.x*2)||(std::abs(p.z)>1.99f?seam(p.y*2):seam(p.z*2));
            V color=V{.53f,.78f,.85f}*(line?.19f:.82f+.13f*p.z);
            if (target(d.y) && std::abs(d.z*4)<.72f)
            {
                depth=4;
                float col=paired ? std::abs(4*d.y)-1.24f : 4*d.y;
                color=V{1,1,1}*((int(col*6+32)+int(4*d.z*6+32))%2?.018f:2.3f);
            }
            for (float side:{-1.f,1.f})
            {
                float offset=(d.y*2.9f-1.63f*side)/.105f;
                if (std::abs(offset)<1 && d.z*2.9f<1.05f && depth>=2.9f)
                {
                    depth=2.9f-.105f*std::sqrt(1-offset*offset);
                    color=(side<0?V{2.1f,.09f,.018f}:V{2.2f,1.45f,.03f})*(1-offset*offset*.85f);
                }
            }
            surface[y*w+x]={color,depth};
        }
        for (int b=0;b<512;++b)
        {
            float a=((b+.5f)/512-.5f)*fan.horizontalRad;
            float y=std::tan(a);
            float r=std::min(6.f,3.4f/std::abs(y));
            if (target(y)) r=4;
            if (std::abs(std::abs(y*2.9f)-1.63f)<.105f) r=2.9f;
            for (int j=0;j<512;++j)
            {
                float dist=(j+.5f)*(fan.farM-fan.nearM)/512+fan.nearM;
                raw[j*512+b]=std::abs(dist-r/std::cos(a))<.05f?.96f:.015f;
            }
        }
    }
    void capture()
    {
        optics.render(field,lens,image.data(),[&](int i){return surface[i];},Threads{});
        polar(field,fan,raw.data(),sonar.data(),Threads{});
    }
    void write(const std::string& name)
    {
        std::ofstream f(name,std::ios::binary);
        f.write((const char*)image.data(),image.size()*sizeof(float));
        f.write((const char*)sonar.data(),sonar.size()*sizeof(float));
        f.write((const char*)raw.data(),raw.size()*sizeof(float));
        assert(f.good());
    }
};
