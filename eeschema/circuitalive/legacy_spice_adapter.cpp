/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "legacy_spice_adapter.h"
#include "circuit_snapshot.h"
#include "simulation_model.h"
#include <sim/sim_lib_mgr.h>
#include <sim/sim_model_ibis.h>
#include <sim/spice_generator.h>
#include <sch_symbol.h>
#include <sch_field.h>
#include <schematic.h>
#include <project.h>
#include <reporter.h>
#include <paths.h>
#include <ki_exception.h>
#include <nlohmann/json.hpp>
#include <wx/filename.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <regex>
#include <set>

namespace CIRCUITALIVE
{
namespace
{
namespace fs=std::filesystem;
std::string Lower(std::string s)
{std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return std::tolower(c);});return s;}

void NormalizeModelNames(std::string& definitions,std::string& instance)
{
    // ngspice interprets punctuation in some parameterized subcircuit names as
    // arithmetic (BC337-25, GaN_PSpice_GS-...). Rename identifiers and references
    // together; never alter the manufacturer's equations or parameter values.
    const std::regex declaration(R"((?:^|\n)\s*\.(?:subckt|model)\s+(\S+))",std::regex::icase);
    std::map<std::string,std::string> names;
    for(auto i=std::sregex_iterator(definitions.begin(),definitions.end(),declaration);i!=std::sregex_iterator();++i)
    {
        const auto old=(*i)[1].str();if(old.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_")==std::string::npos)continue;
        std::string escaped;
        for(unsigned char c:old){if(std::string("\\.^$|()[]{}*+?").find(c)!=std::string::npos)escaped+='\\';escaped+=c;}
        std::string replacement="ca_model";for(unsigned char c:old){const char* hex="0123456789abcdef";replacement+=hex[c>>4];replacement+=hex[c&15];}
        names[escaped]=replacement;
    }
    for(const auto& [old,replacement]:names)
    {
        const std::regex token("(^|[ \\t])"+old+"(?=[ \\t\\r\\n(]|$)",std::regex::icase);
        definitions=std::regex_replace(definitions,token,"$1"+replacement);
        instance=std::regex_replace(instance,token,"$1"+replacement);
    }
}

// Import data, never a simulator command script. In particular, schematic
// annotations and .control/.include/.osdi directives cannot enter a Play deck.
std::string DataOnly(const std::string& text,const fs::path& directory)
{
    if(text.size()>400*1024)throw std::runtime_error("SPICE library exceeds the interactive import limit");
    std::istringstream input(text);std::ostringstream output;std::string line;
    const std::set<std::string> directives={".model",".subckt",".ends",".param",".func",".global"};
    const std::regex stateFile(R"re(state_file\s*=\s*"([^"]+)")re",std::regex::icase);
    while(std::getline(input,line))
    {
        const auto first=line.find_first_not_of(" \t\r");if(first==std::string::npos)continue;
        const auto value=Lower(line.substr(first));
        if(value[0]=='*')continue;
        if(value[0]=='.'&&!directives.contains(value.substr(0,value.find_first_of(" \t\r"))))
            throw std::runtime_error("Unsupported directive in interactive SPICE import: "+line);
        // XSPICE process/HDL modules require a separate permission-aware backend.
        for(const auto* code:{"d_process","d_cosim","d_hdl","d_source","asource"})
            if(value.find(code)!=std::string::npos)throw std::runtime_error("External-process SPICE models cannot be imported");
        std::smatch match;
        if(std::regex_search(line,match,stateFile))
        {
            auto path=fs::path(match[1].str());if(path.is_relative())path=directory/path;
            if(!fs::is_regular_file(path)||fs::file_size(path)>1024*1024)
                throw std::runtime_error("Missing or oversized XSPICE state table: "+path.string());
            auto name=path.lexically_normal().generic_string();
            if(name.find_first_of("\"\r\n")!=std::string::npos)throw std::runtime_error("Invalid state table path");
            line.replace(match.position(1),match.length(1),name);
        }
        output<<line<<'\n';
    }
    return output.str();
}
}

void ImportLegacySpiceModel(CIRCUIT_COMPONENT& component,SCH_SYMBOL& symbol,SCH_SHEET_PATH& sheet,
                            SCHEMATIC& schematic,SIM_LIB_MGR& manager)
{
    try
    {
        const auto legacyParams=component.legacySpiceFields.find("Sim.Params");
        const auto raw=legacyParams==component.legacySpiceFields.end()?component.value:legacyParams->second;
        std::smatch resistorExpression;
        if(component.pins.size()==2&&std::regex_match(raw,resistorExpression,
            std::regex(R"re(\s*[rR]\s*=\s*['{]([^\r\n]+)['}]\s*)re")))
        {
            auto a=component.pins.begin(),b=std::next(a);
            const nlohmann::json model={{"schema_version",1},{"backend","ngspice"},{"id","legacy_resistor"},
                {"name","SPICE behavioral resistor"},{"ignore_legacy_spice_fields",true},
                {"pins",{{{"id","p"},{"label","1"},{"default_pin",a->first}},{{"id","n"},{"label","2"},{"default_pin",b->first}}}},
                {"spice",{{"instance",{"R${id} ${pin:p} ${pin:n} {"+resistorExpression[1].str()+"}"}}}}};
            component.importedSpiceModel=model.dump();return;
        }
        WX_STRING_REPORTER reporter;
        std::vector<SCH_FIELD> fields;
        for(const auto& field:symbol.GetFields())
        {
            fields.emplace_back(&symbol,FIELD_T::USER,field.GetName());
            fields.back().SetText(field.GetShownText(&sheet,false,0,schematic.GetCurrentVariant()));
        }
        std::string resolvedLibrary,libraryData;
        for(auto& field:fields)if(field.GetName()=="Sim.Library")
        {
            const auto requested=field.GetText();
            auto resolved=manager.ResolveLibraryPath(requested,reporter);
            // Legacy demos may refer to an older KiCad major's stock library.
            // Resolve only this known filename through the current installation.
            if(!wxFileName::FileExists(resolved)&&requested.EndsWith("/Simulation_SPICE.sp"))
            {
                for(const wxString env:{"KICAD10_SYMBOL_DIR","KICAD9_SYMBOL_DIR","KICAD8_SYMBOL_DIR","KICAD7_SYMBOL_DIR"})
                {wxString directory;if(wxGetEnv(env,&directory)&&wxFileName::FileExists(directory+"/Simulation_SPICE.sp")){resolved=directory+"/Simulation_SPICE.sp";break;}}
                if(!wxFileName::FileExists(resolved))resolved=PATHS::GetStockSymbolsPath()+"/Simulation_SPICE.sp";
            }
            field.SetText(resolved);resolvedLibrary=resolved.ToStdString();
            const fs::path file(resolvedLibrary);const bool ibis=Lower(file.extension().string())==".ibs";
            if(!fs::is_regular_file(file)||fs::file_size(file)>(ibis?32*1024*1024:400*1024))
                throw std::runtime_error("Missing or oversized simulation library: "+file.string());
            std::ifstream input(file);libraryData.assign(std::istreambuf_iterator<char>(input),{});
            if(ibis)
            {
                const auto text=Lower(libraryData);
                if(text.find("[external model]")!=std::string::npos||text.find("[external circuit]")!=std::string::npos)
                    throw std::runtime_error("External IBIS co-simulation models cannot be imported");
            }
            else libraryData=DataOnly(libraryData,file.parent_path());
            // Preflight before SIM_LIB_MGR: its library parser follows includes.
        }
        const auto library=resolvedLibrary.empty()
            ? manager.CreateModel(&sheet,symbol,true,0,schematic.GetCurrentVariant(),reporter)
            : manager.CreateModel(fields,true,0,symbol.GetAllLibPins(),reporter);
        const SIM_MODEL* selected=&library.model;std::string selectedName=library.name;
        // Expressions such as r='TIME > 350m ? 8 : 89' are SPICE behavioral
        // passives; the symbol's omitted Sim.Type is accepted by older demos.
        if(library.model.GetPinCount()==0&&component.pins.size()==2&&component.deviceHint=="R")
        {
            auto expression=component.legacySpiceFields.find("Sim.Params");
            if(expression!=component.legacySpiceFields.end())
            {
                bool found=false;for(auto& field:fields)if(field.GetName()=="Sim.Type"){field.SetText("=");found=true;}
                if(!found){fields.emplace_back(&symbol,FIELD_T::USER,"Sim.Type");fields.back().SetText("=");}
                const auto behavioral=manager.CreateModel(fields,true,0,symbol.GetAllLibPins(),reporter);
                selected=&behavioral.model;selectedName=behavioral.name;
            }
        }
        SPICE_ITEM item;item.refName=component.reference.substr(0,1)+"legacy_"+component.reference;
        for(char& c:item.refName)if(!std::isalnum(static_cast<unsigned char>(c)))c='_';
        item.baseModelName=selectedName;item.model=selected;
        item.modelName=item.model->SpiceGenerator().ModelName(item);
        nlohmann::json model={{"schema_version",1},{"backend","ngspice"},{"id","legacy_spice"},
            {"name","Imported SPICE model"},{"ignore_legacy_spice_fields",true},
            {"pins",nlohmann::json::array()},{"spice",nlohmann::json::object()}};
        unsigned index=0;
        for(const auto& [physical,net]:component.pins)
        {
            const auto port="p"+std::to_string(++index);
            model["pins"].push_back({{"id",port},{"label",component.pinNames[physical]},
                {"role","passive"},{"default_pin",physical}});
            item.pinNumbers.push_back(physical);item.pinNetNames.push_back("${pin:"+port+"}");
        }
        if(item.model->GetPinCount()==0)throw std::runtime_error("SPICE model has no pins: "+reporter.GetMessages().ToStdString());
        item.fields=fields;
        std::string definitions;
        const auto libraryPath=component.legacySpiceFields.find("Sim.Library");
        if(dynamic_cast<const SIM_MODEL_IBIS*>(item.model))
        {
            // KIBIS produces its own transient driver waveforms and package model.
            // Cache files are managed by KiCad's existing IBIS implementation.
            wxFileName cache(wxFileName::GetTempDir(),"CircuitAlive-IBIS");
            cache.Mkdir(wxS_DIR_DEFAULT,wxPATH_MKDIR_FULL);
            definitions=static_cast<const SPICE_GENERATOR_IBIS&>(item.model->SpiceGenerator())
                .IbisDevice(item,&schematic,cache.GetFullPath()+wxFILE_SEP_PATH,reporter);
        }
        else if(libraryPath!=component.legacySpiceFields.end())
        {
            definitions=libraryData;
        }
        std::string instance=item.model->SpiceGenerator().ItemLine(item);
        std::string modelLine=item.model->SpiceGenerator().ModelLine(item);
        if(!resolvedLibrary.empty()&&!dynamic_cast<const SIM_MODEL_IBIS*>(item.model))
        {
            std::istringstream lines(definitions);std::string line,prefix;std::vector<std::string> terminals;
            while(std::getline(lines,line))
            {
                std::istringstream words(line);std::string directive,name,type;words>>directive>>name>>type;
                if(Lower(name)!=Lower(library.name))continue;
                if(Lower(directive)==".subckt")
                {
                    prefix="X";do{if(type.find('=')!=std::string::npos||Lower(type)=="params:")break;terminals.push_back(type);}while(words>>type);
                }
                else if(Lower(directive)==".model")
                {
                    if(Lower(type).starts_with("ako:"))words>>type;
                    type=Lower(type.substr(0,type.find('(')));
                    if(type=="d"){prefix="D";terminals={"A","K"};}
                    else if(type=="npn"||type=="pnp"){prefix="Q";terminals={"C","B","E"};}
                    else if(type=="nmos"||type=="pmos"||type=="vdmos"){prefix="M";terminals={"D","G","S"};}
                    else if(type=="njf"||type=="pjf"){prefix="J";terminals={"D","G","S"};}
                }
                if(!prefix.empty())break;
            }
            if(!prefix.empty())
            {
                // Some vendor syntax falls back to opaque SPICE in KiCad. Its
                // pin vector can then follow symbol order rather than the
                // .subckt declaration. Bind names first, then legacy ordinals.
                std::map<std::string,std::string> mapping;
                const auto saved=component.legacySpiceFields.find("Sim.Pins");
                if(saved!=component.legacySpiceFields.end())
                {
                    const std::regex pair(R"(([^\s=]+)=([^\s=]+))");
                    for(auto i=std::sregex_iterator(saved->second.begin(),saved->second.end(),pair);i!=std::sregex_iterator();++i)
                        mapping[Lower((*i)[2].str())]=(*i)[1].str();
                }
                instance=prefix+"legacy_"+component.reference;
                for(std::size_t t=0;t<terminals.size();++t)
                {
                    const auto ordinal=std::to_string(t+1),name=Lower(terminals[t]);
                    const auto physical=mapping.contains(name)?mapping.at(name):mapping.contains(ordinal)?mapping.at(ordinal):mapping.empty()?ordinal:std::string();
                    const auto found=std::find(item.pinNumbers.begin(),item.pinNumbers.end(),physical);
                    if(found==item.pinNumbers.end())throw std::runtime_error("Missing SPICE terminal mapping: "+terminals[t]);
                    instance+=" "+item.pinNetNames[std::distance(item.pinNumbers.begin(),found)];
                }
                instance+=" "+(modelLine.empty()?library.name:item.modelName)+item.model->SpiceGenerator().ItemParams()+"\n";
            }
            else if(item.model->GetType()==SIM_MODEL::TYPE::NONE)
                throw std::runtime_error("Unsupported SPICE model type: "+library.name);
        }
        NormalizeModelNames(definitions,instance);
        NormalizeModelNames(modelLine,instance);
        index=0;
        for(const auto& [physical,net]:component.pins)
        {
            ++index;const auto pins=item.model->GetPins();
            if(std::none_of(pins.begin(),pins.end(),[&](const auto& p){return p.get().symbolPinNumber==physical;}))
                instance+="Rnc${id}_"+std::to_string(index)+" ${pin:p"+std::to_string(index)+"} 0 1e15\n";
        }
        model["spice"]["instance"]={DataOnly(instance,component.projectDirectory)};
        model["spice"]["definitions"]={DataOnly(definitions,component.projectDirectory),
            DataOnly(modelLine,component.projectDirectory)};
        component.importedSpiceModel=model.dump();
        MODEL_REPOSITORY::LoadText(component.importedSpiceModel,fs::path(component.projectDirectory)/"imported-spice.casim");
    }
    catch(const IO_ERROR& error){throw std::runtime_error(component.reference+": "+error.What().ToStdString());}
    catch(const std::exception& error){throw std::runtime_error(component.reference+": "+error.what());}
}
}
