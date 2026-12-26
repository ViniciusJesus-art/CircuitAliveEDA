/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_interface_symbol.h"
#include "simulation_model.h"
#include "schematic_adapter.h"
#include <lib_symbol.h>
#include <sch_symbol.h>
#include <sch_pin.h>
#include <sch_shape.h>
#include <sch_field.h>
#include <sch_screen.h>
#include <schematic.h>
#include <algorithm>
#include <stdexcept>

namespace CIRCUITALIVE
{
void ExcludeHostInterfaceFromManufacturing(SCH_SYMBOL& symbol)
{
    symbol.SetExcludedFromBOM(true);symbol.SetExcludedFromBoard(true);symbol.SetExcludedFromPosFiles(true);
    symbol.GetField(FIELD_T::FOOTPRINT)->SetText("");
}
std::size_t NextHostInterfaceSequence(SCHEMATIC& schematic,const std::string& id)
{
    std::string prefix="HST";
    const MODEL_REPOSITORY repository;
    if(!id.empty())for(const auto& model:repository.List())if(model.id==id&&!model.simulationOnly)prefix="U";
    std::size_t sequence=1;
    for(auto& sheet:schematic.Hierarchy())for(const auto* item:sheet.LastScreen()->Items().OfType(SCH_SYMBOL_T)){
        const auto ref=static_cast<const SCH_SYMBOL*>(item)->GetRef(&sheet).ToStdString();
        if(ref.starts_with(prefix)){try{sequence=std::max(sequence,static_cast<std::size_t>(std::stoul(ref.substr(prefix.size())))+1);}catch(const std::exception&){}}
    }
    return sequence;
}
std::unique_ptr<SCH_SYMBOL> MakeHostInterfaceSymbol(const std::string& id,SCH_SHEET_PATH& sheet,const VECTOR2I& position,std::size_t sequence)
{
    const auto repository=MODEL_REPOSITORY();const auto& models=repository.List();
    const auto found=std::find_if(models.begin(),models.end(),[&](const auto& model){return model.id==id&&(model.category=="Host Interfaces"||model.family=="Host Bridge adapters");});
    if(found==models.end()||found->libraryIds.empty())throw std::runtime_error("Unknown Host Interface model");
    if(!found->catalogError.empty())throw std::runtime_error(found->catalogError);
    const auto colon=found->libraryIds.front().find(':');const auto name=found->libraryIds.front().substr(colon+1);
    const wxString prefix=found->simulationOnly?"HST":"U";
    LIB_SYMBOL lib(wxString::FromUTF8(name));lib.SetUnitCount(1,false);lib.GetReferenceField().SetText(prefix);
    lib.SetExcludedFromBOM(found->simulationOnly);lib.SetExcludedFromBoard(found->simulationOnly);lib.SetExcludedFromPosFiles(found->simulationOnly);
    if(!found->simulationOnly)lib.GetFootprintField().SetText(wxString::FromUTF8(found->defaultFootprint));
    const int pitch=schIUScale.mmToIU(2.54),width=pitch*5,height=pitch*int(found->pins.size()+1);
    auto* box=new SCH_SHAPE(SHAPE_T::RECTANGLE,LAYER_DEVICE);box->SetStart({0,-pitch});box->SetEnd({width,height-pitch});
    box->SetUnit(1);box->SetBodyStyle(1);box->SetStroke(STROKE_PARAMS(schIUScale.mmToIU(.2),LINE_STYLE::SOLID));lib.AddDrawItem(box);
    for(std::size_t i=0;i<found->pins.size();++i){const auto& port=found->pins[i];auto* pin=new SCH_PIN(&lib);
        pin->SetNumber(wxString::FromUTF8(port.defaultPin));pin->SetName(wxString::FromUTF8(port.label));pin->SetLength(pitch);
        pin->SetPosition({-pitch,int(i)*pitch});pin->SetOrientation(PIN_ORIENTATION::PIN_RIGHT);
        pin->SetType(ELECTRICAL_PINTYPE::PT_PASSIVE);pin->SetUnit(1);pin->SetBodyStyle(1);lib.AddDrawItem(pin);
    }
    const auto nickname=found->libraryIds.front().substr(0,colon);
    auto symbol=std::make_unique<SCH_SYMBOL>(lib,LIB_ID(wxString::FromUTF8(nickname),wxString::FromUTF8(name)),&sheet,1,1,position);
    symbol->SetRef(&sheet,wxString::Format("%s%zu",prefix,sequence));symbol->GetField(FIELD_T::VALUE)->SetText(wxString::FromUTF8(found->name));
    if(found->simulationOnly)ExcludeHostInterfaceFromManufacturing(*symbol);
    CIRCUIT_COMPONENT component;component.modelFile="builtin:"+id;WriteSymbolModelSettings(*symbol,component);
    return symbol;
}
}
