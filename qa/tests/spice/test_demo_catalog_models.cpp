/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include <boost/test/unit_test.hpp>
#include <circuitalive/circuit_snapshot.h>
#include <circuitalive/simulation_model.h>
#include <cmath>
#include <algorithm>
using namespace CIRCUITALIVE;
namespace
{
CIRCUIT_COMPONENT DC(const std::string& ref,const std::string& node,double value)
{return {ref,"Simulation_SPICE:VDC",std::to_string(value),{{"1",node},{"2","0"}}};}
CIRCUIT_COMPONENT R(const std::string& ref,const std::string& a,const std::string& b,const std::string& value)
{return {ref,"Device:R",value,{{"1",a},{"2",b}}};}
CIRCUIT_COMPONENT Explicit(const std::string& id,const std::map<std::string,std::string>& pins)
{CIRCUIT_COMPONENT c{"U1","Custom:Catalog","0",pins};c.modelFile="builtin:"+id;return c;}
void Extra(CIRCUIT_SNAPSHOT& c,const std::string& line){c.netlist.insert(c.netlist.rfind(".end"),line+'\n');}
std::string V(const CIRCUIT_SNAPSHOT& c,std::size_t index,const std::string& pin)
{return "v("+c.pinNodes.at(index).at(pin)+")";}
}
BOOST_AUTO_TEST_CASE(DemoCatalogPackageAdaptersOmitOnlyUnconnectedPads)
{
    MODEL_REPOSITORY repository;
    const auto original=repository.SelectModel(DC("V1","node",1));
    const auto core=repository.SelectModel(CIRCUIT_COMPONENT{"U1","Amplifier_Operational:LM741","LM741",{}});
    auto selected=core.ForSymbol("builtin:opamp_ad8051_5pin");
    BOOST_CHECK_EQUAL(core.pins.size(),8);BOOST_CHECK_EQUAL(selected.pins.size(),5);
    BOOST_CHECK_EQUAL(selected.ForSymbol(selected.selectedVariant).pins.size(),5);
    const auto restored=selected.ForSymbol(core.selectedVariant);
    BOOST_CHECK_EQUAL(restored.pins.size(),8);
    BOOST_CHECK_EQUAL(restored.pins.front().defaultPin,core.pins.front().defaultPin);
    const auto other=selected.ForSymbol("builtin:opamp_generic5");
    BOOST_CHECK_EQUAL(other.pins.size(),5);
    const auto defaultOf=[](const auto& model,const auto& id){
        return std::find_if(model.parameters.begin(),model.parameters.end(),
            [&](const auto& p){return p.id==id;})->defaultValue;
    };
    BOOST_CHECK(defaultOf(other,"gbw")!=defaultOf(selected,"gbw"));
    auto bad=core;bad.symbolVariants["Custom:Bad"]="{\"omit_unconnected_pins\":[\"in1p\"]}";
    BOOST_CHECK_THROW(bad.ForSymbol("Custom:Bad"),std::runtime_error);
    bad.symbolVariants["Custom:Bad"]="{\"omit_unconnected_pins\":[\"aux1\",\"aux1\"]}";
    BOOST_CHECK_THROW(bad.ForSymbol("Custom:Bad"),std::runtime_error);
    bad.symbolVariants["Custom:Bad"]="{\"omit_unconnected_pins\":[\"unknown\"]}";
    BOOST_CHECK_THROW(bad.ForSymbol("Custom:Bad"),std::runtime_error);
    bad=original;bad.symbolVariants["Custom:Bad"]="{\"omit_unconnected_pins\":[\"p\"]}";
    BOOST_CHECK_THROW(bad.ForSymbol("Custom:Bad"),std::runtime_error);
}
BOOST_AUTO_TEST_CASE(DemoCatalogVoltageAndCurrentSourcesProduceConfiguredWaveforms)
{
    for(bool current:{false,true}) for(const std::string wave:{"sine","pulse","exp","sffm","am","pwl"})
    BOOST_TEST_CONTEXT(wave<<(current?" current":" voltage"))
    {
        auto source=Explicit(wave+std::string(current?"_current":"_voltage"),{{"1","out"},{"2","0"}});
        double at=.00013,expected=0;
        if(wave=="sine"){source.modelParameters={{"offset",".5"},{"amplitude","1"},{"frequency","1000"}};at=.00025;expected=1.5;}
        if(wave=="pulse"){source.modelParameters={{"low","0"},{"high","1"},{"delay","1m"},{"rise","100u"},{"fall","100u"},{"width","1m"},{"period","3m"}};at=.0015;expected=1;}
        if(wave=="exp"){source.modelParameters={{"initial","0"},{"pulsed","1"},{"rise_delay","1m"},{"rise_tau","1m"},{"fall_delay","3m"},{"fall_tau","1m"}};at=.002;expected=1-std::exp(-1);}
        if(wave=="sffm"){source.modelParameters={{"offset",".5"},{"amplitude","1"},{"carrier","1000"},{"signal","100"},{"modulation_index",".5"}};expected=.5+std::sin(2*std::acos(-1.)*1000*at+.5*std::sin(2*std::acos(-1.)*100*at));}
        if(wave=="am"){source.modelParameters={{"amplitude","1"},{"modulation_offset",".5"},{"carrier","1000"},{"signal","100"},{"delay","0"}};expected=(.5+std::sin(2*std::acos(-1.)*100*at))*std::sin(2*std::acos(-1.)*1000*at);}
        if(wave=="pwl"){
            for(unsigned i=0;i<8;++i){source.modelParameters["time"+std::to_string(i)]=std::to_string(i*.001);source.modelParameters["level"+std::to_string(i)]=i==1?"1":i==0?"0":"-1";}
            at=.0005;expected=.5;
        }
        auto c=BuildCircuitSnapshot({source,R("RL","out","0","100")});c.config.signals={V(c,0,"1")};
        c.config.step=c.config.maxStep=1e-6;c.config.horizon=.02;
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(at);
        BOOST_CHECK_SMALL(session.Snapshot().latest.values[0]-(current?-100:1)*expected,.001);
        BOOST_REQUIRE_EQUAL(c.modelBindings.size(),2);BOOST_CHECK(!c.modelBindings[0].imported);
    }
}
BOOST_AUTO_TEST_CASE(DemoCatalogNoiseSourcesRemainBoundedAndNonconstant)
{
    for(const std::string wave:{"white_noise_voltage","random_uniform_voltage"})
    {
        auto source=Explicit(wave,{{"1","out"},{"2","0"}});source.modelParameters={{"sample_period","10u"}};
        source.modelParameters[wave=="white_noise_voltage"?"rms":"range"]=".1";
        auto c=BuildCircuitSnapshot({source,R("RL","out","0","100")});c.config.signals={V(c,0,"1")};c.config.step=c.config.maxStep=1e-6;c.config.horizon=.002;
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);
        double low=1e30,high=-1e30;
        for(unsigned i=1;i<=64;++i){session.AdvanceTo(i*10e-6);const auto value=session.Snapshot().latest.values[0];low=std::min(low,value);high=std::max(high,value);}
        BOOST_CHECK_GT(high-low,.03);BOOST_CHECK_LT(high-low,2.);
    }
}
BOOST_AUTO_TEST_CASE(DemoCatalogCounterCountsBothDirectionsWithoutAStateFile)
{
    auto counter=Explicit("counter_up_down3",{{"1","clock"},{"2","direction"},{"3","q0"},{"4","q1"},{"5","q2"}});
    auto c=BuildCircuitSnapshot({DC("VC","clock",0),DC("VD","direction",5),counter,
        R("R0","q0","0","10k"),R("R1","q1","0","10k"),R("R2","q2","0","10k")});
    c.config.signals={V(c,2,"3"),V(c,2,"4"),V(c,2,"5")};c.config.step=c.config.maxStep=10e-9;c.config.horizon=.001;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);
    double at=1e-6;session.AdvanceTo(at);unsigned count=0;
    for(unsigned n=0;n<32;++n){const bool up=n<16;
        session.SetSourceValue("Vca1",0);session.SetSourceValue("Vca2",up?5:0);session.AdvanceTo(at+=100e-9);
        session.SetSourceValue("Vca1",5);session.AdvanceTo(at+=100e-9);count=(count+(up?1:7))&7;
        const auto values=session.Snapshot().latest.values;
        for(unsigned bit=0;bit<3;++bit)BOOST_CHECK_SMALL(values[bit]-(((count>>bit)&1)?5:0),.01);
    }
}
BOOST_AUTO_TEST_CASE(DemoCatalogVca810GainControlDisableAndSupplyLimits)
{
    auto amplifier=Explicit("vca810",{{"1","input"},{"2","0"},{"3","control"},{"4","nc"},{"5","output"},{"6","vp"},{"7","vn"},{"8","0"}});
    amplifier.modelParameters={{"input_offset","0"},{"output_offset","0"}};
    auto c=BuildCircuitSnapshot({DC("VP","vp",5),DC("VN","vn",-5),DC("VI","input",.01),DC("VC","control",0),amplifier,R("RL","output","0","1k")});
    c.config.signals={V(c,4,"5"),V(c,4,"4")};
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);double at=1e-5;session.AdvanceTo(at);
    for(double control:{0.,-.5,-1.,-1.5,-2.,.2}){
        session.SetSourceValue("Vca4",control);session.AdvanceTo(at+=1e-5);
        const double expected=control>0?0:.01*std::pow(10.,-2*(control+1));
        BOOST_CHECK_SMALL(session.Snapshot().latest.values[0]-expected,.001);
    }
    session.SetSourceValue("Vca1",0);session.SetSourceValue("Vca2",0);session.AdvanceTo(at+=1e-5);
    BOOST_CHECK_SMALL(session.Snapshot().latest.values[0],1e-6);
    BOOST_CHECK_SMALL(session.Snapshot().latest.values[1],1e-12); // NC is observable without a missing vector.
}
BOOST_AUTO_TEST_CASE(DemoCatalogAd8009RetainsTheLowImpedanceCurrentFeedbackInput)
{
    auto amp=Explicit("opamp_ad8009_5pin",{{"1","plus"},{"2","minus"},{"3","vp"},{"4","vn"},{"5","out"}});
    auto c=BuildCircuitSnapshot({DC("VP","vp",5),DC("VN","vn",-5),DC("VI","plus",0),DC("VM","minus",.01),amp,R("RL","out","0","1k")});
    BOOST_CHECK(c.netlist.find("_current_warning")==std::string::npos);
    const auto warning=std::find_if(c.currentWarnings.begin(),c.currentWarnings.end(),
        [](const auto& w){return w.name=="U1";});
    BOOST_REQUIRE(warning!=c.currentWarnings.end());
    BOOST_CHECK_EQUAL(c.config.signals.at(warning->signal),"i(Vout1_ca5)");
    c.config.signals={"i(Vca4)"};
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(1e-5);
    const auto current=std::abs(session.Snapshot().latest.values[0]);BOOST_CHECK_GT(current,.0007);BOOST_CHECK_LT(current,.0015);
    session.SetSourceValue("Vca1",0);session.SetSourceValue("Vca2",0);session.AdvanceTo(2e-5);
    BOOST_CHECK_SMALL(session.Snapshot().latest.values[0],1e-8);
}
BOOST_AUTO_TEST_CASE(DemoCatalogGanConductionMatchesOnResistanceAndHasNoSiliconBodyDiode)
{
    for(bool reverse:{false,true}){
        auto gan=Explicit("gan_gs065018",{{"1","gate"},{"2","drain"},{"3","0"}});
        auto current=Explicit("dc_current",reverse?std::map<std::string,std::string>{{"1","drain"},{"2","0"}}:std::map<std::string,std::string>{{"1","0"},{"2","drain"}});
        current.reference="I1";current.modelParameters={{"current","5.5"}};
        auto c=BuildCircuitSnapshot({DC("VG","gate",reverse?0:6),current,gan});c.config.signals={V(c,2,"2")};
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(1e-5);
        const auto volts=session.Snapshot().latest.values[0];
        if(reverse){BOOST_CHECK_GT(-volts,2.2);BOOST_CHECK_LT(-volts,3.6);}
        else{BOOST_CHECK_GT(volts,.35);BOOST_CHECK_LT(volts,.61);}
    }
}
BOOST_AUTO_TEST_CASE(DemoCatalogAudioPwmDriverKeepsFloatingReturnAndDeadTime)
{
    auto driver=Explicit("audio_pwm_driver",{{"7","input"},{"3","high"},{"4","return"},{"5","low"},{"6","0"}});
    driver.modelParameters={{"frequency","100k"},{"dead_time","100n"},{"transition","10n"}};
    auto c=BuildCircuitSnapshot({DC("VI","input",0),DC("VR","return",10),driver,R("RH","high","return","1k"),R("RL","low","0","1k")});
    Extra(c,"Bmonitor hi 0 V={v("+c.pinNodes[2].at("3")+","+c.pinNodes[2].at("4")+")}");
    c.config.signals={"v(hi)",V(c,2,"5")};c.config.step=c.config.maxStep=10e-9;c.config.historyCapacity=4096;c.config.horizon=30e-6;
    INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(20e-6);
    bool high=false,low=false,gap=false;
    for(const auto& sample:session.Snapshot().history){const bool h=sample.values[0]>6,l=sample.values[1]>6;BOOST_CHECK(!(h&&l));high|=h;low|=l;gap|=!h&&!l;}
    BOOST_CHECK(high);BOOST_CHECK(low);BOOST_CHECK(gap);
}

BOOST_AUTO_TEST_CASE(DemoCatalogPowerMosfetProfilesMatchTheirOnResistanceOperatingPoints)
{
    struct SPEC{const char* id;bool p;double current,minimum,maximum;};
    for(const auto& spec:std::vector<SPEC>{{"fqa46n15",false,25,.025,.045},
            {"fqa36p15",true,18,.06,.095},{"fqp3n30",false,1.6,1.5,2.3},
            {"fqp3p20",true,1.4,1.7,2.8},{"irf610",false,2,1.,1.7},
            {"irf9610",true,1,2.,3.1},{"bs250",true,.2,2.,14.}})
    BOOST_TEST_CONTEXT(spec.id)
    {
        const double sign=spec.p?-1:1;
        const bool bs=std::string(spec.id)=="bs250";
        auto fet=Explicit("mosfet_"+std::string(spec.id),{{bs?"2":"1","gate"},{bs?"1":"2","drain"},{"3","0"}});
        auto current=Explicit("dc_current",spec.p?std::map<std::string,std::string>{{"1","drain"},{"2","0"}}
            :std::map<std::string,std::string>{{"1","0"},{"2","drain"}});
        current.reference="I1";current.modelParameters={{"current",std::to_string(spec.current)}};
        auto c=BuildCircuitSnapshot({DC("VG","gate",sign*10),current,fet});
        c.config.signals={V(c,2,bs?"1":"2")};
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(.0001);
        const double resistance=sign*session.Snapshot().latest.values[0]/spec.current;
        BOOST_CHECK_GE(resistance,spec.minimum);BOOST_CHECK_LE(resistance,spec.maximum);
    }
}

BOOST_AUTO_TEST_CASE(DemoCatalogBipolarAndZenerProfilesUseTheCorrectPinsAndPolarity)
{
    for(bool p:{false,true})
    {
        auto transistor=Explicit(p?"bjt_2sa970":"bjt_2sc2240",{{"1","0"},{"2","collector"},{"3","base"}});
        auto base=Explicit("dc_current",p?std::map<std::string,std::string>{{"1","base"},{"2","0"}}
            :std::map<std::string,std::string>{{"1","0"},{"2","base"}});
        base.reference="IB";base.modelParameters={{"current","5u"}};
        auto c=BuildCircuitSnapshot({DC("VC","collector",p?-6:6),base,transistor});c.config.signals={"i(Vca1)"};
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(.0001);
        const double current=std::abs(session.Snapshot().latest.values[0]);
        BOOST_CHECK_GT(current,.0015);BOOST_CHECK_LT(current,.0028);
    }
    for(const auto& spec:std::vector<std::pair<std::string,double>>{{"1n5245b",15},{"1n5248b",18}})
    {
        auto zener=Explicit("zener_"+spec.first,{{"1","cathode"},{"2","0"}});
        auto bias=Explicit("dc_current",{{"1","0"},{"2","cathode"}});bias.reference="IZ";
        bias.modelParameters={{"current",spec.second==15?"8.5m":"7m"}};
        auto c=BuildCircuitSnapshot({bias,zener});c.config.signals={V(c,1,"1")};
        INTERACTIVE_SIM_SESSION session(CIRCUITALIVE_TEST_WORKER);session.Configure(c.netlist,c.config);session.AdvanceTo(.0001);
        BOOST_CHECK_SMALL(session.Snapshot().latest.values[0]-spec.second,.15);
    }
}
