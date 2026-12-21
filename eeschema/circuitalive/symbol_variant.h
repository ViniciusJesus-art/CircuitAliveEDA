/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "simulation_model.h"
#include "segment_json.h"
#include <algorithm>

namespace CIRCUITALIVE
{
inline nlohmann::json ResolveSymbolVariant(const std::map<std::string,std::string>& variants,const std::string& identity)
{
    auto child=nlohmann::json::parse(variants.at(identity));
    if(!child.contains("inherits"))return child;
    const auto parent=variants.find(child.at("inherits").get<std::string>());
    if(parent==variants.end()||nlohmann::json::parse(parent->second).contains("inherits"))
        throw std::runtime_error("Symbol variants may inherit one concrete electrical profile");
    auto result=nlohmann::json::parse(parent->second);child.erase("inherits");
    for(const auto& [key,value]:child.items())
    {
        if((key=="parameter_defaults"||key=="parameter_limits"||key=="parameter_labels"||key=="pin_map"
            ||key=="pin_labels"||key=="controls"||key=="segments"||key=="settings")&&value.is_object())
        {
            if(!result.contains(key))result[key]=nlohmann::json::object();
            result[key].update(value);
        }
        else result[key]=value;
    }
    return result;
}
inline void ApplySymbolParameterDefaults( std::vector<MODEL_PARAMETER>& parameters,
                                         const nlohmann::json& variant )
{
    const auto limits=variant.value("parameter_limits",nlohmann::json::object());
    if(!limits.is_object())throw std::runtime_error("Invalid profile parameter limits");
    for(const auto& [id,bounds]:limits.items())
    {
        auto parameter=std::find_if(parameters.begin(),parameters.end(),[&](const auto& p){return p.id==id;});
        if(parameter==parameters.end()||parameter->type!="number"||!bounds.is_object())
            throw std::runtime_error("Unknown numeric profile parameter: "+id);
        parameter->minimum=bounds.value("min",parameter->minimum);
        parameter->maximum=bounds.value("max",parameter->maximum);
        if(!std::isfinite(parameter->minimum)||!std::isfinite(parameter->maximum)||parameter->minimum>parameter->maximum)
            throw std::runtime_error("Invalid profile parameter limits: "+id);
    }
    const auto defaults=variant.value("parameter_defaults",std::map<std::string,std::string>{});
    const auto labels=variant.value("parameter_labels",std::map<std::string,std::string>{});
    for(const auto& [id,label]:labels)
    {
        auto parameter=std::find_if(parameters.begin(),parameters.end(),[&](const auto& p){return p.id==id;});
        if(parameter==parameters.end()||label.empty()||label.size()>1024)throw std::runtime_error("Invalid profile parameter label: "+id);
        parameter->label=label;
    }
    for(const auto& [id,text]:defaults)
    {
        auto parameter=std::find_if(parameters.begin(),parameters.end(),[&](const auto& p){return p.id==id;});
        if(parameter==parameters.end())throw std::runtime_error("Unknown symbol parameter: "+id);
        if(text.size()>1024||text.find_first_of("\r\n")!=std::string::npos||text.find('\0')!=std::string::npos)
            throw std::runtime_error("Invalid profile parameter text: "+id);
        if(parameter->type=="choice"&&std::find(parameter->choices.begin(),parameter->choices.end(),text)==parameter->choices.end())
            throw std::runtime_error("Invalid profile parameter choice: "+id);
        parameter->defaultValue=text;
    }
    for(const auto& parameter:parameters)
        if(parameter.type=="number"&&parameter.defaultValue!="$value")
        {
            const auto value=ParseComponentValue(parameter.defaultValue);
            if(value<parameter.minimum||value>parameter.maximum)throw std::runtime_error("Profile default outside limits: "+parameter.id);
        }
}
inline nlohmann::json SegmentPresentation( const nlohmann::json& segment )
{
    auto result=nlohmann::json::object();
    for(const char* key:{"shape","visual","geometry","red","green","blue"})
        if(segment.contains(key))result[key]=segment[key];
    return result;
}
inline void ApplySegmentPresentation( MODEL_SEGMENT& segment,const nlohmann::json& presentation )
{
    auto merged=WriteLuminousSegment(segment);
    // A legacy rectangle must also be able to replace an explicit endpoint layout.
    if(presentation.contains("shape")&&!presentation.contains("geometry"))merged.erase("geometry");
    merged.update(SegmentPresentation(presentation));segment=ReadLuminousSegment(merged);
    for(double color:{segment.red,segment.green,segment.blue})
        if(!std::isfinite(color)||color<0||color>1)throw std::runtime_error("Invalid symbol segment color");
}
}
