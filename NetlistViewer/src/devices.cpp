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
#include <array>
#include <cctype>
#include <cmath>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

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
        { 'E', "IDEAL OPERATIONAL AMPLIFIER", { "OUT", "V-" /* the reference of the output */, "IN+", "IN-" } },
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

//! The size of the triangle of the operational amplifiers, including the pins on its left and on
//! its right, and the position of the pins of the power supplies, which are above and below it.
constexpr int OPAMP_WIDTH = 4, OPAMP_ROWS = 3, OPAMP_SUPPLY_X = 2;

//! Returns the positions of the pins if they are the ones of an operational amplifier.
std::optional<std::vector<wxPoint>> findOpAmpPins(const std::vector<std::string>& names)
{
    struct Pin { std::set<std::string_view> names; wxPoint pos; };
    static const std::array<Pin, 5> pins =
    {{
        { { "IN+", "+IN", "INP", "VIN+", "+VIN", "VINP", "INPLUS", "NONINV", "NONINVIN" }, wxPoint(0, 2) },
        { { "IN-", "-IN", "INN", "INM", "VIN-", "-VIN", "VINN", "VINM", "INMINUS", "INV", "INVIN" }, wxPoint(0, 0) },
        { { "OUT", "VOUT", "OUTPUT" }, wxPoint(OPAMP_WIDTH, 1) },
        { { "V+", "VCC", "VDD", "VS", "VS+", "+VS", "VPOS" }, wxPoint(OPAMP_SUPPLY_X, -1) },
        { { "V-", "VEE", "VSS", "GND", "VS-", "-VS", "VNEG" }, wxPoint(OPAMP_SUPPLY_X, OPAMP_ROWS) }
    }};

    std::vector<wxPoint> ret;
    std::array<bool, 5> found = {};
    for (const std::string& name : names)
    {
        std::string upper;
        for (const unsigned char c : name)
            if (c != '_')
                upper += char(std::toupper(c));
        const auto it = std::ranges::find_if(pins, [&](const Pin& pin) { return pin.names.contains(upper); });
        if (it == pins.end() || std::exchange(found[it - pins.begin()], true))
            return std::nullopt;
        ret.push_back(it->pos);
    }

    // only the power supplies are optional
    if (!found[0] || !found[1] || !found[2])
        return std::nullopt;
    return ret;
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

bool svBlock::isIdealOpAmp(const wxString& name, const wxArrayString& args)
{
    // the output, its reference, the inputs and the gain
    constexpr double MIN_GAIN = 1000;
    double gain = 0;
    if (args.size() != 5 || svSource::isExpression(args[2]))
        return false;
    for (size_t i=0; i<4; i++)
        if (args[i].find_first_of("(),={}") != wxString::npos)
            return false;
    if (name.Upper().Contains("OPAMP"))
        return !args[4].Contains("=") && (!svString(args[4]).getValue(&gain) || gain > 0);
    return svString(args[4]).getValue(&gain) && gain >= MIN_GAIN;
}

wxString svBlock::getDescription() const
{
    if (m_id != 'E')
        return shortenText(m_text);
    double gain = 0;
    return "gain " + (svString(m_text).getValue(&gain) ? wxString(svString::formatValue(gain)) : shortenText(m_text));
}

bool svBlock::parseSPICEProperty(unsigned int j, const std::string& prop)
{
    if (j == 0)
    {
        m_text = prop;
        if (const BlockType* type = findBlockType(m_id))
            m_pinNames = type->pins;
    }
    else if (!isSubcircuit())
        m_text += " " + prop;
    return true;
}

void svBlock::setSubcircuits(const svSubcircuitMap& subcircuits)
{
    if (!isSubcircuit())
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

bool svBlock::isOpAmp() const
{
    getPins();
    return m_opAmp;
}

wxPoint svBlock::getPinDirection(unsigned int nodeIdx) const
{
    const wxPoint pin = getPins()[nodeIdx];
    if (m_opAmp && pin.x == OPAMP_SUPPLY_X)
        return wxPoint(0, pin.y < 0 ? -1 : 1);
    return wxPoint(pin.x > 0 ? 1 : -1, 0);
}

int svBlock::getWidth() const
{
    getPins();
    return m_width;
}

int svBlock::getRows() const
{
    const auto& pins = getPins();
    return m_opAmp ? OPAMP_ROWS : std::ranges::max(pins, {}, &wxPoint::y).y + 1;
}

wxRealPoint svBlock::transform(double x, double y) const
{
    const wxPoint origin = getPins()[0];
    x -= origin.x;
    y -= origin.y;
    switch (m_rotation)
    {
    case SVR_0:   break;
    case SVR_90:  return wxRealPoint(-y, x);
    case SVR_180: return wxRealPoint(-x, -y);
    case SVR_270: return wxRealPoint(y, -x);
    }
    return wxRealPoint(x, y);
}

wxRect2DDouble svBlock::transform(const wxRect2DDouble& rect) const
{
    const wxRealPoint a = transform(rect.GetLeft(), rect.GetTop()), b = transform(rect.GetRight(), rect.GetBottom());
    return wxRect2DDouble(std::min(a.x, b.x), std::min(a.y, b.y), std::abs(a.x - b.x), std::abs(a.y - b.y));
}

const std::vector<wxPoint>& svBlock::getPins() const
{
    if (m_pins.size() == m_nodes.size())
        return m_pins;

    if (const auto pins = !isSubcircuit() && m_id != 'E' ? std::nullopt : findOpAmpPins(m_pinNames); pins && pins->size() == m_nodes.size())
    {
        m_pins = *pins;
        m_opAmp = true;
        m_width = OPAMP_WIDTH;
        return m_pins;
    }
    m_opAmp = false;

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

    // half unit for the wire at each side; 0.19 is approximately the width of a character
    size_t length = 0;
    for (size_t i=0; i<m_nodes.size(); i++)
        length = std::max<size_t>(length, getPinName(i).size());
    m_width = std::max(3, (int)std::ceil(1 + 2*0.19*length + 0.5));

    m_pins.clear();
    int leftRow = 0, rightRow = 0;
    for (Side side : sides)
        m_pins.push_back(side == LEFT ? wxPoint(0, leftRow++) : wxPoint(m_width, rightRow++));
    return m_pins;
}

wxPoint svBlock::getRelativeGridNodePosition(unsigned int nodeIdx) const
{
    const auto& pins = getPins();
    wxASSERT(nodeIdx < pins.size());
    return rotateGridDirection(pins[nodeIdx] - pins[0]);
}

wxPoint svBlock::getRelativeGridNodeDirection(unsigned int nodeIdx) const
    { return rotateGridDirection(getPinDirection(nodeIdx)); }

svBlock::Extents svBlock::getExtents() const
{
    const auto [top, bottom] = std::ranges::minmax(getPins(), {}, &wxPoint::y);
    const wxRect2DDouble area = transform(wxRect2DDouble(0, top.y, getWidth(), bottom.y - top.y));
    return { wxRound(area.GetLeft()), wxRound(area.GetTop()), wxRound(area.GetRight()), wxRound(area.GetBottom()) };
}

std::vector<wxPoint> svBlock::getBodyPoints() const
{
    std::vector<wxPoint> ret;
    for (int y=0; y<getRows(); y++)
        for (int x=1; x<getWidth(); x++)
            if (!m_opAmp || x <= OPAMP_SUPPLY_X || y == 1 /* the tip */)
                ret.push_back(rotateGridDirection(wxPoint(x, y) - getPins()[0]));
    return ret;
}

wxRect2DDouble svBlock::getBodyRect() const
    { return transform(wxRect2DDouble(0.5, -0.5, getWidth() - 1, getRows())); }

wxRect2DDouble svBlock::getTextAnchor() const
{
    // the text is near the tip of the triangle, after the wires of the power supplies
    return isOpAmp() ? transform(wxRect2DDouble(OPAMP_SUPPLY_X + 0.1, 0.3, 1.4, 1.4)) : getBodyRect();
}

wxRect2DDouble svBlock::getDrawnTextAnchor(unsigned int gridSpacing) const
{
    if (!isOpAmp())
        return svBaseDevice::getDrawnTextAnchor(gridSpacing);

    const double grid = gridSpacing;
    const wxRect2DDouble anchor = getTextAnchor();
    return wxRect2DDouble((m_position.x + anchor.m_x)*grid, (m_position.y + anchor.m_y)*grid,
                          anchor.m_width*grid, anchor.m_height*grid);
}

std::vector<wxRect2DDouble> svBlock::getTextObstacles() const
{
    if (!isOpAmp())
        return { getBodyRect() };

    std::vector<wxRect2DDouble> ret;
    for (int i=0; i<OPAMP_WIDTH-1; i++)
        ret.push_back(transform(wxRect2DDouble(0.5 + i, -0.5 + 0.5*i, 1, 3 - i)));
    for (const wxPoint& pin : getPins())
        if (pin.x == OPAMP_SUPPLY_X)
            ret.push_back(transform(wxRect2DDouble(pin.x, std::min(pin.y, 1), 0, std::abs(pin.y - 1))));
        else
            ret.push_back(transform(wxRect2DDouble(pin.x == 0 ? 0 : pin.x - 0.5, pin.y, 0.5, 0)));
    return ret;
}

svTextPlacement svBlock::getDefaultTextPlacement() const
{
    if (!isOpAmp())
        return { svTextSide::Above, 0 };
    if (m_rotation == SVR_90 || m_rotation == SVR_270)
        return { svTextSide::Right, 0 };
    return { svTextSide::Above, m_rotation == SVR_0 ? 1 : -1 };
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

    if (isOpAmp())
    {
        const auto toPixels = [&](double x, double y) {
            const wxRealPoint pt = transform(x, y);
            return wxPoint2DDouble((m_position.x + pt.x)*grid, (m_position.y + pt.y)*grid);
        };
        const auto line = [&](double x1, double y1, double x2, double y2) {
            const wxPoint2DDouble a = toPixels(x1, y1), b = toPixels(x2, y2);
            gc->StrokeLine(a.m_x, a.m_y, b.m_x, b.m_y);
        };

        wxGraphicsPath path = gc->CreatePath();
        path.MoveToPoint(toPixels(0.5, -0.5));
        path.AddLineToPoint(toPixels(OPAMP_WIDTH - 0.5, 1));
        path.AddLineToPoint(toPixels(0.5, 2.5));
        path.CloseSubpath();
        gc->DrawPath(path);

        for (const wxPoint& pin : getPins())
            if (pin.x == OPAMP_SUPPLY_X)
                line(pin.x, pin.y, pin.x, pin.y < 0 ? 0.25 : 1.75);
            else
                line(pin.x, pin.y, pin.x == 0 ? 0.5 : pin.x - 0.5, pin.y);

        // the signs of the inputs
        constexpr double X = 0.9, SIZE = 0.15;
        line(X - SIZE, 0, X + SIZE, 0);
        line(X - SIZE, 2, X + SIZE, 2);
        line(X, 2 - SIZE, X, 2 + SIZE);
        return;
    }

    const wxRect2DDouble body = getBodyRect();
    gc->DrawRectangle((m_position.x + body.GetLeft())*grid, (m_position.y + body.GetTop())*grid,
                      body.m_width*grid, body.m_height*grid);

    gc->SetFont(getSchematicFont(gridSpacing, true), *wxBLACK);

    for (unsigned int i=0; i<getNodesCount(); i++)
    {
        const wxPoint pin = m_position + getRelativeGridNodePosition(i), dir = getRelativeGridNodeDirection(i);
        const wxRealPoint border((pin.x - dir.x*0.5)*grid, (pin.y - dir.y*0.5)*grid);
        drawLine(gc, wxRealPoint(pin.x*grid, pin.y*grid), border);

        const wxString name = getPinName(i);
        wxDouble w = 0, h = 0;
        gc->GetTextExtent(name, &w, &h);
        const double gap = grid/10;
        gc->DrawText(name, std::round(border.x - w/2 - dir.x*(w/2 + gap)), std::round(border.y - h/2 - dir.y*(h/2 + gap)));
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

svBaseDevice* svDeviceFactory::getDeviceMatchingIdentifier(wxUniChar dev)
{
    // IMPORTANT: never return a pointer to our internal database;
    //            always return only clones
    for (auto& i : s_registered)
        if (dev.IsAscii() && i->getSPICEid() == char(dev))
            return i->clone();
    return nullptr;
}
