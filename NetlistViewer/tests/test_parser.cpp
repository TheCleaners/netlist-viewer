/*
    Tests for the SPICE parser and the NVS format; they do not need a display.
    Usage: test_parser <path of the folder containing "tests" and "examples">
*/

#include <wx/wx.h>
#include <math.h>
#include <stdio.h>
#include <sstream>

#include "netlist.h"
#include "devices.h"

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
    CHECK(dev != NULL);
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
    for (size_t i=0; i<WXSIZEOF(good); i++)
    {
        double v;
        const bool ok = svString(wxString::FromUTF8(good[i].str)).getValue(&v);
        if (!ok || fabs(v - good[i].value) > 1e-9*fabs(good[i].value))
        {
            g_failures++;
            printf("FAILED: '%s' parsed as %g (ok=%d)\n", good[i].str, v, ok);
        }
    }

    static const char* bad[] = { "", "-", ".", "Ct", "DC=4V", "IC=2", "1N4148", "2N2222", "1k5", "{r}", "e3" };
    for (size_t i=0; i<WXSIZEOF(bad); i++)
    {
        double v;
        if (svString(bad[i]).getValue(&v))
        {
            g_failures++;
            printf("FAILED: '%s' accepted as value %g\n", bad[i], v);
        }
    }

    CHECK(svString::formatValue(4990) == "4.99 k");
    CHECK(svString::formatValue(1000) == "1 k");
    CHECK(svString::formatValue(1e6) == "1 M");
    CHECK(svString::formatValue(1e-6) == "1 u");
    CHECK(svString::formatValue(1e-3) == "1 m");
    CHECK(svString::formatValue(2.6e-12) == "2.6 p");
    CHECK(svString::formatValue(-0.5) == "-500 m");
    CHECK(svString::formatValue(375) == "375");
    CHECK(svString::formatValue(999.99) == "1 k");
    CHECK(svString::formatValue(1e30) == "1e30");
}

static void testDevices()
{
    CHECK(desc("R1 a b 1Meg") == "1 M");
    CHECK(desc("R1 a b 1k TC=0.01") == "1 k");
    CHECK(desc("R1 a b R=1k") == "1 k");
    CHECK(desc("R1 a b RMOD 1k") == "1 k");
    CHECK(desc("R1 a b {Rload}") == "{Rload}");
    CHECK(desc("R1 a b") == "R1");
    CHECK(desc("C1 a b 1p IC=2") == "1 p");
    CHECK(desc("D1 a b 1N4148") == "1N4148");
    CHECK(desc("D1 a b DMOD 2") == "DMOD");
    CHECK(desc("R1\ta\tb\t1k") == "1 k");
    CHECK(desc("R1 a b\n+1k") == "1 k");
    CHECK(desc("R1 a b 1k ; load") == "1 k");

    // everything after the DC value is ignored but must be accepted
    CHECK(desc("V1 a b DC 1.3e-3") == "1");
    CHECK(desc("V1 a b DC = 4V AC 1 0") == "1");
    CHECK(desc("V1 a b SIN(0 1 1k)") == "1");
    CHECK(desc("E1 a 0 c d 2") == "1");
    CHECK(desc("E1 a 0 c d {gain}") == "1");
    CHECK(desc("E1 a 0 POLY(1) 3 0 0 500") == "1");
    CHECK(desc("G1 a 0 VALUE = { V(3)*V(5,6)*100 }") == "1");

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
    CHECK(!svParserSPICE().parse(arr, ".SUBCKT x a b\nR1 a b 1k"));
}

static void testPlacement()
{
    svCircuit ckt;
    CHECK(parse("Q1 a a b NPN\nR1 a b 1k", ckt));
    CHECK(ckt.getDeviceNodesConnectedTo("a").size() == 4);      // Q1 (twice), R1 and the external pin

    // the external pins must be in a row above all other devices
    ckt.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    int pins = 0;
    for (size_t i=0; i<ckt.getDevices().size(); i++)
        if (dynamic_cast<svExternalPin*>(ckt.getDevices()[i]))
        {
            pins++;
            CHECK(ckt.getDevices()[i]->getGridPosition().y < ckt.getDevices()[0]->getGridPosition().y);
        }
    CHECK(pins == 2);

    // parameters are not nodes
    svCircuitArray arr;
    CHECK(svParserSPICE().parse(arr, ".SUBCKT x a b PARAMS: g=1\nR1 a b 1k\n.ENDS"));
    CHECK(arr.size() == 1 && arr[0].getDevices().size() == 3);

    // hit test when the graphics are not initialized
    CHECK(parse("J1 a b 0 NJF", ckt));
    ckt.hitTest(wxPoint(0,0), 40, 8);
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

static void testNVS()
{
    svCircuit ckt;
    CHECK(parse("R1 a b 1k\nV1 a 0\nE1 a 0 VALUE={1}\nJ1 a b 0 NJF", ckt));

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
    CHECK(loaded.getDevices().at(0)->getDescription() == "1 k");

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

static void testFiles(const wxString& root)
{
    static const struct { const char* file; size_t devices; } files[] =
    {
        { "tests/test_misc1.cir", 7 },
        { "tests/test_passives.cir", 4 },
        { "tests/test_sources.cir", 4 },
        { "tests/test_transistors.cir", 5 },
        { "examples/AD8099.ckt", 44 },
        { "examples/THS4031.ckt", 49 }
    };
    for (size_t i=0; i<WXSIZEOF(files); i++)
    {
        svCircuitArray arr;
        const bool ok = svParserSPICE().load(arr, (root + "/" + files[i].file).ToStdString());
        if (!ok || arr.size() != 1 || arr[0].getDevices().size() != files[i].devices)
        {
            g_failures++;
            printf("FAILED: %s: ok=%d, subcircuits=%d, devices=%d\n", files[i].file, ok,
                   (int)arr.size(), arr.empty() ? 0 : (int)arr[0].getDevices().size());
        }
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
    testPlacement();
    testNVS();
    testFiles(argv[1]);
    svDeviceFactory::unregisterAllDevices();

    printf(g_failures ? "%d check(s) failed\n" : "All tests passed\n", g_failures);
    return g_failures ? 1 : 0;
}
