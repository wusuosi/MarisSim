// Interactive synthetic fixture, intentionally outside all UE modules.
// Pipe: line of controls -> display RGB8 + normalized FLS8 and shadow8. Never used as UE evidence.
#include "water_scene.h"
#include <sstream>

int main(int argc,char** argv)
{
    Settings cfg;
    cfg.enabled=true;
    Scene scene(640,360,cfg,argc==2 && std::string(argv[1])=="--paired");
    auto& field=scene.field;
    std::vector<unsigned char> data(3*scene.n+2*scene.m);
    std::string line;
    while (std::getline(std::cin,line))
    {
        std::istringstream in(line);
        int led,type,reset,reference,high;
        float strength,jet;
        in>>reset>>reference>>high>>led>>type>>strength>>jet>>cfg.visibility
          >>cfg.tint.x>>cfg.tint.y>>cfg.tint.z>>cfg.sediment>>cfg.snow>>cfg.size>>cfg.gasSize
          >>cfg.settling>>cfg.flow.y>>cfg.caustics>>cfg.patchiness>>cfg.patchM>>cfg.seed;
        for (auto* p:{&cfg.lf,&cfg.hf})
            in>>p->noise>>p->extinction>>p->silt>>p->bubbles>>p->siltLoss>>p->bubbleLoss>>p->tail>>p->decay;
        if (!in || type<0 || type>3) return 2;
        if (reset) field.reset();
        field.beginInputs();
        cfg.sources.clear();
        if (type==1) cfg.sources.push_back({{2,-.4f,-2.34f},{2,-.4f,-2.34f},strength,.08f,true});
        if (type==2) cfg.sources.push_back({{2,-.8f,-2.34f},{2,-.06f,-2.34f},strength,.13f,true});
        if (type==3) cfg.sources.push_back({{2,-.58f,-2.12f},{2,-.18f,-2.12f},strength,.29f,false});
        cfg.wake=1;
        field.cfg=cfg;
        for (float sign:{-1.f,1.f})
        {
            if (led) field.lamps.push_back({{0,.14f*sign,-2},{1,0,0},.82f,1});
            if (jet!=0) field.jets.push_back({{.02f,sign*.13f,-2.12f},{-jet*1.5f,sign*.3f,0},std::abs(jet)});
        }
        scene.fan.high=high;
        // Hold the aperture and scene fixed here to isolate receiver response.
        field.advance(1.f/30);
        scene.capture();
        for (int i=0;i<scene.n;++i)
            for (int c=0;c<3;++c)
                data[i*3+c]=uint8_t(255*sat(scene.image[(3*reference+c)*scene.n+i]));
        for (int i=0;i<scene.m;++i)
            data[3*scene.n+i]=uint8_t(255*sat(reference ? scene.raw[i] : scene.sonar[i]));
        for (int i=0;i<scene.m;++i)
            data[3*scene.n+scene.m+i]=uint8_t(255*sat(scene.sonar[3*scene.m+i]));
        std::cout.write((const char*)data.data(),data.size()).flush();
    }
}
