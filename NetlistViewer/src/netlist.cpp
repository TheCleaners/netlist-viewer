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
#include <wx/filename.h>

#include <cstring>
#include <cstdio>

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <utility>

#include <boost/graph/kamada_kawai_spring_layout.hpp>
#include <boost/graph/circle_layout.hpp>

#include "netlist.h"
#include "devices.h"
#include "router.h"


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

wxPoint svInvalidPoint = wxPoint(-1e9, -1e9);
svNode svGroundNode = svNode("0");      // SPICE conventional name for GND

// ----------------------------------------------------------------------------
// svString
// ----------------------------------------------------------------------------

extern std::string eng(double value, int digits, int numeric);


/* static */
svString svString::formatValue(double v)
{
    return svString(eng(v, 4, 0));
}

static bool isDigit(const wxUniChar& c)
{
    return c >= '0' && c <= '9';
}

bool svString::getValue(double *res) const
{
    *res = 0;

    // find the end of the number: [+-]digits[.digits][E[+-]digits]
    const size_t len = size();
    size_t i = 0, digits = 0;
    if (i < len && (at(i) == '+' || at(i) == '-'))
        i++;
    for (; i < len && isDigit(at(i)); i++)
        digits++;
    if (i < len && at(i) == '.')
        for (i++; i < len && isDigit(at(i)); i++)
            digits++;
    if (digits == 0)
        return false;

    if (i < len && (at(i) == 'e' || at(i) == 'E'))
    {
        size_t j = i+1;
        if (j < len && (at(j) == '+' || at(j) == '-'))
            j++;
        if (j < len && isDigit(at(j)))
        {
            while (j < len && isDigit(at(j)))
                j++;
            i = j;
        }
    }

    double number;
    if (!wxString(substr(0, i)).ToCDouble(&number))
        return false;

    // what follows must be made only of letters: an optional multiplier and the
    // measurement unit, which SPICE ignores. Note that this excludes model names
    // like "1N4148" or "2N2222".
    wxString suffix(substr(i));
    suffix.Replace(wxString(wxUniChar(0x00B5)), "U");       // micro sign
    suffix.Replace(wxString(wxUniChar(0x03BC)), "U");       // greek letter mu
    suffix.Replace(wxString(wxUniChar(0x03A9)), "OHM");     // greek letter omega
    suffix.Replace(wxString(wxUniChar(0x2126)), "OHM");     // ohm sign
    suffix.MakeUpper();
    for (auto&& j : suffix)
        if (j < 'A' || j > 'Z')
            return false;

    // IMPORTANT: "M" means "milli" so that it must be the last one starting with M
    static const struct {
        const char* prefix;
        double multiplier;
    } mult[] =
    {
        { "MEG", 1e6 },
        { "MICRO", 1e-6 },
        { "MILLI", 1e-3 },
        { "MIL", 25.4e-6 },         // 1/1000 of inch
        { "M", 1e-3 },
        { "F", 1e-15 },
        { "P", 1e-12 },
        { "N", 1e-9 },
        { "U", 1e-6 },
        { "K", 1e3 },
        { "G", 1e9 },
        { "T", 1e12 }
    };

    for (auto j : mult)
        if (suffix.StartsWith(j.prefix))
        {
            number *= j.multiplier;
            break;
        }

    *res = number;
    return true;
}

wxFont getSchematicFont(unsigned int gridSpacing, bool isSmall)
{
    wxFont font = *wxSWISS_FONT;
    double size = font.GetPointSize();
    if (isSmall && size > 7)
        size--;
    font.SetFractionalPointSize(std::max(1.0, size*gridSpacing/40));
    return font;
}

// ----------------------------------------------------------------------------
// svParserSPICE
// ----------------------------------------------------------------------------

//! Removes the comment at the end of the given line and normalizes its blanks, so that
//! it can be split at spaces and each "name = value" property is a single token.
static wxString normalizeLine(const wxString& line)
{
    wxString ret(line.BeforeFirst(';'));
    ret.Replace("\t", " ");
    while (ret.Replace(" =", "=") > 0) {}
    while (ret.Replace("= ", "=") > 0) {}

    return ret.Trim(false /* from left */).Trim(true /* from right */);
}

//! Collects the type of all the models defined by .MODEL statements.
static svModelMap parseModels(const wxArrayString& lines)
{
    svModelMap ret;
    for (const auto& line : lines)
    {
        // the statement is:  .MODEL {name} [AKO:{other name}] {type}[(]{parameters}[)]
        wxArrayString arr = wxStringTokenize(line, " (", wxTOKEN_STRTOK);
        if (arr.size() < 3 || arr[0].Upper() != ".MODEL")
            continue;

        wxString type = arr[2].Upper();
        if (type.StartsWith("AKO:") && arr.size() > 3)
            type = arr[3].Upper();
        else if (type == "VDMOS")       // the polarity is given by a flag
            type = line.Upper().Contains("PCHAN") ? "PMOS" : "NMOS";

        ret[arr[1].Upper().ToStdString()] = type.ToStdString();
    }
    return ret;
}

//! Splits a .SUBCKT statement; returns the name of the subcircuit followed by its nodes.
static std::vector<std::string> parseSubcktStatement(const wxString& line)
{
    std::vector<std::string> ret;
    const wxArrayString args = wxStringTokenize(line, " ", wxTOKEN_STRTOK);
    for (size_t i=1; i<args.size(); i++)
    {
        // the nodes may be followed by the parameters of the subcircuit
        if (args[i].Upper() == "PARAMS:" || args[i].Contains("="))
            break;
        ret.push_back(args[i].ToStdString());
    }
    return ret;
}

//! Collects the external nodes of all the subcircuits defined by .SUBCKT statements.
static svSubcircuitMap parseSubcircuits(const wxArrayString& lines)
{
    svSubcircuitMap ret;
    for (const auto& line : lines)
        if (line.BeforeFirst(' ').Upper() == ".SUBCKT")
            if (const auto args = parseSubcktStatement(line); !args.empty())
                ret[wxString(args[0]).Upper().ToStdString()] = { args.begin()+1, args.end() };
    return ret;
}

//! Returns true if the given statement does not describe a device with some nodes.
static bool isDirective(const wxString& line)
    { return line.StartsWith(".") || line.Upper().StartsWith("K"); }

svModelMap getModels(const std::vector<std::string>& directives)
{
    wxArrayString lines;
    for (const auto& directive : directives)
        lines.push_back(directive);
    return parseModels(lines);
}

int findCircuit(const svCircuitArray& circuits, const wxString& name)
{
    const auto it = std::ranges::find_if(circuits, [&](const svCircuit& circuit) {
        return name.IsSameAs(wxString(circuit.getName()), false /* SPICE is case insensitive */);
    });
    return it != circuits.end() ? int(it - circuits.begin()) : wxNOT_FOUND;
}

//! Returns the name of the subcircuit of the given device; it's empty for the other devices.
static std::string getSubcircuitName(const svBaseDevice* device)
{
    const auto* block = dynamic_cast<const svBlock*>(device);
    return block ? block->getSubcircuitName() : "";
}

size_t addMissingSubcircuits(svCircuitArray& circuits)
{
    const size_t defined = circuits.size();
    for (size_t i=0; i<defined; i++)
        for (size_t j=0; j<circuits[i].getDevices().size(); j++)
        {
            const auto* device = circuits[i].getDevices()[j];
            const std::string name = getSubcircuitName(device);
            if (name.empty() || findCircuit(circuits, name) != wxNOT_FOUND)
                continue;

            // the names of the pins are unknown: use the numbers shown by the instances
            svCircuit missing(name);
            for (unsigned int pin=1; pin<=device->getNodesCount(); pin++)
                missing.addExternalNode("pin" + std::to_string(pin));
            circuits.push_back(missing);
        }
    return circuits.size() - defined;
}

std::vector<svHierarchyItem> buildHierarchy(const svCircuitArray& circuits)
{
    // the big libraries could have a huge number of nested instances
    constexpr size_t MAX_ITEMS = 5000;

    // find the circuits used by each one
    struct Child { std::string instance; size_t circuit; };
    std::vector<std::vector<Child>> children(circuits.size());
    std::vector<bool> used(circuits.size(), false), visited(circuits.size(), false);
    for (size_t i=0; i<circuits.size(); i++)
        for (const auto* device : circuits[i].getDevices())
            if (const std::string name = getSubcircuitName(device); !name.empty())
                if (const int idx = findCircuit(circuits, name); idx != wxNOT_FOUND)
                {
                    children[i].push_back({ device->getReference().ToStdString(), size_t(idx) });
                    if (std::cmp_not_equal(idx, i))
                        used[idx] = true;
                }

    std::vector<svHierarchyItem> ret;
    const auto add = [&](auto& self, size_t circuit, const std::string& instance, int parent) -> void {
        // a circuit which contains itself is an error of the netlist
        for (int i=parent; i != wxNOT_FOUND; i=ret[i].parent)
            if (ret[i].circuit == circuit)
                return;
        if (ret.size() >= MAX_ITEMS && parent != wxNOT_FOUND)
            return;

        visited[circuit] = true;
        const int item = ret.size();
        ret.push_back({ circuit, instance, parent });
        for (const Child& child : children[circuit])
            self(self, child.circuit, child.instance, item);
    };

    for (size_t i=0; i<circuits.size(); i++)
        if (!used[i])
            add(add, i, "", wxNOT_FOUND);
    for (size_t i=0; i<circuits.size(); i++)
        if (!visited[i])
            add(add, i, "", wxNOT_FOUND);
    return ret;
}

void warnAboutGenericDevices(const svCircuit& circuit)
{
    wxString boxes, couplings;
    for (const auto* device : circuit.getDevices())
        if (device->isGeneric())
            boxes += (boxes.empty() ? "" : ", ") + device->getReference();

    // the directives of the top-level circuit include the definitions of the subcircuits
    bool insideSubckt = false;
    for (const wxString line : circuit.getDirectives())
    {
        const wxString statement = line.BeforeFirst(' ').Upper();
        if (statement == ".SUBCKT")
            insideSubckt = true;
        else if (statement == ".ENDS")
            insideSubckt = false;
        else if (!insideSubckt && statement.StartsWith("K"))
            couplings += (couplings.empty() ? "" : ", ") + line.BeforeFirst(' ');
    }

    if (!boxes.empty())
        wxLogWarning("There's no specific symbol for these devices, which are drawn as boxes: %s", boxes);
    if (!couplings.empty())
        wxLogWarning("The couplings between inductors are not drawn: %s", couplings);
}

static bool containsDigit(const wxString& value)
{
    for (size_t i=0; i<value.size(); i++)
        if (value[i] >= '0' && value[i] <= '9')
            return true;
    return false;
}

//! Returns true if the given line, which may be the title of the netlist, is instead
//! the definition of a device.
static bool looksLikeDevice(const wxString& line)
{
    const wxArrayString arr = wxStringTokenize(line, " ", wxTOKEN_STRTOK);
    if (arr.size() < 3)
        return false;

    // e.g. "R1" or "RLOAD", but not "Resistor"; this includes devices which are not supported:
    // it's better to give an error than to show an incomplete circuit
    const wxString suffix = arr[0].Mid(1);
    if (containsDigit(suffix) || (suffix.size() > 1 && suffix == suffix.Upper()))
        return true;

    const std::unique_ptr<svBaseDevice> dev(svDeviceFactory::getDeviceMatchingIdentifier(arr[0].Upper()[0]));
    if (!dev || dev->isGeneric())
        return false;

    // these ones are controlled by a voltage source; it can also be e.g. "Half wave rectifier 1"
    if ((dev->getSPICEid() == 'F' || dev->getSPICEid() == 'H') &&
        (arr.size() < 5 || !(arr[3].Upper().StartsWith("V") || arr[3].Upper().StartsWith("POLY"))))
        return false;

    const wxArrayString args(arr.size()-1, &arr[1]);
    const bool enoughNodes = dev->parseNodesCount(args) > 0;

    for (size_t i=1; i<arr.size() && enoughNodes; i++)
        if (containsDigit(arr[i]))
            return true;
    return false;
}

bool svParserSPICE::load(svCircuitArray& ret, const std::string& filename)
{
    wxFileInputStream input_stream(filename);
    if (!input_stream.IsOk())
    {
        wxLogError("Cannot open file '%s'.", filename);
        return false;
    }

    wxStringOutputStream netlist_contents;
    if (input_stream.Read(netlist_contents).GetLastError() != wxSTREAM_EOF)
    {
        wxLogError("Cannot read file '%s'.", filename);
        return false;
    }

    return parse(ret, netlist_contents.GetString(), wxFileName(wxString(filename)).GetName());
}

bool svParserSPICE::parse(svCircuitArray& ret, const wxString& netlist, const wxString& name)
{
    // first of all, split the netlist at newline boundaries
    wxArrayString lines = wxStringTokenize(netlist, "\n");
    wxArrayString toparse;
    bool hasTitle = false;
    for (auto& line : lines)
    {
        line = normalizeLine(line);

        // discard empty lines
        if (line.size() == 0)
            continue;

        // discard comments
        if (line.StartsWith("*"))
        {
            if (toparse.empty())
                hasTitle = true;        // the first line is the title of the netlist
            continue;
        }

        // + is the continuation character in SPICE syntax
        if (line.StartsWith("+"))
        {
            if (toparse.empty())
            {
                wxLogError("Continuation line '%s' does not follow any other statement", line);
                return false;
            }

            toparse.back() += " " + line.Mid(1);
        }
        else
            toparse.push_back(line);
    }

    // FIXME: the line numbers reported in wxLogError from now on will have a 
    // "wrong" number since we removed empty lines and comment lines...
    // this should be fixed adding a toparse => lines index map table

    const svModelMap models = parseModels(toparse);
    const svSubcircuitMap subcircuits = parseSubcircuits(toparse);

    // find the .SUBCKT blocks and collect the statements of the top-level circuit
    std::vector<size_t> subcktStart, subcktEnd;
    std::vector<std::string> directives, subcktLines;
    wxArrayString toplevel;
    bool foundEnd = false;
    for (size_t i=0; i<toparse.size() && !foundEnd; i++)
    {
        const wxString statement = toparse[i].BeforeFirst(' ').Upper();
        if (statement == ".SUBCKT")
        {
            size_t end = i+1;
            while (end < toparse.size() && toparse[end].BeforeFirst(' ').Upper() != ".ENDS")
                end++;
            if (end == toparse.size())
            {
                wxLogError("Could not find the .ENDS statement for the .SUBCKT statement of line %zu", i+1);
                return false;
            }

            subcktStart.push_back(i);
            subcktEnd.push_back(end);
            for (; i<=end; i++)
                subcktLines.push_back(toparse[i].ToStdString());
            i = end;
        }
        else if (statement == ".END")
            foundEnd = true;
        else if (statement == ".TITLE")
            hasTitle = true;
        else if (statement.StartsWith("."))
            directives.push_back(toparse[i].ToStdString());
        else
        {
            // the first line of a SPICE file is its title
            if (toplevel.empty() && !hasTitle && !looksLikeDevice(toparse[i]))
                hasTitle = true;
            else
            {
                toplevel.push_back(toparse[i]);
                if (isDirective(toparse[i]))
                    directives.push_back(toparse[i].ToStdString());
            }
        }
    }

    // a file with some .SUBCKT blocks can be just a library, whose other lines are not relevant
    // NOTE: with Visual C++ the std::ranges algorithms don't link with a wxArrayString of a wxWidgets DLL
    const bool usesSubcircuits = std::any_of(toplevel.begin(), toplevel.end(), [](const wxString& line) {
        return line.Upper().StartsWith("X");
    });
    const bool hasMainCircuit = !toplevel.empty() && (subcktStart.empty() || foundEnd || usesSubcircuits);
    if (hasMainCircuit)
    {
        svCircuit circuit;
        if (!circuit.parseSPICESubCkt(toplevel, 0, toplevel.size()))
            return false;
        circuit.setModels(models);
        circuit.setSubcircuits(subcircuits);
        circuit.setName(name.ToStdString());

        std::vector<std::string> allDirectives(directives);
        allDirectives.insert(allDirectives.end(), subcktLines.begin(), subcktLines.end());
        circuit.setDirectives(allDirectives);
        ret.push_back(circuit);
    }

    for (size_t i=0; i<subcktStart.size(); i++)
    {
        const std::vector<std::string> args = parseSubcktStatement(toparse[subcktStart[i]]);
        svCircuit sub;
        if (!sub.parseSPICESubCkt(toparse, subcktStart[i]+1, subcktEnd[i]))
        {
            if (!hasMainCircuit)
                return false;
            wxLogWarning("The contents of the subcircuit '%s' cannot be shown", args.empty() ? "" : args[0]);
            continue;
        }
        sub.setModels(models);
        sub.setSubcircuits(subcircuits);

        svSubcircuitDefinition definition;
        for (size_t j=subcktStart[i]+1; j<subcktEnd[i]; j++)
            if (isDirective(toparse[j]))
                definition.directives.push_back(toparse[j].ToStdString());
        const wxArrayString tokens = wxStringTokenize(toparse[subcktStart[i]], " ", wxTOKEN_STRTOK);
        for (size_t j=args.size()+1; j<tokens.size(); j++)
            if (tokens[j].Upper() != "PARAMS:")
                definition.parameters += (definition.parameters.empty() ? "" : " ") + tokens[j].ToStdString();
        sub.setDefinition(definition);

        std::vector<std::string> subDirectives(directives);
        subDirectives.insert(subDirectives.end(), definition.directives.begin(), definition.directives.end());
        sub.setDirectives(subDirectives);
        if (!args.empty())
            sub.setName(args[0]);
        for (const auto& node : args | std::views::drop(1))
            sub.addExternalNode(wxString(node).Lower().ToStdString());  // SPICE is case insensitive

        ret.push_back(sub);
    }

    return true;
}

// ----------------------------------------------------------------------------
// automatic placement
// (based on the work of Zeyad Abbas: https://github.com/ZeyadAbbas/netlist-viewer)
// ----------------------------------------------------------------------------

namespace
{

static bool isInputLikeNode(const svNode& node)
{
    const wxString upper = wxString(node).Upper();
    return upper == "IN" || upper.StartsWith("VIN") || upper.StartsWith("INPUT");
}

static bool isOutputLikeNode(const svNode& node)
{
    const wxString upper = wxString(node).Upper();
    return upper == "OUT" || upper.StartsWith("VOUT") || upper.StartsWith("OUTPUT");
}

static wxPoint getTerminalEscape(const svBaseDevice* dev, unsigned int nodeIdx)
{
    return dev->getGridPosition() +
           dev->getRelativeGridNodePosition(nodeIdx) +
           dev->getRelativeGridNodeDirection(nodeIdx);
}

static void alignTerminalEscape(svBaseDevice* dev, unsigned int nodeIdx,
                                const wxPoint& desiredEscape)
{
    dev->setGridPosition(
        desiredEscape -
        dev->getRelativeGridNodePosition(nodeIdx) -
        dev->getRelativeGridNodeDirection(nodeIdx));
}

static int orderlyBranchLaneOffset(unsigned int branch)
{
    // One grid is not enough once the rendered symbol, its horizontal
    // annotation and any ground/power decoration are taken into account.
    // Two grids is the nominal lane pitch; the collision test below can skip
    // additional lanes when a wider label or neighboring branch needs it.
    return (int)branch * 2;
}

struct svPlacementRect
{
    int left;
    int top;
    int right;
    int bottom;
};

static void includePlacementPoint(svPlacementRect* rect, const wxPoint& pt)
{
    rect->left = std::min(rect->left, pt.x);
    rect->right = std::max(rect->right, pt.x);
    rect->top = std::min(rect->top, pt.y);
    rect->bottom = std::max(rect->bottom, pt.y);
}

static svPlacementRect getPlacementRect(const svBaseDevice* dev)
{
    const wxPoint pos = dev->getGridPosition();
    svPlacementRect rect;
    rect.left = pos.x + dev->getLeftmostGridNodePosition();
    rect.right = pos.x + dev->getRightmostGridNodePosition();
    rect.top = pos.y + dev->getTopmostGridNodePosition();
    rect.bottom = pos.y + dev->getBottommostGridNodePosition();

    for (size_t nodeIdx=0; nodeIdx<dev->getNodesCount(); nodeIdx++)
    {
        const wxPoint node =
            pos + dev->getRelativeGridNodePosition((unsigned int)nodeIdx);
        includePlacementPoint(&rect, node);

        const wxPoint direction =
            dev->getRelativeGridNodeDirection((unsigned int)nodeIdx);
        if (dev->getNode((unsigned int)nodeIdx) == svGroundNode)
        {
            // Ground is drawn after placement: one complete grid stub followed
            // by the symbol itself. Reserving the ground origin is enough at
            // grid resolution; the art itself is less than one grid tall/wide.
            includePlacementPoint(&rect, node + direction);
        }
        else if (isPowerNode(dev->getNode((unsigned int)nodeIdx)))
        {
            // Supply terminals receive an outward global-rail marker and text.
            // The text is above/below the vertical ones and at the side of the others.
            includePlacementPoint(&rect, node + direction*(direction.y == 0 ? 2 : 1));
        }
    }

    if (dev->getSPICEid() == 0)
    {
        // External pins report a zero-sized logical box even though the pin
        // circle/stem is visible. Reserve one grid around the anchor. Pin text
        // is kept clear by placing pins outside the core, below.
        rect.left -= 1;
        rect.right += 1;
        rect.top -= 1;
        rect.bottom += 1;
    }

    return rect;
}

static svPlacementRect getBodyPlacementRect(const svBaseDevice* dev)
{
    const wxPoint pos = dev->getGridPosition();
    svPlacementRect rect;
    rect.left = pos.x + dev->getLeftmostGridNodePosition();
    rect.right = pos.x + dev->getRightmostGridNodePosition();
    rect.top = pos.y + dev->getTopmostGridNodePosition();
    rect.bottom = pos.y + dev->getBottommostGridNodePosition();
    return rect;
}

static bool gridSegmentIntersectsPlacementRect(
    const wxPoint& from,
    const wxPoint& to,
    const svPlacementRect& rect)
{
    if (from.x == to.x)
    {
        return from.x >= rect.left && from.x <= rect.right &&
               std::max(from.y, to.y) >= rect.top &&
               std::min(from.y, to.y) <= rect.bottom;
    }
    if (from.y == to.y)
    {
        return from.y >= rect.top && from.y <= rect.bottom &&
               std::max(from.x, to.x) >= rect.left &&
               std::min(from.x, to.x) <= rect.right;
    }
    return false;
}

static bool terminalLeadHitsDeviceBody(const svBaseDevice* from,
                                       const svBaseDevice* body)
{
    const svPlacementRect bodyRect = getBodyPlacementRect(body);
    for (size_t nodeIdx=0; nodeIdx<from->getNodesCount(); nodeIdx++)
    {
        const wxPoint node =
            from->getGridPosition() +
            from->getRelativeGridNodePosition((unsigned int)nodeIdx);
        const wxPoint escape =
            node + from->getRelativeGridNodeDirection((unsigned int)nodeIdx);
        if (gridSegmentIntersectsPlacementRect(node, escape, bodyRect))
            return true;
    }
    return false;
}

static bool gridSegmentContainsGridPoint(const wxPoint& from,
                                         const wxPoint& to,
                                         const wxPoint& point)
{
    if (from.x == to.x)
    {
        return point.x == from.x &&
               point.y >= std::min(from.y, to.y) &&
               point.y <= std::max(from.y, to.y);
    }
    if (from.y == to.y)
    {
        return point.y == from.y &&
               point.x >= std::min(from.x, to.x) &&
               point.x <= std::max(from.x, to.x);
    }
    return false;
}

static bool terminalLeadHitsGroundOrigin(const svBaseDevice* from,
                                         const svBaseDevice* groundOwner)
{
    std::vector<wxPoint> groundOrigins;
    for (size_t groundIdx=0; groundIdx<groundOwner->getNodesCount(); groundIdx++)
    {
        if (groundOwner->getNode((unsigned int)groundIdx) != svGroundNode)
            continue;

        const wxPoint node =
            groundOwner->getGridPosition() +
            groundOwner->getRelativeGridNodePosition((unsigned int)groundIdx);
        groundOrigins.push_back(
            node + groundOwner->getRelativeGridNodeDirection(
                (unsigned int)groundIdx));
    }

    if (groundOrigins.empty())
        return false;

    for (size_t nodeIdx=0; nodeIdx<from->getNodesCount(); nodeIdx++)
    {
        const wxPoint node =
            from->getGridPosition() +
            from->getRelativeGridNodePosition((unsigned int)nodeIdx);
        const wxPoint escape =
            node + from->getRelativeGridNodeDirection((unsigned int)nodeIdx);
        for (auto groundOrigin : groundOrigins)
        {
            if (gridSegmentContainsGridPoint(node, escape, groundOrigin))
                return true;
        }
    }
    return false;
}

static bool placementRectsOverlap(const svPlacementRect& a,
                                  const svPlacementRect& b)
{
    return a.left <= b.right && a.right >= b.left &&
           a.top <= b.bottom && a.bottom >= b.top;
}

//! Returns true if the text of the first device is over the second device or over its text.
static bool textConflicts(const svBaseDevice* a, const svBaseDevice* b)
{
    if (a->getSPICEid() == 0)
        return false;

    const wxRect2DDouble text = a->getTextRect();
    if (b->getSPICEid() != 0 && text.Intersects(b->getTextRect()))
        return true;

    const svPlacementRect rc = getPlacementRect(b);
    return text.Intersects(wxRect2DDouble(rc.left - 0.25, rc.top - 0.25,
                                          rc.right - rc.left + 0.5, rc.bottom - rc.top + 0.5));
}

//! Returns true if the name of a power supply is over the marker of the other device.
static bool markersConflict(const svBaseDevice* a, const svBaseDevice* b)
{
    for (unsigned int i=0; i<a->getNodesCount(); i++)
    {
        const wxPoint dir = a->getRelativeGridNodeDirection(i);
        if (!isPowerNode(a->getNode(i)) || dir.y == 0)
            continue;
        const wxPoint name = a->getGridPosition() + a->getRelativeGridNodePosition(i) + dir*2;
        for (unsigned int j=0; j<b->getNodesCount(); j++)
            if ((b->getNode(j) == svGroundNode || isPowerNode(b->getNode(j))) &&
                name == b->getGridPosition() + b->getRelativeGridNodePosition(j) + b->getRelativeGridNodeDirection(j))
                return true;
    }
    return false;
}

static bool placementConflicts(size_t deviceIdx,
                               const svBaseDeviceArray& devices,
                               const std::vector<bool>& placed)
{
    const svPlacementRect candidate = getPlacementRect(devices[deviceIdx]);
    for (size_t i=0; i<devices.size(); i++)
    {
        if (i == deviceIdx || !placed[i])
            continue;
        if (placementRectsOverlap(candidate, getPlacementRect(devices[i])))
            return true;
        if (markersConflict(devices[deviceIdx], devices[i]) || markersConflict(devices[i], devices[deviceIdx]))
            return true;
        if (textConflicts(devices[deviceIdx], devices[i]) || textConflicts(devices[i], devices[deviceIdx]))
            return true;
        if (terminalLeadHitsDeviceBody(devices[deviceIdx], devices[i]) ||
            terminalLeadHitsDeviceBody(devices[i], devices[deviceIdx]))
            return true;
        if (terminalLeadHitsGroundOrigin(devices[deviceIdx], devices[i]) ||
            terminalLeadHitsGroundOrigin(devices[i], devices[deviceIdx]))
            return true;
    }
    return false;
}

//! Places a device connected to the ground or to a power supply in the free position closest to
//! the given point, which is where its other pin has to be connected.
//! The device is moved only sideways or in the given vertical direction (1 = down, -1 = up).
static bool placeNearAnchor(size_t deviceIdx, unsigned int nodeIdx, const wxPoint& anchor, int direction,
                            const svBaseDeviceArray& devices, const std::vector<bool>& placed)
{
    const int MAX_DISTANCE = 40;
    for (int distance=0; distance<=MAX_DISTANCE; distance++)
        for (int dx=distance; dx>=0; dx--)
        {
            const int dy = distance - dx;
            for (int side=1; side>=-1; side-=2)
            {
                alignTerminalEscape(devices[deviceIdx], nodeIdx, anchor + wxPoint(side*dx, direction*dy));
                if (!placementConflicts(deviceIdx, devices, placed))
                    return true;
            }
        }
    return false;
}

static bool getOccupiedPlacementBounds(const svBaseDeviceArray& devices,
                                       const std::vector<bool>& placed,
                                       svPlacementRect* bounds)
{
    bool haveBounds = false;
    for (size_t i=0; i<devices.size(); i++)
    {
        if (!placed[i])
            continue;

        const svPlacementRect rect = getPlacementRect(devices[i]);
        if (!haveBounds)
        {
            *bounds = rect;
            haveBounds = true;
        }
        else
        {
            bounds->left = std::min(bounds->left, rect.left);
            bounds->right = std::max(bounds->right, rect.right);
            bounds->top = std::min(bounds->top, rect.top);
            bounds->bottom = std::max(bounds->bottom, rect.bottom);
        }
    }
    return haveBounds;
}

static void choosePreferredRotation(svBaseDevice* dev)
{
    if (!dev->getBodyPoints().empty())
    {
        dev->setRotation(SVR_0);
        return;
    }

    if (dev->getNodesCount() != 2)
        return;

    const bool firstGround = dev->getNode(0) == svGroundNode;
    const bool secondGround = dev->getNode(1) == svGroundNode;
    const bool firstPower = isPowerNode(dev->getNode(0));
    const bool secondPower = isPowerNode(dev->getNode(1));

    if (firstGround)
        dev->setRotation(SVR_180);
    else if (secondGround || firstPower)
        dev->setRotation(SVR_0);
    else if (secondPower)
        dev->setRotation(SVR_180);
    else
        dev->setRotation(SVR_270);
}

} // namespace

// ----------------------------------------------------------------------------
// svCircuit
// ----------------------------------------------------------------------------

svCircuit::svCircuit(const std::string& name)
{
    m_name = name;
}

svCircuit::svCircuit(const svCircuit& tocopy)
{
    assign(tocopy);
}

svCircuit::~svCircuit()
{
    release();
}

void svCircuit::addExternalNode(const svNode& extNode)
{ 
    m_nodes.insert(extNode); 
    addDevice(new svExternalPin(extNode));
}

bool svCircuit::parseSPICESubCkt(const wxArrayString& lines, size_t startIdx, size_t endIdx)
{
    release();

    for (size_t i=startIdx; i<endIdx; i++)
    {
        wxArrayString arr = wxStringTokenize(lines[i], " ", wxTOKEN_DEFAULT);
        if (arr.size() <= 1)
            continue;

        wxString comp_name = arr[0];
        arr.erase(arr.begin());

        // these statements (.MODEL, .PARAM, .TRAN, etc) do not describe devices
        if (comp_name.StartsWith("."))
            continue;

        // the couplings between inductors don't have any node; see warnAboutGenericDevices()
        if (comp_name.Upper().StartsWith("K"))
            continue;

        // first letter of the component identifies it:
        svBaseDevice* dev = svDeviceFactory::getDeviceMatchingIdentifier(comp_name.Upper()[0]);
        if (!dev)
        {
            wxLogError("Unknown component type for '%s'\n", comp_name);
            return false;
        }

        if (dev->getSPICEid() == 'E' && svBlock::isIdealOpAmp(comp_name, arr))
        {
            delete dev;
            dev = new svBlock('E');
        }

        addDevice(dev);     // takes the ownership of the pointer
        dev->setName(comp_name.substr(1).ToStdString());

        const unsigned int nodesCount = dev->parseNodesCount(arr);
        if (nodesCount == 0)
        {
            wxLogError("At line %zu: device '%s' is missing one (or more) of the required nodes", 
                       i, dev->getHumanReadableDesc().c_str());
            return false;
        }

        for (size_t j=0; j<nodesCount; j++)
        {
            // convert to lowercase because SPICE is case insensitive
            std::string nodeName = arr[0].Lower().ToStdString();

            // add this node both to the global circuit and to the current device...
            addNode(nodeName);
            dev->addNode(nodeName);

            arr.erase(arr.begin());     // this node has been processed; remove it
        }

        wxASSERT(dev->getNodes().size() == dev->getNodesCount());
        dev->setParameters(wxJoin(arr, ' ', '\0').ToStdString());

        for (size_t j=0; j<arr.size(); j++)
        {
            // there are additional properties device-specific:
            if (!dev->parseSPICEProperty(j, arr[j].ToStdString()))
            {
                wxLogError("Error parsing argument '%s' of line %zu: '%s'", arr[j], i, lines[i]);
                return false;
            }
        }
    }

    return true;
}

void svCircuit::setModels(const svModelMap& models)
{
    for (auto& device : m_devices)
        device->setModels(models);
}

void svCircuit::setSubcircuits(const svSubcircuitMap& subcircuits)
{
    for (auto& device : m_devices)
        device->setSubcircuits(subcircuits);
}

void svCircuit::checkLoadedDevices()
{
    std::set<svBaseDevice*> unique(m_devices.begin(), m_devices.end());
    bool ok = unique.size() == m_devices.size() && !unique.contains(nullptr);
    for (size_t i=0; i<m_devices.size() && ok; i++)
        ok = m_devices[i]->getNodes().size() == m_devices[i]->getNodesCount();
    for (const auto& group : m_groups)
        ok = ok && std::ranges::all_of(group.devices, [this](size_t idx) { return idx < m_devices.size(); });

    if (!ok)
    {
        // some pointers may be repeated: leak these devices rather than risk to delete them twice
        m_devices.clear();
        throw boost::archive::archive_exception(boost::archive::archive_exception::input_stream_error);
    }
}

//! Returns false if the output of the given operational amplifier is not on the same side of the
//! original one. It's needed because the original symbols can be mirrored, while ours can't.
static bool hasSameDirection(const svBlock& opAmp, const std::vector<std::optional<wxPoint>>& pins)
{
    wxPoint original, ours;     // from the inputs to the output
    for (unsigned int i=0; i<opAmp.getNodesCount(); i++)
    {
        const wxPoint dir = opAmp.getPinDirection(i);
        if (dir.x == 0)
            continue;           // a power supply
        if (i >= pins.size() || !pins[i])
            return true;
        const int weight = dir.x > 0 ? 2 : -1;      // there are two inputs
        original += *pins[i]*weight;
        ours += opAmp.getRelativeGridNodePosition(i)*weight;
    }
    return std::abs(original.x) >= std::abs(original.y) ? original.x*ours.x > 0 : original.y*ours.y > 0;
}

//! The grid points used by some devices.
class OccupiedPoints
{
    struct Use { svNode node; bool body; };
    std::multimap<wxPoint, Use, svGridPointLess> m_points;

    static std::vector<std::pair<wxPoint, Use>> getPoints(const svBaseDevice* device)
    {
        std::vector<std::pair<wxPoint, Use>> ret;
        const wxPoint pos = device->getGridPosition();
        for (const wxPoint& pt : device->getBodyPoints())
            ret.push_back({ pos + pt, { "", true } });
        for (unsigned int i=0; i<device->getNodesCount(); i++)
        {
            const svNode& node = device->getNode(i);
            const wxPoint pin = pos + device->getRelativeGridNodePosition(i);
            ret.push_back({ pin, { node, false } });
            if (node == svGroundNode || isPowerNode(node))
                ret.push_back({ pin + device->getRelativeGridNodeDirection(i), { node, false } });
        }
        return ret;
    }

public:
    void add(const svBaseDevice* device)
    {
        for (const auto& [pt, use] : getPoints(device))
            m_points.emplace(pt, use);
    }

    //! Returns true if the given device would be over the others or connected in a wrong way.
    bool conflicts(const svBaseDevice* device) const
    {
        int shared = 0;
        for (const auto& [pt, use] : getPoints(device))
        {
            const auto [first, last] = m_points.equal_range(pt);
            for (auto it = first; it != last; ++it)
            {
                if (use.body || it->second.body || use.node != it->second.node)
                    return true;
                shared++;
            }
        }
        if (shared > 1)
            return true;        // probably they are one over the other

        // the wires must be able to leave the pins, but not necessarily straight on
        for (unsigned int i=0; i<device->getNodesCount(); i++)
        {
            const wxPoint pin = device->getGridPosition() + device->getRelativeGridNodePosition(i),
                          dir = device->getRelativeGridNodeDirection(i);
            const auto isFree = [&](const wxPoint& pt) {
                const auto [first, last] = m_points.equal_range(pt);
                return std::all_of(first, last, [&](const auto& item) {
                    return !item.second.body && item.second.node == device->getNode(i);
                });
            };
            if (!isFree(pin + dir) && !isFree(pin + wxPoint(-dir.y, dir.x)) && !isFree(pin + wxPoint(dir.y, -dir.x)))
                return true;
        }
        return false;
    }
};

//! Chooses the rotation and the position which put the pins as close as possible to the given ones.
static void placeLike(svBaseDevice* device, const std::vector<std::optional<wxPoint>>& pins, double unit)
{
    double bestError = INFINITY;
    svRotation bestRotation = SVR_0;
    wxPoint bestPos;
    for (const svRotation rotation : { SVR_0, SVR_90, SVR_180, SVR_270 })
    {
        device->setRotation(rotation);
        std::vector<wxRealPoint> offsets;
        for (unsigned int i=0; i<device->getNodesCount() && i<pins.size(); i++)
            if (pins[i])
            {
                const wxPoint pin = device->getRelativeGridNodePosition(i);
                offsets.emplace_back(pins[i]->x/unit - pin.x, pins[i]->y/unit - pin.y);
            }
        wxRealPoint mean;
        for (const auto& offset : offsets)
            mean += offset/double(offsets.size());
        double error = 0;
        for (const auto& offset : offsets)
            error += std::hypot(offset.x - mean.x, offset.y - mean.y);

        // the boxes are different from the original ones: rotate them only if they are really similar
        const auto* block = dynamic_cast<const svBlock*>(device);
        if (block && block->isOpAmp() && !hasSameDirection(*block, pins))
            error += 1000;
        if (rotation != SVR_0 && block && !block->isOpAmp() && device->getNodesCount() > 3)
            error = error*2 + 0.1;
        if (error < bestError - 1e-6)
        {
            bestError = error;
            bestRotation = rotation;
            bestPos = wxPoint(wxRound(mean.x), wxRound(mean.y));
        }
    }
    device->setRotation(bestRotation);
    device->setGridPosition(bestPos);
}

void svCircuit::placeDevicesLike(const std::vector<std::vector<std::optional<wxPoint>>>& pins)
{
    const auto isKnown = [&](size_t i) {
        return i < pins.size() && std::ranges::any_of(pins[i], [](const auto& pin) { return pin.has_value(); });
    };
    const auto indexes = std::views::iota(size_t(0), m_devices.size());
    if (m_devices.empty() || std::ranges::none_of(indexes, isKnown))
    {
        placeDevices(SVPA_PLACE_NON_OVERLAPPED);
        return;
    }

    // our symbols are different from the original ones, thus the best scale depends on how much space
    // there's between them; the first one is the scale used to export the schematics to LTspice
    struct Placement { svRotation rotation; wxPoint pos; };
    std::vector<Placement> best;
    double bestCost = INFINITY;
    for (const double unit : { 96, 72, 56, 48, 40, 32, 24 })
    {
        OccupiedPoints occupied;
        double cost = 0;
        int right = 0;
        for (const bool known : { true, false })
            for (const size_t i : indexes)
            {
                if (isKnown(i) != known)
                    continue;
                svBaseDevice* device = m_devices[i];
                if (known)
                    placeLike(device, pins[i], unit);
                else
                    device->setGridPosition(wxPoint(right + 5, 5));

                // find the closest free position
                const wxPoint original = device->getGridPosition();
                for (int distance=0; occupied.conflicts(device) && distance < 100; distance++)
                    for (int d=0; d<8*distance; d++)
                    {
                        // walk along the square around the original position
                        const int side = d/(2*distance), offset = d%(2*distance) - distance;
                        const std::array<wxPoint, 4> steps = { wxPoint(distance, offset), wxPoint(-distance, -offset),
                                                               wxPoint(-offset, distance), wxPoint(offset, -distance) };
                        device->setGridPosition(original + steps[side]);
                        if (!occupied.conflicts(device))
                        {
                            cost += distance;
                            break;
                        }
                    }
                occupied.add(device);
                right = std::max(right, device->getGridPosition().x + device->getRightmostGridNodePosition());
            }

        // NOTE: negative coordinates are not visible
        wxPoint min(INT_MAX, INT_MAX);
        for (const auto* device : m_devices)
        {
            const wxPoint pos = device->getGridPosition();
            min.x = std::min(min.x, pos.x + device->getLeftmostGridNodePosition());
            min.y = std::min(min.y, pos.y + device->getTopmostGridNodePosition());
        }
        for (auto* device : m_devices)
            device->setGridPosition(device->getGridPosition() - min + wxPoint(3, 3));
        updateBoundingBox();

        // something is too far to look for the wires
        constexpr double MAX_AREA = 2e6;
        if (double(m_bb.width + 1)*(m_bb.height + 1) > MAX_AREA)
            break;

        for (const auto& net : getRoutes())
            cost += 100.0*net.unrouted.size();
        cost += m_badTexts;
        cost = cost/m_devices.size() + 0.05*96/unit;        // prefer the compact schematics
        if (cost < bestCost)
        {
            bestCost = cost;
            best.clear();
            for (const auto* device : m_devices)
                best.push_back({ device->getRotation(), device->getGridPosition() });
        }
        if (cost <= 0.05*96/unit)
            break;
    }

    if (best.empty())
    {
        placeDevices(SVPA_PLACE_NON_OVERLAPPED);
        return;
    }
    for (const size_t i : indexes)
    {
        m_devices[i]->setRotation(best[i].rotation);
        m_devices[i]->setGridPosition(best[i].pos);
    }
    updateBoundingBox();
}

svUGraph svCircuit::buildGraph() const
{
    if (m_nodes.empty())
        return svUGraph(0);

    // first, convert the std::set containing the circuit's nodes to a std::vector
    // so that we can associate each circuit node with a number (the node's index) 
    std::vector<svNode> circuitNodes;
    for (const auto& node : m_nodes)
        circuitNodes.push_back(node);

    wxASSERT(circuitNodes[0] == svGroundNode);
    svUGraph ug(circuitNodes.size()-1 /* the node 0 (GND) does not need to be part of the graph */);

    // now create an "edge" in the graph for each device
    for (auto device : m_devices)
    {
        // all nodes of the same device should be placed nearby...
        const std::vector<svNode>& deviceNodes = device->getNodes();
        std::vector<int> deviceNodeIndexes;
        for (const auto& deviceNode : deviceNodes)
        {
            if (deviceNode != svGroundNode)
            {
                // find this node in the circuit's vector of nodes
                auto result = std::ranges::find(circuitNodes, deviceNode);
                wxASSERT(result != circuitNodes.end());
                
                deviceNodeIndexes.push_back(result - circuitNodes.begin() - 1);
            }
        }

        for (size_t j=0; j<deviceNodeIndexes.size(); j++)
            for (size_t k=0; k<deviceNodeIndexes.size(); k++)
                if (k != j)
                    add_edge(deviceNodeIndexes[j], deviceNodeIndexes[k], ug);
    }

    return ug;
}

static bool isFullyRouted(const svNetRouteArray& nets)
{
    for (const auto& net : nets)
        if (!net.unrouted.empty())
            return false;
    return true;
}

const svNetRouteArray& svCircuit::getRoutes() const
{
    std::vector<int> positions;
    for (const auto* device : m_devices)
    {
        const wxPoint pos = device->getGridPosition();
        positions.insert(positions.end(), { pos.x, pos.y, device->getRotation() });
    }

    if (positions != m_routedPositions || (!m_bestRoutes && !m_fastRouting))
    {
        m_bestRoutes = !m_fastRouting || m_routes.empty();
        m_routes = m_bestRoutes ? routeNets(m_devices) : updateRoutes(m_devices, m_routes);
        m_routedPositions = std::move(positions);
        placeTexts();
        updateGroupAreas();
    }
    return m_routes;
}

const wxRect& svCircuit::placeDevices(svPlaceAlgorithm ag)
{
    m_bb = wxRect(0,0,0,0);

    if (m_devices.size() == 0)
        return m_bb;

    switch (ag)
    {
    case SVPA_PLACE_NON_OVERLAPPED:
        {
            for (auto& device : m_devices)
                choosePreferredRotation(device);

            std::vector<bool> placed(m_devices.size(), false);
            std::map<svNode, wxPoint> netAnchors;
            std::map<svNode, unsigned int> signalBranches;

            // Use transistors (and blocks) as the visual spine of the schematic. Their
            // natural orientation already follows the usual collector/drain
            // up, base/gate left, emitter/source down convention.
            unsigned int transistorCount = 0;
            int spineX = 10;
            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (m_devices[i]->getBodyPoints().empty())
                    continue;

                // the transistors have a pitch of 5 units; leave the same space around the blocks
                if (m_devices[i]->getNodesCount() != 3 || m_devices[i]->getBodyPoints().size() > 1)
                {
                    const wxRect2DDouble text = m_devices[i]->getTextRect();
                    const int textMargin = std::max(0, (int)std::ceil((text.m_width -
                        m_devices[i]->getRightmostGridNodePosition() + m_devices[i]->getLeftmostGridNodePosition())/2));
                    m_devices[i]->setGridPosition(
                        wxPoint(spineX + textMargin - m_devices[i]->getLeftmostGridNodePosition(), 4));
                    spineX += 5 + 2*textMargin + m_devices[i]->getRightmostGridNodePosition() -
                              m_devices[i]->getLeftmostGridNodePosition();
                }
                else
                {
                    m_devices[i]->setGridPosition(wxPoint(spineX, 4));
                    spineX += 5;
                }
                placed[i] = true;
                transistorCount++;

                for (size_t nodeIdx=0; nodeIdx<m_devices[i]->getNodesCount(); nodeIdx++)
                {
                    const svNode& node = m_devices[i]->getNode(nodeIdx);
                    if (node != svGroundNode &&
                        !netAnchors.contains(node))
                    {
                        netAnchors[node] = getTerminalEscape(m_devices[i], nodeIdx);
                    }
                }
            }

            // Circuits without transistors still need a real topology seed.
            // Prefer a grounded independent source, then a floating source,
            // then the first ordinary two-terminal device. This keeps bridge
            // and isolated-source circuits out of the fallback row.
            if (netAnchors.empty())
            {
                const wxPoint seed(4, 5);
                size_t seedDevice = m_devices.size();

                for (size_t i=0; i<m_devices.size(); i++)
                {
                    if (m_devices[i]->getNodesCount() != 2)
                        continue;
                    if (m_devices[i]->getSPICEid() != 'V' &&
                        m_devices[i]->getSPICEid() != 'I')
                        continue;

                    int nonGround = wxNOT_FOUND;
                    if (m_devices[i]->getNode(0) == svGroundNode)
                        nonGround = 1;
                    else if (m_devices[i]->getNode(1) == svGroundNode)
                        nonGround = 0;
                    if (nonGround == wxNOT_FOUND)
                        continue;

                    alignTerminalEscape(m_devices[i], nonGround, seed);
                    placed[i] = true;
                    netAnchors[m_devices[i]->getNode(nonGround)] = seed;
                    seedDevice = i;
                    break;
                }

                if (seedDevice == m_devices.size())
                {
                    for (size_t i=0; i<m_devices.size(); i++)
                    {
                        if (m_devices[i]->getNodesCount() != 2)
                            continue;
                        if (m_devices[i]->getSPICEid() != 'V' &&
                            m_devices[i]->getSPICEid() != 'I')
                            continue;
                        if (m_devices[i]->getNode(0) == svGroundNode ||
                            m_devices[i]->getNode(1) == svGroundNode)
                            continue;

                        m_devices[i]->setRotation(SVR_270);
                        alignTerminalEscape(m_devices[i], 0, seed);
                        placed[i] = true;
                        netAnchors[m_devices[i]->getNode(0)] =
                            getTerminalEscape(m_devices[i], 0);
                        netAnchors[m_devices[i]->getNode(1)] =
                            getTerminalEscape(m_devices[i], 1);
                        seedDevice = i;
                        break;
                    }
                }

                if (seedDevice == m_devices.size())
                {
                    for (size_t i=0; i<m_devices.size(); i++)
                    {
                        if (m_devices[i]->getNodesCount() != 2)
                            continue;

                        const bool firstGround =
                            m_devices[i]->getNode(0) == svGroundNode;
                        const bool secondGround =
                            m_devices[i]->getNode(1) == svGroundNode;
                        if (firstGround && secondGround)
                            continue;

                        if (!firstGround && !secondGround)
                        {
                            m_devices[i]->setRotation(SVR_270);
                            alignTerminalEscape(m_devices[i], 0, seed);
                            netAnchors[m_devices[i]->getNode(0)] =
                                getTerminalEscape(m_devices[i], 0);
                            netAnchors[m_devices[i]->getNode(1)] =
                                getTerminalEscape(m_devices[i], 1);
                        }
                        else
                        {
                            const unsigned int nonGround = firstGround ? 1 : 0;
                            alignTerminalEscape(m_devices[i], nonGround, seed);
                            netAnchors[m_devices[i]->getNode(nonGround)] = seed;
                        }

                        placed[i] = true;
                        break;
                    }
                }
            }

            // Attach pull-ups, collector loads, emitter resistors, bypass
            // capacitors, etc. to already anchored signal nets.
            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (placed[i] || m_devices[i]->getNodesCount() != 2)
                    continue;

                for (size_t nodeIdx=0; nodeIdx<2; nodeIdx++)
                {
                    const svNode& anchorNode = m_devices[i]->getNode(nodeIdx);
                    const svNode& otherNode = m_devices[i]->getNode(1-nodeIdx);
                    auto anchorIt = netAnchors.find(anchorNode);
                    if (anchorIt == netAnchors.end())
                        continue;

                    if (otherNode == svGroundNode || isPowerNode(otherNode))
                    {
                        placed[i] = placeNearAnchor(i, nodeIdx, anchorIt->second,
                                                    otherNode == svGroundNode ? 1 : -1, m_devices, placed);
                        break;
                    }
                }
            }

            // Grow ordinary two-terminal signal paths left-to-right. Choose
            // the rotation from the anchored terminal so the unanchored end
            // always advances three grid steps to the right. Additional
            // fan-out branches get orderly rows instead of stacking symbols.
            bool progress = true;
            while (progress)
            {
                progress = false;
                for (size_t i=0; i<m_devices.size(); i++)
                {
                    if (placed[i] || m_devices[i]->getNodesCount() != 2)
                        continue;
                    if (m_devices[i]->getNode(0) == svGroundNode ||
                        m_devices[i]->getNode(1) == svGroundNode)
                        continue;
                    if (isPowerNode(m_devices[i]->getNode(0)) ||
                        isPowerNode(m_devices[i]->getNode(1)))
                        continue;

                    const auto firstAnchor = netAnchors.find(m_devices[i]->getNode(0));
                    const auto secondAnchor = netAnchors.find(m_devices[i]->getNode(1));
                    const bool firstKnown = firstAnchor != netAnchors.end();
                    const bool secondKnown = secondAnchor != netAnchors.end();
                    if (!firstKnown && !secondKnown)
                        continue;

                    unsigned int anchorIdx = 0;
                    if (!firstKnown)
                        anchorIdx = 1;
                    else if (secondKnown && secondAnchor->second.x < firstAnchor->second.x)
                        anchorIdx = 1;

                    const unsigned int otherIdx = 1 - anchorIdx;
                    const svNode& anchorNode = m_devices[i]->getNode(anchorIdx);
                    const svNode& otherNode = m_devices[i]->getNode(otherIdx);
                    const bool otherAlreadyKnown =
                        netAnchors.contains(otherNode);

                    // External signal names carry useful flow information.
                    // Keep VIN/input nets toward the left edge and VOUT/output
                    // nets toward the right, even when a passive happens to be
                    // listed in reverse order in the SPICE deck.
                    bool growRight = true;
                    if (isOutputLikeNode(anchorNode) && !isOutputLikeNode(otherNode))
                        growRight = false;
                    else if (isInputLikeNode(otherNode) && !isInputLikeNode(anchorNode))
                        growRight = false;
                    else if (isInputLikeNode(anchorNode) || isOutputLikeNode(otherNode))
                        growRight = true;

                    if (growRight)
                        m_devices[i]->setRotation(anchorIdx == 0 ? SVR_270 : SVR_90);
                    else
                        m_devices[i]->setRotation(anchorIdx == 0 ? SVR_90 : SVR_270);
                    wxPoint desired = netAnchors.find(anchorNode)->second;

                    if (!otherAlreadyKnown)
                    {
                        unsigned int& branch = signalBranches[anchorNode];
                        bool clearLane = false;
                        while (!clearLane)
                        {
                            desired = netAnchors.find(anchorNode)->second;
                            desired.y += orderlyBranchLaneOffset(branch++);
                            alignTerminalEscape(m_devices[i], anchorIdx, desired);

                            const wxPoint candidateOther =
                                getTerminalEscape(m_devices[i], otherIdx);
                            clearLane = true;
                            for (auto it=netAnchors.begin(); it!=netAnchors.end(); ++it)
                            {
                                if (it->first != m_devices[i]->getNode(otherIdx) &&
                                    it->second == candidateOther)
                                {
                                    clearLane = false;
                                    break;
                                }
                            }
                            if (clearLane && placementConflicts(i, m_devices, placed))
                                clearLane = false;
                        }
                    }
                    else
                    {
                        // This is a back-edge/feedback part: both nets already
                        // exist, so dropping the component directly beside one
                        // anchor stacks it on the forward path. Use the closest
                        // free row above the anchor and route both nets to it later.
                        svPlacementRect occupied;
                        getOccupiedPlacementBounds(m_devices, placed, &occupied);
                        const wxPoint anchor = netAnchors.find(anchorNode)->second;
                        bool clearLane = false;
                        for (int y=anchor.y-2; y>=occupied.top-4 && !clearLane; y--)
                        {
                            alignTerminalEscape(m_devices[i], anchorIdx, wxPoint(anchor.x, y));
                            clearLane = !placementConflicts(i, m_devices, placed);
                        }
                        if (!clearLane)
                            continue;
                    }

                    placed[i] = true;

                    if (!otherAlreadyKnown)
                        netAnchors[otherNode] =
                            getTerminalEscape(m_devices[i], otherIdx);

                    progress = true;
                }
            }

            // Signal growth can reveal a node only after the first shunt pass.
            // Give newly discovered nets the same orderly ground/rail branch
            // treatment before falling back to the catch-all row. This is
            // especially important for clamp/reference networks where a diode
            // reaches a supply from a signal node discovered later in the chain.
            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (placed[i] || m_devices[i]->getNodesCount() != 2)
                    continue;

                for (size_t nodeIdx=0; nodeIdx<2; nodeIdx++)
                {
                    const svNode& anchorNode = m_devices[i]->getNode(nodeIdx);
                    const svNode& otherNode = m_devices[i]->getNode(1-nodeIdx);
                    auto anchorIt = netAnchors.find(anchorNode);
                    if (anchorIt == netAnchors.end())
                        continue;
                    if (otherNode != svGroundNode && !isPowerNode(otherNode))
                        continue;

                    placed[i] = placeNearAnchor(i, nodeIdx, anchorIt->second,
                                                otherNode == svGroundNode ? 1 : -1, m_devices, placed);
                    break;
                }
            }

            // Place explicit .SUBCKT ports at the edge of the topology instead
            // of dropping them into the fallback row. Input-like ports face
            // inward from the left, output-like ports from the right; generic
            // port names use their anchored position relative to the circuit.
            int minAnchorX = INT_MAX;
            int maxAnchorX = INT_MIN;
            for (auto it=netAnchors.begin();
                 it!=netAnchors.end(); ++it)
            {
                minAnchorX = std::min(minAnchorX, it->second.x);
                maxAnchorX = std::max(maxAnchorX, it->second.x);
            }
            const int centerAnchorX =
                minAnchorX <= maxAnchorX ? (minAnchorX + maxAnchorX) / 2 : 0;
            svPlacementRect pinCoreBounds;
            const bool havePinCoreBounds =
                getOccupiedPlacementBounds(m_devices, placed, &pinCoreBounds);

            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (placed[i] || m_devices[i]->getSPICEid() != 0 ||
                    m_devices[i]->getNodesCount() != 1)
                    continue;

                const svNode& node = m_devices[i]->getNode(0);
                auto anchorIt = netAnchors.find(node);
                if (anchorIt == netAnchors.end())
                    continue;

                bool placeRight = isOutputLikeNode(node);
                if (!placeRight && !isInputLikeNode(node))
                    placeRight = anchorIt->second.x > centerAnchorX;

                // SVR_270 puts the port body to the left and its wire outward
                // direction to the right; SVR_90 mirrors that on the right.
                // Put the visible pin beyond the occupied core rather than
                // directly on top of the internal net anchor.
                m_devices[i]->setRotation(placeRight ? SVR_90 : SVR_270);
                bool foundClearLane = false;
                for (unsigned int attempt=0; attempt<64; attempt++)
                {
                    wxPoint desired = anchorIt->second;
                    const int edgeClearance = 2;
                    if (havePinCoreBounds)
                    {
                        desired.x = placeRight
                            ? std::max(anchorIt->second.x + edgeClearance,
                                       pinCoreBounds.right + edgeClearance)
                            : std::min(anchorIt->second.x - edgeClearance,
                                       pinCoreBounds.left - edgeClearance);
                    }
                    else
                    {
                        desired.x += placeRight ? edgeClearance : -edgeClearance;
                    }
                    if (attempt > 0)
                        desired.y += orderlyBranchLaneOffset(attempt);
                    alignTerminalEscape(m_devices[i], 0, desired);
                    if (!placementConflicts(i, m_devices, placed))
                    {
                        foundClearLane = true;
                        break;
                    }
                }
                if (foundClearLane)
                    placed[i] = true;
            }

            // Now that input/output nets have anchors, attach their grounded
            // sources and loads directly below those nodes.
            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (placed[i] || m_devices[i]->getNodesCount() != 2)
                    continue;

                int signalIdx = wxNOT_FOUND;
                if (m_devices[i]->getNode(0) == svGroundNode)
                    signalIdx = 1;
                else if (m_devices[i]->getNode(1) == svGroundNode)
                    signalIdx = 0;

                if (signalIdx == wxNOT_FOUND)
                    continue;

                const svNode& signalNode = m_devices[i]->getNode(signalIdx);
                auto anchorIt = netAnchors.find(signalNode);
                if (anchorIt == netAnchors.end() || isPowerNode(signalNode))
                    continue;

                placed[i] = placeNearAnchor(i, signalIdx, anchorIt->second, 1, m_devices, placed);
            }

            // Derive a compact location for grounded power sources from the
            // rail-connected parts already on the page.
            std::map<svNode, wxPoint> powerPlacement;
            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (!placed[i])
                    continue;

                for (size_t nodeIdx=0; nodeIdx<m_devices[i]->getNodesCount(); nodeIdx++)
                {
                    const svNode& node = m_devices[i]->getNode(nodeIdx);
                    if (!isPowerNode(node))
                        continue;

                    const wxPoint escape =
                        getTerminalEscape(m_devices[i], nodeIdx);
                    auto it = powerPlacement.find(node);
                    if (it == powerPlacement.end())
                        powerPlacement[node] = escape;
                    else
                    {
                        it->second.x = std::min(it->second.x, escape.x);
                        it->second.y = std::min(it->second.y, escape.y);
                    }
                }
            }

            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (placed[i] || m_devices[i]->getNodesCount() != 2)
                    continue;

                int powerIdx = wxNOT_FOUND;
                if (isPowerNode(m_devices[i]->getNode(0)) &&
                    m_devices[i]->getNode(1) == svGroundNode)
                    powerIdx = 0;
                else if (isPowerNode(m_devices[i]->getNode(1)) &&
                         m_devices[i]->getNode(0) == svGroundNode)
                    powerIdx = 1;

                if (powerIdx == wxNOT_FOUND)
                    continue;

                const svNode& powerNode = m_devices[i]->getNode(powerIdx);
                wxPoint desired(4, 1);
                auto it = powerPlacement.find(powerNode);
                if (it != powerPlacement.end())
                    desired = wxPoint(it->second.x - 2, it->second.y);

                bool foundClearLane = false;
                for (unsigned int attempt=0; attempt<64; attempt++)
                {
                    wxPoint candidate = desired - wxPoint((int)attempt * 2, 0);
                    alignTerminalEscape(m_devices[i], powerIdx, candidate);
                    if (!placementConflicts(i, m_devices, placed))
                    {
                        desired = candidate;
                        foundClearLane = true;
                        break;
                    }
                }
                if (foundClearLane)
                {
                    placed[i] = true;
                    netAnchors[powerNode] = desired;
                }
            }

            // Unusual unsupported topology falls back to a compact row below
            // the main schematic instead of overlapping the primary drawing.
            int fallbackX = 3;
            int fallbackY = 12 + (int)transistorCount * 2;
            svPlacementRect occupied;
            if (getOccupiedPlacementBounds(m_devices, placed, &occupied))
                fallbackY = std::max(fallbackY, occupied.bottom + 3);
            for (size_t i=0; i<m_devices.size(); i++)
            {
                if (placed[i])
                    continue;

                const int left = m_devices[i]->getLeftmostGridNodePosition();
                const int right = m_devices[i]->getRightmostGridNodePosition();
                int candidateX = fallbackX;
                while (true)
                {
                    m_devices[i]->setGridPosition(
                        wxPoint(candidateX-left, fallbackY));
                    if (!placementConflicts(i, m_devices, placed))
                        break;
                    candidateX += 2;
                }

                placed[i] = true;
                fallbackX = candidateX + std::max(3, right-left+3);
            }
        }
        break;

    case SVPA_KAMADA_KAWAI:
        {
            svUGraph graph = buildGraph();
            //svUGraph::PositionMap map;
            
            struct point2D
            {
                double x, y;
            };

            //typedef typename boost::graph_traits<Graph>::vertex_descriptor Vertex;
//            boost::property_map<svUGraph, point2D> map;// = g�et(boost::vertex_index, graph);
        //    boost::property_map<svUGraph, vertex_id_t>::type vertex_id_map; 
//            circle_graph_layout(graph, map, 20.0);
        }
        break;

    case SVPA_HEURISTIC_1:
        {
            // start placing the first device at the center of our virtual grid
            // (we place it using its first node as reference)
            for (auto& device : m_devices)
                device->setGridPosition(wxPoint(0,0));

            // now place other devices connected to the same nodes of the first device:
            for (size_t j=0; j<m_devices[0]->getNodesCount(); j++)
            {
                // TODO: verify the position is free
                // TODO: cycle on the nodes, not on the devices! first place close together
                //       all devices attached to the same node

                if (m_devices[0]->getNode(j) != svGroundNode)        // node 0 == GND
                {
                    unsigned int temp;
                    for (size_t i=1; i<m_devices.size(); i++)
                        if (m_devices[i]->isConnectedTo(m_devices[0]->getNode(j), &temp))
                        {
                            // place it to the right of the previous device so that it can be easily
                            // connected...
                            wxPoint pos = m_devices[0]->getGridPosition() + wxPoint(1,0);
                            pos.x -= m_devices[i]->getLeftmostGridNodePosition();
                            pos.y += m_devices[i]->getRelativeGridNodePosition(temp).y;
                            m_devices[i]->setGridPosition(pos);
                            break;
                        }
                
                    break;
                }
            }

            // TODO: finish placement of other devices
        }
        break;
    }

    // define the translation values to use to make all grid points positive:
    wxPoint offset;
    for (auto& device : m_devices)
    {
        wxPoint pt = device->getGridPosition();
        offset.x = std::min(offset.x, pt.x + device->getLeftmostGridNodePosition());
        offset.y = std::min(offset.y, pt.y + device->getTopmostGridNodePosition());
    }

    // keep some room for the wires, the ground symbols and the texts around the devices
    offset = wxPoint(5,5) + offset*(-1);

    for (auto& device : m_devices)
        device->setGridPosition(device->getGridPosition() + offset);

    // if there is not enough space for all the wires, then spread the devices
    for (int i=0; i<2 && !isFullyRouted(getRoutes()); i++)
        for (auto& device : m_devices)
            device->setGridPosition(device->getGridPosition()*2);

    updateBoundingBox();
    return m_bb;
}

void svCircuit::updateBoundingBox()
{
    m_bb = wxRect(0, 0, 0, 0);
    if (m_devices.empty())
        return;

    m_bb.x = m_bb.y = INT_MAX-1;
    for (auto& device : m_devices)
    {
        m_bb.x = std::min(device->getGridPosition().x +
                          device->getLeftmostGridNodePosition(), m_bb.x);
        m_bb.y = std::min(device->getGridPosition().y +
                          device->getTopmostGridNodePosition(), m_bb.y);

        m_bb.width = std::max(device->getGridPosition().x +
                              device->getRightmostGridNodePosition(), m_bb.width);
        m_bb.height = std::max(device->getGridPosition().y +
                               device->getBottommostGridNodePosition(), m_bb.height);
    }

    m_bb.width -= m_bb.x;
    m_bb.height -= m_bb.y;
}

void svCircuit::initGraphics(wxGraphicsContext*gc, unsigned int gridSize)
{
    s_pathGround = gc->CreatePath();

    double w = gridSize/3.0, d = gridSize/10.0;
    drawLine(s_pathGround, wxRealPoint(-w,0), wxRealPoint(w,0));
    drawLine(s_pathGround, wxRealPoint(-w*2/4,d), wxRealPoint(w*2/4,d));
    drawLine(s_pathGround, wxRealPoint(-w*1/4,2*d), wxRealPoint(w*1/4,2*d));
}

// ----------------------------------------------------------------------------
// drawing helpers
// ----------------------------------------------------------------------------

static double getGroundRotation(const wxPoint& direction)
{
    if (direction == wxPoint(-1, 0))
        return M_PI / 2;
    if (direction == wxPoint(0, -1))
        return M_PI;
    if (direction == wxPoint(1, 0))
        return 3 * M_PI / 2;
    return 0;
}

static void drawPowerNetMarker(wxGraphicsContext* gc,
                               const svWireTerminal& terminal,
                               const svNode& node,
                               unsigned int gridSize)
{
    drawLine(gc, terminal.pos * gridSize, (terminal.pos + terminal.direction) * gridSize);

    const wxRealPoint p = (terminal.pos + terminal.direction) * gridSize;
    const wxRealPoint dir(terminal.direction.x, terminal.direction.y);
    const wxRealPoint perpendicular(-terminal.direction.y, terminal.direction.x);
    const double stemLength = gridSize * 0.34;
    const double wingOffset = gridSize * 0.18;
    const double wingBack = gridSize * 0.13;

    const wxRealPoint apex(p.x + dir.x*stemLength,
                           p.y + dir.y*stemLength);
    const wxRealPoint wingCenter(p.x + dir.x*wingBack,
                                 p.y + dir.y*wingBack);
    const wxRealPoint wing1(wingCenter.x + perpendicular.x*wingOffset,
                            wingCenter.y + perpendicular.y*wingOffset);
    const wxRealPoint wing2(wingCenter.x - perpendicular.x*wingOffset,
                            wingCenter.y - perpendicular.y*wingOffset);

    drawLine(gc, p, apex);
    drawLine(gc, apex, wing1);
    drawLine(gc, apex, wing2);

    const wxString label = wxString::FromUTF8(node.c_str()).Upper();
    wxDouble textW = 0, textH = 0, descent = 0, leading = 0;
    gc->GetTextExtent(label, &textW, &textH, &descent, &leading);

    double x = apex.x - textW/2.0;
    double y = apex.y - textH - 3;
    if (terminal.direction == wxPoint(0, 1))
        y = apex.y + 3;
    else if (terminal.direction == wxPoint(-1, 0))
    {
        x = apex.x - textW - 4;
        y = apex.y - textH/2.0;
    }
    else if (terminal.direction == wxPoint(1, 0))
    {
        x = apex.x + 4;
        y = apex.y - textH/2.0;
    }

    gc->DrawText(label, x, y);
}

//! Draws a dot where three or more wires (or pins) of the same net are connected.
static void drawJunctions(wxGraphicsContext* gc, const svNetRoute& net, unsigned int gridSize)
{
    std::map<wxPoint, int, svGridPointLess> connections;
    for (const auto& edge : net.edges)
    {
        connections[edge.first]++;
        connections[edge.second]++;
    }
    for (const auto& terminal : net.terminals)
        connections[terminal.pos]++;

    gc->SetBrush(*wxBLACK_BRUSH);
    const double r = std::max(2.5, gridSize/12.0);
    for (auto i=connections.begin(); i != connections.end(); i++)
        if (i->second >= 3)
            gc->DrawEllipse(i->first.x*(int)gridSize - r, i->first.y*(int)gridSize - r, 2*r, 2*r);
}

//! Writes the name of the net near one of its wires, if there's a place where it does not
//! overlap the given obstacles; then adds the text to the obstacles.
static void drawNetName(wxGraphicsContext* gc, const svNetRoute& net, unsigned int gridSize,
                        std::vector<wxRect2DDouble>& obstacles)
{
    // the name is useful only if it was chosen by someone
    if (wxString(net.node).IsNumber())
        return;
    for (const auto& terminal : net.terminals)
        if (terminal.externalPin)
            return;     // the pin already shows the name

    gc->SetFont(getSchematicFont(gridSize, true), wxColour(0, 0, 160));

    wxDouble w = 0, h = 0;
    gc->GetTextExtent(net.node, &w, &h);

    // list the possible positions: above the horizontal wires, on the right of
    // the vertical ones and near the pins
    const double gap = 3;
    std::vector<wxPoint2DDouble> positions;
    for (const auto& edge : net.edges)
        if (edge.first.y == edge.second.y)
        {
            const double x = edge.first.x*(double)gridSize, y = edge.first.y*(double)gridSize;
            positions.emplace_back(x + gridSize*0.5 - w/2, y - h - gap);
            positions.emplace_back(x + gridSize - w/2, y - h - gap);
        }
    for (const auto& edge : net.edges)
        if (edge.first.x == edge.second.x)
            positions.emplace_back(edge.first.x*(double)gridSize + gap,
                                                (edge.first.y+0.5)*gridSize - h/2);
    for (const auto& terminal : net.terminals)
    {
        const wxPoint pt = terminal.pos*gridSize;
        positions.emplace_back(pt.x + gap, pt.y - h - gap);
        positions.emplace_back(pt.x - w - gap, pt.y - h - gap);
    }

    for (auto& position : positions)
    {
        const wxRect2DDouble rc(position.m_x, position.m_y, w, h);
        bool isFree = rc.m_x >= 0 && rc.m_y >= 0;
        for (size_t j=0; j<obstacles.size() && isFree; j++)
            isFree = !rc.Intersects(obstacles[j]);
        if (isFree)
        {
            gc->DrawText(net.node, std::round(rc.m_x), std::round(rc.m_y));
            obstacles.push_back(rc);
            return;
        }
    }
}

static bool isCrossedByWires(const wxRect2DDouble& text, const svNetRouteArray& nets)
{
    return std::ranges::any_of(nets, [&](const svNetRoute& net) {
        return std::ranges::any_of(net.edges, [&](const svGridEdge& e) {
            return e.first.x <= text.GetRight() && e.second.x >= text.GetLeft() &&
                   e.first.y <= text.GetBottom() && e.second.y >= text.GetTop();
        });
    });
}

void svCircuit::draw(wxGraphicsContext* gc, unsigned int gridSize, const std::set<size_t>& selectedDevices) const
{
    // the areas where the names of the nets cannot be written
    std::vector<wxRect2DDouble> obstacles;

    const std::vector<svTextPlacement>& texts = getTextPlacements();
    const std::vector<wxRect2DDouble>& frames = getGroupAreas();

    // draw the frames of the groups
    gc->SetTransform(gc->CreateMatrix());
    gc->SetBrush(*wxTRANSPARENT_BRUSH);
    const wxColour frameColour(110, 130, 170);
    for (size_t i=0; i<m_groups.size(); i++)
    {
        const wxRect2DDouble& area = frames[i];
        if (area.IsEmpty())
            continue;
        gc->SetPen(wxPen(frameColour, 1, wxPENSTYLE_SHORT_DASH));
        gc->DrawRectangle(area.m_x*gridSize, area.m_y*gridSize, area.m_width*gridSize, area.m_height*gridSize);

        gc->SetFont(getSchematicFont(gridSize), frameColour);
        wxDouble w = 0, h = 0;
        gc->GetTextExtent(m_groups[i].name, &w, &h);
        wxRect2DDouble text(std::round(area.m_x*gridSize), std::round(area.m_y*gridSize - h - 2), w, h);

        // the title can be moved along the frame to avoid the wires
        const double maxX = area.GetRight()*gridSize - w;
        const wxRect2DDouble original(text);
        while (text.m_x <= maxX && isCrossedByWires(wxRect2DDouble(text.m_x/gridSize, text.m_y/gridSize,
                                                                    w/gridSize, h/gridSize), getRoutes()))
            text.m_x += gridSize*0.5;
        if (text.m_x > maxX)
            text = original;
        gc->DrawText(m_groups[i].name, std::round(text.m_x), text.m_y);
        obstacles.push_back(text);
    }

    // draw all the devices
    wxPen normal(*wxBLACK, 2),
          selected(*wxRED, 2);
    gc->SetFont(getSchematicFont(gridSize), *wxBLACK);
    for (size_t i=0; i<m_devices.size(); i++)
    {
        obstacles.push_back(m_devices[i]->drawWithDesc(gc, gridSize, selectedDevices.contains(i) ? selected : normal,
                                                       texts[i]));

        const wxRect body = m_devices[i]->getRealBoundingBox(gridSize);
        obstacles.emplace_back(body.x, body.y, body.width, body.height);

#if 0
        // draw the bounding box for each device
        gc->SetTransform(gc->CreateMatrix());   // reset the transformation matrix
        wxRect r = m_devices[i]->getRealBoundingBox(gridSize);
        gc->SetPen(selected);
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->DrawRectangle(r.x, r.y, r.width, r.height);
#endif

        // draw the markers for the ground and the power supplies
        for (unsigned int j=0; j<m_devices[i]->getNodesCount(); j++)
        {
            const svNode& node = m_devices[i]->getNode(j);
            svWireTerminal terminal;
            terminal.pos = m_devices[i]->getGridPosition() + m_devices[i]->getRelativeGridNodePosition(j);
            terminal.direction = m_devices[i]->getRelativeGridNodeDirection(j);
            terminal.externalPin = false;

            gc->SetTransform(gc->CreateMatrix());   // reset the transformation matrix
            gc->SetPen(selectedDevices.contains(i) ? selected : normal);
            if (node == svGroundNode)
            {
                const wxPoint pt = (terminal.pos + terminal.direction)*gridSize;
                drawLine(gc, terminal.pos*gridSize, pt);
                obstacles.emplace_back(pt.x - gridSize/3.0, pt.y - gridSize/3.0,
                                                   gridSize/1.5, gridSize/1.5);

                wxGraphicsMatrix m = gc->CreateMatrix();
                m.Translate(pt.x, pt.y);
                m.Rotate(getGroundRotation(terminal.direction));
                gc->SetTransform(m);
                gc->StrokePath(s_pathGround);
            }
            else if (isPowerNode(node))
            {
                gc->SetFont(getSchematicFont(gridSize), *wxBLACK);
                drawPowerNetMarker(gc, terminal, node, gridSize);
            }
        }
    }

    // draw the wires
    gc->SetTransform(gc->CreateMatrix());
    const wxPen airwire(*wxRED, 1, wxPENSTYLE_SHORT_DASH);
    const svNetRouteArray& nets = getRoutes();
    for (const auto& net : nets)
    {
        gc->SetPen(normal);
        for (auto e=net.edges.begin(); e != net.edges.end(); e++)
            drawLine(gc, e->first*gridSize, e->second*gridSize);
        for (auto e=net.edges.begin(); e != net.edges.end(); e++)
            obstacles.emplace_back(e->first.x*(double)gridSize - 1, e->first.y*(double)gridSize - 1,
                                               (e->second.x - e->first.x)*(double)gridSize + 2,
                                               (e->second.y - e->first.y)*(double)gridSize + 2);
        drawJunctions(gc, net, gridSize);

        // these can appear when the devices are moved too close to each other
        gc->SetPen(airwire);
        for (size_t j=0; j<net.unrouted.size(); j++)
            drawLine(gc, net.unrouted[j].first*gridSize, net.unrouted[j].second*gridSize);
    }

    for (const auto& net : nets)
        drawNetName(gc, net, gridSize, obstacles);
}

//! Adds to the given area the one of a device with its text and its markers.
static void includeDevice(wxRect2DDouble& area, const svBaseDevice* device, const svTextPlacement& text)
{
    // there can be a marker near each pin, with the symbol of the ground or a name
    const wxPoint pos = device->getGridPosition();
    for (unsigned int i=0; i<device->getNodesCount(); i++)
    {
        const svNode& node = device->getNode(i);
        const int length = node == svGroundNode || isPowerNode(node) ? 2 : 1;
        const wxPoint pt = pos + device->getRelativeGridNodePosition(i) + device->getRelativeGridNodeDirection(i)*length;
        area.Union(wxPoint2DDouble(pt.x, pt.y));
    }
    area.Union(wxPoint2DDouble(pos.x + device->getLeftmostGridNodePosition(), pos.y + device->getTopmostGridNodePosition()));
    area.Union(wxPoint2DDouble(pos.x + device->getRightmostGridNodePosition(), pos.y + device->getBottommostGridNodePosition()));
    area.Union(device->getTextRect(text));
}

void svCircuit::updateGroupAreas() const
{
    m_groupAreas.assign(m_groups.size(), wxRect2DDouble());
    if (m_groups.empty())
        return;

    // NOTE: the inner groups follow the one which contains them
    const auto contains = [](const svDeviceGroup& a, const svDeviceGroup& b) {
        return !b.devices.empty() && std::ranges::includes(a.devices, b.devices);
    };
    std::vector<int> depth(m_groups.size(), 0);     // how many groups are nested inside each one
    for (size_t i=m_groups.size(); i-- > 0; )
        for (size_t j=i+1; j<m_groups.size(); j++)
            if (contains(m_groups[i], m_groups[j]))
                depth[i] = std::max(depth[i], depth[j] + 1);

    std::map<svNode, std::vector<size_t>> users;    // the devices connected to each node
    for (size_t i=0; i<m_devices.size(); i++)
        for (const auto& node : m_devices[i]->getNodes())
            users[node].push_back(i);

    for (size_t i=0; i<m_groups.size(); i++)
    {
        const auto& devices = m_groups[i].devices;
        if (devices.empty())
            continue;

        const wxPoint first = m_devices[devices[0]]->getGridPosition();
        wxRect2DDouble area(first.x, first.y, 0, 0);
        for (size_t idx : devices)
            includeDevice(area, m_devices[idx], m_textPlacements[idx]);

        // the wires between these devices should be inside, unless they go very far
        const double MAX_DISTANCE = 1;
        const double left = area.GetLeft() - MAX_DISTANCE, right = area.GetRight() + MAX_DISTANCE,
                     top = area.GetTop() - MAX_DISTANCE, bottom = area.GetBottom() + MAX_DISTANCE;
        for (const auto& net : m_routes)
            if (std::ranges::includes(devices, users[net.node]))
                for (const auto& [from, to] : net.edges)
                    for (const wxPoint& pt : { from, to })
                        if (pt.x >= left && pt.x <= right && pt.y >= top && pt.y <= bottom)
                            area.Union(wxPoint2DDouble(pt.x, pt.y));

        // the frames must not be over the wires, which have integer coordinates, or over the inner
        // frames; the titles of the inner ones need some space too
        const double margin = 0.1*std::min(depth[i], 4);
        const auto before = [](double x) { return std::ceil(x - 0.2 - 0.5) - 0.5; };
        const double x1 = before(area.GetLeft()) - margin, y1 = before(area.GetTop()) - margin - depth[i]*0.5,
                     x2 = -before(-area.GetRight()) + margin, y2 = -before(-area.GetBottom()) + margin;
        m_groupAreas[i] = wxRect2DDouble(x1, y1, x2 - x1, y2 - y1);
    }
}

//! Returns true if the two areas have at least a point in common; they can also be just lines.
static bool areOverlapped(const wxRect2DDouble& a, const wxRect2DDouble& b)
{
    return a.GetLeft() <= b.GetRight() && b.GetLeft() <= a.GetRight() &&
           a.GetTop() <= b.GetBottom() && b.GetTop() <= a.GetBottom();
}

void svCircuit::placeTexts() const
{
    // the things which can be under a text and how bad it is
    struct Obstacle { wxRect2DDouble area; int cost; };
    constexpr int COST_WIRE = 10, COST_SYMBOL = 40, COST_TEXT = 50, COST_OUTSIDE = 1000;
    std::vector<Obstacle> obstacles;
    const auto addLine = [&obstacles](const wxPoint& a, const wxPoint& b) {
        obstacles.push_back({ wxRect2DDouble(std::min(a.x, b.x), std::min(a.y, b.y), std::abs(a.x-b.x), std::abs(a.y-b.y)),
                              COST_WIRE });
    };
    for (const auto& net : m_routes)
        for (const auto& [from, to] : net.edges)
            addLine(from, to);

    m_badTexts = 0;
    m_textPlacements.clear();
    for (size_t i=0; i<m_devices.size(); i++)
    {
        const svBaseDevice* device = m_devices[i];
        m_textPlacements.push_back(device->getDefaultTextPlacement());

        const wxPoint pos = device->getGridPosition();
        for (wxRect2DDouble area : device->getTextObstacles())
        {
            area.Offset(wxPoint2DDouble(pos.x, pos.y));
            obstacles.push_back({ area, COST_SYMBOL });
        }

        for (unsigned int j=0; j<device->getNodesCount(); j++)
        {
            const svNode& node = device->getNode(j);
            const bool power = isPowerNode(node);
            if (node != svGroundNode && !power)
                continue;
            const wxPoint pt = pos + device->getRelativeGridNodePosition(j), dir = device->getRelativeGridNodeDirection(j);
            const wxPoint marker = pt + dir;
            addLine(pt, marker);
            obstacles.push_back({ wxRect2DDouble(marker.x - 0.33, marker.y - 0.33, 0.66, 0.66), COST_SYMBOL });
            if (power)
            {
                const double width = 0.22*node.size();
                const wxPoint2DDouble center(marker.x + dir.x*(0.4 + width/2), marker.y + dir.y*0.6);
                obstacles.push_back({ wxRect2DDouble(center.m_x - width/2, center.m_y - 0.25, width, 0.5),
                                      COST_TEXT });
            }
        }
    }

    const auto getCost = [&](size_t idx, const svTextPlacement& placement) {
        wxRect2DDouble text = m_devices[idx]->getTextRect(placement);
        int cost = text.GetLeft() < 0 || text.GetTop() < 0 ? COST_OUTSIDE : 0;
        text.Inset(0.02, 0.1);       // the wires can touch the border
        for (const auto& [area, obstacleCost] : obstacles)
            if (areOverlapped(text, area))
                cost += obstacleCost;
        for (size_t i=0; i<m_devices.size(); i++)
            if (i != idx && areOverlapped(text, m_devices[i]->getTextRect(m_textPlacements[i])))
                cost += COST_TEXT;
        return cost;
    };

    for (size_t i=0; i<m_devices.size(); i++)
    {
        int best = getCost(i, m_textPlacements[i]);
        if (best == 0)
            continue;

        // try the similar positions first
        const bool horizontal = m_textPlacements[i].isHorizontal();
        using enum svTextSide;
        const std::array sides = horizontal ? std::array{ Above, Below, Right, Left } : std::array{ Right, Left, Above, Below };
        svTextPlacement chosen = m_textPlacements[i];
        for (const svTextSide side : sides)
            for (const int shift : { 0, 1, -1 })
                if (const int cost = getCost(i, { side, shift }); cost < best)
                {
                    best = cost;
                    chosen = { side, shift };
                }
        m_textPlacements[i] = chosen;
        if (best > 0)
            m_badTexts++;
    }
}

wxRect2DDouble svCircuit::getDrawnArea() const
{
    if (m_devices.empty())
        return wxRect2DDouble();

    const wxPoint first = m_devices[0]->getGridPosition();
    wxRect2DDouble ret(first.x, first.y, 0, 0);
    const std::vector<svTextPlacement>& texts = getTextPlacements();
    for (size_t i=0; i<m_devices.size(); i++)
        includeDevice(ret, m_devices[i], texts[i]);
    for (const auto& area : getGroupAreas())
        if (!area.IsEmpty())
            ret.Union(area);
    for (const auto& net : getRoutes())
        for (const auto& [from, to] : net.edges)
        {
            ret.Union(wxPoint2DDouble(from.x, from.y));
            ret.Union(wxPoint2DDouble(to.x, to.y));
        }
    return ret;
}

std::vector<wxPoint> svCircuit::getDeviceNodesConnectedTo(const svNode& node) const
{
    std::vector<wxPoint> ret;
    for (auto device : m_devices)
    {
        // NOTE: the same device can be connected more than once to the same node
        const std::vector<svNode>& nodes = device->getNodes();
        for (size_t j = 0; j < nodes.size(); j++)
            if (nodes[j] == node)
                ret.push_back(device->getGridPosition() + device->getRelativeGridNodePosition(j));
    }
    return ret;
}

void svCircuit::assign(const svCircuit& tocopy)
{
    release();
    m_name = tocopy.m_name;
    m_nodes = tocopy.m_nodes;
    m_bb = tocopy.m_bb;
    m_directives = tocopy.m_directives;
    m_groups = tocopy.m_groups;
    m_definition = tocopy.m_definition;
    for (auto device : tocopy.m_devices)
        m_devices.push_back(device->clone());
}

void svCircuit::release()
{
    for (auto& device : m_devices)
        delete device;
    m_devices.clear();
    m_name.clear();
    m_nodes.clear();
    m_directives.clear();
    m_groups.clear();
    m_definition = {};
    m_bb = wxRect(0, 0, 0, 0);
    m_routes.clear();
    m_routedPositions.clear();
    m_textPlacements.clear();
    m_groupAreas.clear();
    m_bestRoutes = m_fastRouting = false;
}

int svCircuit::hitTest(const wxPoint& gridPt, unsigned int gridSize, unsigned int tolerance) const
        {
    for (size_t i = 0; i < m_devices.size(); i++)
    {
        wxRect r = m_devices[i]->getRealBoundingBox(gridSize);
        r.Inflate(tolerance, tolerance);
        if (r.x < gridPt.x && r.y < gridPt.y && r.x + r.width >= gridPt.x && r.y + r.height >= gridPt.y)
            return i;
    }
    return wxNOT_FOUND;
}
