/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "model_pin_mapping.h"
#include <set>

namespace CIRCUITALIVE
{
std::map<std::string,std::string> CanonicalModelPins(const SIMULATION_MODEL& model,
                                                   const std::map<std::string,std::string>& saved)
{
    auto result=saved;
    for(const auto& [old,port]:model.portAliases)if(const auto found=result.find(old);found!=result.end())
    {
        if(result.contains(port)&&result.at(port)!=found->second)throw std::runtime_error("Conflicting saved model port aliases");
        result[port]=found->second;result.erase(found);
    }
    return result;
}
std::map<std::string, std::string> ModelPinMapping( const SIMULATION_MODEL& model,
                                                 const CIRCUIT_COMPONENT& component )
{
    std::map<std::string, std::string> mapping;
    const auto savedPins=CanonicalModelPins(model,component.modelPins);
    std::set<std::string> used;
    for( const auto& pin : model.pins )
    {
        auto& physical = mapping[pin.id];
        const auto saved = savedPins.find( pin.id );
        if( saved != savedPins.end() && component.pins.contains( saved->second )
            && used.insert( saved->second ).second )
            physical = saved->second;
    }
    for( const auto& pin : model.pins )
        if( !savedPins.contains( pin.id ) && component.pins.contains( pin.defaultPin )
            && used.insert( pin.defaultPin ).second )
            mapping.at( pin.id ) = pin.defaultPin;
    return mapping;
}

void AssignModelPin( std::map<std::string, std::string>& mapping,
                     const std::string& port, const std::string& physical )
{
    auto& current = mapping.at( port );
    if( !physical.empty() )
        for( auto& [other, assigned] : mapping )
            if( other != port && assigned == physical )
            {
                assigned = current;
                break;
            }
    current = physical;
}
}
