#include "Water/WaterRuntime.h"
#include "Dom/JsonObject.h"

namespace MarisWater
{
static bool number(const FJsonObject& obj,const TCHAR* key,float& out,float lo,float hi)
{
    double d=0;
    if (!obj.TryGetNumberField(key,d) || !FMath::IsFinite(d) || float(d)<lo || float(d)>hi) return false;
    out=float(d);
    return true;
}
static bool triple(const FJsonObject& obj,const TCHAR* key,V& out,float lo,float hi)
{
    const TArray<TSharedPtr<FJsonValue>>* a=nullptr;
    if (!obj.TryGetArrayField(key,a) || a->Num()!=3) return false;
    double v[3];
    for (int i=0;i<3;++i)
        if (!(*a)[i]->TryGetNumber(v[i]) || !FMath::IsFinite(v[i]) || v[i]<lo || v[i]>hi) return false;
    out={float(v[0]),float(v[1]),float(v[2])};
    return true;
}
static bool profile(const FJsonObject& obj,const TCHAR* key,Response& out)
{
    const TSharedPtr<FJsonObject>* p=nullptr;
    if (!obj.TryGetObjectField(key,p)) return false;
    return number(**p,TEXT("noise"),out.noise,0,1)
        && number(**p,TEXT("extinction"),out.extinction,0,2)
        && number(**p,TEXT("silt"),out.silt,0,1)
        && number(**p,TEXT("bubbles"),out.bubbles,0,10)
        && number(**p,TEXT("silt_loss"),out.siltLoss,0,10)
        && number(**p,TEXT("bubble_loss"),out.bubbleLoss,0,100)
        && number(**p,TEXT("tail"),out.tail,0,2)
        && number(**p,TEXT("decay_m"),out.decay,.01f,5);
}
bool configure(const FJsonObject& obj,Field& field)
{
    Settings s;
    if (!obj.TryGetBoolField(TEXT("enabled"),s.enabled)) return false;
    if (!s.enabled) { field.reset(); field.cfg=s; return true; }
    const TArray<TSharedPtr<FJsonValue>>* sources=nullptr;
    if (!obj.TryGetNumberField(TEXT("seed"),s.seed)
        || !number(obj,TEXT("visibility_m"),s.visibility,.3f,100)
        || (obj.HasField(TEXT("patchiness")) && !number(obj,TEXT("patchiness"),s.patchiness,0,1))
        || (obj.HasField(TEXT("patch_m")) && !number(obj,TEXT("patch_m"),s.patchM,.5f,6))
        || !number(obj,TEXT("sediment"),s.sediment,0,1)
        || !number(obj,TEXT("snow"),s.snow,0,1)
        || !number(obj,TEXT("size"),s.size,.1f,5)
        || !number(obj,TEXT("gas_size"),s.gasSize,.1f,5)
        || (obj.HasField(TEXT("microbubble_share")) && !number(obj,TEXT("microbubble_share"),s.gas.microShare,0,1))
        || (obj.HasField(TEXT("microbubble_decay_per_s")) && !number(obj,TEXT("microbubble_decay_per_s"),s.gas.microDecay,0,10))
        || (obj.HasField(TEXT("bubble_decay_per_s")) && !number(obj,TEXT("bubble_decay_per_s"),s.gas.largeDecay,0,10))
        || !number(obj,TEXT("settling_mps"),s.settling,0,.5f)
        || !number(obj,TEXT("surface_z_m"),s.surface,-10000,10000)
        || !number(obj,TEXT("wake"),s.wake,0,1)
        || !number(obj,TEXT("bed"),s.bed,0,1)
        || !number(obj,TEXT("caustics"),s.caustics,0,1)
        || !triple(obj,TEXT("tint"),s.tint,0,1)
        || !triple(obj,TEXT("flow_mps"),s.flow,-10,10)
        || !profile(obj,TEXT("lf"),s.lf) || !profile(obj,TEXT("hf"),s.hf)
        || !obj.TryGetArrayField(TEXT("sources"),sources) || sources->Num()>16) return false;
    s.flow.y*=-1; // SDK uses right-handed +Y left.
    for (auto& value:*sources)
    {
        Source src;
        const TSharedPtr<FJsonObject>* a=nullptr;
        if (!value->TryGetObject(a) || !(*a)->TryGetBoolField(TEXT("gas"),src.gas)
            || !triple(**a,TEXT("start_m"),src.start,-10000,10000)
            || !triple(**a,TEXT("end_m"),src.end,-10000,10000)
            || !number(**a,TEXT("strength"),src.rate,0,1)
            || !number(**a,TEXT("radius_m"),src.radius,.03f,3)) return false;
        src.start.y*=-1; src.end.y*=-1;
        s.sources.push_back(src);
    }
    bool restart=false;
    obj.TryGetBoolField(TEXT("restart"),restart);
    if (restart || field.cfg.seed!=s.seed || !field.cfg.enabled) field.reset();
    field.cfg=std::move(s);
    return true;
}
}
