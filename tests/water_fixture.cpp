#include "water_scene.h"
static void checks(const Settings& s)
{
    assert(waterLength(-1,.5f,10,0)==2);
    assert(waterLength(1,-.5f,10,0)==8);
    assert(waterLength(1,0,10,0)==0);
    assert(chord({1,0,0},{2,0,0},.2f,0,1)==0);
    assert(std::abs(chord({1,0,0},{2,0,0},.3f,0,6)-.4f)<.0001f);
    Scene c(321,181,s);
    Field& field=c.field;
    int center=c.n/2;
    for (float visibility:{12.f,6.5f,3.f,1.25f})
    {
        field.cfg.visibility=visibility;
        field.cfg.tint={}; c.surface[center]={{1,1,1},visibility};
        c.capture();
        assert(std::abs(c.image[center+c.n]-display(.05f))<.00001f);
        assert(c.image[center]<c.image[center+c.n]);
        c.surface[center].depth=.35f; c.capture();
        assert(std::abs(c.image[center]-c.image[center+c.n])<.00001f);
    }
    field.cfg=s;
    c.raw.assign(c.m,.58f);
    field.clouds.push_back({{2,-.38f,-2},{},.28f,1,0,-3,17,true});
    c.capture();
    auto peak=[](auto first,int n){return std::max_element(first,first+n)-first;};
    int i=peak(c.image.data()+8*c.n,c.n),j=peak(c.sonar.data()+2*c.m,c.m);
    assert(std::abs(i%c.w-(c.lens.cx-c.lens.fx*.19f))<=1);
    assert(std::abs(j%512-(256-std::atan(.19f)*512/c.fan.horizontalRad))<=1);
    assert(std::abs(j/512-(std::hypot(2.f,.38f)-.1f)*512/9.9f)<2);
    int far=220*512+j%512, near=40*512+j%512;
    assert(c.sonar[3*c.m+far]>.9f && c.sonar[3*c.m+near]==0 && c.sonar[far]<.1f);
    assert(c.sonar[3*c.m+220*512+450]==0);
    polar(field,c.fan,c.raw.data(),c.sonar.data(),Threads{},[](const Cloud&){return false;});
    assert(c.sonar[3*c.m+far]==0 && c.sonar[far]==c.raw[far]);
    c.capture();
    float lf=c.sonar[3*c.m+far]; c.fan.high=true; c.capture();
    assert(c.sonar[3*c.m+far]>lf);
    for (auto& pixel:c.surface) pixel.depth=1;
    c.capture(); assert(c.image[8*c.n+i]==0);
    field.clouds[0].p.z=-1; c.capture();
    assert(c.sonar[3*c.m+far]==0 && c.sonar[far]==c.raw[far]);
    field.reset(); field.cfg.enabled=false; c.capture();
    assert(std::equal(c.raw.begin(),c.raw.end(),c.sonar.begin()));
    assert(std::equal(c.image.begin(),c.image.begin()+3*c.n,c.image.begin()+3*c.n));
    field.cfg=s; field.cfg.bed=1; field.cfg.wake=1; field.cfg.flow={0,.2f,0};
    for (int trial=0;trial<2;++trial)
    {
        field.reset(); field.beds.push_back({{1,0,-3},1});
        field.jets.push_back({{-1,0,-2},{-1,0,0},1});
        field.advance(.1f); assert(field.clouds.size()==2);
        field.beginInputs(); field.advance(.2f);
        assert(field.clouds[0].p.y>0 && field.clouds[1].p.x<-1);
        assert(field.clouds[0].density<1 && field.clouds[1].p.z>-2);
        for (int t=0;t<110;++t) field.advance(.2f);
        assert(field.clouds.empty() && field.tracers.empty());
    }
    std::cout<<"geometry, contrast, occlusion, LF/HF, disable, persistence and reset checks passed\n";
}
static void patchChecks(const Settings& defaults)
{
    Scene demo(321,181,defaults,true);
    auto& f=demo.field;
    f.cfg.visibility=3;
    f.cfg.tint={.14f,.20f,.095f};
    f.cfg.seed=19;
    f.cfg.sediment=.5f;
    f.cfg.patchiness=0;
    demo.capture();
    const auto baseline=demo.image;
    const auto reference=demo.sonar;
    f.cfg.patchiness=.85f;
    demo.capture();
    const auto varying=demo.image;
    assert(varying!=baseline && demo.sonar==reference);
    assert(std::equal(varying.begin()+3*demo.n,varying.end(),baseline.begin()+3*demo.n));
    auto contrast=[&](const std::vector<float>& rgb,int x)
    {
        double sum=0, sq=0;
        for (int v=70;v<110;++v) for (int u=x-20;u<x+20;++u)
        {
            float g=rgb[demo.n+v*demo.w+u];
            sum+=g; sq+=g*g;
        }
        return std::sqrt(sq/1600-std::pow(sum/1600,2));
    };
    double left=contrast(varying,110),right=contrast(varying,210);
    assert(std::abs(contrast(baseline,110)-contrast(baseline,210))<.003);
    assert(left>right*1.5);
    // Re-aim the camera. Same world ray at a different pixel must retain opacity.
    auto& lens=demo.lens;
    auto& m=demo.optics.clarity;
    V ray{1,(200-lens.cx)/lens.fx,0};
    ray=ray*(1/ray.length());
    auto other=lens;
    other.pose.f=ray; other.pose.right={-ray.y,ray.x,0}; other.cy=88;
    lens.cy=88;
    m.build(f,lens,Threads{});
    float expected=m.integral(200,88,4);
    m.build(f,other,Threads{});
    assert(std::abs(m.integral(160,88,4)-expected)<1e-4f);
    lens.cy=90;
    float last=0;
    for (int i=0;i<2000;++i)
    {
        float val=m.integral(133.4f,52.1f,i*.01f);
        assert(val>=last && std::isfinite(val));
        last=val;
    }
    f.cfg.flow={0,.35f,0};
    for (int i=0;i<190;++i) f.advance(1.f/30);
    demo.capture();
    std::cout<<"paired green RMS at start "<<left<<"/"<<right<<" after 190 steps "
             <<contrast(demo.image,110)<<"/"<<contrast(demo.image,210)<<"\n";
    assert(contrast(demo.image,210)>contrast(demo.image,110)*1.5);
    // Drift is measured in world metres. Translating the field and observation
    // point together preserves density at the same simulation time.
    V point{1.3f,.4f,-2};
    float load=Clarity::density(f,point);
    f.drift=f.drift+V{0,.4f,0};
    assert(std::abs(load-Clarity::density(f,point+V{0,.4f,0}))<1e-5f);
    f.reset(); demo.capture(); assert(demo.image==varying);
    f.cfg.seed+=1; demo.capture(); assert(demo.image!=varying);
    f.cfg.patchiness=0; demo.capture(); assert(demo.image==baseline);
    f.clouds.push_back({{2,-.38f,-2},{},.28f,1,0,-3,17,true});
    f.clouds.push_back({{2,.38f,-2},{},.34f,1,0,-3,18,false});
    demo.capture();
    const auto withClouds=demo.sonar;
    for (int k=1;k<=3;++k)
        assert(*std::max_element(withClouds.begin()+k*demo.m,withClouds.begin()+(k+1)*demo.m)>0);
    f.cfg.patchiness=1; demo.capture();
    assert(withClouds==demo.sonar);
    f.reset();
    lens.pose.p.z=5;
    for (auto& pixel:demo.surface) pixel.depth=1;
    demo.capture();
    assert(std::equal(demo.image.begin(),demo.image.begin()+3*demo.n,demo.image.begin()+3*demo.n));
    // Camera above water, optical axis straight down: only the last two metres
    // of the three-metre ray should contribute to the green extinction.
    lens.pose={{0,0,1},{0,0,-1},{0,1,0},{1,0,0}};
    f.cfg.tint={};
    int center=demo.n/2;
    demo.surface[center]={{1,1,1},3};
    demo.capture();
    float wet=m.integral(lens.cx,lens.cy,3)-m.integral(lens.cx,lens.cy,1);
    assert(wet>0 && std::abs(demo.image[center+demo.n]-display(std::exp(-2.995732f*wet/3)))<1e-5f);
    f.cfg.patchM=.5f; demo.capture();
    assert(std::isfinite(demo.image[center+demo.n]));
    std::cout<<"nonzero sonar layers unchanged, water crossing and view rotation passed\n";
}

int main(int argc,char** argv)
{
    if (argc!=5) return 2;
    std::ifstream file(argv[1]);
    Settings s; s.enabled=true;
    for (Response* p:{&s.lf,&s.hf})
        file>>p->noise>>p->extinction>>p->silt>>p->bubbles>>p->siltLoss>>p->bubbleLoss>>p->tail>>p->decay;
    assert(file);
    checks(s);
    file>>s.patchiness>>s.patchM>>s.seed;
    assert(file);
    patchChecks(s);
    Scene demo(640,360,s);
    std::string dir=argv[2];
    demo.field.cfg.caustics=.65f;
    for (int i=1;i<=4;++i)
    {
        auto& cfg=demo.field.cfg;
        file>>cfg.visibility>>cfg.tint.x>>cfg.tint.y>>cfg.tint.z>>cfg.sediment>>cfg.snow;
        assert(file); demo.capture(); demo.write(dir+"/level"+std::to_string(i));
    }
    demo.field.cfg=s;
    demo.field.cfg.sources={{{2,-.8f,-2.34f},{2,-.06f,-2.34f},.95f,.13f,true}};
    demo.field.cfg.snow=.2f;
    bool leftBeam=false;
    for (int i=0;i<=240;++i)
    {
        if (i==36) demo.field.cfg.sources.clear();
        demo.field.advance(.03333333f);
        if (i>=36)
        {
            const auto& clouds=demo.field.clouds;
            bool clear=std::none_of(clouds.begin(),clouds.end(),[](const Cloud& c){
                float r=std::hypot(c.p.x,c.p.y);
                float height=c.p.z+2;
                return std::abs(height)*std::cos(.174533f)-r*std::sin(.174533f)<c.radius;
            });
            if (clear && !leftBeam)
            {
                demo.capture();
                assert(std::equal(demo.raw.begin(),demo.raw.end(),demo.sonar.begin()));
                std::cout<<"beam clear, raw signal restored at frame "<<i<<" after source stop at frame 36\n";
                leftBeam=true;
            }
        }
        if (i==0 || i==48 || i==240)
        {
            demo.capture();
            demo.write(dir+"/gas"+std::to_string(i));
        }
    }
    assert(leftBeam);
    int frames=std::atoi(argv[3]);
    if (!frames) return 0;
    Scene test(1280,720,s);
    Field& f=test.field;
    f.cfg.visibility=3; f.cfg.bed=1; f.cfg.wake=1; f.cfg.snow=1;
    f.cfg.sediment=.5f; f.cfg.caustics=.75f; f.cfg.flow={0,.1f,0};
    f.cfg.sources={{{2,-1,-2.5f},{2,1,-2.5f},.85f,.16f,true}};
    f.beds.push_back({{.8f,0,-2.6f},1});
    for (float side:{-.12f,.12f})
    {
        f.lamps.push_back({{0,side,-2},{1,0,0},.74f,1});
        f.jets.push_back({{-.1f,side,-2},{-1,side,0},.75f});
    }
    std::vector<double> times;
    using Clock=std::chrono::steady_clock;
    int hz=std::atoi(argv[4]);
    for (int i=-3*hz;i<frames;++i)
    {
        auto begin=Clock::now();
        f.advance(1.f/hz);
        test.capture();
        double ms=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        if (i>=0) times.push_back(ms);
    }
    std::sort(times.begin(),times.end());
    std::ofstream metrics(dir+"/cpu.json");
    metrics<<"{\"hz\":"<<hz<<",\"frames\":"<<frames<<",\"p50_ms\":"<<times[frames/2]<<",\"p95_ms\":"<<times[int(frames*.95)]
        <<",\"p99_ms\":"<<times[int(frames*.99)]<<",\"max_ms\":"<<times.back()
        <<",\"over_33ms\":"<<std::count_if(times.begin(),times.end(),[](double d){return d>1000./30;})
        <<",\"over_20ms\":"<<std::count_if(times.begin(),times.end(),[](double d){return d>20;})
        <<",\"clouds_final\":"<<f.clouds.size()<<",\"tracers_final\":"<<f.tracers.size()
        <<",\"packets_recycled\":"<<f.dropped<<"}\n";
}
