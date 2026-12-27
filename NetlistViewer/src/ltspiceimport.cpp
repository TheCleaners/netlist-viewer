/////////////////////////////////////////////////////////////////////////////
// Name:        ltspiceimport.cpp
// Purpose:     Import of the LTspice schematics
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wx.h>
#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <string_view>
#include <vector>

#include "netlist.h"
#include "devices.h"
#include "router.h"
#include "ltspice.h"

namespace
{

constexpr int MAX_DEPTH = 10;       // of the hierarchical schematics

struct SymbolPin
{
    wxPoint pos;
    int order;              //!< The position in the netlist, from 1.
    wxString name;
};

struct Symbol
{
    std::vector<SymbolPin> pins;
    std::map<wxString, wxString> attributes;        //!< By uppercase name.
};

//! The most common symbols, to import the schematics also when LTspice is not installed.
std::optional<Symbol> getStandardSymbol(const wxString& name)
{
    struct Standard
    {
        std::string_view names;     // each one between spaces
        const char* prefix;
        std::vector<wxPoint> pins;
        const char* value = "";
    };
    static const std::array symbols =
    {
        Standard{ " res ", "R", { {16,16}, {16,96} }, "R" },
        Standard{ " res2 ", "R", { {16,0}, {16,64} }, "R" },
        Standard{ " cap polcap ", "C", { {16,0}, {16,64} }, "C" },
        Standard{ " ind ind2 ", "L", { {16,16}, {16,96} }, "L" },
        Standard{ " diode schottky zener led varactor tvsdiode ", "D", { {16,0}, {16,64} }, "D" },
        Standard{ " voltage battery misc/battery ", "V", { {0,16}, {0,96} }, "V" },
        Standard{ " cell misc/cell ", "V", { {0,0}, {0,64} }, "V" },
        Standard{ " current ", "I", { {0,0}, {0,80} }, "I" },
        Standard{ " load ", "I", { {16,0}, {16,64} }, "I" },
        Standard{ " bv ", "B", { {0,16}, {0,96} } },
        Standard{ " bi ", "B", { {0,0}, {0,80} } },
        Standard{ " bi2 ", "B", { {0,80}, {0,0} } },
        Standard{ " npn npn2 npn3 ", "QN", { {64,0}, {0,48}, {64,96} }, "NPN" },
        Standard{ " pnp pnp2 ", "QP", { {64,0}, {0,48}, {64,96} }, "PNP" },
        Standard{ " npn4 ", "QN", { {64,0}, {0,48}, {64,96}, {64,48} }, "NPN" },
        Standard{ " pnp4 ", "QP", { {64,0}, {0,48}, {64,96}, {64,48} }, "PNP" },
        Standard{ " lpnp ", "QP", { {64,0}, {0,48}, {64,96}, {64,48} }, "LPNP" },
        Standard{ " nmos ", "MN", { {48,0}, {0,80}, {48,96} }, "NMOS" },
        Standard{ " pmos ", "MP", { {48,0}, {0,80}, {48,96} }, "PMOS" },
        Standard{ " nmos4 ", "MN", { {48,0}, {0,80}, {48,96}, {48,48} }, "NMOS" },
        Standard{ " pmos4 ", "MP", { {48,0}, {0,80}, {48,96}, {48,48} }, "PMOS" },
        Standard{ " njf ", "JN", { {48,0}, {0,64}, {48,96} }, "NJF" },
        Standard{ " pjf ", "JP", { {48,0}, {0,64}, {48,96} }, "PJF" },
        Standard{ " e ", "E", { {0,16}, {0,96}, {-48,32}, {-48,80} } },
        Standard{ " e2 ", "E", { {0,16}, {0,96}, {-48,80}, {-48,32} } },
        Standard{ " g ", "G", { {0,96}, {0,16}, {-48,32}, {-48,80} } },
        Standard{ " g2 ", "G", { {0,96}, {0,16}, {-48,80}, {-48,32} } },
        Standard{ " f ", "F", { {0,0}, {0,80} } },
        Standard{ " h ", "H", { {0,16}, {0,96} } },
        Standard{ " sw ", "S", { {0,16}, {0,96}, {-48,80}, {-48,32} }, "SW" },
        Standard{ " csw ", "W", { {0,0}, {0,80} }, "CSW" },
        Standard{ " tline ", "T", { {-48,-16}, {-48,16}, {48,-16}, {48,16} }, "Td=50n Z0=50" }
    };

    const std::string key = " " + name.Lower().utf8_string() + " ";
    const auto it = std::ranges::find_if(symbols, [&](const Standard& s) { return s.names.contains(key); });
    if (it == symbols.end())
        return std::nullopt;

    Symbol ret;
    for (const wxPoint& pin : it->pins)
        ret.pins.push_back({ pin, int(ret.pins.size()) + 1, "" });
    ret.attributes["PREFIX"] = it->prefix;
    ret.attributes["VALUE"] = it->value;
    return ret;
}

wxString joinWords(const wxArrayString& words, size_t first)
{
    wxString ret;
    for (size_t i=first; i<words.size(); i++)
        ret += (i > first ? " " : "") + words[i];
    return ret;
}

wxArrayString getLines(const wxString& text)
{
    wxArrayString ret = wxStringTokenize(text, "\r\n", wxTOKEN_STRTOK);
    for (auto& line : ret)
        line.Trim();
    return ret;
}

bool parsePoint(const wxArrayString& words, size_t first, wxPoint& ret)
{
    constexpr int MAX = 10'000'000;     // to avoid the overflows with the corrupted files
    return first + 1 < words.size() && words[first].ToInt(&ret.x) && words[first+1].ToInt(&ret.y) &&
           std::abs(ret.x) <= MAX && std::abs(ret.y) <= MAX;
}

Symbol parseSymbol(const wxString& contents)
{
    Symbol ret;
    for (const auto& line : getLines(contents))
    {
        const wxArrayString words = wxStringTokenize(line, " ", wxTOKEN_STRTOK);
        if (words.empty())
            continue;
        if (wxPoint pos; words[0] == "PIN" && parsePoint(words, 1, pos))
            ret.pins.push_back({ pos, int(ret.pins.size()) + 1, "" });
        else if (words[0] == "PINATTR" && words.size() > 2 && !ret.pins.empty())
        {
            if (int order; words[1] == "SpiceOrder" && words[2].ToInt(&order))
                ret.pins.back().order = order;
            else if (words[1] == "PinName")
                ret.pins.back().name = joinWords(words, 2);
        }
        else if (words[0] == "SYMATTR" && words.size() > 2)
            ret.attributes[words[1].Upper()] = joinWords(words, 2);
    }
    std::ranges::stable_sort(ret.pins, {}, &SymbolPin::order);
    return ret;
}

//! A device of the schematic.
struct Instance
{
    wxString symbol;
    wxPoint pos;
    int rotation = 0;       //!< From 0 to 3.
    bool mirrored = false;
    std::map<wxString, wxString> attributes;

    wxPoint getPoint(wxPoint pt) const
    {
        for (int i=0; i<rotation; i++)
            pt = wxPoint(-pt.y, pt.x);
        if (mirrored)
            pt.x = -pt.x;
        return pos + pt;
    }
};

//! Something with a position on the schematic, which gets connected to the others.
struct Flag
{
    wxPoint pos;
    wxString name;
    bool port = false;
};

struct Schematic
{
    std::vector<svGridEdge> wires;
    std::vector<Flag> flags;
    std::vector<Instance> instances;
    std::deque<wxString> directives;
};

std::optional<Schematic> parseSchematic(const wxString& contents)
{
    Schematic ret;
    bool found = false;
    for (const auto& line : getLines(contents))
    {
        const wxArrayString words = wxStringTokenize(line, " ", wxTOKEN_STRTOK);
        if (words.empty())
            continue;

        wxPoint a, b;
        if (words[0] == "SHEET")
            found = true;
        else if (words[0] == "WIRE" && parsePoint(words, 1, a) && parsePoint(words, 3, b))
            ret.wires.emplace_back(a, b);
        else if (words[0] == "FLAG" && parsePoint(words, 1, a) && words.size() > 3)
            ret.flags.push_back({ a, joinWords(words, 3) });
        else if (words[0] == "IOPIN" && parsePoint(words, 1, a))
        {
            for (Flag& flag : ret.flags)
                flag.port = flag.port || flag.pos == a;
        }
        else if (words[0] == "SYMBOL" && words.size() >= 5 && parsePoint(words, words.size() - 3, a))
        {
            // NOTE: the name can contain some spaces
            Instance instance;
            wxArrayString name(words);
            name.resize(words.size() - 3);
            instance.symbol = joinWords(name, 1);
            while (instance.symbol.Replace("\\", "/") > 0) {}
            while (instance.symbol.Replace("//", "/") > 0) {}
            instance.pos = a;

            const wxString& rotation = words.back();
            long degrees = 0;
            rotation.Mid(1).ToLong(&degrees);
            instance.mirrored = rotation.StartsWith("M");
            instance.rotation = int(degrees/90) % 4;
            ret.instances.push_back(instance);
        }
        else if (words[0] == "SYMATTR" && words.size() > 1 && !ret.instances.empty())
        {
            wxString value = joinWords(words, 2);
            if (value == "\"\"")        // an empty value replaces the default one
                value.clear();
            ret.instances.back().attributes[words[1].Upper()] = value;
        }
        else if (words[0] == "TEXT")
        {
            // the position is followed by the alignment and by the size; the comments begin with ;
            const size_t start = line.find('!');
            if (start == wxString::npos || line.find(';') < start)
                continue;
            wxString text = line.Mid(start + 1);
            text.Replace("\\n", "\n");
            for (const auto& directive : wxStringTokenize(text, "\n", wxTOKEN_STRTOK))
                ret.directives.push_back(directive);
        }
    }
    return found ? std::optional(ret) : std::nullopt;
}

//! Finds what is connected together.
class Connections
{
    std::vector<size_t> m_parent;

public:
    explicit Connections(size_t count) : m_parent(count)
        { std::iota(m_parent.begin(), m_parent.end(), size_t(0)); }

    size_t find(size_t i)
    {
        while (m_parent[i] != i)
            i = m_parent[i] = m_parent[m_parent[i]];
        return i;
    }
    void connect(size_t a, size_t b)
        { m_parent[find(a)] = find(b); }
};

class Importer
{
    const svLTspiceLoader& m_loader;
    svLTspiceImport m_ret;
    std::set<wxString> m_missing, m_libraries;
    std::map<wxString, wxString> m_blocks;      //!< The hierarchical blocks already added.

    std::optional<Symbol> getSymbol(const wxString& name)
    {
        // the symbols near the schematic can replace the standard ones
        if (const auto contents = m_loader(name + ".asy", false))
            return parseSymbol(*contents);
        if (const auto symbol = getStandardSymbol(name))
            return symbol;
        if (const auto contents = m_loader(name + ".asy", true))
            return parseSymbol(*contents);
        return std::nullopt;
    }

    //! Returns the devices, in SPICE syntax; circuit is the name of the subcircuit or an empty string.
    wxString convert(const Schematic& schematic, const wxString& circuit, int depth);

    //! Converts the schematic with the contents of a block; the pins are the given ones.
    void addBlock(const wxString& name, const Schematic& schematic, const Symbol& symbol, int depth);

public:
    explicit Importer(const svLTspiceLoader& loader) : m_loader(loader) {}

    std::expected<svLTspiceImport, wxString> run(const wxString& contents, const wxString& name);
};

void Importer::addBlock(const wxString& name, const Schematic& schematic, const Symbol& symbol, int depth)
{
    wxString pins;
    for (const auto& pin : symbol.pins)
        pins += " " + pin.name;
    m_blocks[name.Lower()] = "";        // now a block which contains itself doesn't loop forever
    const wxString devices = convert(schematic, name, depth);
    m_blocks[name.Lower()] = ".subckt " + name + pins + "\n" + devices + ".ends\n";
}

wxString Importer::convert(const Schematic& schematic, const wxString& circuit, int depth)
{
    struct Device
    {
        const Instance* instance;
        Symbol symbol;
        size_t firstPin;        // in the list of the points
    };
    std::vector<Device> devices;

    // the wires, the flags and the pins
    std::vector<svGridEdge> items(schematic.wires);
    const size_t firstFlag = items.size();
    for (const Flag& flag : schematic.flags)
        items.emplace_back(flag.pos, flag.pos);
    for (const Instance& instance : schematic.instances)
    {
        auto symbol = getSymbol(instance.symbol);
        if (!symbol)
        {
            m_missing.insert(instance.symbol);
            continue;
        }
        if (symbol->pins.empty())
            continue;           // just a drawing
        for (const auto& [name, value] : instance.attributes)
            symbol->attributes[name] = value;
        devices.push_back({ &instance, *symbol, items.size() });
        for (const auto& pin : symbol->pins)
            items.emplace_back(instance.getPoint(pin.pos), instance.getPoint(pin.pos));
    }

    // the wires are connected to what is over them, but not to those which just cross them
    const auto contains = [](const svGridEdge& wire, const wxPoint& pt) {
        const wxPoint a = pt - wire.first, b = wire.second - wire.first;
        return (long long)a.x*b.y == (long long)a.y*b.x &&
               pt.x >= std::min(wire.first.x, wire.second.x) && pt.x <= std::max(wire.first.x, wire.second.x) &&
               pt.y >= std::min(wire.first.y, wire.second.y) && pt.y <= std::max(wire.first.y, wire.second.y);
    };
    Connections connections(items.size());
    for (size_t i=0; i<items.size(); i++)
        for (size_t j=0; j<items.size(); j++)
            if (i != j && (contains(items[j], items[i].first) || contains(items[j], items[i].second)))
                connections.connect(i, j);

    // the flags with the same name are connected as well
    std::map<wxString, size_t> byName;
    for (size_t i=0; i<schematic.flags.size(); i++)
        if (const auto [it, inserted] = byName.try_emplace(schematic.flags[i].name.Lower(), firstFlag + i); !inserted)
            connections.connect(firstFlag + i, it->second);

    std::map<size_t, wxString> names;
    for (const auto& [name, item] : byName)
    {
        // when a net has more names, the ground wins
        wxString& current = names[connections.find(item)];
        if (current.empty() || name == "0")
            current = name;
        current.Replace(" ", "_");
    }
    int next = 1;
    const auto getNode = [&](size_t item) {
        wxString& name = names[connections.find(item)];
        while (name.empty())
            if (const wxString number = wxString::Format("%d", next++); !byName.contains(number))
                name = number;
        return name;
    };

    std::map<size_t, int> sizes;
    for (size_t i=0; i<items.size(); i++)
        sizes[connections.find(i)]++;
    const auto isIsolated = [&](size_t item) { return sizes[connections.find(item)] == 1; };

    auto& pins = m_ret.pins[circuit.Lower()];
    wxString ret;
    for (const auto& [instance, symbol, firstPin] : devices)
    {
        const auto get = [&symbol](const char* name) {
            const auto it = symbol.attributes.find(name);
            return it != symbol.attributes.end() ? it->second : wxString();
        };

        wxString prefix = get("PREFIX").Upper().Left(1), value = get("VALUE"), block;
        if (prefix.empty())
        {
            // the contents of this block are in another schematic
            block = instance->symbol.AfterLast('/');
            block.Replace(" ", "_");
            prefix = "X";
            value = block;
            if (!m_blocks.contains(block.Lower()))
            {
                const auto contents = depth < MAX_DEPTH ? m_loader(instance->symbol + ".asc", false) : std::nullopt;
                const auto inner = contents ? parseSchematic(*contents) : std::nullopt;
                if (!inner)
                {
                    m_missing.insert(instance->symbol);
                    continue;
                }
                addBlock(block, *inner, symbol, depth + 1);
            }
        }

        wxString name = get("INSTNAME");
        name.Replace(" ", "_");
        if (!name.Upper().StartsWith(prefix))
            name = prefix + name;

        // the special functions of LTspice have always 8 pins
        std::deque<wxString> nodes;
        std::vector<std::optional<wxPoint>> positions;
        if (prefix == "A")
        {
            nodes.assign(8, "0");
            positions.resize(8);
        }
        for (size_t i=0; i<symbol.pins.size(); i++)
        {
            size_t idx = i;
            if (prefix == "A")
                idx = std::clamp(symbol.pins[i].order, 1, 8) - 1;
            else
            {
                nodes.emplace_back();
                positions.emplace_back();
            }
            nodes[idx] = prefix == "A" && isIsolated(firstPin + i) ? wxString("0") : getNode(firstPin + i);
            positions[idx] = instance->getPoint(symbol.pins[i].pos);
        }
        if (prefix == "M" && nodes.size() == 3)
            nodes.push_back(nodes[2]);      // the bulk is connected to the source

        // the order of the attributes is the one documented by LTspice
        wxString model = get("SPICEMODEL"), library = get("MODELFILE"), value2 = get("VALUE2");
        if (prefix == "X" && !value.empty() && !value2.empty())
        {
            if (!model.empty())
                library = model;
            model.clear();
            value = value2;
            value2.clear();
        }
        if (!library.empty())
            m_libraries.insert(library);

        ret += name;
        for (const wxString& node : nodes)
            ret += " " + node;
        for (const wxString& text : { model, value, value2, get("SPICELINE"), get("SPICELINE2") })
            if (!text.empty())
                ret += " " + text;
        ret += "\n";
        pins[name.Upper()] = positions;

        if (prefix == "X" && block.empty())
        {
            std::vector<std::string> pinNames;
            for (const auto& pin : symbol.pins)
                pinNames.push_back(pin.name.utf8_string());
            const wxString subcircuit = !model.empty() ? model : value;
            m_ret.pinNames.try_emplace(subcircuit.BeforeFirst(' ').Upper().ToStdString(), pinNames);
        }
    }

    for (const Flag& flag : schematic.flags)
        if (flag.port)
        {
            const wxString node = getNode(firstFlag + (&flag - schematic.flags.data()));
            if (circuit.empty() && !std::ranges::contains(m_ret.ports, node))
                m_ret.ports.push_back(node);
            pins[">" + node.Upper()] = { flag.pos };
        }

    for (const wxString& directive : schematic.directives)
        ret += directive + "\n";
    return ret;
}

std::expected<svLTspiceImport, wxString> Importer::run(const wxString& contents, const wxString& name)
{
    const auto schematic = parseSchematic(contents);
    if (!schematic)
        return std::unexpected("This is not a LTspice schematic");

    // NOTE: .end is needed because the subcircuits could be interpreted as a library
    m_ret.netlist = "* " + name + "\n" + convert(*schematic, "", 0);
    for (const auto& block : m_blocks | std::views::values)
        m_ret.netlist += block;
    for (const wxString& library : m_libraries)
        m_ret.netlist += ".lib " + library + "\n";
    m_ret.netlist += ".end\n";
    m_ret.netlist.Replace(wxUniChar(0xB5), "u");
    m_ret.netlist.Replace(wxUniChar(0x3BC), "u");
    m_ret.missing.assign(m_missing.begin(), m_missing.end());
    return m_ret;
}

//! Reads a file saved by any version of LTspice.
std::optional<wxString> readFile(const wxString& path)
{
    if (!wxFileName::FileExists(path))
        return std::nullopt;
    wxFFile file(path, "rb");
    if (!file.IsOpened())
        return std::nullopt;
    std::string bytes(size_t(file.Length()), '\0');
    if (file.Read(bytes.data(), bytes.size()) != bytes.size())
        return std::nullopt;

    if (bytes.size() >= 2 && (bytes.starts_with("\xFF\xFE") || bytes[1] == '\0'))
    {
        const size_t start = bytes.starts_with("\xFF\xFE") ? 2 : 0;
        return wxString(bytes.data() + start, wxMBConvUTF16LE(), (bytes.size() - start)/2*2);
    }
    if (bytes.starts_with("\xEF\xBB\xBF"))
        bytes.erase(0, 3);
    if (const wxString text = wxString::FromUTF8(bytes.data(), bytes.size()); !text.empty() || bytes.empty())
        return text;
    return wxString(bytes.data(), wxConvISO8859_1, bytes.size());
}

//! Returns the folders with the symbols of LTspice, starting from the most recent version.
const std::deque<wxString>& getLibraryFolders()
{
    static const std::deque<wxString> folders = [] {
        std::deque<wxString> candidates;
        const auto addUser = [&](const wxString& home) {
            candidates.push_back(home + "/AppData/Local/LTspice/lib/sym");
            candidates.push_back(home + "/Documents/LTspiceXVII/lib/sym");
            candidates.push_back(home + "/My Documents/LTspiceXVII/lib/sym");
        };
        const auto addDrive = [&](const wxString& drive) {
            for (const char* folder : { "/Program Files/LTC/LTspiceXVII", "/Program Files (x86)/LTC/LTspiceXVII",
                                        "/Program Files (x86)/LTC/LTspiceIV", "/Program Files/LTC/LTspiceIV" })
                candidates.push_back(drive + folder + "/lib/sym");
        };
        const wxString home = wxGetHomeDir();
        addUser(home);
        candidates.push_back(home + "/Library/Application Support/LTspice/lib/sym");
#ifdef __WINDOWS__
        addDrive("C:");
#else
        // LTspice can be used with Wine
        wxString prefix;
        if (!wxGetEnv("WINEPREFIX", &prefix) || prefix.empty())
            prefix = home + "/.wine";
        if (const wxString users = prefix + "/drive_c/users"; wxDir::Exists(users))
        {
            wxDir dir(users);
            wxString user;
            for (bool ok = dir.GetFirst(&user, "", wxDIR_DIRS); ok; ok = dir.GetNext(&user))
                addUser(users + "/" + user);
        }
        addDrive(prefix + "/drive_c");
#endif
        std::erase_if(candidates, [](const wxString& folder) { return !wxDir::Exists(folder); });
        return candidates;
    }();
    return folders;
}

//! Finds a file ignoring the case, like Windows does; the name can contain some folders.
std::optional<wxString> findFile(const wxString& folder, const wxString& name)
{
    wxString path = folder;
    for (const auto& part : wxStringTokenize(name, "/", wxTOKEN_STRTOK))
    {
        if (part == "..")
            return std::nullopt;
        if (!wxDir::Exists(path))
            return std::nullopt;
        if (wxFileName::Exists(path + "/" + part))
        {
            path += "/" + part;
            continue;
        }
        wxDir dir(path);
        wxString entry;
        bool ok = dir.IsOpened() && dir.GetFirst(&entry);
        while (ok && !entry.IsSameAs(part, false))
            ok = dir.GetNext(&entry);
        if (!ok)
            return std::nullopt;
        path += "/" + entry;
    }
    return path;
}

//! Finds a symbol in any folder of the library, because some of them were moved by the last versions.
std::optional<wxString> findSymbol(const wxString& folder, const wxString& name)
{
    if (const auto path = findFile(folder, name))
        return path;

    static std::map<wxString, std::map<wxString, wxString>> indexes;
    const auto [it, inserted] = indexes.try_emplace(folder);
    if (inserted)
    {
        wxArrayString files;
        wxDir::GetAllFiles(folder, &files, "", wxDIR_FILES | wxDIR_DIRS);
        for (const auto& file : files)
            it->second.try_emplace(wxFileName(file).GetFullName().Lower(), file);
    }
    const auto found = it->second.find(name.AfterLast('/').Lower());
    return found != it->second.end() ? std::optional(found->second) : std::nullopt;
}

} // namespace

std::expected<svLTspiceImport, wxString> convertFromLTspice(const wxString& contents, const wxString& name,
                                                            const svLTspiceLoader& loader)
{
    return Importer(loader).run(contents, name);
}

std::expected<svCircuitArray, wxString> importLTspice(const wxString& contents, const wxString& name,
                                                      const svLTspiceLoader& loader)
{
    const auto schematic = convertFromLTspice(contents, name, loader);
    if (!schematic)
        return std::unexpected(schematic.error());

    svCircuitArray ret;
    if (!svParserSPICE().parse(ret, schematic->netlist, name))
        return std::unexpected("Some devices of this schematic are not supported");
    for (svCircuit& circuit : ret)
    {
        // the main circuit is the first one
        const bool main = &circuit == ret.data();
        const auto pins = schematic->pins.find(main ? wxString() : wxString(circuit.getName()).Lower());
        if (pins == schematic->pins.end())
            continue;       // it's defined by a directive

        svSubcircuitMap names;
        for (const auto& [subcircuit, pinNames] : schematic->pinNames)
            if (findCircuit(ret, wxString(subcircuit)) == wxNOT_FOUND)
                names[subcircuit] = pinNames;
        circuit.setSubcircuits(names);
        if (main)
            for (const wxString& port : schematic->ports)
                circuit.addExternalNode(port.ToStdString());

        std::vector<std::vector<std::optional<wxPoint>>> positions;
        for (const auto* device : circuit.getDevices())
        {
            const wxString key = device->getSPICEid() == 0 ? ">" + wxString(device->getNode(0)).Upper()
                                                           : device->getReference().Upper();
            const auto it = pins->second.find(key);
            positions.push_back(it != pins->second.end() ? it->second : std::vector<std::optional<wxPoint>>());
        }
        circuit.placeDevicesLike(positions);
    }

    if (!schematic->missing.empty())
    {
        wxString missing;
        for (const wxString& symbol : schematic->missing)
            missing += "\n  " + symbol;
        wxLogWarning("These symbols were not found, thus their devices are missing from the schematic. Copy "
                     "their .asy files next to it, or install LTspice:%s", missing);
    }
    return ret;
}

std::expected<svCircuitArray, wxString> loadLTspice(const wxString& filename)
{
    const auto contents = readFile(filename);
    if (!contents)
        return std::unexpected("Cannot read the file '" + filename + "'");

    const wxFileName path(filename);
    const wxString folder = path.GetPath().empty() ? wxString(".") : path.GetPath();
    return importLTspice(*contents, path.GetName(), [&](const wxString& name, bool library) -> std::optional<wxString> {
        if (!library)
        {
            const auto file = findFile(folder, name);
            return file ? readFile(*file) : std::nullopt;
        }
        for (const wxString& symbols : getLibraryFolders())
            if (const auto file = findSymbol(symbols, name))
                return readFile(*file);
        return std::nullopt;
    });
}
