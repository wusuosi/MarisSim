#pragma once
#include "acoustic_c_api.h"
#include <iterator>
#include <vector>

// Non-owning adapter. UEAcousticBridge remains independent of the water
// plugin. The frame and this view live through the synchronous ABI copy.
class FAcousticMediumView
{
    std::vector<AcousticMediumCell> Cells;
public:
    template<class Frame>
    AcousticMediumSnapshot Bind(const Frame& Source)
    {
        Cells.clear();
        Cells.reserve(Source.packets.size());
        for (const auto& Packet : Source.packets)
        {
            AcousticMediumCell Cell{};
            Cell.packet_key = Packet.key;
            Cell.radius_m = Packet.radius;
            Cell.parabolic = 1;
            Cell.clip_surface = 1;
            Cell.surface_z_m = Source.surfaceZ;
            Cell.xyz_m[0] = Packet.p.x;
            Cell.xyz_m[1] = -Packet.p.y;
            Cell.xyz_m[2] = Packet.p.z;
            Cell.velocity_mps[0] = Packet.velocity.x;
            Cell.velocity_mps[1] = -Packet.velocity.y;
            Cell.velocity_mps[2] = Packet.velocity.z;
            Cell.temperature_c = Packet.temperatureC;
            Cell.salinity_psu = Packet.salinityPsu;
            Cell.pressure_pa = Packet.pressurePa;
            Cell.sediment_mg_l = Packet.sedimentMgL;
            Cell.gas_fraction = Packet.gasFraction;
            if (Cell.sediment_mg_l>0) Cell.sediment = {uint32_t(std::size(Packet.sand.density)), Packet.sand.radius,
                             Packet.sand.density, Packet.sand.width};
            if (Cell.gas_fraction>0) Cell.bubbles = {uint32_t(std::size(Packet.gas.density)), Packet.gas.radius,
                            Packet.gas.density, Packet.gas.width};
            Cells.push_back(Cell);
        }
        return {Source.timestampSec, uint32_t(Cells.size()), Cells.data()};
    }
};
