/////////////////////////////////////////////////////////////////////////////
// Name:        flatten.cpp
// Purpose:     Expansion of the subcircuits
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wx.h>
#include <wx/tokenzr.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string_view>
#include <vector>

#include "netlist.h"
#include "devices.h"
#include "router.h"
#include "flatten.h"

namespace
{

//! The free space around the frames, where the wires can pass.
constexpr int GAP = 5;

using Names = std::map<wxString, wxString>;

bool isWordChar(wxUniChar c)
    { return wxIsalnum(c) || c == '_' || c == '$'; }

//! What the names mean inside an instance of a subcircuit.
struct Scope
{
    wxString suffix;            //!< Empty for the root.
    Names nodes;                //!< By lowercase name.
    Names devices, params, models;      //!< By uppercase name.
};

class Flattener
{
    const svCircuitArray& m_circuits;
    std::map<size_t, svCircuit> m_placed;
    std::set<wxString> m_usedNodes, m_usedDevices, m_globalNodes;
    Names m_models;             //!< The definitions of the models, by uppercase name.

    // the result
    struct Item
    {
        wxPoint pos;
        svRotation rotation;
        std::vector<std::pair<wxString, wxPoint>> terminals = {};   // only those connected by wires
    };
    wxArrayString m_lines;      //!< The devices, in SPICE syntax.
    std::vector<Item> m_items;  //!< One for each line.
    std::vector<std::pair<svNode, Item>> m_pins;
    std::vector<svDeviceGroup> m_groups;
    std::vector<std::string> m_directives;

    const svCircuit& getPlacedCircuit(size_t idx);

    static wxString getUniqueName(std::set<wxString>& used, const wxString& name, const Scope& scope, bool upper);
    wxString getNode(const wxString& name, Scope& scope);
    wxString getDevice(const wxString& name, Scope& scope);

    //! Converts a list like "a", "a,b" or "(a,b)".
    wxString convertNodes(const wxString& token, Scope& scope);

    //! Replaces the parameters inside the expressions (or everywhere) and the names inside V() and I().
    wxString convertExpression(const wxString& text, Scope& scope, bool everywhere);
    wxString convertParameters(const svBaseDevice& device, Scope& scope);

    void addDirectives(const std::vector<std::string>& directives, Scope& scope);
    Scope createScope(const svBlock& instance, const svCircuit& circuit, Scope& parent);

    //! Chooses the positions of some subcircuits, already added at any position, so that the wires
    //! are short. The first area is the one of the other devices, which can be empty.
    struct Block { size_t firstItem, lastItem; wxRect area; };
    wxRect placeBlocks(std::vector<Block> blocks, wxRect area, size_t firstItem);

    //! Adds the contents of a circuit and returns their area.
    wxRect addCircuit(size_t idx, Scope& scope, std::vector<size_t>& path);

public:
    explicit Flattener(const svCircuitArray& circuits) : m_circuits(circuits) {}

    svCircuit run(size_t root);
};

const svCircuit& Flattener::getPlacedCircuit(size_t idx)
{
    const auto [it, inserted] = m_placed.try_emplace(idx);
    if (inserted)
    {
        it->second = m_circuits[idx];
        if (!it->second.isPlaced())
            it->second.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    }
    return it->second;
}

wxString Flattener::getUniqueName(std::set<wxString>& used, const wxString& name, const Scope& scope, bool upper)
{
    wxString ret = name + scope.suffix;
    while (!used.insert(upper ? ret.Upper() : ret.Lower()).second)
        ret += "_";
    return ret;
}

wxString Flattener::getNode(const wxString& name, Scope& scope)
{
    const wxString key = name.Lower();
    if (scope.suffix.empty() || key == svGroundNode || key == "gnd" || key.StartsWith("$g_") || m_globalNodes.contains(key))
        return name;
    const auto [it, inserted] = scope.nodes.try_emplace(key);
    if (inserted)
        it->second = getUniqueName(m_usedNodes, key, scope, false);
    return it->second;
}

wxString Flattener::getDevice(const wxString& name, Scope& scope)
{
    if (scope.suffix.empty())
        return name;
    const auto [it, inserted] = scope.devices.try_emplace(name.Upper());
    if (inserted)
        it->second = getUniqueName(m_usedDevices, name, scope, true);
    return it->second;
}

wxString Flattener::convertNodes(const wxString& token, Scope& scope)
{
    wxString ret, word;
    for (size_t i=0; i<=token.size(); i++)
    {
        const bool separator = i == token.size() || token[i] == '(' || token[i] == ')' || token[i] == ',';
        if (!separator)
        {
            word += token[i];
            continue;
        }
        if (!word.empty())
            ret += getNode(word, scope);
        word.clear();
        if (i < token.size())
            ret += token[i];
    }
    return ret;
}

wxString Flattener::convertExpression(const wxString& text, Scope& scope, bool everywhere)
{
    double temp;
    wxString ret;
    int depth = 0;
    bool quoted = false;
    for (size_t i=0; i<text.size(); )
    {
        const wxUniChar c = text[i];
        if (c == '{')
            depth++;
        else if (c == '}')
            depth--;
        else if (c == '\'')
            quoted = !quoted;

        if (!isWordChar(c))
        {
            ret += c;
            i++;
            continue;
        }

        size_t end = i;
        while (end < text.size() && isWordChar(text[end]))
            end++;
        const wxString word = text.Mid(i, end - i);
        const bool function = end < text.size() && text[end] == '(';
        const size_t close = function ? text.find(')', end) : wxString::npos;
        i = end;

        if (close != wxString::npos && word.IsSameAs("V", false))
        {
            ret += word + convertNodes(text.Mid(end, close - end + 1), scope);
            i = close + 1;
        }
        else if (close != wxString::npos && word.IsSameAs("I", false))
        {
            ret += word + "(" + getDevice(text.Mid(end + 1, close - end - 1).Strip(wxString::both), scope) + ")";
            i = close + 1;
        }
        else if (const auto it = scope.params.find(word.Upper());
                 it != scope.params.end() && !function && (everywhere || depth > 0 || quoted))
            ret += svString(it->second).getValue(&temp) ? it->second : "(" + it->second + ")";
        else
            ret += word;
    }

    // "{10k}" is just a value
    if (ret.StartsWith("{") && ret.EndsWith("}") && svString(ret.Mid(1, ret.size()-2)).getValue(&temp))
        ret = ret.Mid(1, ret.size()-2);
    return ret;
}

wxString Flattener::convertParameters(const svBaseDevice& device, Scope& scope)
{
    const wxString text(device.getParameters());
    if (scope.suffix.empty())
        return text;

    const char id = device.getSPICEid();
    if (id == 'B')
        return convertExpression(text, scope, true);

    // the first properties of some devices are other nodes or devices
    wxArrayString tokens = wxStringTokenize(text, " ", wxTOKEN_STRTOK);
    size_t names = 0, first = 0;
    // NOTE: the operational amplifiers have all their nodes in the usual list
    const bool nodes = (id == 'E' || id == 'G') && device.getNodesCount() == 2, devices = id == 'F' || id == 'H' || id == 'W';
    if ((nodes || devices) && !tokens.empty())
    {
        if (!svSource::isExpression(tokens[0]))
            names = nodes ? 2 : 1;
        else if (long dimension; tokens[0].Upper().StartsWith("POLY") &&
                                 tokens[0].AfterFirst('(').BeforeFirst(')').ToLong(&dimension) && dimension > 0)
        {
            first = 1;
            names = size_t(dimension) * (nodes ? 2 : 1);
        }
    }
    else if (const auto* transistor = dynamic_cast<const svTransistorDevice*>(&device); transistor && transistor->hasExtraNode())
        names = 1;

    wxString ret;
    size_t converted = 0;
    for (size_t i=0; i<tokens.size(); i++)
    {
        wxString token = tokens[i];
        if (i >= first && converted < names)
        {
            token = devices ? getDevice(token, scope) : convertNodes(token, scope);
            converted += 1 + tokens[i].Freq(',');       // e.g. "(a,b)"
        }
        else if (const auto model = scope.models.find(token.Upper()); model != scope.models.end())
            token = model->second;
        else if (const auto param = scope.params.find(token.AfterLast('=').Upper());
                 param != scope.params.end() && std::string_view("RCLVIEFGH").contains(id))
        {
            // some simulators don't require the braces
            double temp;
            const wxString value = svString(param->second).getValue(&temp) ? param->second : "{" + param->second + "}";
            token = token.Contains("=") ? token.BeforeLast('=') + "=" + value : value;
        }
        ret += (ret.empty() ? "" : " ") + token;
    }

    // NOTE: the expressions can contain spaces
    return convertExpression(ret, scope, false);
}

void Flattener::addDirectives(const std::vector<std::string>& directives, Scope& scope)
{
    for (const wxString line : directives)
    {
        const wxString statement = line.BeforeFirst(' ').Upper();
        wxString converted = scope.suffix.empty() ? line : convertExpression(line, scope, false);

        if (statement == ".PARAM" || statement == ".PARAMS")
        {
            if (!scope.suffix.empty())
                continue;       // already replaced by their values
        }
        else if (statement == ".MODEL")
        {
            const wxString name = converted.AfterFirst(' ').BeforeFirst(' ').BeforeFirst('(');
            const auto [it, inserted] = m_models.try_emplace(name.Upper(), converted);
            if (!inserted && it->second == converted)
                continue;
            if (!inserted)
            {
                // a subcircuit has its own version of this model
                const wxString unique = name + scope.suffix;
                scope.models[name.Upper()] = unique;
                converted = line.BeforeFirst(' ') + " " + unique + converted.Mid(converted.find(name) + name.size());
                if (!m_models.try_emplace(unique.Upper(), converted).second)
                    continue;
            }
        }
        else if (statement.StartsWith("K") && !scope.suffix.empty())
        {
            const wxArrayString tokens = wxStringTokenize(converted, " ", wxTOKEN_STRTOK);
            converted.clear();
            for (size_t i=0; i<tokens.size(); i++)
                converted += (i > 0 ? " " : "") +
                             (i == 0 || tokens[i].Upper().StartsWith("L") ? getDevice(tokens[i], scope) : tokens[i]);
        }

        if (std::string text = converted.ToStdString(); !std::ranges::contains(m_directives, text))
            m_directives.push_back(std::move(text));
    }
}

Scope Flattener::createScope(const svBlock& instance, const svCircuit& circuit, Scope& parent)
{
    Scope ret;
    ret.suffix = "_" + getDevice(instance.getReference(), parent).Lower();

    // connect the pins
    size_t pin = 0;
    for (const auto* device : circuit.getDevices())
        if (device->getSPICEid() == 0 && pin < instance.getNodesCount())
            ret.nodes[wxString(device->getNode(0)).Lower()] = getNode(instance.getNode(pin++), parent);

    // the parameters of the instance have the precedence over the default ones
    const auto split = [](const wxString& text) {
        std::vector<std::pair<wxString, wxString>> params;
        for (const auto& token : wxStringTokenize(text, " ", wxTOKEN_STRTOK))
            if (token.Contains("="))
                params.emplace_back(token.BeforeFirst('=').Upper(), token.AfterFirst('='));
            else if (!params.empty())
                params.back().second += " " + token;    // e.g. "{a + b}"
        return params;
    };
    const auto getValue = [this](const wxString& text, Scope& scope) {
        wxString value = convertExpression(text, scope, true);
        if (value.size() > 2 && ((value.StartsWith("{") && value.EndsWith("}")) ||
                                 (value.StartsWith("'") && value.EndsWith("'"))))
            value = value.Mid(1, value.size()-2);
        return value;
    };

    std::set<wxString> assigned;
    for (const auto& [name, value] : split(wxString(instance.getParameters()).AfterFirst(' ')))
    {
        ret.params[name] = getValue(value, parent);
        assigned.insert(name);
    }
    for (const auto& [name, value] : split(circuit.getDefinition().parameters))
        if (!assigned.contains(name))
            ret.params[name] = getValue(value, ret);
    for (const wxString line : circuit.getDefinition().directives)
        if (line.Upper().StartsWith(".PARAM"))
            for (const auto& [name, value] : split(line.AfterFirst(' ')))
                ret.params[name] = getValue(value, ret);
    return ret;
}

wxRect Flattener::addCircuit(size_t idx, Scope& scope, std::vector<size_t>& path)
{
    path.push_back(idx);
    const size_t firstOwnItem = m_items.size();
    const svCircuit& circuit = getPlacedCircuit(idx);

    struct Child { const svBlock* instance; size_t circuit; };
    std::vector<Child> children;
    bool empty = true;
    for (const auto* device : circuit.getDevices())
    {
        const Item item = { device->getGridPosition(), device->getRotation() };
        if (device->getSPICEid() == 0)
        {
            // the pins of the subcircuits are replaced by the wires
            if (scope.suffix.empty())
            {
                m_pins.emplace_back(device->getNode(0), item);
                empty = false;
            }
            continue;
        }

        if (const auto* block = dynamic_cast<const svBlock*>(device); block && !block->getSubcircuitName().empty())
        {
            const int child = findCircuit(m_circuits, block->getSubcircuitName());
            const auto isPin = [](const svBaseDevice* other) { return other->getSPICEid() == 0; };
            if (child != wxNOT_FOUND && !std::ranges::contains(path, size_t(child)) &&
                !std::ranges::all_of(m_circuits[child].getDevices(), isPin) &&
                std::cmp_equal(std::ranges::count_if(m_circuits[child].getDevices(), isPin), block->getNodesCount()))
            {
                children.push_back({ block, size_t(child) });
                continue;
            }
        }

        wxString line = getDevice(device->getReference(), scope);
        Item& added = m_items.emplace_back(item);
        for (unsigned int i=0; i<device->getNodesCount(); i++)
        {
            const wxString node = getNode(device->getNode(i), scope);
            line += " " + node;
            if (const svNode name = node.Lower().ToStdString(); name != svGroundNode && !isPowerNode(name))
                added.terminals.emplace_back(node.Lower(), item.pos + device->getRelativeGridNodePosition(i));
        }
        line += " " + convertParameters(*device, scope);
        m_lines.push_back(line.Trim());
        empty = false;
    }

    wxRect area;
    if (!empty)
    {
        const wxRect2DDouble drawn = circuit.getDrawnArea();
        area = wxRect(wxPoint(std::floor(drawn.GetLeft()), std::floor(drawn.GetTop())),
                      wxPoint(std::ceil(drawn.GetRight()), std::ceil(drawn.GetBottom())));
    }

    std::vector<Block> blocks;
    for (const Child& child : children)
    {
        const svCircuit& contents = getPlacedCircuit(child.circuit);
        Scope inner = createScope(*child.instance, contents, scope);
        addDirectives(contents.getDefinition().directives, inner);

        const size_t firstItem = m_items.size(), group = m_groups.size();
        m_groups.push_back({ (getDevice(child.instance->getReference(), scope) + ": " +
                              child.instance->getSubcircuitName()).ToStdString(), {} });
        wxRect innerArea = addCircuit(child.circuit, inner, path);
        innerArea.Inflate(1);       // the frame
        blocks.push_back({ firstItem, m_items.size(), innerArea });
        for (size_t i=firstItem; i<m_items.size(); i++)
            m_groups[group].devices.push_back(i);
    }
    path.pop_back();
    return placeBlocks(std::move(blocks), area, firstOwnItem);
}

wxRect Flattener::placeBlocks(std::vector<Block> blocks, wxRect area, size_t firstItem)
{
    // the terminals already placed, for each node
    std::map<wxString, std::vector<wxPoint>> placed;
    const auto addTerminals = [&](size_t first, size_t last) {
        for (size_t i=first; i<last; i++)
            for (const auto& [node, pos] : m_items[i].terminals)
                placed[node].push_back(pos);
    };
    addTerminals(firstItem, blocks.empty() ? m_items.size() : blocks.front().firstItem);

    constexpr double COST_LEFT = 15;            // the schematics are read from left to right
    constexpr size_t MAX_NEIGHBOURS = 20;       // to be fast also when there are a lot of blocks
    std::vector<wxRect> areas;
    if (!area.IsEmpty())
        areas.push_back(area);
    while (!blocks.empty())
    {
        // start from the block with more connections to the others
        const auto countConnections = [&](const Block& block) {
            std::set<wxString> nodes;
            for (size_t i=block.firstItem; i<block.lastItem; i++)
                for (const auto& [node, pos] : m_items[i].terminals)
                    if (placed.contains(node))
                        nodes.insert(node);
            return nodes.size();
        };
        const auto next = std::ranges::max_element(blocks, {}, countConnections);
        const Block block = *next;
        blocks.erase(next);

        std::map<wxString, std::vector<wxPoint>> shared;    // the terminals of this block
        for (size_t i=block.firstItem; i<block.lastItem; i++)
            for (const auto& [node, pos] : m_items[i].terminals)
                if (placed.contains(node))
                    shared[node].push_back(pos - block.area.GetTopLeft());

        const wxSize size = block.area.GetSize();
        wxPoint best(0, 0);
        double bestCost = INFINITY;
        const auto tryPosition = [&](const wxPoint& pos) {
            const wxRect candidate(pos, size);
            if (std::ranges::any_of(areas, [&](const wxRect& other) { return other.Intersects(wxRect(candidate).Inflate(GAP - 1)); }))
                return;

            // prefer the compact schematics, a bit larger than tall
            const wxRect total = area.IsEmpty() ? candidate : wxRect(area).Union(candidate);   // NOTE: Union() changes its object
            double cost = std::max(total.width/1.6, double(total.height)) + 0.1*(total.width + total.height);
            if (!area.IsEmpty() && pos.x < area.x)
                cost += COST_LEFT;
            for (const auto& [node, terminals] : shared)
            {
                int distance = INT_MAX;
                for (const wxPoint& a : terminals)
                    for (const wxPoint& b : placed[node])
                        distance = std::min(distance, std::abs(pos.x + a.x - b.x) + std::abs(pos.y + a.y - b.y));
                cost += distance;
            }
            if (cost < bestCost)
            {
                bestCost = cost;
                best = pos;
            }
        };

        // try to put it near each of the other ones, possibly with a straight wire
        if (areas.empty())
            tryPosition(wxPoint(0, 0));
        std::set<int> alignedX, alignedY;
        for (const auto& [node, terminals] : shared)
        {
            const wxPoint& last = placed[node].back();
            for (const wxPoint& pt : { terminals.front(), terminals.back() })
            {
                alignedX.insert({ last.x - pt.x, placed[node].front().x - pt.x });
                alignedY.insert({ last.y - pt.y, placed[node].front().y - pt.y });
            }
        }
        for (size_t i=0; i<areas.size(); i++)
        {
            if (i > 0 && i + MAX_NEIGHBOURS < areas.size())
                continue;
            const wxRect& other = areas[i];
            std::set<int> xs(alignedX), ys(alignedY);
            xs.insert({ other.x, other.x + (other.width - size.x)/2, other.x + other.width - size.x });
            ys.insert({ other.y, other.y + (other.height - size.y)/2, other.y + other.height - size.y });
            for (const int y : ys)
            {
                tryPosition(wxPoint(other.x + other.width + GAP, y));
                tryPosition(wxPoint(other.x - GAP - size.x, y));
            }
            for (const int x : xs)
            {
                tryPosition(wxPoint(x, other.y + other.height + GAP));
                tryPosition(wxPoint(x, other.y - GAP - size.y));
            }
        }
        if (bestCost == INFINITY)       // there's always some space on the right of everything
            best = wxPoint(area.x + area.width + GAP, area.y);

        const wxPoint offset = best - block.area.GetTopLeft();
        for (size_t i=block.firstItem; i<block.lastItem; i++)
        {
            m_items[i].pos += offset;
            for (auto& [node, pos] : m_items[i].terminals)
                pos += offset;
        }
        addTerminals(block.firstItem, block.lastItem);
        areas.emplace_back(best, size);
        area = area.IsEmpty() ? areas.back() : area.Union(areas.back());
    }
    return area;
}

svCircuit Flattener::run(size_t root)
{
    const svCircuit& circuit = m_circuits[root];

    // the names of the root circuit don't change: the other ones must be different
    for (const svNode& node : circuit.getNodes())
        m_usedNodes.insert(wxString(node).Lower());
    for (const auto* device : circuit.getDevices())
        m_usedDevices.insert(device->getReference().Upper());

    Scope scope;
    std::vector<std::string> directives;
    bool insideSubckt = false;
    for (const wxString line : circuit.getDirectives())
    {
        const wxString statement = line.BeforeFirst(' ').Upper();
        if (statement == ".SUBCKT")
            insideSubckt = true;
        else if (statement == ".ENDS")
            insideSubckt = false;
        else if (!insideSubckt)
            directives.push_back(line.ToStdString());

        if (statement == ".GLOBAL")
            for (const auto& node : wxStringTokenize(line.AfterFirst(' '), " ", wxTOKEN_STRTOK))
                m_globalNodes.insert(node.Lower());
    }
    addDirectives(directives, scope);

    std::vector<size_t> path;
    const wxRect area = addCircuit(root, scope, path);

    // NOTE: this deletes everything else
    svCircuit ret;
    if (!ret.parseSPICESubCkt(m_lines, 0, m_lines.size()) || ret.getDevices().size() != m_items.size())
        return circuit;         // should never happen

    const wxPoint offset = wxPoint(2, 2) - area.GetTopLeft();
    for (const auto& [node, item] : m_pins)
    {
        ret.addExternalNode(node);
        m_items.push_back(item);
    }
    for (size_t i=0; i<m_items.size(); i++)
    {
        ret.getDevices()[i]->setRotation(m_items[i].rotation);
        ret.getDevices()[i]->setGridPosition(m_items[i].pos + offset);
    }
    ret.setName(circuit.getName());
    ret.setDirectives(m_directives);
    ret.setModels(getModels(m_directives));
    ret.setGroups(m_groups);
    ret.updateBoundingBox();
    return ret;
}

} // namespace

svCircuit flattenCircuit(const svCircuitArray& circuits, size_t root)
{
    return Flattener(circuits).run(root);
}
