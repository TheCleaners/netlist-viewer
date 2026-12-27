/////////////////////////////////////////////////////////////////////////////
// Name:        netlist.cpp
// Purpose:     SPICE netlist parsing & processing
// Author:      Francesco Montorsi
// Created:     30/05/2010
// Copyright:   (c) 2010 Francesco Montorsi
// Licence:     GPL licence
/////////////////////////////////////////////////////////////////////////////

// ============================================================================
// declarations
// ============================================================================

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------

#include <wx/wx.h>
#include <wx/wfstream.h>
#include <wx/sstream.h>
#include <wx/tokenzr.h>

#include <cstring>
#include <cstdio>

#include <algorithm>
#include <cmath>

#include <boost/graph/kamada_kawai_spring_layout.hpp>
#include <boost/graph/circle_layout.hpp>

#include "netlist.h"
#include "devices.h"


/*
    For more informations about the SPICE netlist format please go to:
      http://www.ecircuitcenter.com/SPICEsummary.htm
*/


// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// globals
// ----------------------------------------------------------------------------

// template specializations:
template<> void svDeviceFactory::registerAllDevicesForSerialization<boost::archive::text_iarchive>(boost::archive::text_iarchive&);
template<> void svDeviceFactory::registerAllDevicesForSerialization<boost::archive::text_oarchive>(boost::archive::text_oarchive&);

svBaseDeviceArray svDeviceFactory::s_registered;
wxGraphicsPath svExternalPin::s_path;
wxGraphicsPath svCapacitor::s_path;
wxGraphicsPath svResistor::s_path;
wxGraphicsPath svInductor::s_path;
wxGraphicsPath svDiode::s_path;
wxGraphicsPath svMOS::s_path;
wxGraphicsPath svMOS::s_pathArrow;
wxGraphicsPath svBJT::s_path;
wxGraphicsPath svBJT::s_pathArrow;
wxGraphicsPath svJFET::s_path;
wxGraphicsPath svJFET::s_pathArrow;
wxGraphicsPath svSource::s_pathIndipendent;
wxGraphicsPath svSource::s_pathDipendent;
wxGraphicsPath svSource::s_pathCurrentArrow;
wxGraphicsPath svSource::s_pathVoltageSigns;
wxGraphicsPath svCircuit::s_pathGround;


// ----------------------------------------------------------------------------
// svBlock
// ----------------------------------------------------------------------------

namespace
{

//! The devices which always have the same nodes.
struct BlockType
{
    char id;
    const char* description;
    std::vector<std::string> pins;
};

const BlockType* findBlockType(char id)
{
    static const std::vector<BlockType> types =
    {
        { 'O', "LOSSY TRANSMISSION LINE", { "1+", "1-", "2+", "2-" } },
        { 'S', "VOLTAGE-CONTROLLED SWITCH", { "+", "-", "c+", "c-" } },
        { 'T', "TRANSMISSION LINE", { "1+", "1-", "2+", "2-" } },
        { 'U', "RC LINE", { "1", "2", "ref" } },
        { 'W', "CURRENT-CONTROLLED SWITCH", { "+", "-" } },
        { 'Z', "MESFET", { "d", "g", "s" } }
    };
    const auto it = std::ranges::find(types, id, &BlockType::id);
    return it != types.end() ? &*it : nullptr;
}

} // namespace

std::string svBlock::getHumanReadableDesc() const
{
    const BlockType* type = findBlockType(m_id);
    return type ? type->description : isGeneric() ? "GENERIC DEVICE" : "SUBCIRCUIT";
}

unsigned int svBlock::parseNodesCount(const wxArrayString& args) const
{
    if (const BlockType* type = findBlockType(m_id))
        return args.size() >= type->pins.size() ? type->pins.size() : 0;

    // the nodes are followed by the name of the subcircuit (or of the model) and by its parameters
    // NOTE: with Visual C++ the std::ranges algorithms don't link with a wxArrayString of a wxWidgets DLL
    const auto end = std::find_if(args.begin(), args.end(), [](const wxString& arg) {
        return arg.Contains("=") || arg.Upper() == "PARAMS:";
    });
    const auto count = end - args.begin();
    return count >= 2 ? count - 1 : 0;
}

bool svBlock::parseSPICEProperty(unsigned int j, const std::string& prop)
{
    if (j == 0)
    {
        m_text = prop;
        if (const BlockType* type = findBlockType(m_id))
            m_pinNames = type->pins;
    }
    else if (isGeneric())
        m_text += " " + prop;
    return true;
}

void svBlock::setSubcircuits(const svSubcircuitMap& subcircuits)
{
    if (isGeneric())
        return;

    const auto it = subcircuits.find(wxString(m_text).Upper().ToStdString());
    if (it != subcircuits.end() && it->second.size() == m_nodes.size())
    {
        m_pinNames = it->second;
        m_pins.clear();
    }
}

wxString svBlock::getPinName(size_t idx) const
{
    const wxString name = idx < m_pinNames.size() ? wxString(m_pinNames[idx]) : wxString::Format("%zu", idx+1);
    return name.size() > 10 ? name.Left(8) + "..." : name;
}

bool svBlock::isRightPin(unsigned int nodeIdx) const
    { return getPins()[nodeIdx].x > 0; }

int svBlock::getWidth() const
{
    size_t length = 0;
    for (size_t i=0; i<m_nodes.size(); i++)
        length = std::max<size_t>(length, getPinName(i).size());

    // half unit for the wire at each side; 0.19 is approximately the width of a character
    return std::max(3, (int)std::ceil(1 + 2*0.19*length + 0.5));
}

const std::vector<wxPoint>& svBlock::getPins() const
{
    if (m_pins.size() == m_nodes.size())
        return m_pins;

    // the inputs go on the left, the outputs on the right and the others where there's space
    const auto startsWith = [this](size_t i, std::initializer_list<const char*> prefixes) {
        const wxString name = i < m_pinNames.size() ? wxString(m_pinNames[i]).Upper() : wxString();
        return std::ranges::any_of(prefixes, [&](const char* prefix) { return name.StartsWith(prefix); });
    };

    enum Side { LEFT, RIGHT, ANY };
    std::vector<Side> sides;
    for (size_t i=0; i<m_nodes.size(); i++)
        sides.push_back(startsWith(i, { "OUT", "VOUT" }) ? RIGHT :
                        startsWith(i, { "IN", "VIN", "+IN", "-IN" }) ? LEFT : ANY);

    const size_t half = (m_nodes.size() + 1) / 2;
    for (size_t left = std::ranges::count(sides, LEFT); auto& side : sides)
        if (side == ANY)
        {
            side = left < half ? LEFT : RIGHT;
            left += side == LEFT;
        }

    m_pins.clear();
    int leftRow = 0, rightRow = 0;
    for (Side side : sides)
        m_pins.push_back(side == LEFT ? wxPoint(0, leftRow++) : wxPoint(getWidth(), rightRow++));
    return m_pins;
}

wxPoint svBlock::getRelativeGridNodePosition(unsigned int nodeIdx) const
{
    const auto& pins = getPins();
    wxASSERT(nodeIdx < pins.size());
    return rotateGridDirection(pins[nodeIdx] - pins[0]);
}

wxPoint svBlock::getRelativeGridNodeDirection(unsigned int nodeIdx) const
    { return rotateGridDirection(wxPoint(isRightPin(nodeIdx) ? 1 : -1, 0)); }

svBlock::Extents svBlock::getExtents() const
{
    const auto& pins = getPins();
    const int bottom = std::ranges::max(pins, {}, &wxPoint::y).y;
    const wxPoint a = rotateGridDirection(wxPoint(0,0) - pins[0]);
    const wxPoint b = rotateGridDirection(wxPoint(getWidth(), bottom) - pins[0]);
    return { std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y) };
}

std::vector<wxPoint> svBlock::getBodyPoints() const
{
    const Extents e = getExtents();
    const bool horizontal = m_rotation == SVR_0 || m_rotation == SVR_180;
    const int dx = horizontal ? 1 : 0, dy = 1 - dx;

    std::vector<wxPoint> ret;
    for (int y=e.top+dy; y<=e.bottom-dy; y++)
        for (int x=e.left+dx; x<=e.right-dx; x++)
            ret.emplace_back(x, y);
    return ret;
}

wxRect2DDouble svBlock::getBodyRect() const
{
    const Extents e = getExtents();
    const bool horizontal = m_rotation == SVR_0 || m_rotation == SVR_180;
    const double dx = horizontal ? 0.5 : -0.5, dy = -dx;
    return wxRect2DDouble(e.left + dx, e.top + dy, e.right - e.left - 2*dx, e.bottom - e.top - 2*dy);
}

wxRect2DDouble svBlock::getTextRect() const
{
    // see svBaseDevice::getTextRect()
    const wxRect2DDouble body = getBodyRect();
    const double width = 0.19 * std::max(getReference().size(), getDescription().size());
    return wxRect2DDouble(m_position.x + body.GetCentre().m_x - width/2,
                          m_position.y + body.GetTop() - 1.2, width, 1);
}

wxRect svBlock::getRealBoundingBox(unsigned int gridSpacing) const
{
    // NOTE: the body and the pins
    const Extents e = getExtents();
    const wxRect2DDouble body = getBodyRect();
    const double left = std::min<double>(e.left, body.GetLeft()), right = std::max<double>(e.right, body.GetRight()),
                 top = std::min<double>(e.top, body.GetTop()), bottom = std::max<double>(e.bottom, body.GetBottom());
    return wxRect((m_position.x + left)*gridSpacing, (m_position.y + top)*gridSpacing,
                  (right - left)*gridSpacing, (bottom - top)*gridSpacing);
}

void svBlock::draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const
{
    // the names of the pins must always be horizontal, thus the rotation is not done by the GC
    const double grid = gridSpacing;
    gc->SetTransform(gc->CreateMatrix());
    gc->SetPen(pen);
    gc->SetBrush(*wxWHITE_BRUSH);

    const wxRect2DDouble body = getBodyRect();
    gc->DrawRectangle((m_position.x + body.GetLeft())*grid, (m_position.y + body.GetTop())*grid,
                      body.m_width*grid, body.m_height*grid);

    wxFont font = *wxSWISS_FONT;
    if (font.GetPointSize() > 7)
        font.SetPointSize(font.GetPointSize()-1);
    gc->SetFont(font, *wxBLACK);

    for (unsigned int i=0; i<getNodesCount(); i++)
    {
        const wxPoint pin = m_position + getRelativeGridNodePosition(i), dir = getRelativeGridNodeDirection(i);
        const wxRealPoint border((pin.x - dir.x*0.5)*grid, (pin.y - dir.y*0.5)*grid);
        drawLine(gc, wxRealPoint(pin.x*grid, pin.y*grid), border);

        const wxString name = getPinName(i);
        wxDouble w = 0, h = 0;
        gc->GetTextExtent(name, &w, &h);
        const double gap = grid/10;
        gc->DrawText(name, border.x - w/2 - dir.x*(w/2 + gap), border.y - h/2 - dir.y*(h/2 + gap));
    }
}

// ----------------------------------------------------------------------------
// device factory
// ----------------------------------------------------------------------------

void svDeviceFactory::registerAllDevices()
{
    svDeviceFactory::registerDevice(new svExternalPin);
    svDeviceFactory::registerDevice(new svCapacitor);
    svDeviceFactory::registerDevice(new svResistor);
    svDeviceFactory::registerDevice(new svInductor);
    svDeviceFactory::registerDevice(new svDiode);
    svDeviceFactory::registerDevice(new svISource);
    svDeviceFactory::registerDevice(new svVSource);
    svDeviceFactory::registerDevice(new svMOS);
    svDeviceFactory::registerDevice(new svBJT);
    svDeviceFactory::registerDevice(new svJFET);
    svDeviceFactory::registerDevice(new svGSource);
    svDeviceFactory::registerDevice(new svESource);
    svDeviceFactory::registerDevice(new svFSource);
    svDeviceFactory::registerDevice(new svHSource);
    svDeviceFactory::registerDevice(new svBehavioralSource);
    svDeviceFactory::registerDevice(new svBlock('X'));
    for (char id : svBlock::GENERIC_IDS)
        svDeviceFactory::registerDevice(new svBlock(id));
}

void svDeviceFactory::initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
{
    svExternalPin::initGraphics(gc, gridSpacing);
    svCapacitor::initGraphics(gc, gridSpacing);
    svResistor::initGraphics(gc, gridSpacing);
    svInductor::initGraphics(gc, gridSpacing);
    svDiode::initGraphics(gc, gridSpacing);
    svMOS::initGraphics(gc, gridSpacing);
    svBJT::initGraphics(gc, gridSpacing);
    svJFET::initGraphics(gc, gridSpacing);
    svISource::initGraphics(gc, gridSpacing);
    svVSource::initGraphics(gc, gridSpacing);
    svGSource::initGraphics(gc, gridSpacing);
    svESource::initGraphics(gc, gridSpacing);
    svCircuit::initGraphics(gc, gridSpacing);
}

void svDeviceFactory::releaseGraphics()
{
    svExternalPin::releaseGraphics();
    svCapacitor::releaseGraphics();
    svResistor::releaseGraphics();
    svInductor::releaseGraphics();
    svDiode::releaseGraphics();
    svMOS::releaseGraphics();
    svBJT::releaseGraphics();
    svJFET::releaseGraphics();
    svISource::releaseGraphics();
    svVSource::releaseGraphics();
    svGSource::releaseGraphics();
    svESource::releaseGraphics();
    svCircuit::releaseGraphics();
}

void svDeviceFactory::unregisterAllDevices()
{
    for (auto& i : s_registered)
        delete i;
    s_registered.clear();
}

svBaseDevice* svDeviceFactory::getDeviceMatchingIdentifier(char dev)
{
    // IMPORTANT: never return a pointer to our internal database;
    //            always return only clones
    for (auto& i : s_registered)
        if (i->getSPICEid() == dev)
            return i->clone();
    return nullptr;
}
