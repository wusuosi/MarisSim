// Portable simulation step, optical read and real C ABI upload. Destroy all
// borrowed storage before Python renders either frequency from the scene.
#include "Water/WaterOptics.h"
#include "AcousticMediumView.h"
#include "medium.h"
#include <cmath>

extern "C" int publish_frame(AcousticSceneHandle scene,int stage,double* stats)
{
    using namespace MarisWater;
    static Field field;
    if (stage==0) {
        field.reset();
        field.cfg.enabled=true;
        field.cfg.flow={0,-.36f,0};
    } else if (stage==1) {
        field.emit({1,.18f,-1.1f},{},.14f,1,true);
        field.emit({1,-.3f,-1},{},.08f,.2f,false);
        field.advance(.001f);
    } else if (stage==2) {
        field.advance(.5f);
    } else {
        field.advance(15.f);
    }
    stats[3]=field.time;
    field.publish(stats[3]);
    if (field.tick!=unsigned(stage) || !field.frame.matches(stats[3],field.tick) ||
        field.frame.matches(stats[3]+1,field.tick)) return -1;
    FAcousticMediumView adapter;
    auto snapshot=adapter.Bind(field.frame);
    if (snapshot.count!=((stage==1 || stage==2) ? 2u : 0u)) return -2;
    // Advecting tracers are optical samples only. They cannot become
    // additional cells, even if many are visible in the image.
    if (snapshot.count) {
        auto& c=snapshot.cells[0];
        if (field.tracers.size()<3 || c.bubbles.count!=4 || c.sediment.count ||
            c.xyz_m[1]!=-field.clouds[0].p.y || c.velocity_mps[1]<=0 ||
            c.pressure_pa<110000 || c.pressure_pa>115000 ||
            snapshot.cells[1].sediment.count!=2 || snapshot.cells[1].bubbles.count) return -3;
        auto optical=field.opticalPacket(0);
        if (optical.density!=field.clouds[0].density &&
            std::abs(optical.density-field.clouds[0].density)>1.e-6f) return -4;
        medium::Cell ball{{c.xyz_m[0],c.xyz_m[1],c.xyz_m[2]},c.radius_m,0,0,0,{},true,c.surface_z_m};
        for (int i=0;i<=200;++i) {
            float x=i*.01f;
            double acoustic=medium::overlap({0,0,-1},{x,0,-1},ball);
            double camera=chord({1,0,0},optical.p-V{0,0,-1},optical.radius,0,x);
            if (std::abs(acoustic-camera)>2.e-6) return -5;
        }
    }
    constexpr int n=65*65;
    std::vector<float> image(9*n);
    Lens lens{Pose{{0,0,-1}},65,65,64,64,32,32,1};
    Optics{}.render(field,lens,image.data(),[](int){return Sample{{.1f,.1f,.1f},2.f};},
                    [](int count,auto fn){for(int i=0;i<count;++i) fn(i);});
    stats[0]=image[8*n+n/2];
    stats[1]=*std::max_element(image.begin()+8*n,image.end());
    stats[2]=image[n/2];
    float speed=1500;
    AcousticSSPProfile ssp{};
    ssp.sound_speeds_mps=&speed;
    ssp.num_samples=1;
    ssp.temperature_c=15;
    ssp.salinity_psu=35;
    ssp.medium=&snapshot;
    int result=acoustic_set_environment(scene,&ssp,nullptr);
    field.frame={}; // free all per-frame spectra before either sensor fires
    return result;
}
