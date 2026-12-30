// Portable native-medium regression. No sensor, CUDA context or preview renderer.
#include "Water/WaterField.h"
#include "AcousticMediumView.h"
#include "spectrum.h"
#include <cassert>

using namespace MarisWater;

static void near(double a,double b)
{
    assert(std::abs(a-b)<=2.e-5*std::abs(b));
}

static medium::Snapshot decode(const MediumFrame& frame)
{
    FAcousticMediumView bridge;
    medium::Snapshot snap;
    assert(medium::read(bridge.Bind(frame),snap));
    return snap;
}

static double fraction(const Spectrum<4>& gas, size_t first)
{
    double v=0;
    for (size_t i=first;i<first+2;++i)
        v+=medium::volume(gas.radius[i])*gas.density[i]*gas.width[i];
    return v;
}

static void source_sweep()
{
    Field w;
    w.cfg.enabled=true;
    w.publish(0);
    assert(decode(w.frame).packets.empty());
    for (float scale:{.1f,1.f,5.f}) for (float micro:{0.f,MicroShare,1.f})
    {
        w.cfg.gasSize=scale;
        w.cfg.gas.microShare=micro;
        w.emit({1,0,-1},{},.12f,1,true);
    }
    w.publish(0);
    MediumFrame frame=w.frame;
    w.reset(); // No pointers into a reused vector or mutable configuration.
    assert(decode(frame).packets.size()==9);
    size_t idx=0;
    for (float scale:{.1f,1.f,5.f}) for (float micro:{0.f,MicroShare,1.f})
    {
        const auto& p=frame.packets.at(idx++);
        near(p.gasFraction,Profile::GasFraction);
        near(fraction(p.gas,0),micro*Profile::GasFraction);
        near(fraction(p.gas,2),(1-micro)*Profile::GasFraction);
        for(size_t i=0;i<4;++i) {
            near(p.gas.radius[i],Profile::GasRadius[i]*(i<2 ? 1 : scale));
            near(p.gas.width[i],Profile::GasWidth[i]*(i<2 ? 1 : scale));
        }
    }
}

static void ageing(int steps)
{
    Field w;
    w.cfg.enabled=true;
    w.cfg.gas={.25f,2.f,.1f};
    w.cfg.gasSize=2;
    w.emit({1,0,-1},{},.12f,.8f,true);
    w.emit({1,.3f,-1},{},.15f,.8f,false);
    w.cfg.gas={1,0,0};
    w.cfg.gasSize=.1f;
    auto n=w.tracers.size();
    w.emit({1,-.3f,-1},{},.15f,.8f,true);
    assert(w.tracers.size()==n);
    for(int i=0;i<steps;++i) w.advance(.5f/steps);
    w.publish(w.time);
    assert(decode(w.frame).packets.size()==3);
    const auto& p=w.frame.packets[0];
    double v=.8*Profile::GasFraction*std::pow(.12/p.radius,3);
    near(fraction(p.gas,0),v*.25*std::exp(-1.));
    near(fraction(p.gas,2),v*.75*std::exp(-.05));
    near(p.gas.radius[2],2*Profile::GasRadius[2]);
    near(w.opticalPacket(0).density,p.gasFraction/Profile::GasFraction);
    const auto& sand=w.frame.packets[1];
    near(sand.gasFraction,0);
    near(sand.sedimentMgL,.8*Profile::SandMgL*std::pow(.15/sand.radius,3)*std::exp(-.08));
    const auto& last=w.frame.packets[2];
    near(fraction(last.gas,2),0);
    near(fraction(last.gas,0),.8*Profile::GasFraction*std::pow(.15/last.radius,3));
    w.advance(15);
    w.publish(w.time);
    assert(decode(w.frame).packets.empty() && w.tracers.empty());
}

static void minority(bool fastMicro)
{
    Field w;
    w.cfg.enabled=true;
    w.cfg.gas={.5f,fastMicro ? 10.f : 0.f,fastMicro ? 0.f : 10.f};
    w.emit({1,0,-1},{},.12f,1,true);
    for (int i=0;i<40;++i) w.advance(.05f);
    w.publish(w.time);
    const auto& p=w.frame.packets.at(0);
    const double initial=.5*Profile::GasFraction*std::pow(.12/p.radius,3);
    near(fraction(p.gas,fastMicro ? 0 : 2),initial*std::exp(-20.));
    near(fraction(p.gas,fastMicro ? 2 : 0),initial);
    assert(decode(w.frame).packets.size()==1);
}

int main()
{
    minority(true);
    minority(false);
    source_sweep();
    ageing(1);
    ageing(50);
}
