/*
    Tests for the SPICE parser, the layout and the NVS format; they do not need a display.
    Usage: test_parser <path of the folder containing "tests" and "examples">
*/

#include <wx/wx.h>
#include <wx/ffile.h>
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/sstream.h>
#include <wx/tokenzr.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <sstream>
#include <map>
#include <vector>

#include "netlist.h"
#include "devices.h"
#include "document.h"
#include "router.h"
#include "flatten.h"
#include "ltspice.h"
#include "settings.h"
#include "viewbuttons.h"

static int g_failures = 0;

#define CHECK(cond) \
    do { if (!(cond)) { g_failures++; printf("%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond); } } while (0)

//! Parses a subcircuit with nodes a and b containing the given lines.
static bool parse(const wxString& body, svCircuit& ckt)
{
    svParserSPICE parser;
    svCircuitArray arr;
    if (!parser.parse(arr, ".SUBCKT x a b\n" + body + "\n.ENDS") || arr.size() != 1)
        return false;

    ckt = arr[0];
    return true;
}

//! Returns the description of the first device in the given lines.
static wxString desc(const wxString& body)
{
    svCircuit ckt;
    if (!parse(body, ckt) || ckt.getDevices().empty())
        return "ERROR";
    return ckt.getDevices()[0]->getDescription();
}

template<class T> static bool isNChannel(const wxString& body)
{
    svCircuit ckt;
    CHECK(parse(body, ckt));
    const T* dev = dynamic_cast<const T*>(ckt.getDevices().at(0));
    CHECK(dev != nullptr);
    return dev && dev->isNChannel();
}

static void testValues()
{
    static const struct { const char* str; double value; } good[] =
    {
        { "1", 1 }, { "2.3", 2.3 }, { "-.5", -0.5 }, { "+3.", 3 }, { "0", 0 },
        { "2.3e-9", 2.3e-9 }, { "1E3", 1e3 }, { "1e3k", 1e6 },
        { "23.3n", 23.3e-9 }, { "2.3nF", 2.3e-9 }, { "99.9pFaraD", 99.9e-12 }, { "10V", 10 },
        { "1Meg", 1e6 }, { "1MEGohm", 1e6 }, { "1m", 1e-3 }, { "1M", 1e-3 }, { "1milli", 1e-3 },
        { "1micro", 1e-6 }, { "1mil", 25.4e-6 }, { "4.7k", 4700 }, { "1u", 1e-6 },
        { "1\xC2\xB5" "F", 1e-6 }, { "1\xCE\xBC", 1e-6 }, { "5\xCE\xA9", 5 }
    };
    for (auto i : good)
    {
        double v;
        const bool ok = svString(wxString::FromUTF8(i.str)).getValue(&v);
        if (!ok || fabs(v - i.value) > 1e-9*fabs(i.value))
        {
            g_failures++;
            printf("FAILED: '%s' parsed as %g (ok=%d)\n", i.str, v, ok);
        }
    }

    static const char* bad[] = { "", "-", ".", "Ct", "DC=4V", "IC=2", "1N4148", "2N2222", "1k5", "{r}", "e3" };
    for (auto& i : bad)
    {
        double v;
        if (svString(i).getValue(&v))
        {
            g_failures++;
            printf("FAILED: '%s' accepted as value %g\n", i, v);
        }
    }

    CHECK(svString::formatValue(4990) == "4.99k");
    CHECK(svString::formatValue(1000) == "1k");
    CHECK(svString::formatValue(1e6) == "1M");
    CHECK(svString::formatValue(1e-6) == "1u");
    CHECK(svString::formatValue(1e-3) == "1m");
    CHECK(svString::formatValue(2.6e-12) == "2.6p");
    CHECK(svString::formatValue(-0.5) == "-500m");
    CHECK(svString::formatValue(375) == "375");
    CHECK(svString::formatValue(999.99) == "1k");
    CHECK(svString::formatValue(1e30) == "1e30");
}

static void testDevices()
{
    CHECK(desc("R1 a b 1Meg") == "1M");
    CHECK(desc("R1 a b 1k TC=0.01") == "1k");
    CHECK(desc("R1 a b R=1k") == "1k");
    CHECK(desc("R1 a b RMOD 1k") == "1k");
    CHECK(desc("R1 a b {Rload}") == "{Rload}");
    CHECK(desc("R1 a b") == "");
    CHECK(desc("C1 a b 1p IC=2") == "1pF");
    CHECK(desc("L1 a b 10u") == "10uH");
    CHECK(desc("D1 a b 1N4148") == "1N4148");
    CHECK(desc("D1 a b DMOD 2") == "DMOD");
    CHECK(desc("Q1 a b 0 2N2222 2") == "2N2222");
    CHECK(desc("R1\ta\tb\t1k") == "1k");
    CHECK(desc("R1 a b\n+1k") == "1k");
    CHECK(desc("R1 a b 1k ; load") == "1k");
    CHECK(desc("R1 a b 1k\n.PARAM x=1") == "1k");

    CHECK(desc("V1 a b") == "");
    CHECK(desc("I1 a b DC 1.3e-3") == "1.3mA");
    CHECK(desc("V1 a b DC = 4V AC 1 0") == "4V AC 1 0");
    CHECK(desc("V1 a b SIN(0 1 1k)") == "SIN(0 1 1k)");
    CHECK(desc("V1 a b 0") == "0V");
    CHECK(desc("E1 a 0 c d 2") == "2*V(c,d)");
    CHECK(desc("E1 a 0 c d {gain}") == "V(c,d)");
    CHECK(desc("E1 a 0 POLY(1) 3 0 0 500") == "POLY(1)");
    CHECK(desc("G1 a 0 VALUE = { V(3)*V(5,6)*100 }") == "VALUE={");

    svCircuit named;
    CHECK(parse("Rload a b 1k", named));
    CHECK(named.getDevices().at(0)->getReference() == "Rload");

    // polarity: from the model, whatever the position of its definition...
    CHECK(!isNChannel<svBJT>("Q1 a b 0 QIN\n.MODEL QIN PNP BF=300"));
    CHECK(!isNChannel<svBJT>("Q1 a b 0 qin 2\n.model QIN pnp(BF=300)"));
    CHECK(isNChannel<svBJT>("Q1 a b 0 PNPLIKE\n.MODEL PNPLIKE NPN(BF=300)"));
    CHECK(!isNChannel<svBJT>("Q1 a b 0 sub QIN\n.MODEL QIN PNP"));
    CHECK(!isNChannel<svMOS>("M1 a b 0 0 MX L = 1u W=2u\n.MODEL MX PMOS (VTO=-1)"));
    CHECK(isNChannel<svMOS>("M1 a b 0 0 MX L=1u W=2u\n.MODEL MX NMOS"));
    CHECK(!isNChannel<svMOS>("M1 a b 0 0 MX\n.MODEL MX VDMOS(pchan Vto=-1)"));
    CHECK(!isNChannel<svJFET>("J1 a b 0 JX\n.MODEL JX PJF"));
    // ...or from its name
    CHECK(!isNChannel<svBJT>("Q1 a b 0 PNPstd"));
    CHECK(isNChannel<svBJT>("Q1 a b 0 NPNstd"));

    // errors
    wxLogNull noLog;
    svCircuit ckt;
    svCircuitArray arr;
    CHECK(!parse("R1 a", ckt));
    CHECK(!parse("C1 a b 1p IC=foo", ckt));
    CHECK(!svParserSPICE().parse(arr, "+ foo"));
    CHECK(!svParserSPICE().parse(arr, wxString::FromUTF8("R1 a b 1k\n\xE2\x89\xA5 a b 1k\n")));
    CHECK(!svParserSPICE().parse(arr, ".SUBCKT x a b\nR1 a b 1k"));
}

//! Returns the names of the external pins drawn on the right side of the first device, which must be a block.
static unsigned int countRightPins(const svCircuit& ckt)
{
    const auto* block = dynamic_cast<const svBlock*>(ckt.getDevices().at(0));
    CHECK(block != nullptr);
    unsigned int ret = 0;
    for (unsigned int i=0; block && i<block->getNodesCount(); i++)
        ret += block->isRightPin(i);
    return ret;
}

static void testBlocks()
{
    CHECK(desc("F1 a 0 V1 10") == "10*I(V1)");
    CHECK(desc("H1 a 0 V1 {gain}") == "I(V1)");
    CHECK(desc("H1 a 0 POLY(1) V1 0 1") == "POLY(1)");
    CHECK(desc("B1 a 0 V = V(b)*2") == "V=V(b)*2");
    CHECK(desc("B1 a 0 I=V(b) + 1") == "I=V(b) + 1");

    wxLogNull noLog;
    svCircuit ckt;
    svCircuitArray arr;

    // the nodes are before the name of the subcircuit, whatever the syntax of the parameters
    for (const char* line : { "X1 a b 0 foo", "X1 a b 0 foo g=1 h = 2", "X1 a b 0 foo PARAMS: g=1", "x1 A B 0 foo params: g = {k}" })
    {
        CHECK(parse(line, ckt));
        CHECK(ckt.getDevices().at(0)->getNodesCount() == 3);
        CHECK(ckt.getDevices().at(0)->getDescription() == "foo");
        CHECK(ckt.getDevices().at(0)->getNode(1) == "b");
    }
    CHECK(!parse("X1 foo", ckt));
    CHECK(!parse("X1 g=1", ckt));

    // devices with a fixed number of nodes
    CHECK(parse("S1 a b c 0 SMOD ON", ckt));
    CHECK(ckt.getDevices().at(0)->getNodesCount() == 4 && ckt.getDevices().at(0)->getDescription() == "SMOD ON");
    CHECK(parse("W1 a b V1 WMOD", ckt));
    CHECK(ckt.getDevices().at(0)->getNodesCount() == 2 && ckt.getDevices().at(0)->getDescription() == "V1 WMOD");
    CHECK(!parse("T1 a b c", ckt));

    // couplings don't have nodes
    CHECK(parse("L1 a 0 1u\nL2 b 0 1u\nK1 L1 L2 0.99", ckt));
    CHECK(ckt.getDevices().size() == 4);        // including the external pins

    // the names of the pins decide their side: here only "out" is on the right...
    CHECK(svParserSPICE().parse(arr, "X1 a b c d amp\n.subckt AMP out in1 in2 in3\nR1 out in1 1k\n.ends"));
    CHECK(arr.size() == 2 && countRightPins(arr[0]) == 1);
    // ...while these ones are unknown
    arr.clear();
    CHECK(svParserSPICE().parse(arr, "X1 a b c d amp2"));
    CHECK(arr.size() == 1 && countRightPins(arr[0]) == 2);

    // the zero-th node is the origin and the pins are never over the body, for all rotations
    svBaseDevice* dev = arr.at(0).getDevices().at(0);
    for (int i=0; i<4; i++, dev->rotateClockwise())
    {
        CHECK(dev->getRelativeGridNodePosition(0u) == wxPoint(0,0));
        const auto body = dev->getBodyPoints();
        CHECK(!body.empty());
        for (unsigned int j=0; j<dev->getNodesCount(); j++)
        {
            const wxPoint pin = dev->getRelativeGridNodePosition(j);
            CHECK(!std::ranges::contains(body, pin));
            CHECK(std::ranges::contains(body, pin - dev->getRelativeGridNodeDirection(j)));
        }
    }

    // the operational amplifiers are recognized by the names of their pins
    for (const auto& [pins, opAmp] : { std::pair{"inp inn vcc vee out", true}, {"In+ In- V+ V- OUT", true}, {"out in- in+", true},
                                       {"+IN -IN VS OUT", true}, {"in+ in- vcc vee out shdn", false}, {"in+ in- out out", false},
                                       {"inp vcc vee out", false}, {"1 2 3 4 5", false} })
    {
        const size_t count = wxStringTokenize(pins).size();
        wxString nodes;
        for (size_t i=0; i<count; i++)
            nodes += wxString::Format(" n%zu", i);
        arr.clear();
        CHECK(svParserSPICE().parse(arr, "X1" + nodes + " amp\n.subckt amp " + pins + "\nR1 in out 1k\n.ends"));
        auto* block = dynamic_cast<svBlock*>(arr.at(0).getDevices().at(0));
        CHECK(block && block->isOpAmp() == opAmp);
        for (int i=0; block && opAmp && i<4; i++, block->rotateClockwise())
        {
            CHECK(block->getRelativeGridNodePosition(0u) == wxPoint(0,0));
            CHECK(countRightPins(arr[0]) == 1);
            const auto body = block->getBodyPoints();
            wxRect2DDouble text = block->getTextRect();
            text.Offset(-wxPoint2DDouble(block->getGridPosition().x, block->getGridPosition().y));
            text.Inset(0.02, 0.02);         // it can touch the border
            for (const wxRect2DDouble& area : block->getTextObstacles())
                CHECK(area.GetRight() <= text.GetLeft() || area.GetLeft() >= text.GetRight() ||
                      area.GetBottom() <= text.GetTop() || area.GetTop() >= text.GetBottom());
            for (unsigned int j=0; j<block->getNodesCount(); j++)
            {
                const wxPoint pin = block->getRelativeGridNodePosition(j);
                CHECK(!std::ranges::contains(body, pin));
                CHECK(std::ranges::contains(body, pin - block->getRelativeGridNodeDirection(j)));
            }
        }
    }

    // the sources with a high gain are ideal operational amplifiers
    for (const auto& [line, opAmp] : { std::pair{"Eopamp out 0 a b 100000", true}, {"E1 out 0 a b 100k", true}, {"E1 out ref a b 1Meg", true},
                                       {"Eopamp out 0 a b {gain}", true}, {"E1 out 0 a b 5", false}, {"E1 out 0 a b {gain}", false},
                                       {"E1 out 0 a b -100k", false}, {"E1 out 0 POLY(1) a b 0 100k", false}, {"E1 out 0 (a,b) 100k", false},
                                       {"Eopamp out 0 VALUE = {V(a,b)*100k}", false}, {"G1 out 0 a b 100k", false} })
    {
        CHECK(parse(line, ckt));
        const auto* dev = ckt.getDevices().at(0);
        const auto* block = dynamic_cast<const svBlock*>(dev);
        CHECK((block && block->isOpAmp()) == opAmp && !dev->isGeneric());
        CHECK(dev->getNodesCount() == (opAmp ? 4 : 2));
        if (opAmp)
            CHECK(block->getSubcircuitName().empty() && dev->getNode(2) == "a" && dev->getNode(3) == "b" &&
                  dev->getRelativeGridNodeDirection(0u) == wxPoint(1,0));
    }
    CHECK(desc("Eopamp a 0 b c 100000") == "gain 100k");

    // their nodes are renamed when a subcircuit is expanded
    arr.clear();
    CHECK(svParserSPICE().parse(arr, "X1 in out amp\n.subckt amp p q\nE1 q 0 p m 100k\nR1 q m 1k\nR2 m 0 1k\n.ends"));
    const svCircuit flat = flattenCircuit(arr, 0);
    const auto amplifier = std::ranges::find_if(flat.getDevices(), [](const auto* dev) { return dev->getSPICEid() == 'E'; });
    CHECK(amplifier != flat.getDevices().end());
    if (amplifier != flat.getDevices().end())
        CHECK(((*amplifier)->getNodes() == std::vector<svNode>{ "out", "0", "in", "m_x1" }) && (*amplifier)->getParameters() == "100k");

    // the names of the external pins are not over their wires
    arr.clear();
    CHECK(svParserSPICE().parse(arr, ".subckt amp in out\nR1 in m 1k\nQ1 out m 0 NPN\nR2 out m 1k\n.ends"));
    arr.at(0).placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    for (size_t i=0; i<arr[0].getDevices().size(); i++)
        if (const auto* pin = arr[0].getDevices()[i]; pin->getSPICEid() == 0)
        {
            wxRect2DDouble text = pin->getTextRect(arr[0].getTextPlacements().at(i));
            text.Inset(0.02, 0.1);
            for (const auto& net : arr[0].getRoutes())
                for (const auto& [from, to] : net.edges)
                    CHECK(std::max(from.x, to.x) <= text.GetLeft() || std::min(from.x, to.x) >= text.GetRight() ||
                          std::max(from.y, to.y) <= text.GetTop() || std::min(from.y, to.y) >= text.GetBottom());
        }

    // titles which could be confused with a device
    for (const char* title : { "Simple BJT amplifier with 2N2222 stage", "Half wave rectifier 1", "Full adder 4 bit version" })
    {
        arr.clear();
        CHECK(svParserSPICE().parse(arr, wxString(title) + "\nR1 a b 1k"));
        CHECK(arr.size() == 1 && arr[0].getDevices().size() == 1);
    }

    CHECK(!parse("?1 a b foo", ckt));
}

static void testPlacement()
{
    svCircuit ckt;
    CHECK(parse("Q1 a a b NPN\nR1 a b 1k", ckt));
    CHECK(ckt.getDeviceNodesConnectedTo("a").size() == 4);      // Q1 (twice), R1 and the external pin

    // parameters are not nodes
    svCircuitArray arr;
    CHECK(svParserSPICE().parse(arr, ".SUBCKT x a b PARAMS: g=1\nR1 a b 1k\n.ENDS"));
    CHECK(arr.size() == 1 && arr[0].getDevices().size() == 3);

    // hit test when the graphics are not initialized
    CHECK(parse("J1 a b 0 NJF", ckt));
    ckt.hitTest(wxPoint(0,0), 40, 8);
}

static void testTopLevel()
{
    svParserSPICE parser;
    svCircuitArray arr;

    // without .SUBCKT
    CHECK(parser.parse(arr, "R1 a b 1k\nC1 b 0 1u"));
    CHECK(arr.size() == 1 && arr[0].getDevices().size() == 2);

    // with a title
    arr.clear();
    CHECK(parser.parse(arr, "Common emitter amplifier\nR1 a b 1k\n.TRAN 1u 1m\n.END\nR2 a b 1k", "test"));
    CHECK(arr.size() == 1 && arr[0].getDevices().size() == 1 && arr[0].getName() == "test");

    // the top-level circuit is the first one
    arr.clear();
    CHECK(parser.parse(arr, "* title\nRload a 0 1k\n.subckt x a b\nR1 a b 1k\nR2 a b 1k\n.ends\n.end"));
    CHECK(arr.size() == 2 && arr[0].getDevices().size() == 1 && arr[1].getDevices().size() == 4);
    CHECK(findCircuit(arr, "X") == 1 && findCircuit(arr, "y") == wxNOT_FOUND);

    // the hierarchy of the circuits, whatever the order of the definitions
    arr.clear();
    CHECK(parser.parse(arr, "V1 a 0 1\nX1 a 0 amp\nX2 a 0 AMP\nX3 a b c other\n.subckt inner a\nR1 a 0 1\n.ends\n"
                            ".subckt amp a b\nX9 a inner\n.ends\n.subckt unused a\nR1 a 0 1\n.ends\n.end"));
    CHECK(arr.size() == 4);
    CHECK(addMissingSubcircuits(arr) == 1 && arr.size() == 5);
    CHECK(arr.back().getName() == "other" && arr.back().getDevices().size() == 3);
    arr.back().placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    CHECK(addMissingSubcircuits(arr) == 0);
    std::string tree;
    for (const auto& [circuit, instance, parent] : buildHierarchy(arr))
        tree += instance + ":" + arr[circuit].getName() + "<" + std::to_string(parent) + " ";
    CHECK(tree == ":test<-1 X1:amp<0 X9:inner<1 X2:amp<0 X9:inner<3 X3:other<0 :unused<-1 " ||
          tree == ":netlist<-1 X1:amp<0 X9:inner<1 X2:amp<0 X9:inner<3 X3:other<0 :unused<-1 ");

    // circuits which contain themselves
    arr.clear();
    CHECK(parser.parse(arr, ".subckt a x\nX1 x b\n.ends\n.subckt b x\nX1 x a\nX2 x b\n.ends"));
    CHECK(buildHierarchy(arr).size() == 2);

    // a subcircuit which is not valid must not hide the rest
    {
        wxLogNull noLog;
        arr.clear();
        CHECK(parser.parse(arr, "R1 a 0 1\n.subckt bad a\n?1 a\n.ends\n.end") && arr.size() == 1);
    }

    // the first line can be a device without a specific symbol
    wxLogNull noLog;
    arr.clear();
    CHECK(parser.parse(arr, "X1 a b foo\nR1 a b 1k"));
    CHECK(arr.size() == 1 && arr[0].getDevices().size() == 2);
}

// ----------------------------------------------------------------------------
// layout
// ----------------------------------------------------------------------------

using PointMap = std::map<wxPoint, int, svGridPointLess>;

//! Returns the representative of the set containing the given point.
static wxPoint findSet(std::map<wxPoint, wxPoint, svGridPointLess>& parent, wxPoint pt)
{
    while (parent.contains(pt) && parent[pt] != pt)
        pt = parent[pt];
    return pt;
}

//! Checks that a schematic can't be misread; returns a description of the problem or an empty string.
//! This function verifies the result without relying on the code of the router.
static wxString checkLayout(const svCircuit& ckt)
{
    const svNetRouteArray& nets = ckt.getRoutes();
    const svBaseDeviceArray& devices = ckt.getDevices();

    // which node is connected to the pins and to the ground/power markers?
    std::map<wxPoint, svNode, svGridPointLess> pins;
    svGridEdgeSet bodies;
    size_t expected = 0, found = 0;
    for (auto device : devices)
        for (unsigned int j=0; j<device->getNodesCount(); j++)
        {
            const svNode& node = device->getNode(j);
            const bool marker = node == svGroundNode || isPowerNode(node);
            const wxPoint pt = device->getGridPosition() + device->getRelativeGridNodePosition(j);
            const wxPoint end = pt + device->getRelativeGridNodeDirection(j);
            if (pins.contains(pt) && pins[pt] != node)
                return wxString::Format("pins of %s and %s at (%d,%d)", node, pins[pt], pt.x, pt.y);
            pins[pt] = node;
            if (marker)
            {
                if (pins.contains(end) && pins[end] != node)
                    return wxString::Format("marker of %s over a pin of %s", node, pins[end]);
                pins[end] = node;
                bodies.insert(svGridPointLess()(pt, end) ? svGridEdge(pt, end) : svGridEdge(end, pt));
            }
            else
                expected++;
        }

    std::set<wxPoint, svGridPointLess> covered;
    for (const auto* device : devices)
        for (const wxPoint& pt : device->getBodyPoints())
            covered.insert(device->getGridPosition() + pt);

    std::map<svGridEdge, size_t, svGridEdgeLess> owner;
    std::map<wxPoint, std::set<size_t>, svGridPointLess> touching;
    for (size_t n=0; n<nets.size(); n++)
    {
        found += nets[n].terminals.size();
        if (!nets[n].unrouted.empty())
            return wxString::Format("net %s is not fully routed", nets[n].node);

        std::map<wxPoint, wxPoint, svGridPointLess> parent;
        for (auto e=nets[n].edges.begin(); e != nets[n].edges.end(); e++)
        {
            const wxPoint delta = e->second - e->first;
            if (delta != wxPoint(1,0) && delta != wxPoint(0,1))
                return "invalid edge";
            if (e->first.x < 0 || e->first.y < 0)
                return "wire outside the visible area";
            if (owner.contains(*e))
                return wxString::Format("nets %s and %s are overlapped", nets[n].node, nets[owner[*e]].node);
            if (bodies.contains(*e))
                return wxString::Format("net %s is over a ground or power marker", nets[n].node);
            if (covered.contains(e->first) || covered.contains(e->second))
                return wxString::Format("net %s is over a device", nets[n].node);
            owner[*e] = n;

            const wxPoint ends[2] = { e->first, e->second };
            for (int k=0; k<2; k++)
            {
                touching[ends[k]].insert(n);
                if (pins.contains(ends[k]) && pins[ends[k]] != nets[n].node)
                    return wxString::Format("net %s touches a pin of %s", nets[n].node, pins[ends[k]]);
                if (!parent.contains(ends[k]))
                    parent[ends[k]] = ends[k];
            }
            const wxPoint a = findSet(parent, e->first), b = findSet(parent, e->second);
            parent[a] = b;
        }

        for (size_t t=0; t<nets[n].terminals.size(); t++)
            if (findSet(parent, nets[n].terminals[t].pos) != findSet(parent, nets[n].terminals[0].pos))
                return wxString::Format("net %s is not connected", nets[n].node);
    }
    if (found != expected)
        return "some pins are missing";

    // different nets can share a point only if both go straight, one horizontal and one vertical
    for (auto i=touching.begin(); i != touching.end(); i++)
    {
        if (i->second.size() < 2)
            continue;
        const wxPoint pt = i->first;
        const svGridEdge right(pt, pt+wxPoint(1,0)), left(pt-wxPoint(1,0), pt),
                         down(pt, pt+wxPoint(0,1)), up(pt-wxPoint(0,1), pt);
        if (!owner.contains(right) || !owner.contains(left) || !owner.contains(up) || !owner.contains(down) ||
            owner[right] != owner[left] || owner[up] != owner[down])
            return wxString::Format("ambiguous crossing at (%d,%d)", pt.x, pt.y);
    }
    return "";
}

//! Reads the given LTspice schematic like LTspice does and compares its connections with those
//! of the circuit. The positions of the pins of the standard symbols come from LTspice.
static wxString checkLTspice(const svCircuit& ckt)
{
    using Pins = std::vector<wxPoint>;
    std::map<std::string, Pins> symbols =
    {
        { "res",     { {16,16}, {16,96} } }, { "ind",     { {16,16}, {16,96} } },
        { "cap",     { {16,0},  {16,64} } }, { "diode",   { {16,0},  {16,64} } },
        { "voltage", { {0,16},  {0,96} } },  { "current", { {0,0},   {0,80} } },
        { "bv",      { {0,16},  {0,96} } },  { "bi",      { {0,0},   {0,80} } },
        { "npn",  { {64,0}, {0,48}, {64,96} } }, { "pnp",  { {64,0}, {0,48}, {64,96} } },
        { "nmos", { {48,0}, {0,80}, {48,96} } }, { "pmos", { {48,0}, {0,80}, {48,96} } },
        { "njf",  { {48,0}, {0,64}, {48,96} } }, { "pjf",  { {48,0}, {0,64}, {48,96} } }
    };

    const auto schematic = convertToLTspice(ckt, "test");
    if (!schematic)
        return schematic.error();
    for (const auto& [name, contents] : schematic->symbols)
        for (std::istringstream is(contents); is; )
        {
            std::string line;
            wxPoint pin;
            if (std::getline(is, line) && sscanf(line.c_str(), "PIN %d %d", &pin.x, &pin.y) == 2)
                symbols[name].push_back(pin);
        }

    struct Instance { std::string name; Pins pins; };
    std::vector<Instance> instances;
    std::vector<svGridEdge> wires;
    std::vector<std::pair<wxPoint, std::string>> flags;
    for (std::istringstream is(schematic->asc); is; )
    {
        std::string line, type, name;
        std::getline(is, line);
        std::istringstream args(line);
        args >> type;
        wxPoint a, b;
        if (type == "WIRE" && args >> a.x >> a.y >> b.x >> b.y)
            wires.emplace_back(a, b);
        else if (type == "FLAG" && args >> a.x >> a.y >> name)
            flags.emplace_back(a, name);
        else if (std::string rotation; type == "SYMBOL" && args >> name >> a.x >> a.y >> rotation)
        {
            if (!symbols.contains(name))
                return "unknown symbol " + name;
            Instance instance;
            for (const wxPoint& p : symbols[name])
                instance.pins.push_back(a + (rotation == "R0"  ? p : rotation == "R90" ? wxPoint(-p.y, p.x) :
                                             rotation == "R180" ? wxPoint(-p.x, -p.y) : wxPoint(p.y, -p.x)));
            instances.push_back(instance);
        }
        else if (type == "SYMATTR" && args >> name && name == "InstName")
            args >> instances.back().name;
        if (type == "WIRE" || type == "FLAG" || type == "SYMBOL")
            if (a.x % 16 != 0 || a.y % 16 != 0)
                return "outside the grid: " + line;
    }

    // two wires are connected if one of them ends over the other
    const auto touches = [](const wxPoint& pt, const svGridEdge& wire) {
        return pt.x >= std::min(wire.first.x, wire.second.x) && pt.x <= std::max(wire.first.x, wire.second.x) &&
               pt.y >= std::min(wire.first.y, wire.second.y) && pt.y <= std::max(wire.first.y, wire.second.y);
    };
    std::vector<size_t> group(wires.size());
    std::iota(group.begin(), group.end(), 0u);
    for (size_t i=0; i<wires.size(); i++)
        for (size_t j=0; j<wires.size(); j++)
            if (group[i] != group[j] && (touches(wires[i].first, wires[j]) || touches(wires[i].second, wires[j])))
                std::ranges::replace(group, size_t(group[j]), size_t(group[i]));

    // the names of the nets connected to the given point
    const auto getNames = [&](const wxPoint& pt) {
        std::set<std::string> names;
        for (const auto& [pos, name] : flags)
            if (pos == pt)
                names.insert(name);
        for (size_t i=0; i<wires.size(); i++)
            if (touches(pt, wires[i]))
                for (const auto& [pos, name] : flags)
                    for (size_t j=0; j<wires.size(); j++)
                        if (group[j] == group[i] && touches(pos, wires[j]))
                            names.insert(name);
        return names;
    };

    size_t count = 0;
    for (const auto* device : ckt.getDevices())
    {
        if (device->getSPICEid() == 0)
            continue;
        if (count == instances.size() || instances[count].name != device->getReference())
            return "missing device " + device->getReference();
        const Instance& instance = instances[count++];
        if (instance.pins.size() != device->getNodesCount())
            return "wrong pins for " + device->getReference();
        for (unsigned int i=0; i<device->getNodesCount(); i++)
            if (getNames(instance.pins[i]) != std::set<std::string>{ device->getNode(i) })
                return wxString::Format("pin %u of %s is not connected (only) to %s", i, instance.name, device->getNode(i));
    }
    return count == instances.size() ? wxString() : wxString("too many devices");
}

static void testLayout(const wxString& name, svCircuit& ckt)
{
    ckt.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    wxString error = checkLayout(ckt);
    if (error.empty())
        error = checkLTspice(ckt);
    if (!error.empty())
    {
        g_failures++;
        printf("FAILED: layout of %s: %s\n", (const char*)name.utf8_str(), (const char*)error.utf8_str());
    }
}

//! Returns the number of devices whose description has a wire over it.
static size_t countCrossedLabels(const svCircuit& ckt)
{
    return size_t(std::ranges::count_if(std::views::iota(size_t(0), ckt.getDevices().size()), [&](size_t i) {
        const svBaseDevice* device = ckt.getDevices()[i];
        if (device->getSPICEid() == 0)
            return false;

        wxRect2DDouble text = device->getTextRect(ckt.getTextPlacements()[i]);
        text.Inset(0.1, 0.1);
        return std::ranges::any_of(ckt.getRoutes(), [&](const svNetRoute& net) {
            return std::ranges::any_of(net.edges, [&](const svGridEdge& e) {
                return e.first.x <= text.GetRight() && e.second.x >= text.GetLeft() &&
                       e.first.y <= text.GetBottom() && e.second.y >= text.GetTop();
            });
        });
    }));
}

//! Moves some devices like the user does with the mouse and checks the wires at every step.
static void testDragging(const wxString& name, svCircuit& ckt)
{
    const svBaseDeviceArray& devices = ckt.getDevices();
    for (size_t i=0; i<devices.size(); i+=5)
    {
        const wxPoint original = devices[i]->getGridPosition();
        ckt.setFastRouting(true);
        for (int step=0; step<6; step++)
        {
            if (step == 3)
                devices[i]->rotateClockwise();
            devices[i]->setGridPosition(devices[i]->getGridPosition() + wxPoint(1, step%2));

            // some positions are never valid, e.g. when there's a pin over another one; besides,
            // the fast algorithm can fail to connect a pin
            const wxString error = checkLayout(ckt);
            if (!error.empty() && !error.Contains("not fully routed") && checkLayout(svCircuit(ckt)).empty())
            {
                g_failures++;
                printf("FAILED: dragging device %d of %s: %s\n", (int)i, (const char*)name.utf8_str(),
                       (const char*)error.utf8_str());
            }
        }

        // when the device is dropped the result must not depend on the previous wires
        ckt.setFastRouting(false);
        const svCircuit copy(ckt);
        CHECK(std::ranges::equal(ckt.getRoutes(), copy.getRoutes(), {}, &svNetRoute::edges, &svNetRoute::edges));

        // the devices are now rotated
        if (checkLayout(ckt).empty())
            if (const wxString error = checkLTspice(ckt); !error.empty())
            {
                g_failures++;
                printf("FAILED: LTspice export of %s with device %d moved: %s\n", (const char*)name.utf8_str(),
                       (int)i, (const char*)error.utf8_str());
            }

        // put it back, otherwise the circuit gets more and more tangled
        devices[i]->setGridPosition(original);
        devices[i]->rotateClockwise();
        devices[i]->rotateClockwise();
        devices[i]->rotateClockwise();
    }
}

static void testRandomLayouts()
{
    // simple generator, so that the circuits are the same on every platform
    auto random = [seed = 1u](size_t n) mutable {
        seed = seed*1103515245u + 12345u;
        return (seed >> 16) % n;
    };

    static constexpr std::array names = { "0", "0", "vcc", "vin", "vout" };
    static constexpr std::string_view types = "RRRCCLDVIEQQMJFBXXTS";
    wxLogNull noLog;        // some devices give a warning
    for (int i=0; i<150; i++)
    {
        const size_t devices = 1 + random(25), nodes = 2 + random(devices + 1);
        std::string body;
        for (size_t j=0; j<devices; j++)
        {
            const char type = types[random(types.size())];
            body += type + std::to_string(j);
            const size_t pins = type == 'X' ? 1 + random(9) : type == 'T' || type == 'S' ? 4 :
                                std::string_view("QMJ").contains(type) ? 3 : 2;
            for (size_t k=0; k<pins; k++)
            {
                const size_t node = random(nodes + names.size());
                body += node < names.size() ? std::string(" ") + names[node] : " n" + std::to_string(node);
            }
            body += type == 'X' ? " sub\n" : "\n";
        }

        svCircuit ckt;
        CHECK(parse(body, ckt));
        const wxString name = wxString::Format("random circuit %d", i);
        testLayout(name, ckt);
        if (i%30 == 0)
            testDragging(name, ckt);
    }
}

static bool loadNVS(const std::string& contents, svCircuit& ckt)
{
    std::istringstream is(contents);
    try {
        boost::archive::text_iarchive ia(is);
        svDeviceFactory::registerAllDevicesForSerialization(ia);
        ia >> ckt;
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

static void testLTspice()
{
    wxLogNull noLog;
    svCircuit ckt;
    const auto convert = [&](const char* body) {
        svCircuitArray arr;
        CHECK(svParserSPICE().parse(arr, body) && !arr.empty());
        arr.at(0).placeDevices(SVPA_PLACE_NON_OVERLAPPED);
        ckt = arr[0];
        CHECK(checkLTspice(ckt).empty());
        const auto ret = convertToLTspice(ckt, "a b");
        CHECK(ret.has_value());
        return ret.value_or(svLTspiceSchematic());
    };

    // the original values must be kept, including what's not shown by this program
    auto s = convert("title\nR1 a 0 4k7 tc=1m\nV1 a 0 PWL(0 0 1u 1 2u 0 3u 1 4u 0) AC 1\nD1 a 0 DX 2\n"
                     ".model DX D(Is=1p)\n.tran 1m\n.lib C:\\new\\x.lib\n.end");
    CHECK(s.symbols.empty() && s.incomplete.empty());
    CHECK(s.asc.contains("SYMBOL res ") && s.asc.contains("SYMATTR Value 4k7 tc=1m\n"));
    CHECK(s.asc.contains("SYMATTR Value PWL(0 0 1u 1 2u 0 3u 1 4u 0) AC 1\n"));
    CHECK(s.asc.contains("SYMATTR Value DX\nSYMATTR Value2 2\n"));
    CHECK(s.asc.contains(" Left 2 !.model DX D(Is=1p)\\n.tran 1m\\n.lib C:/new/x.lib\n"));

    // the bulk is part of the symbol only when it's connected to the source
    CHECK(convert("M1 d g s s NM W=1u").asc.contains("SYMATTR Value NM\nSYMATTR Value2 W=1u\n"));
    CHECK(convert("M1 d g s VDM").asc.contains("SYMBOL nmos "));
    s = convert("M1 d g s 0 PMOS1 W=1u");
    CHECK(s.symbols.size() == 1 && s.symbols.contains("a_b_MP"));
    CHECK(s.asc.contains("SYMATTR Value 0 PMOS1 W=1u\n"));
    CHECK(convert("Q1 c b e 0 QX").asc.contains("SYMBOL npn "));
    CHECK(convert("Q1 c b e sub QX").symbols.contains("a_b_QN"));

    // the controlling nodes are part of the value
    s = convert("E1 a 0 b c 10\nE2 b c a 0 {k}\nR1 b c 1\nK1 L1 L2 0.9\nL1 a 0 1\nL2 b c 1");
    CHECK(s.symbols.size() == 1 && s.symbols.at("a_b_E").contains("SYMATTR Prefix E\n"));
    CHECK(s.asc.contains("SYMATTR Value b c 10\n") && s.asc.contains("SYMATTR Value a 0 {k}\n"));
    CHECK(s.asc.contains("!K1 L1 L2 0.9\n"));

    // the same symbol is shared by the subcircuits with the same pins
    s = convert("X1 a b amp g=2\nX2 b a AMP\nX3 a b 0 amp\n.subckt amp in out\nR1 in out 1k\n.ends\n.end");
    CHECK(s.symbols.size() == 2 && s.asc.contains("SYMATTR Value amp g=2\n"));
    CHECK(s.asc.contains("!.subckt amp in out\\nR1 in out 1k\\n.ends\n"));

    // a title can begin with a K
    CHECK(!convert("Kelvin bridge\nR1 a 0 1\n.end").asc.contains("Kelvin"));

    // different nets must never be connected together
    CHECK(parse("R1 a b 1\nR2 c d 1", ckt));
    ckt.getDevices()[1]->setGridPosition(ckt.getDevices()[0]->getGridPosition());
    CHECK(!convertToLTspice(ckt, "a").has_value());

    // saving must not overwrite the symbols of the user
    const wxString folder = wxFileName::CreateTempFileName("nv");
    CHECK(wxRemoveFile(folder) && wxFileName::Mkdir(folder));
    const wxFileName asc(folder, "out.asc"), asy(folder, "out_foo.asy");
    CHECK(parse("X1 a b foo", ckt));
    ckt.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    CHECK(saveAsLTspice(ckt, asc.GetFullPath()).has_value());
    CHECK(saveAsLTspice(ckt, asc.GetFullPath()).has_value());
    CHECK(asc.FileExists() && asy.FileExists());
    wxFFile(asy.GetFullPath(), "wb").Write("mine");
    CHECK(!saveAsLTspice(ckt, asc.GetFullPath()).has_value());
    CHECK(asy.GetSize() == 4);
    wxRemoveFile(asc.GetFullPath());
    wxRemoveFile(asy.GetFullPath());
    wxFileName::Rmdir(folder);
}

static void testFlatten()
{
    svCircuitArray arr;
    const auto flatten = [&](const char* netlist) {
        arr.clear();
        CHECK(svParserSPICE().parse(arr, netlist));
        const svCircuit flat = flattenCircuit(arr, 0);
        CHECK(checkLayout(flat).empty());
        CHECK(checkLTspice(flat).empty());
        std::string ret;
        for (const auto* device : flat.getDevices())
        {
            ret += device->getReference().ToStdString();
            for (const auto& node : device->getNodes())
                ret += " " + node;
            ret += (device->getParameters().empty() ? "" : " ") + device->getParameters() + "|";
        }
        for (const auto& directive : flat.getDirectives())
            ret += directive + "|";
        return ret;
    };

    // nested instances, with names which would be in conflict
    CHECK(flatten("t\nV1 in 0 1\nR1_x1 in m_x1 9\nX1 in out amp\n.subckt amp a b\nR1 a m 1\nX2 m b buf\n.ends\n"
                  ".subckt buf p q\nR1 p q 2\nC1 q 0 3\n.ends\n.end") ==
          "V1 in 0 1|R1_x1 in m_x1 9|R1_x1_ in m_x1_ 1|R1_x2_x1 m_x1_ out 2|C1_x2_x1 out 0 3|");
    CHECK(flattenCircuit(arr, 0).getGroups().size() == 2);
    CHECK(flattenCircuit(arr, 0).getGroups()[0].devices.size() == 3);

    // the names inside the values
    CHECK(flatten("t\nX1 a s\n.global vg\n.subckt s a\nE1 a 0 m 0 2\nE2 m 0 POLY(2) (a,0) m vg 0 1\nF1 a 0 V1 3\nV1 m vg 0\n"
                  "B1 a 0 V=V(a,m)*I(V1)+V(m)\nM1 a m 0 vb NM\nG1 a 0 VALUE={V(m)}\nL1 a 0 1\nL2 m 0 1\nK1 L1 L2 0.9\n.ends\n.end") ==
          "E1_x1 a 0 m_x1 0 2|E2_x1 m_x1 0 POLY(2) (a,0) m_x1 vg 0 1|F1_x1 a 0 V1_x1 3|V1_x1 m_x1 vg 0|"
          "B1_x1 a 0 V=V(a,m_x1)*I(V1_x1)+V(m_x1)|M1_x1 a m_x1 0 vb_x1 NM|G1_x1 a 0 VALUE={V(m_x1)}|L1_x1 a 0 1|"
          "L2_x1 m_x1 0 1|.global vg|K1_x1 L1_x1 L2_x1 0.9|");

    // the parameters
    CHECK(flatten("t\nX1 a s r=5k\nX2 a s PARAMS: g={k+1}\n.param k=3\n.subckt s a PARAMS: r=1k g=2\n.param d={2*g}\n"
                  "R1 a 0 {r}\nR2 a 0 {r*d}\nE1 a 0 a 0 g\n.ends\n.end") ==
          "R1_x1 a 0 5k|R2_x1 a 0 {5k*(2*2)}|E1_x1 a 0 a 0 2|R1_x2 a 0 1k|R2_x2 a 0 {1k*(2*(k+1))}|E1_x2 a 0 a 0 {k+1}|.param k=3|");

    // two different models with the same name
    CHECK(flatten("t\nD1 a 0 DX\nX1 a s\nX2 a u\n.model DX D(Is=1)\n.subckt s a\nD1 a 0 DX\n.model DX D(Is=2)\n.ends\n"
                  ".subckt u a\nD1 a 0 DX\n.ends\n.end") ==
          "D1 a 0 DX|D1_x1 a 0 DX_x1|D1_x2 a 0 DX|.model DX D(Is=1)|.model DX_x1 D(Is=2)|");

    // these ones cannot be expanded
    CHECK(flatten("t\nX1 a b foo g=1\nR1 a b 1\n.end") == "X1 a b foo g=1|R1 a b 1|");
    CHECK(flatten("t\nX1 a s\n.subckt s a\nR1 a 0 1\nX2 a s\n.ends\n.end") == "R1_x1 a 0 1|X2_x1 a s|");
    CHECK(flatten("t\nX1 a b s\n.subckt s a\nR1 a 0 1\n.ends\n.end") == "X1 a b s|");

    // the external pins of the first circuit are still there
    CHECK(flatten(".subckt s a b\nX1 a b u\n.ends\n.subckt u c d\nR1 c d 1\n.ends") == "R1_x1 a b 1|a a|b b|");

    // the devices of each group must be inside its frame and the frames must not overlap
    const svCircuitArray copy(arr);
    flatten("t\nV1 a 0 1\nX1 a b s\nX2 b c s\nX3 c d s\nX4 d 0 s\n.subckt s a b\nR1 a m 1\nR2 m b 1\nC1 m 0 1\n.ends\n.end");
    const svCircuit flat = flattenCircuit(arr, 0);
    const auto& groups = flat.getGroups();
    CHECK(groups.size() == 4);
    for (size_t i=0; i<groups.size(); i++)
        for (size_t j=i+1; j<groups.size(); j++)
            CHECK(!flat.getGroupAreas()[i].Intersects(flat.getGroupAreas()[j]));
}

static void testPowerNodes()
{
    for (const char* name : { "vcc", "VCC1", "vdd", "VDDA", "vss", "vee", "vbat", "+v" })
        CHECK(isPowerNode(name));
    for (const char* name : { "vref", "VREF", "in", "out", "vin", "vcm" })
        CHECK(!isPowerNode(name));

    // a reference is connected by wires, a supply isn't
    svCircuitArray arr;
    CHECK(svParserSPICE().parse(arr, "t\nI1 0 vref 1m\nR1 vref 0 1k\nV1 vcc 0 5\nR2 vcc 0 1k\n.end"));
    arr[0].placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    CHECK(checkLayout(arr[0]).empty() && checkLTspice(arr[0]).empty());
    const auto& routes = arr[0].getRoutes();
    CHECK(routes.size() == 1 && routes[0].node == "vref" && !routes[0].edges.empty());
}

static void testLTspiceImport()
{
    // the files available for the imports
    std::map<wxString, wxString> files;
    const svLTspiceLoader loader = [&](const wxString& name, bool library) -> std::optional<wxString> {
        const auto it = files.find((library ? "lib/" : "") + name);
        return it != files.end() ? std::optional(it->second) : std::nullopt;
    };
    const auto convert = [&](const wxString& asc) {
        const auto ret = convertFromLTspice("Version 4\nSHEET 1 880 680\n" + asc, "t", loader);
        return ret ? ret->netlist : "error: " + ret.error();
    };

    // the wires which cross each other are not connected; a wire which ends over another one is
    CHECK(convert("WIRE 0 0 200 0\nWIRE 100 -100 100 100\nFLAG 0 0 a\nFLAG 100 100 b\nSYMBOL res -16 -16 R0\nSYMATTR InstName R1\n"
                  "SYMATTR Value 1k\nSYMBOL res 84 84 R0\nSYMATTR InstName R2\nSYMATTR Value 2k\n") ==
          "* t\nR1 a 1 1k\nR2 b 2 2k\n.end\n");
    CHECK(convert("WIRE 0 0 200 0\nWIRE 100 0 100 100\nFLAG 0 0 a\nSYMBOL res 84 84 R0\nSYMATTR InstName R2\n") == "* t\nR2 a 1 R\n.end\n");

    // rotated and mirrored symbols; the positions were checked with LTspice
    CHECK(convert("FLAG 0 16 a\nFLAG 64 16 b\nSYMBOL cap 0 0 M90\nSYMATTR InstName C1\n") == "* t\nC1 a b C\n.end\n");
    CHECK(convert("FLAG 0 16 a\nFLAG -64 16 b\nSYMBOL cap 0 0 R90\nSYMATTR InstName C1\n") == "* t\nC1 a b C\n.end\n");
    CHECK(convert("FLAG 16 0 a\nFLAG 16 -64 b\nSYMBOL cap 0 0 M180\nSYMATTR InstName C1\n") == "* t\nC1 a b C\n.end\n");
    CHECK(convert("FLAG -64 0 c\nFLAG 0 48 b\nFLAG -64 96 0\nSYMBOL npn 0 0 M0\nSYMATTR InstName U1\nSYMATTR Value X\n") ==
          "* t\nQU1 c b 0 X\n.end\n");

    // the directives, the comments and the attributes
    CHECK(convert("FLAG 0 16 a\nFLAG 0 96 0\nSYMBOL voltage 0 0 R0\nSYMATTR InstName V1\nSYMATTR Value \"\"\nSYMATTR Value2 AC 1\n"
                  "SYMATTR SpiceLine Rser=1\nTEXT 0 0 Left 2 !.ac dec 10 1 1k\\n.param x=1\nTEXT 0 0 Left 2 ;wow!\n") ==
          "* t\nV1 a 0 AC 1 Rser=1\n.ac dec 10 1 1k\n.param x=1\n.end\n");
    CHECK(convert("FLAG 48 0 d\nFLAG 0 80 g\nFLAG 48 96 s\nSYMBOL nmos 0 0 R0\nSYMATTR InstName M1\n") == "* t\nM1 d g s s NMOS\n.end\n");

    // the symbols of the library, those near the schematic and the missing ones
    files["lib/OpAmps/x.asy"] = "SYMATTR Prefix X\nSYMATTR Value x1\nSYMATTR Value2 x2\nSYMATTR SpiceModel x.lib\n"
                                "PIN 0 32 NONE 0\nPINATTR PinName Out\nPINATTR SpiceOrder 2\nPIN 0 0 NONE 0\nPINATTR PinName In+\nPINATTR SpiceOrder 1\n";
    CHECK(convert("FLAG 0 0 i\nFLAG 0 32 o\nSYMBOL OpAmps\\\\x 0 0 R0\nSYMATTR InstName U1\n") == "* t\nXU1 i o x2\n.lib x.lib\n.end\n");
    CHECK(convert("FLAG 0 0 i\nSYMBOL my symbol 0 0 R0\nSYMATTR InstName U1\n") == "* t\n.end\n");
    files["my symbol.asy"] = "SYMATTR Prefix R\nPIN 0 0 NONE 0\nPIN 0 9 NONE 0\n";
    CHECK(convert("FLAG 0 0 i\nSYMBOL my symbol 0 0 R0\nSYMATTR InstName U1\n") == "* t\nRU1 i 1\n.end\n");

    // the special functions have always 8 pins
    files["lib/buf.asy"] = "SYMATTR Prefix A\nSYMATTR SpiceModel BUF\nPIN 0 0 NONE 0\nPINATTR SpiceOrder 1\nPIN 9 0 NONE 0\nPINATTR SpiceOrder 7\n"
                           "PIN 9 9 NONE 0\nPINATTR SpiceOrder 6\n";
    CHECK(convert("FLAG 0 0 i\nFLAG 9 0 o\nSYMBOL buf 0 0 R0\nSYMATTR InstName A1\n") == "* t\nA1 i 0 0 0 0 0 o 0 BUF\n.end\n");

    // the hierarchical schematics, also when they contain themselves
    files["sub.asy"] = "SymbolType BLOCK\nPIN 0 0 NONE 0\nPINATTR PinName p\nPINATTR SpiceOrder 1\n";
    files["sub.asc"] = "Version 4\nSHEET 1 0 0\nFLAG 16 16 p\nFLAG 16 96 0\nSYMBOL res 0 0 R0\nSYMATTR InstName R1\nSYMATTR Value 5\n"
                       "SYMBOL sub 16 16 R0\nSYMATTR InstName X9\n";
    CHECK(convert("FLAG 0 0 i\nSYMBOL sub 0 0 R0\nSYMATTR InstName X1\n") ==
          "* t\nX1 i sub\n.subckt sub p\nR1 p 0 5\nX9 p sub\n.ends\n.end\n");

    // these are not schematics
    CHECK(!convertFromLTspice("", "t", loader) && !convertFromLTspice("V1 a 0 1\nR1 a 0 1\n", "t", loader));

    // the devices keep their positions
    const auto arr = importLTspice("Version 4\nSHEET 1 880 680\nWIRE 0 0 960 0\nFLAG 0 80 0\nFLAG 960 80 0\nSYMBOL res -16 -16 R0\n"
                                   "SYMATTR InstName R1\nSYMBOL res 944 -16 R0\nSYMATTR InstName R2\n", "t", loader);
    CHECK(arr && arr->size() == 1 && (*arr)[0].isPlaced());
    const auto& devices = (*arr)[0].getDevices();
    CHECK(devices.size() == 2 && devices[1]->getGridPosition() == devices[0]->getGridPosition() + wxPoint(10, 0));

    // the output of a mirrored amplifier must remain on the same side
    const auto opAmpLoader = [](const wxString& name, bool) -> std::optional<wxString> {
        if (!name.Lower().Contains("amp1"))
            return std::nullopt;
        wxString asy = "Version 4\nSymbolType CELL\nSYMATTR Prefix X\nSYMATTR Value amp1\n";
        int order = 1;
        for (const char* pin : { "-32 16|In+", "-32 -16|In-", "0 -32|V+", "0 32|V-", "32 0|OUT" })
            asy += "PIN " + wxString(pin).BeforeFirst('|') + " NONE 0\nPINATTR PinName " + wxString(pin).AfterFirst('|') +
                   wxString::Format("\nPINATTR SpiceOrder %d\n", order++);
        return asy;
    };
    for (const auto& [orientation, direction] : { std::pair{"R0", wxPoint(1,0)}, {"R90", wxPoint(0,1)}, {"R180", wxPoint(-1,0)},
                                                  {"R270", wxPoint(0,-1)}, {"M0", wxPoint(-1,0)}, {"M180", wxPoint(1,0)} })
    {
        const auto amp = importLTspice(wxString("Version 4\nSHEET 1 0 0\nSYMBOL amp1 320 320 ") + orientation +
                                       "\nSYMATTR InstName U1\n", "t", opAmpLoader);
        CHECK(amp && (*amp)[0].getDevices().size() == 1);
        const auto* block = amp ? dynamic_cast<const svBlock*>((*amp)[0].getDevices().at(0)) : nullptr;
        CHECK(block && block->isOpAmp() && block->getRelativeGridNodeDirection(4) == direction);
    }

    // unless they are too far
    const auto distant = importLTspice("Version 4\nSHEET 1 0 0\nFLAG 0 0 a\nFLAG 9000000 9000000 a\nSYMBOL res -16 -16 R0\nSYMATTR InstName R1\n"
                                   "SYMBOL res 8999984 8999984 R0\nSYMATTR InstName R2\n", "t", loader);
    CHECK(distant && (*distant)[0].isPlaced() && (*distant)[0].getBoundingBox().width < 100);
}

//! Exports a circuit to LTspice and imports it again: nothing must change.
static wxString checkLTspiceRoundTrip(const svCircuit& ckt)
{
    const auto schematic = convertToLTspice(ckt, "test");
    if (!schematic)
        return schematic.error();
    const auto arr = importLTspice(wxString::FromUTF8(schematic->asc), "t", [&](const wxString& name, bool) -> std::optional<wxString> {
        const auto it = schematic->symbols.find(name.BeforeLast('.').utf8_string());
        return it != schematic->symbols.end() ? std::optional(wxString::FromUTF8(it->second)) : std::nullopt;
    });
    if (!arr)
        return arr.error();
    if (arr->empty())
        return ckt.getDevices().empty() ? "" : "no circuit";

    std::map<wxString, const svBaseDevice*> imported;
    wxPoint offset;
    for (const auto* device : (*arr)[0].getDevices())
        if (device->getSPICEid() != 0)
            imported[device->getReference()] = device;
    bool first = true;
    for (const auto* device : ckt.getDevices())
    {
        if (device->getSPICEid() == 0)
            continue;
        const auto it = imported.find(device->getReference());
        if (it == imported.end())
            return "missing " + device->getReference();
        if (it->second->getNodes() != device->getNodes())
            return "different nodes for " + device->getReference();
        if (it->second->getRotation() != device->getRotation())
            return "different rotation for " + device->getReference();
        if (first)
            offset = it->second->getGridPosition() - device->getGridPosition();
        first = false;
        if (it->second->getGridPosition() != device->getGridPosition() + offset)
            return "different position for " + device->getReference();
    }
    return "";
}

static void testSettings()
{
    for (const char* text : { "+", "-", "A", "Ctrl+,", "Ctrl+Shift+Alt+Home", "F12", "Ctrl++", "Space", "Alt+Left" })
    {
        const auto key = svKey::fromString(text);
        CHECK(key && key->toString() == text);
    }
    CHECK(svKey::fromString("ctrl+g") == (svKey{ 'G', wxMOD_CONTROL }));
    for (const char* text : { "", "Ctrl+", "F99", "Foo", "Ctrl+Foo" })
        CHECK(!svKey::fromString(text));

    const auto fromEvent = [](int code, int modifiers) {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.m_keyCode = code;
        event.SetControlDown(modifiers & wxMOD_CONTROL);
        event.SetShiftDown(modifiers & wxMOD_SHIFT);
        return svKey::fromEvent(event);
    };
    CHECK(fromEvent('=', wxMOD_SHIFT) == *svKey::fromString("+"));
    CHECK(fromEvent(WXK_NUMPAD_SUBTRACT, 0) == *svKey::fromString("-"));
    CHECK(fromEvent(WXK_NUMPAD0, 0) == *svKey::fromString("0"));
    CHECK(fromEvent('O', wxMOD_CONTROL) == *svKey::fromString("Ctrl+O"));
    CHECK(!fromEvent(WXK_SHIFT, wxMOD_SHIFT).isValid());

    // the default keys must be all valid and different
    svSettings settings;
    for (size_t i=0; i<SV_COMMAND_COUNT; i++)
        CHECK(settings.findCommand(settings.keys[i]) == svCommand(i));
    CHECK(!settings.findCommand(svKey()));

    // a key can be used only once
    CHECK(settings.assignKey(svCommand::ZoomIn, settings.getKey(svCommand::PanUp)) == svCommand::PanUp);
    CHECK(!settings.getKey(svCommand::PanUp).isValid());
    CHECK(!settings.assignKey(svCommand::ZoomIn, settings.getKey(svCommand::ZoomIn)));

    settings.wheelZoom = svWheelZoom::Always;
    settings.panModifier = svPanModifier::Alt;
    settings.buttons = svButtonsMode::Fade;
    settings.layout = "a|b=c;d";
    wxStringInputStream empty("");
    wxFileConfig config(empty);
    CHECK(svSettings::load(config) == svSettings());
    settings.save(config);
    CHECK(svSettings::load(config) == settings);
    config.Write("View/PanModifier", 99L);
    config.Write("Keys/ZoomOut", "nonsense");
    CHECK(svSettings::load(config).panModifier == svSettings().panModifier);
    CHECK(svSettings::load(config).getKey(svCommand::ZoomOut) == svSettings().getKey(svCommand::ZoomOut));

    svViewButtons buttons;
    CHECK(!buttons.hitTest(wxPoint(0, 0)));
    buttons.setCommands({ svCommand::ZoomIn, svCommand::ZoomOut });
    buttons.setLayout(wxSize(800, 600), 32);
    const wxRect area = buttons.getArea();
    CHECK(wxRect(0, 0, 800, 600).Contains(area));
    CHECK(buttons.hitTest(area.GetTopLeft() + wxPoint(10, 10)) == svCommand::ZoomIn);
    CHECK(buttons.hitTest(area.GetBottomRight() - wxPoint(10, 10)) == svCommand::ZoomOut);
    CHECK(!buttons.hitTest(wxPoint(400, 300)));
}

static std::string describe(const svCircuit& circuit);

static void testNVS()
{
    svCircuit ckt;
    CHECK(parse("R1 a b 1k\nV1 a 0 5 AC 1\nE1 a 0 VALUE={1}\nJ1 a b 0 NJF\nX1 a b 0 sub\nF1 a b V1 2\nB1 a 0 I=1", ckt));

    std::ostringstream os;
    {
        boost::archive::text_oarchive oa(os);
        svDeviceFactory::registerAllDevicesForSerialization(oa);
        const svCircuit& tosave = ckt;
        oa << tosave;
    }
    const std::string good = os.str();

    svCircuit loaded;
    CHECK(loadNVS(good, loaded));
    CHECK(loaded.getDevices().size() == ckt.getDevices().size());
    CHECK(loaded.getDevices().at(0)->getDescription() == "1k");

    CHECK(loaded.getDevices().at(1)->getDescription() == "5V AC 1");
    CHECK(loaded.getDevices().at(1)->getParameters() == "5 AC 1");

    // the files of the old versions can still be opened, also if they come from Windows
    std::string windows;
    for (const char c : good)
        windows += c == '\n' ? std::string("\r\n") : std::string(1, c);
    for (const std::string& old : { good, windows })
    {
        const auto document = loadDocument(old);
        CHECK(document && document->oldFormat && document->circuits.size() == 1);
        if (document)
            CHECK(describe(document->circuits[0]) == describe(loaded));
    }

    // corrupted files can be refused or not but must not crash
    for (size_t i=0; i<good.size(); i++)
    {
        svCircuit truncated;
        loadNVS(good.substr(0, i), truncated);

        for (char c='0'; c<='9'; c++)
        {
            std::string bad(good);
            bad[i] = c;
            svCircuit corrupted;
            if (loadNVS(bad, corrupted))
                corrupted.updateBoundingBox();
        }
    }
}

//! Returns what can be seen of a circuit.
static std::string describe(const svCircuit& circuit)
{
    std::string ret = circuit.getName() + "\n";
    for (const auto* dev : circuit.getDevices())
    {
        ret += (dev->getReference() + " " + dev->getDescription()).ToStdString();
        for (const svNode& node : dev->getNodes())
            ret += " " + node;
        ret += " [" + dev->getParameters() + "] " + std::to_string(dev->getGridPosition().x) + "," +
               std::to_string(dev->getGridPosition().y) + "," + std::to_string(dev->getRotation()) + "\n";
    }
    for (const auto& group : circuit.getGroups())
        ret += group.name + " " + std::to_string(group.devices.size()) + "\n";
    for (const auto& directive : circuit.getDirectives())
        ret += directive + "\n";
    return ret;
}

static void testDocument()
{
    svDocument document;
    CHECK(svParserSPICE().parse(document.circuits,
        "V1 in 0 5\nX1 in out amp g=2\nX2 out o2 unknown\n.model D1 D\n"
        ".subckt amp a b g=1\n.param r={g*1k}\nR1 a b {r}\nD1 b 0 D1\nE1 b 0 a 0 100k\n.ends"));
    document.missing = addMissingSubcircuits(document.circuits);
    CHECK(document.circuits.size() == 3 && document.missing == 1);
    document.circuits[0].placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    document.flatCircuits[0] = flattenCircuit(document.circuits, 0);
    document.current = 1;
    document.flat = true;
    document.view = svView{ 55.5, wxRealPoint(-3.25, 7) };

    const std::string saved = saveDocument(document);
    const auto loaded = loadDocument(saved);
    CHECK(loaded.has_value() && !loaded->oldFormat);
    if (!loaded)
        return;
    CHECK(loaded->circuits.size() == 3 && loaded->flatCircuits.size() == 1);
    for (size_t i=0; i<loaded->circuits.size() && i<document.circuits.size(); i++)
        CHECK(describe(loaded->circuits[i]) == describe(document.circuits[i]));
    CHECK(loaded->flatCircuits.contains(0) && describe(loaded->flatCircuits.at(0)) == describe(document.flatCircuits.at(0)));
    CHECK(loaded->missing == 1 && loaded->current == 1 && loaded->flat && loaded->view == document.view);
    // the definitions of the subcircuits are needed to expand them again
    CHECK(describe(flattenCircuit(loaded->circuits, 0)) == describe(flattenCircuit(document.circuits, 0)));

    CHECK(!loadDocument(""));
    CHECK(!loadDocument("not a schematic"));
    CHECK(!loadDocument("NetlistViewer document 1"));
    CHECK(!loadDocument("NetlistViewer document 99\n"));

    // the damaged files are refused
    for (size_t i=0; i<saved.size(); i+=7)
    {
        CHECK(!loadDocument(saved.substr(0, i)));
        std::string bad(saved);
        bad[i] = bad[i] == '9' ? '1' : '9';
        CHECK(!loadDocument(bad) || i < saved.find('\n'));     // e.g. a leading zero of the checksum
    }
}

static void testFiles(const wxString& root)
{
    // NOTE: 0 means that the number of devices is not verified
    struct TestFile { const char* file; size_t devices; size_t maxCrossedLabels; };
    static constexpr std::array files =
    {
        TestFile{ "tests/test_misc1.cir", 7, 0 },
        TestFile{ "tests/test_passives.cir", 4, 0 },
        TestFile{ "tests/test_sources.cir", 6, 0 },
        TestFile{ "tests/test_transistors.cir", 5, 0 },
        TestFile{ "examples/AD8099.ckt", 44, 0 },
        TestFile{ "examples/THS4031.ckt", 49, 1 },
        TestFile{ "tests/layout/bridge-rectifier.cir", 0, 0 },
        TestFile{ "tests/layout/common-emitter.cir", 0, 0 },
        TestFile{ "tests/layout/differential-pair.cir", 0, 0 },
        TestFile{ "tests/layout/vcvs-feedback.cir", 0, 0 },
        TestFile{ "tests/layout/subcircuits.cir", 18, 0 }
    };
    for (const auto& [file, devices, maxCrossedLabels] : files)
    {
        svCircuitArray arr;
        const bool ok = svParserSPICE().load(arr, (root + "/" + file).ToStdString());
        if (!ok || arr.empty() || (devices > 0 && arr[0].getDevices().size() != devices))
        {
            g_failures++;
            printf("FAILED: %s: ok=%d, subcircuits=%d, devices=%d\n", file, ok,
                   (int)arr.size(), arr.empty() ? 0 : (int)arr[0].getDevices().size());
            continue;
        }

        for (auto& circuit : arr)
        {
            testLayout(file, circuit);
            if (const wxString error = checkLTspiceRoundTrip(circuit); !error.empty())
            {
                g_failures++;
                printf("FAILED: LTspice round trip of %s: %s\n", file, (const char*)error.utf8_str());
            }
        }
        if (arr.size() > 1)
        {
            const svCircuit flat = flattenCircuit(arr, 0);
            CHECK(flat.getGroups().size() > 0);
            CHECK(checkLayout(flat).empty() && checkLTspice(flat).empty());
            CHECK(countCrossedLabels(flat) == 0);
        }
        if (const size_t crossed = countCrossedLabels(arr[0]); crossed > maxCrossedLabels)
        {
            g_failures++;
            printf("FAILED: %s: there are wires over %d labels\n", file, (int)crossed);
        }
        testDragging(file, arr[0]);
    }
}

int main(int argc, char** argv)
{
    wxInitializer init;
    if (!init.IsOk() || argc != 2)
    {
        printf("Usage: test_parser <path of the NetlistViewer folder>\n");
        return 2;
    }

    svDeviceFactory::registerAllDevices();
    testValues();
    testDevices();
    testBlocks();
    testPlacement();
    testTopLevel();
    testRandomLayouts();
    testNVS();
    testDocument();
    testLTspice();
    testPowerNodes();
    testLTspiceImport();
    testSettings();
    testFlatten();
    testFiles(argv[1]);
    svDeviceFactory::unregisterAllDevices();

    printf(g_failures ? "%d check(s) failed\n" : "All tests passed\n", g_failures);
    return g_failures ? 1 : 0;
}
