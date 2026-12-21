/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <qa_utils/wx_utils/unit_test_utils.h>
#include <circuitalive/host_interface_symbol.h>
#include <circuitalive/schematic_adapter.h>
#include <circuitalive/simulation_model.h>
#include <sch_symbol.h>
#include <sch_field.h>
#include <sch_sheet.h>
#include <sch_sheet_path.h>
#include <sch_screen.h>
#include <schematic.h>
#include <settings/settings_manager.h>
#include <project.h>
#include <sim/host_bridge_access.h>

BOOST_AUTO_TEST_CASE(HostInterfaceSymbolsAreEmbeddedAndExcludedFromManufacturing)
{
    SETTINGS_MANAGER manager;manager.LoadProject("");SCHEMATIC schematic(&manager.Prj());schematic.Reset();
    auto* sheet=schematic.GetTopLevelSheet(0);SCH_SHEET_PATH path;path.push_back(sheet);
    BOOST_REQUIRE(sheet);if(!sheet->GetScreen())sheet->SetScreen(new SCH_SCREEN(&schematic));
    unsigned index=1;
    for(const auto* id:{"host_uart","host_ethernet","host_network_uart","host_usb","host_wifi"}){
        auto symbol=CIRCUITALIVE::MakeHostInterfaceSymbol(id,path,{0,0},index++);
        BOOST_CHECK(symbol->GetExcludedFromBOM());BOOST_CHECK(symbol->GetExcludedFromBoard());BOOST_CHECK(symbol->GetExcludedFromPosFiles());
        BOOST_CHECK(symbol->GetField(FIELD_T::FOOTPRINT)->GetText().empty());
        BOOST_REQUIRE(symbol->GetLibSymbolRef());BOOST_CHECK_EQUAL(symbol->GetLibId().GetLibNickname(),"CircuitAlive_Host");
        const auto component=CIRCUITALIVE::ReadSymbolModelSettings(*symbol,path,{},"",true);
        const auto model=CIRCUITALIVE::MODEL_REPOSITORY().Resolve(component);
        BOOST_CHECK(model.model.simulationOnly);BOOST_CHECK_EQUAL(component.modelFile,"builtin:"+std::string(id));
        BOOST_CHECK_EQUAL(component.pins.size(),model.model.pins.size());
        sheet->GetScreen()->Append(symbol.release());
    }
    BOOST_CHECK_EQUAL(CIRCUITALIVE::NextHostInterfaceSequence(schematic),6);
}
BOOST_AUTO_TEST_CASE(HostInterfaceHardwareModulesKeepTheirFootprintAndManufacturingData)
{
    SETTINGS_MANAGER manager;manager.LoadProject("");SCHEMATIC schematic(&manager.Prj());schematic.Reset();
    auto* sheet=schematic.GetTopLevelSheet(0);BOOST_REQUIRE(sheet);
    if(!sheet->GetScreen())sheet->SetScreen(new SCH_SCREEN(&schematic));
    SCH_SHEET_PATH path;path.push_back(sheet);unsigned index=1;
    for(const auto* id:{"module_uart_host","module_wifi_at_host","converter_ft232rl_host","module_esp32_at_host"}){
        auto symbol=CIRCUITALIVE::MakeHostInterfaceSymbol(id,path,{0,0},index++);
        BOOST_CHECK(!symbol->GetExcludedFromBOM());BOOST_CHECK(!symbol->GetExcludedFromBoard());BOOST_CHECK(!symbol->GetExcludedFromPosFiles());
        BOOST_CHECK(!symbol->GetField(FIELD_T::FOOTPRINT)->GetText().empty());
        BOOST_CHECK(symbol->GetRef(&path).StartsWith("U"));
        const auto component=CIRCUITALIVE::ReadSymbolModelSettings(*symbol,path,{},"",true);
        const auto resolved=CIRCUITALIVE::MODEL_REPOSITORY().Resolve(component);
        BOOST_CHECK(!resolved.model.simulationOnly);
        const auto runtime=CIRCUITALIVE::InitialModelRuntime(component,resolved);
        BOOST_CHECK_EQUAL(CIRCUITALIVE::HostConnectionRequests({runtime}).size(),1);
        sheet->GetScreen()->Append(symbol.release());
    }
    BOOST_CHECK_EQUAL(CIRCUITALIVE::NextHostInterfaceSequence(schematic,"module_uart_host"),5);
    BOOST_CHECK_EQUAL(CIRCUITALIVE::NextHostInterfaceSequence(schematic),1);
}

BOOST_AUTO_TEST_CASE(HostInterfacesExcludedFromSimulationDoNotRequestHostAccess)
{
    SETTINGS_MANAGER manager;manager.LoadProject("");SCHEMATIC schematic(&manager.Prj());schematic.Reset();
    auto* sheet=schematic.GetTopLevelSheet(0);BOOST_REQUIRE(sheet);
    if(!sheet->GetScreen())sheet->SetScreen(new SCH_SCREEN(&schematic));
    SCH_SHEET_PATH path;path.push_back(sheet);unsigned index=1;
    for(const auto* id:{"host_uart","host_ethernet","host_usb","host_wifi","module_uart_host","module_wifi_at_host"})
    {
        auto symbol=CIRCUITALIVE::MakeHostInterfaceSymbol(id,path,{0,int(index)*10000000},index);
        ++index;symbol->SetExcludedFromSim(true);sheet->GetScreen()->Append(symbol.release());
    }
    const auto snapshot=CIRCUITALIVE::CaptureSchematic(schematic,true);
    BOOST_CHECK(snapshot.circuit.config.programmableDevices.empty());
    BOOST_CHECK(CIRCUITALIVE::HostConnectionRequests(snapshot.circuit.config.programmableDevices).empty());
}
