/* Copyright (C) 2026 CircuitAliveEDA contributors. SPDX-License-Identifier: GPL-3.0-or-later */
#include "simulation_overlay.h"
#include "probe_geometry.h"
#include "control_geometry.h"
#include "control_references.h"
#include "output_geometry.h"
#include <nlohmann/json.hpp>
#include <base_units.h>
#include <view/view.h>
#include <gal/graphics_abstraction_layer.h>
#include <algorithm>
#include <set>

namespace CIRCUITALIVE
{
void SIMULATION_OVERLAY::ViewDraw( int layer, KIGFX::VIEW* view ) const
{
    auto& gal = *view->GetGAL();
    // The schematic painter leaves font alignment/mirroring behind. BitmapText
    // otherwise inherits those settings, moving white digits off their bodies.
    const auto size = gal.GetGlyphSize();
    const auto horizontal = gal.GetHorizontalJustify();
    const auto vertical = gal.GetVerticalJustify();
    const bool bold = gal.IsFontBold(), italic = gal.IsFontItalic();
    const bool underlined = gal.IsFontUnderlined(), mirrored = gal.IsTextMirrored();
    KIGFX::GAL_SCOPED_ATTRS saved( gal, KIGFX::GAL_SCOPED_ATTRS::ALL_ATTRS );
    gal.ResetTextAttributes();
    KIGFX::VIEW_OVERLAY::ViewDraw( layer, view );
    gal.SetGlyphSize( size );
    gal.SetHorizontalJustify( horizontal );
    gal.SetVerticalJustify( vertical );
    gal.SetFontBold( bold ); gal.SetFontItalic( italic );
    gal.SetFontUnderlined( underlined ); gal.SetTextMirrored( mirrored );
}

void SIMULATION_OVERLAY::RenderProbeAnnotations(
        const std::vector<PROBE_ANNOTATION>& annotations, const wxString& sheet )
{
    Clear();
    SetIsFill( false ); SetIsStroke( true );
    SetStrokeColor( KIGFX::COLOR4D( .12, .5, .9, 1 ) );
    SetLineWidth( schIUScale.mmToIU( .12 ) );
    SetGlyphSize( VECTOR2I( schIUScale.mmToIU( 1 ), schIUScale.mmToIU( 1 ) ) );
    for( const auto& annotation : annotations )
        if( annotation.sheet == sheet )
            BitmapText( wxString::FromUTF8( annotation.name ), annotation.position, ANGLE_0 );
}

void SIMULATION_OVERLAY::Render( const SCHEMATIC_SNAPSHOT& aCircuit,
                                 const EDITOR_SESSION_VIEW& aSession,
                                 const wxString& aCurrentSheet, bool aLogicLevels )
{
    Clear();
    if( aSession.state == EDITOR_SESSION_STATE::STOPPED
        || aSession.state == EDITOR_SESSION_STATE::FAILED )
        return;
    std::set<std::string> conflictingNodes;
    for( std::size_t i = 0; i < aCircuit.circuit.drivenNets.size() && i < aSession.netContentions.size(); ++i )
        if( aSession.netContentions[i] )
            conflictingNodes.insert( aCircuit.circuit.drivenNets[i].nodes.begin(), aCircuit.circuit.drivenNets[i].nodes.end() );
    // Render the entire affected connection, even when pin indicators are hidden.
    const KIGFX::COLOR4D contentionColor( 1, .12, .65, 1 );
    SetIsStroke( true ); SetIsFill( false ); SetStrokeColor( contentionColor );
    SetLineWidth( schIUScale.mmToIU( .65 ) );
    for( const auto& wire : aCircuit.wires )
        if( wire.sheet == aCurrentSheet && conflictingNodes.contains( wire.node ) )
            Line( wire.start, wire.end );
    SetLineWidth( schIUScale.mmToIU( 0.12 ) );
    if( aLogicLevels )
        for( const auto& location : aCircuit.pins )
        {
            if( location.sheet != aCurrentSheet ) continue;
            const auto i = location.logicIndex;
            if( i < aCircuit.circuit.logicPins.size() && i < aSession.logicLevels.size() )
            {
                const auto& pin = aCircuit.circuit.logicPins[i];
                const auto level = aSession.logicLevels[i];
                const bool conflict = pin.component < aCircuit.circuit.pinNodes.size()
                    && conflictingNodes.contains( aCircuit.circuit.pinNodes[pin.component].at( pin.pin ) );
                const bool rapid = i < aSession.logicRapid.size() && aSession.logicRapid[i];
                const auto color = conflict ? contentionColor : rapid ? KIGFX::COLOR4D( .75, .2, 1, 1 )
                    : level == LOGIC_LEVEL::HIGH ? KIGFX::COLOR4D( .95, .12, .08, 1 )
                    : level == LOGIC_LEVEL::LOW ? KIGFX::COLOR4D( .08, .35, 1, 1 )
                    : level == LOGIC_LEVEL::HIGH_Z ? KIGFX::COLOR4D( .55, .57, .6, 1 ) : KIGFX::COLOR4D( 1, .7, .05, 1 );
                SetIsStroke( true ); SetIsFill( true ); SetStrokeColor( KIGFX::COLOR4D( .1, .1, .1, 1 ) ); SetFillColor( color );
                Circle( VECTOR2D( location.position ), schIUScale.mmToIU( .45 ) );
                SetIsFill( false ); SetStrokeColor( color );
                SetGlyphSize( VECTOR2I( schIUScale.mmToIU( .8 ), schIUScale.mmToIU( .8 ) ) );
                const char* text = conflict ? "!" : rapid ? "~" : level == LOGIC_LEVEL::HIGH ? "1" : level == LOGIC_LEVEL::LOW ? "0"
                    : level == LOGIC_LEVEL::HIGH_Z ? "Z" : "X";
                BitmapText( text, location.position + VECTOR2I( schIUScale.mmToIU( .7 ), schIUScale.mmToIU( -.7 ) ), ANGLE_0 );
            }
        }
    for( std::size_t i = 0; i < aCircuit.circuit.leds.size(); ++i )
    {
        const auto& location = aCircuit.locations.at( aCircuit.circuit.leds[i].component );
        if( location.sheet != aCurrentSheet )
            continue;
        const auto& appearance=aCircuit.circuit.leds[i].appearance;
        const double brightness = i < aSession.ledCurrents.size()
                ? LedBrightness( aSession.ledCurrents[i], aCircuit.circuit.leds[i].brightnessCurrent ) : 0;
        const auto display=LedDisplay(brightness,appearance);
        SetIsFill( true );
        SetIsStroke( true );
        SetStrokeColor( KIGFX::COLOR4D( appearance.red,appearance.green,appearance.blue,display.strokeOpacity ) );
        SetFillColor( KIGFX::COLOR4D( display.red,display.green,display.blue,display.fillOpacity ) );
        if(appearance.diameterMm>0)Circle( VECTOR2D( location.lightPosition ), schIUScale.mmToIU(appearance.diameterMm/2) );
        SetIsFill( false );
        SetStrokeColor( KIGFX::COLOR4D( appearance.red,appearance.green,appearance.blue,display.haloOpacity ) );
        if(appearance.haloDiameterMm>0&&display.haloOpacity>0)
            Circle( VECTOR2D( location.lightPosition ), schIUScale.mmToIU(appearance.haloDiameterMm/2) );
    }
    for(std::size_t i=0;i<aCircuit.circuit.segments.size();++i)
    {
        const auto& segment=aCircuit.circuit.segments[i];const auto& location=aCircuit.locations.at(segment.component);
        if(location.sheet==aCurrentSheet)DrawLuminousSegment(*this,location.body,segment.appearance,
            i<aSession.segmentLevels.size()?aSession.segmentLevels[i]:0,location.axisX,location.axisY);
    }
    for(const auto& display:aCircuit.circuit.displays)
    {
        const auto& location=aCircuit.locations.at(display.component);
        if(location.sheet!=aCurrentSheet||!display.appearance.visual.visible)continue;
        const auto box=ControlBounds(location.body,display.appearance.visual);
        auto found=aSession.sample.presentation.find(display.reference);if(found==aSession.sample.presentation.end())continue;
        try
        {
            const auto state=nlohmann::json::parse(found->second);
            const bool powered=state.value("powered",false),on=powered&&state.value("display",false);
            const bool backlight=powered&&state.value("backlight",false);
            SetIsFill(true);SetIsStroke(true);SetLineWidth(schIUScale.mmToIU(.12));
            SetStrokeColor(KIGFX::COLOR4D(.08,.2,.10,1));SetFillColor(backlight?KIGFX::COLOR4D(.58,.84,.2,1):KIGFX::COLOR4D(.31,.42,.25,1));
            SetDepthOffset(1);
            Rectangle(VECTOR2D(box.GetOrigin()),VECTOR2D(box.GetEnd()));
            SetDepthOffset(0);
            SetIsFill(false);
            if(!on)continue;
            const auto cells=state.at("cells").get<std::vector<int>>();const auto cg=state.at("cgram").get<std::vector<int>>();
            if(cells.size()!=32||cg.size()!=64)continue;
            const double cw=box.GetWidth()/17.0,ch=box.GetHeight()/2.5;
            const VECTOR2D origin=VECTOR2D(box.GetOrigin())+VECTOR2D(cw*.5,ch*.25);
            SetStrokeColor(KIGFX::COLOR4D(.03,.1,.03,1));SetFillColor(KIGFX::COLOR4D(.03,.1,.03,1));
            SetGlyphSize(VECTOR2I(cw*.65,ch*.65));SetLineWidth(schIUScale.mmToIU(.08));
            for(int i=0;i<32;++i)
            {
                const VECTOR2D at=origin+VECTOR2D((i%16)*cw,(i/16)*ch);
                const int code=cells[i];
                if(code<16)
                {
                    SetIsFill(true);
                    for(int row=0;row<8;++row)for(int col=0;col<5;++col)if(cg[(code&7)*8+row]&(16>>col))
                        Rectangle(at+VECTOR2D(col*cw/6.0,row*ch/9.0),at+VECTOR2D((col+.75)*cw/6.0,(row+.75)*ch/9.0));
                    SetIsFill(false);
                }
                else if(code!=32)
                {
                    wxString text;
                    if(code>=32&&code<=126)text=wxString(static_cast<wxChar>(code));
                    else if(code==0xdf)text=wxString::FromUTF8("°");else if(code==0xff)text=wxString::FromUTF8("█");else text="?";
                    BitmapText(text,VECTOR2I(at+VECTOR2D(cw*.4,ch*.45)),ANGLE_0);
                }
                const int address=(i/16?64:0)+(i%16+state.value("shift",0))%40;
                if(address==state.value("address",-1))
                {
                    if(state.value("cursor",false))Line(at+VECTOR2D(0,ch*.9),at+VECTOR2D(cw*.8,ch*.9));
                    if(state.value("blink",false)){SetIsFill(true);Rectangle(at,at+VECTOR2D(cw*.8,ch*.9));SetIsFill(false);}
                }
            }
        }
        catch(const std::exception&){} // Invalid optional presentation cannot disrupt editor rendering.
    }
    std::set<std::size_t> adjusted;
    for( std::size_t i = 0; i < aCircuit.circuit.adjustments.size(); ++i )
    {
        const auto& control = aCircuit.circuit.adjustments[i];
        if( !control.visual.visible ) continue;
        if( !control.visual.custom && !adjusted.insert( control.component ).second ) continue;
        const auto& location = aCircuit.locations.at( control.component );
        if( location.sheet != aCurrentSheet ) continue;
        const double value = i < aSession.adjustments.size() ? aSession.adjustments[i] : control.initial;
        SetIsFill( false ); SetIsStroke( true ); SetStrokeColor( KIGFX::COLOR4D( .05, .7, .75, 1 ) );
        const BOX2I box = ControlBounds( location.body, control.visual );
        Rectangle( VECTOR2D( box.GetOrigin() ), VECTOR2D( box.GetEnd() ) );
        SetGlyphSize( VECTOR2I( schIUScale.mmToIU( 1 ), schIUScale.mmToIU( 1 ) ) );
        const auto label=LiveControlText(aCircuit.circuit,aSession.switches,aSession.adjustments,control.component,control.id,"label",control.label);
        const auto unit=LiveControlText(aCircuit.circuit,aSession.switches,aSession.adjustments,control.component,control.id,"unit",control.unit);
        auto text = unit == "%" ? wxString::Format( "%.1f%%", 100 * value )
            : wxString::Format( "%.3g %s", value, wxString::FromUTF8( unit ) );
        if( !label.empty() && control.visual.custom ) text.Prepend( wxString::FromUTF8( label ) + ": " );
        BitmapText( text, box.GetOrigin() - VECTOR2I( 0, schIUScale.mmToIU( 1.5 ) ), ANGLE_0 );
    }
    for( std::size_t i = 0; i < aCircuit.circuit.switches.size(); ++i )
    {
        const auto& control = aCircuit.circuit.switches[i];
        if( !control.visual.visible ) continue;
        const auto& location = aCircuit.locations.at( control.component );
        if( location.sheet != aCurrentSheet )
            continue;
        bool closed = i < aSession.switches.size() && aSession.switches[i];
        if( auto probe = aCircuit.circuit.sourceProbes.find( control.component );
            probe != aCircuit.circuit.sourceProbes.end() && probe->second == PROBE_KIND::LOGIC )
        {
            const auto color = closed ? KIGFX::COLOR4D( .95,.12,.08,1 ) : KIGFX::COLOR4D( .08,.35,1,1 );
            auto point = [&]( double x, double y )
            {
                return location.position + location.axisX * schIUScale.mmToIU(x)
                        + location.axisY * schIUScale.mmToIU(y);
            };
            std::deque<VECTOR2D> points;
            for( auto [x, y] : SOURCE_PROBE_OUTLINE ) points.emplace_back( point( x, y ) );
            // Keep the background behind the number in both OpenGL and software rendering.
            SetDepthOffset( 1 );
            SetIsFill( true ); SetIsStroke( true ); SetStrokeColor( color ); SetFillColor( color );
            SetLineWidth( schIUScale.mmToIU( SOURCE_PROBE_STROKE ) );
            Polygon( points ); Line( point(-.6,0), location.position );
            SetDepthOffset( 0 );
            SetIsFill( false ); SetStrokeColor( KIGFX::COLOR4D(1,1,1,1) );
            // Stroke these two glyphs directly: no font atlas, inherited text
            // alignment or symbol mirroring can hide the live logic state.
            const auto center = point( SOURCE_PROBE_TEXT_X, 0 );
            auto digit = [&]( double x, double y )
            {
                return VECTOR2D( center ) + VECTOR2D( schIUScale.mmToIU( x ), schIUScale.mmToIU( y ) );
            };
            SetLineWidth( schIUScale.mmToIU( .12 ) );
            if( closed )
            {
                Line( digit( -.18, -.18 ), digit( 0, -.36 ) );
                Line( digit( 0, -.36 ), digit( 0, .36 ) );
                Line( digit( -.18, .36 ), digit( .18, .36 ) );
            }
            else
                Polygon( std::deque<VECTOR2D>{ digit( -.13, -.36 ), digit( .13, -.36 ),
                    digit( .24, -.24 ), digit( .24, .24 ), digit( .13, .36 ),
                    digit( -.13, .36 ), digit( -.24, .24 ), digit( -.24, -.24 ), digit( -.13, -.36 ) } );
            continue;
        }
        SetIsFill( false );
        SetIsStroke( true );
        SetStrokeColor( closed ? KIGFX::COLOR4D( 0.05, 0.8, 0.25, 1 )
                               : KIGFX::COLOR4D( 1, 0.55, 0.1, 1 ) );
        const BOX2I box = ControlBounds( location.body, control.visual );
        Rectangle( VECTOR2D( box.GetOrigin() ), VECTOR2D( box.GetEnd() ) );
        SetGlyphSize( VECTOR2I( schIUScale.mmToIU( 1 ), schIUScale.mmToIU( 1 ) ) );
        const auto label=LiveControlText(aCircuit.circuit,aSession.switches,aSession.adjustments,control.component,control.id,"label",control.label);
        const auto text = ( label.empty() ? wxString() : wxString::FromUTF8( label ) + ": " )
                + ( closed ? "ON" : "OFF" );
        BitmapText( text, box.GetOrigin() - VECTOR2I( 0, schIUScale.mmToIU( 1.5 ) ),
                    ANGLE_0 );
    }
}

int SIMULATION_OVERLAY::DisplayAt( const SCHEMATIC_SNAPSHOT& circuit, const EDITOR_SESSION_VIEW& session,
                                 const wxString& sheet, const VECTOR2I& position ) const
{
    // Displays drawn last are in front when their rectangles overlap.
    for( std::size_t n = circuit.circuit.displays.size(); n > 0; --n )
    {
        const auto& display = circuit.circuit.displays[n - 1];
        const auto& location = circuit.locations.at( display.component );
        if( location.sheet == sheet && display.appearance.visual.visible
            && session.sample.presentation.contains( display.reference )
            && ControlBounds( location.body, display.appearance.visual ).Contains( position ) )
            return static_cast<int>( n - 1 );
    }
    return -1;
}

int SIMULATION_OVERLAY::SwitchAt( const SCHEMATIC_SNAPSHOT& aCircuit,
                                  const wxString& aCurrentSheet,
                                  const VECTOR2I& aPosition ) const
{
    for( bool custom : { true, false } )
    for( std::size_t i = 0; i < aCircuit.circuit.switches.size(); ++i )
    {
        const auto& control = aCircuit.circuit.switches[i];
        if( control.visual.custom != custom ) continue;
        const auto& location = aCircuit.locations.at( control.component );
        const BOX2I box = ControlBounds( location.body, control.visual );
        if( location.sheet == aCurrentSheet && box.Contains( aPosition ) )
            return static_cast<int>( i );
    }
    return -1;
}

int SIMULATION_OVERLAY::AdjustmentAt( const SCHEMATIC_SNAPSHOT& circuit,
                                    const wxString& sheet, const VECTOR2I& position ) const
{
    // Explicit rectangles take priority over whole-symbol targets of either kind.
    for( bool custom : { true, false } )
    for( std::size_t i = 0; i < circuit.circuit.adjustments.size(); ++i )
    {
        const auto& control = circuit.circuit.adjustments[i];
        if( control.visual.custom != custom ) continue;
        const auto& location = circuit.locations.at( control.component );
        if( !custom )
            for( const auto& button : circuit.circuit.switches )
                if( button.visual.custom && circuit.locations.at( button.component ).sheet == sheet
                    && ControlBounds( circuit.locations.at( button.component ).body, button.visual ).Contains( position ) )
                    return -1;
        const BOX2I box = ControlBounds( location.body, control.visual );
        if( location.sheet == sheet && box.Contains( position ) ) return i;
    }
    return -1;
}
}
