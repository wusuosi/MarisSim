// Offline verification of the generated UE descriptors with the actual core.
#include "AcousticCatalog.h"
#include "surface.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace surface;

// Direct quadrature of folded density in the CDF variable. Projected
// area b_o dx dphi/2 maps to mass du dphi/2. Resolve both the polar and
// azimuthal widths of a narrow mirror and its image across the horizon.
template<class F> double integrate(double a, double b, F f) {
    constexpr double x[]={.1834346424956498,.525532409916329,.7966664774136267,.9602898564975363};
    constexpr double w[]={.362683783378362,.3137066458778873,.2223810344533745,.1012285362903763};
    double h=(b-a)/24, total=0;
    for (int i=0;i<12;++i) for (int j=0;j<4;++j) {
        double t=a+(2*i+1)*h;
        total+=w[j]*(f(t-h*x[j])+f(t+h*x[j]));
    }
    return h*total;
}
static double hemisphere(double u, double k) {
    double center=acos(u), span=k ? 14/sqrt(k) : pi;
    return integrate(fmax(0.,center-span),fmin(pi/2,center+span),[&](double theta) {
        double width=k ? fmin(pi,14/sqrt(k*sin(center)*sin(theta))) : pi;
        return 2*sin(theta)*integrate(0.,width,[&](double p){
            return folded(u,cos(theta),-cos(p),k);
        });
    });
}

int main() {
    AcousticMaterialDesc slots[AcousticCatalog::Count]{};
    AcousticCatalog::Populate(slots);
    unsigned n=0,angles=0;
    double peak=0,worst=0,delta=0,reciprocity=0;
    for (auto d:slots) {
        if (!d.acoustic_impedance) continue;
        assert(d.flags & ACOUSTIC_MAT_FLAG_LAMBERT);
        Material m{{d.acoustic_impedance,d.longitudinal_speed_mps,d.structure},
                    d.roughness_rms_m,d.corr_length_m,d.beta,pow(10.,.1*d.lambert_mu_db),d.lambert_power,0};
        for (double f:{1.2e6,2.1e6}) for (int j=0;j<5;++j) {
            double hz=f*(1.+offset(j,5)*(f==1.2e6?.18:.30));
            Band band{m,hz,1500,1537500,{},(f==1.2e6?.6:.4)*pi/180};
            // Use the same static elastic fields as OptiX, across all five subbands.
            const Vec3 position{.018f,-.027f,.003f};
            band.micro=elastic_micro(m,position,42,height(position,m.rms,m.length,42),
                                   height(position,1.,envelope_length(m),42^0x86fc7123u));
            band.m.length=local_length(m,position,42);
            assert((band.micro.length>0.)==(m.medium.structure.model!=ACOUSTIC_FLUID && m.rms>0.));
            std::vector<Node> table;
            band.build(table);
            Budget mass=band.total();
            // Independent off-grid power checks include grazing and plate resonances.
            for (int a=1;a<=90000;++a) {
                double c=sin(a*pi/180000), eta=power(band.fresnel(c));
                Budget b=band.at(c).b;
                double spec=eta*exp(-pow(4*pi*hz/1500*m.rms*c,2));
                double share=d.beta;
                if (m.medium.structure.model==ACOUSTIC_ELASTIC_LAYER && share>0.)
                    share=1./(1.+c*(1./share-1.));
                double diffuse=fmin((eta-spec)*share,m.mu*pow(c,m.exponent));
                assert(isfinite(eta) && eta<=1.+1.e-12);
                double error=fmax(fabs(b.v[0]-spec),fmax(fabs(b.v[2]-diffuse),fabs(b.v[1]-(eta-spec-diffuse))));
                if (error>1.e-5) {
                    printf("marginal error %.9g %s angle %g Hz %.1f\n",error,AcousticCatalog::Names[d.material_id],90.-a*.001,hz);
                    return 1;
                }
                delta=fmax(delta,error);
                ++angles;
            }
            for (double deg:{0.,10.,20.,35.,60.,80.,89.,89.9,89.99}) {
                auto i=band.at(cos(deg*pi/180));
                double energy=0;
                for (int t=0;t<3;++t) if (i.b.v[t]>0) {
                    double u=fmin(1.,i.integral.v[t]/mass.v[t]);
                    energy+=i.b.v[t]*hemisphere(u,band.concentration(t));
                }
                for (auto o:{i, band.at(.2), band.at(.97)}) for (double a:{-1.,.2,1.}) {
                    auto r=evaluate(band,i,o,mass,a,-1,1);
                    auto s=evaluate(band,o,i,mass,a,-1,1);
                    double z=power(r.pressure);
                    assert(fabs(z-sum(r.density))<1.e-12*(1+z));
                    reciprocity=fmax(reciprocity,sqrt(power(r.pressure-s.pressure)/(1+z)));
                }
                worst=fmax(worst,fabs(energy-sum(i.b)));
                assert(energy<=1.+1.e-10 && fabs(energy-sum(i.b))<1.e-10);
                peak=fmax(peak,energy);
                ++n;
            }
        }
    }
    printf("%u S4 hemispheres (0.4/0.6 deg) peak %.10f, integration err %.3g, reciprocity %.3g, "
           "%u off-grid budgets worst %.3g\n",n,peak,worst,reciprocity,angles,delta);
    assert(n==18*2*5*9 && reciprocity<1.e-12);
}
