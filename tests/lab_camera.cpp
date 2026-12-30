// Offline entry to the exact camera stage used in CaptureToShm. RGB only.
#include "LabCamera.h"
#include <chrono>
using namespace MarisWater;

struct Rows
{
    template<class Fn> void operator()(int n,Fn fn) const
    {
        #pragma omp parallel for schedule(static) num_threads(6)
        for (int i=0;i<n;++i) fn(i);
    }
};

extern "C" double process_rgb(uint8_t* rgb,int w,int h,const float* frame)
{
    static thread_local LabCamera camera;
    auto xyz=[&](int k) {return V{frame[k],frame[k+1],frame[k+2]};};
    Lens lens{{xyz(0),xyz(3),xyz(6),xyz(9)},w,h,frame[12],frame[13],frame[14],frame[15],1};
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now();
    camera.render(lens,frame[16],[&](int i){
        auto* p=rgb+3*i;
        return V{float(p[0]),float(p[1]),float(p[2])};
    },[&](int i,uint8_t r,uint8_t g,uint8_t b){
        auto* p=rgb+3*i;
        p[0]=r; p[1]=g; p[2]=b;
    },Rows{});
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
