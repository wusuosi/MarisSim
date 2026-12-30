#pragma once
#include "CoreMinimal.h"
#include "Async/ParallelFor.h"
#include "WaterField.h"

class FJsonObject;

namespace MarisWater
{
inline V vec(FVector p) { return {float(p.X),float(p.Y),float(p.Z)}; }
inline Pose transform(const FTransform& t)
{
    return {vec(t.GetLocation()*.01),vec(t.GetUnitAxis(EAxis::X)),
            vec(t.GetUnitAxis(EAxis::Y)),vec(t.GetUnitAxis(EAxis::Z))};
}
struct Workers
{
    template<class Func> void operator()(int count,Func func) const { ParallelFor(count,func); }
};
MARISWATER_API bool configure(const FJsonObject& Json,Field& Water);
}
