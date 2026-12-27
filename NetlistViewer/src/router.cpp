/////////////////////////////////////////////////////////////////////////////
// Name:        router.cpp
// Purpose:     automatic routing of the wires of a schematic
// Licence:     GPL
/////////////////////////////////////////////////////////////////////////////

// For compilers that support precompilation, includes "wx/wx.h".
#include <wx/wxprec.h>

#ifdef __BORLANDC__
    #pragma hdrstop
#endif

#include <wx/wx.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <queue>
#include <ranges>

#include "router.h"
#include "devices.h"

namespace
{

const std::array DIRECTIONS = { wxPoint(1,0), wxPoint(0,1), wxPoint(-1,0), wxPoint(0,-1) };
constexpr int NO_DIRECTION = 4;

// the special owners of points and edges; values >= 0 are the indexes of the nets
constexpr int FREE = -1;
constexpr int BLOCKED = -2;

// the cost of the wires
constexpr int COST_STEP = 10;
constexpr int COST_BEND = 25;
constexpr int COST_CROSSING = 30;
constexpr int COST_WRONG_EXIT = 15;     // the wire does not leave a pin in its natural direction
constexpr int COST_NEAR_PIN = 20;       // the wire passes in front of a pin of another net
constexpr int COST_OVER_TEXT = 150;     // the wire passes over the description of a device

// free space left around the devices for the wires, in grid units
constexpr int MARGIN = 8;

constexpr int MAX_ATTEMPTS = 12;
constexpr int MAX_ATTEMPTS_FAST = 2;
constexpr int MAX_IMPROVEMENTS = 3;

//! The Lee algorithm: nets are routed one at a time; the wires of a net are found with a
//! shortest path search and then become obstacles for the following nets.
class Router
{
    svNetRouteArray m_nets;

    wxPoint m_origin;
    int m_width, m_height;

    // the fixed obstacles; there are two edges for each point: the right one and the bottom one
    std::vector<int> m_pointOwner;
    std::vector<int> m_pointCost;
    std::vector<int> m_edgeCost;
    std::vector<bool> m_edgeBlocked;

    //! The net whose wire uses each edge.
    std::vector<int> m_wires;

    //! The natural directions of the wires for the terminals; NO_DIRECTION for the other points.
    std::vector<int> m_exits;

    bool contains(const wxPoint& pt) const
    {
        return pt.x >= m_origin.x && pt.x < m_origin.x+m_width &&
               pt.y >= m_origin.y && pt.y < m_origin.y+m_height;
    }

    int index(const wxPoint& pt) const
        { return (pt.y-m_origin.y)*m_width + pt.x-m_origin.x; }
    wxPoint point(int idx) const
        { return m_origin + wxPoint(idx % m_width, idx / m_width); }

    //! Returns the index of the edge which leaves the given point in the given direction.
    //! The adjacent point must be inside the grid.
    int edge(int pt, int dir) const
    {
        switch (dir)
        {
        case 0: return 2*pt;
        case 1: return 2*pt + 1;
        case 2: return 2*(pt-1);
        default: return 2*(pt-m_width) + 1;
        }
    }

    int edge(const svGridEdge& e) const
        { return edge(index(e.first), e.first.y == e.second.y ? 0 : 1); }

    static int directionIndex(const wxPoint& dir)
        { return std::ranges::find(DIRECTIONS, dir) - DIRECTIONS.begin(); }

    //! Returns the net which owns the wire leaving the given point.
    int wireAt(int pt, int dir) const
    {
        // NOTE: the edges which leave the grid either are never used or have a negative index
        const int e = edge(pt, dir);
        return e >= 0 ? m_wires[e] : FREE;
    }

    bool hasOtherWires(int pt, int net) const
    {
        const auto isOther = [net](int wire) { return wire != FREE && wire != net; };
        return isOther(wireAt(pt, 0)) || isOther(wireAt(pt, 1)) ||
               isOther(wireAt(pt, 2)) || isOther(wireAt(pt, 3));
    }

    //! Returns true if a wire can go straight through the given point crossing at a right
    //! angle the wire of another net.
    bool canCross(int pt, int dir) const
    {
        const int side1 = wireAt(pt, (dir+1)%4), side2 = wireAt(pt, (dir+3)%4);
        return side1 != FREE && side1 == side2 &&
               wireAt(pt, dir) == FREE && wireAt(pt, (dir+2)%4) == FREE;
    }

    bool isAvailable(int pt, int net) const
        { return m_pointOwner[pt] == FREE || m_pointOwner[pt] == net; }

    void blockEdge(const wxPoint& from, const wxPoint& to)
    {
        const int dir = directionIndex(to - from);
        wxASSERT(dir != NO_DIRECTION);
        if (dir != NO_DIRECTION && contains(from) && contains(to))
            m_edgeBlocked[edge(index(from), dir)] = true;
    }

    void blockPoint(const wxPoint& pt)
    {
        // if two devices are overlapped, then the terminals take the precedence
        if (contains(pt) && m_pointOwner[index(pt)] == FREE)
            m_pointOwner[index(pt)] = BLOCKED;
    }

    //! Makes the points in front of the pins of the given net more (or less) expensive.
    void addPinCost(const svNetRoute& net, int cost)
    {
        for (const auto& t : net.terminals)
            if (const wxPoint pt = t.pos + t.direction; contains(pt))
                m_pointCost[index(pt)] += cost;
    }

    void addDevice(const svBaseDevice* dev);
    void addText(wxRect2DDouble text);
    bool connectNearest(int net, std::set<int>& tree, std::set<int>& targets);

    void setWires(int net, int owner)
    {
        for (const auto& e : m_nets[net].edges)
            m_wires[edge(e)] = owner;
    }

    bool routeNet(int net);
    int getCost(int net) const;
    void improve();

    //! Returns the indexes of the nets, starting from those with the shortest wires.
    std::vector<int> getOrder() const;

    static size_t countUnrouted(const svNetRouteArray& nets)
    {
        return std::transform_reduce(nets.begin(), nets.end(), size_t(0), std::plus<>(),
                                     [](const svNetRoute& net) { return net.unrouted.size(); });
    }

    void routeAll(int maxAttempts);

public:
    Router(const svBaseDeviceArray& devices, svNetRouteArray nets);

    //! Finds the best wires for all nets.
    svNetRouteArray route();

    //! Changes only the wires of the previous result which are not valid anymore.
    svNetRouteArray update(const svNetRouteArray& previous);
};

Router::Router(const svBaseDeviceArray& devices, svNetRouteArray nets)
    : m_nets(std::move(nets))
{
    wxPoint tl(INT_MAX, INT_MAX), br(INT_MIN, INT_MIN);
    for (const auto* device : devices)
        for (unsigned int j=0; j<device->getNodesCount(); j++)
        {
            const wxPoint pt = device->getGridPosition() + device->getRelativeGridNodePosition(j);
            tl = wxPoint(std::min(tl.x, pt.x), std::min(tl.y, pt.y));
            br = wxPoint(std::max(br.x, pt.x), std::max(br.y, pt.y));
        }

    // NOTE: negative coordinates are not visible, thus avoid them unless there are devices there
    m_origin = wxPoint(std::min(tl.x, std::max(0, tl.x-MARGIN)), std::min(tl.y, std::max(0, tl.y-MARGIN)));
    m_width = br.x + MARGIN - m_origin.x + 1;
    m_height = br.y + MARGIN - m_origin.y + 1;

    const size_t points = m_width*m_height;
    m_pointOwner.assign(points, FREE);
    m_pointCost.assign(points, 0);
    m_exits.assign(points, NO_DIRECTION);
    m_edgeCost.assign(2*points, 0);
    m_edgeBlocked.assign(2*points, false);
    m_wires.assign(2*points, FREE);

    for (size_t i=0; i<m_nets.size(); i++)
    {
        for (const auto& t : m_nets[i].terminals)
        {
            m_pointOwner[index(t.pos)] = i;
            m_exits[index(t.pos)] = directionIndex(t.direction);
        }
        addPinCost(m_nets[i], COST_NEAR_PIN);
    }

    for (const auto* device : devices)
        addDevice(device);
}

void Router::addDevice(const svBaseDevice* dev)
{
    const wxPoint pos = dev->getGridPosition();
    const wxPoint first = pos + dev->getRelativeGridNodePosition(0u);

    // the body of the device
    if (const auto body = dev->getBodyPoints(); !body.empty())
        for (const wxPoint& pt : body)
            blockPoint(pos + pt);
    else if (dev->getNodesCount() == 1)
        blockEdge(first, first - dev->getRelativeGridNodeDirection(0));
    else
        blockEdge(first, pos + dev->getRelativeGridNodePosition(1u));

    if (dev->getSPICEid() != 0)
        addText(dev->getTextRect());

    // the markers of ground and power supplies
    for (unsigned int i=0; i<dev->getNodesCount(); i++)
        if (dev->getNode(i) == svGroundNode || isPowerNode(dev->getNode(i)))
        {
            const wxPoint pt = pos + dev->getRelativeGridNodePosition(i);
            const wxPoint marker = pt + dev->getRelativeGridNodeDirection(i);
            blockPoint(pt);
            blockPoint(marker);
            blockEdge(pt, marker);

            // the name of the power supply is after the horizontal markers
            const wxPoint direction = marker - pt;
            if (direction.y == 0 && dev->getNode(i) != svGroundNode)
            {
                const double width = 0.22*dev->getNode(i).size() + 0.2;
                addText(wxRect2DDouble(direction.x > 0 ? marker.x : marker.x - width, marker.y - 0.3, width, 0.6));
            }
        }
}

//! Makes the edges which pass over the given text more expensive.
void Router::addText(wxRect2DDouble text)
{
    text.Inset(0.1, 0.1);       // wires can touch the border
    for (int y=std::floor(text.GetTop()); y<=text.GetBottom(); y++)
        for (int x=std::floor(text.GetLeft()); x<=text.GetRight(); x++)
        {
            const wxPoint pt(x, y);
            if (!contains(pt))
                continue;
            if (y >= text.GetTop() && contains(pt + DIRECTIONS[0]) && x+1 >= text.GetLeft())
                m_edgeCost[edge(index(pt), 0)] += COST_OVER_TEXT;
            if (x >= text.GetLeft() && contains(pt + DIRECTIONS[1]) && y+1 >= text.GetTop())
                m_edgeCost[edge(index(pt), 1)] += COST_OVER_TEXT;
        }
}

//! Finds the shortest path from any point of the given tree to any of the given targets,
//! then moves the target found (and the points of the path) in the tree.
bool Router::connectNearest(int net, std::set<int>& tree, std::set<int>& targets)
{
    // a state is composed by a point and by the direction used to reach it
    using QueueItem = std::pair<int, int>;      // cost, state
    std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<>> queue;
    std::vector<int> cost(m_width*m_height*5, INT_MAX);
    std::vector<int> parent(cost.size(), wxNOT_FOUND);

    for (int pt : tree)
        if (!hasOtherWires(pt, net))       // a junction over a crossing would connect the two nets
        {
            cost[pt*5 + NO_DIRECTION] = 0;
            queue.emplace(0, pt*5 + NO_DIRECTION);
        }

    int found = wxNOT_FOUND;
    while (!queue.empty())
    {
        const auto [currentCost, state] = queue.top();
        queue.pop();

        const int pt = state/5, dir = state%5;
        if (currentCost > cost[state])
            continue;       // a better path to this state was already found
        if (targets.contains(pt))
        {
            found = state;
            break;
        }

        const bool crossing = hasOtherWires(pt, net);
        const wxPoint currentPt = point(pt);
        for (int d=0; d<4; d++)
        {
            if (dir != NO_DIRECTION && (d == (dir+2)%4 || (crossing && d != dir)))
                continue;

            const wxPoint nextPt = currentPt + DIRECTIONS[d];
            if (!contains(nextPt))
                continue;

            const int next = index(nextPt), e = edge(pt, d);
            if (m_edgeBlocked[e] || m_wires[e] != FREE || !isAvailable(next, net))
                continue;

            int c = currentCost + COST_STEP + m_edgeCost[e];
            if (hasOtherWires(next, net))
            {
                if (!canCross(next, d))
                    continue;
                c += COST_CROSSING;
            }
            if (dir != NO_DIRECTION && d != dir)
                c += COST_BEND;
            if (m_exits[pt] != NO_DIRECTION && m_exits[pt] != d)
                c += COST_WRONG_EXIT;
            if (m_exits[next] == NO_DIRECTION)
                c += m_pointCost[next];
            else if (m_exits[next] != (d+2)%4)
                c += COST_WRONG_EXIT;

            const int nextState = next*5 + d;
            if (c < cost[nextState])
            {
                cost[nextState] = c;
                parent[nextState] = state;
                queue.emplace(c, nextState);
            }
        }
    }

    if (found == wxNOT_FOUND)
        return false;

    targets.erase(found/5);
    for (int s=found; s != wxNOT_FOUND; s=parent[s])
    {
        tree.insert(s/5);
        if (parent[s] != wxNOT_FOUND)
        {
            const int e = edge(parent[s]/5, s%5);
            m_wires[e] = net;
            m_nets[net].edges.emplace(point(e/2), point(e/2) + DIRECTIONS[e%2]);
        }
    }
    return true;
}

//! Replaces the wires of the given net; returns false if it's not possible to connect all terminals.
bool Router::routeNet(int idx)
{
    setWires(idx, FREE);
    svNetRoute& net = m_nets[idx];
    net.edges.clear();
    net.unrouted.clear();

    std::set<int> targets;
    for (const auto& terminal : net.terminals)
        targets.insert(index(terminal.pos));

    const wxPoint start = net.terminals.front().pos;
    std::set<int> tree = { index(start) };
    targets.erase(index(start));

    // passing in front of a pin is a problem only for the other nets
    addPinCost(net, -COST_NEAR_PIN);
    while (!targets.empty())
        if (!connectNearest(idx, tree, targets))
        {
            // continue from this terminal, so that at least the others get connected
            const int isolated = *targets.begin();
            net.unrouted.emplace_back(start, point(isolated));
            tree.insert(isolated);
            targets.erase(isolated);
        }
    addPinCost(net, COST_NEAR_PIN);

    return net.unrouted.empty();
}

//! Returns the cost of the current wires of the given net.
int Router::getCost(int idx) const
{
    int cost = 0;
    std::set<int> points;
    for (const auto& e : m_nets[idx].edges)
    {
        cost += COST_STEP + m_edgeCost[edge(e)];
        points.insert(index(e.first));
        points.insert(index(e.second));
    }

    for (int pt : points)
    {
        std::array<bool, 4> used;
        for (int d=0; d<4; d++)
            used[d] = wireAt(pt, d) == idx;

        if (hasOtherWires(pt, idx))
            cost += COST_CROSSING;
        if ((used[0] || used[2]) && (used[1] || used[3]))
            cost += COST_BEND;
        if (m_exits[pt] == NO_DIRECTION)
            cost += m_pointCost[pt];
        else if (!used[m_exits[pt]])
            cost += COST_WRONG_EXIT;
    }

    // see routeNet()
    for (const auto& t : m_nets[idx].terminals)
        if (const wxPoint pt = t.pos + t.direction;
            contains(pt) && points.contains(index(pt)) && m_exits[index(pt)] == NO_DIRECTION)
            cost -= COST_NEAR_PIN;
    return cost;
}

std::vector<int> Router::getOrder() const
{
    std::vector<int> order(m_nets.size());
    std::iota(order.begin(), order.end(), 0);
    std::ranges::stable_sort(order, {}, [this](int i) {
        const auto& terminals = m_nets[i].terminals;
        const auto [left, right] = std::ranges::minmax(terminals | std::views::transform([](const auto& t) { return t.pos.x; }));
        const auto [top, bottom] = std::ranges::minmax(terminals | std::views::transform([](const auto& t) { return t.pos.y; }));
        return right - left + bottom - top;
    });
    return order;
}

void Router::routeAll(int maxAttempts)
{
    // when a net cannot be routed because of the wires of the others, start again from it
    std::vector<int> order = getOrder();
    std::set<int> impossible;       // nets which cannot be routed even without any other wire
    svNetRouteArray best;
    for (int attempt=0; attempt<maxAttempts; attempt++)
    {
        std::ranges::fill(m_wires, FREE);
        for (auto& net : m_nets)
            net.edges.clear();

        int failed = wxNOT_FOUND;
        for (int net : order)
            if (!routeNet(net))
            {
                if (net == order.front())
                    impossible.insert(net);
                if (failed == wxNOT_FOUND && !impossible.contains(net))
                    failed = net;
            }

        if (best.empty() || countUnrouted(m_nets) < countUnrouted(best))
            best = m_nets;
        if (failed == wxNOT_FOUND)
            break;

        const auto it = std::ranges::find(order, failed);
        std::rotate(order.begin(), it, it+1);
    }

    m_nets = std::move(best);
    std::ranges::fill(m_wires, FREE);
    for (size_t i=0; i<m_nets.size(); i++)
        setWires(i, i);
}

//! Routes again each net, now that the wires of all the others are known.
void Router::improve()
{
    bool changed = true;
    for (int i=0; i<MAX_IMPROVEMENTS && changed; i++)
    {
        changed = false;
        for (int net : getOrder())
        {
            const svNetRoute old = m_nets[net];
            const int oldCost = getCost(net);

            routeNet(net);
            const size_t unrouted = m_nets[net].unrouted.size();
            if (unrouted < old.unrouted.size() ||
                (unrouted == old.unrouted.size() && getCost(net) < oldCost))
                changed = true;
            else
            {
                setWires(net, FREE);
                m_nets[net] = old;
                setWires(net, net);
            }
        }
    }
}

svNetRouteArray Router::route()
{
    routeAll(MAX_ATTEMPTS);
    improve();
    return std::move(m_nets);
}

svNetRouteArray Router::update(const svNetRouteArray& previous)
{
    std::map<svNode, const svNetRoute*> byNode;
    for (const auto& net : previous)
        byNode[net.node] = &net;

    std::vector<int> toRoute;
    for (int i : getOrder())
    {
        const auto it = byNode.find(m_nets[i].node);
        const auto isValid = [&](const svGridEdge& e) {
            return contains(e.first) && contains(e.second) && !m_edgeBlocked[edge(e)] &&
                   isAvailable(index(e.first), i) && isAvailable(index(e.second), i);
        };

        if (it != byNode.end() && it->second->terminals == m_nets[i].terminals &&
            it->second->unrouted.empty() && std::ranges::all_of(it->second->edges, isValid))
        {
            m_nets[i].edges = it->second->edges;
            setWires(i, i);
        }
        else
            toRoute.push_back(i);
    }

    bool ok = true;
    for (int i : toRoute)
        ok = routeNet(i) && ok;
    if (!ok)
        routeAll(MAX_ATTEMPTS_FAST);
    return std::move(m_nets);
}

//! Returns the nets to route, without any wire.
svNetRouteArray getNets(const svBaseDeviceArray& devices)
{
    std::map<svNode, svNetRoute> byNode;
    for (const auto* device : devices)
        for (unsigned int j=0; j<device->getNodesCount(); j++)
        {
            const svNode& node = device->getNode(j);
            if (node == svGroundNode || isPowerNode(node))
                continue;

            byNode[node].node = node;
            byNode[node].terminals.push_back({
                .pos = device->getGridPosition() + device->getRelativeGridNodePosition(j),
                .direction = device->getRelativeGridNodeDirection(j),
                .externalPin = device->getSPICEid() == 0
            });
        }

    svNetRouteArray nets;
    for (auto& [node, net] : byNode)
        nets.push_back(std::move(net));
    return nets;
}

} // namespace

bool isPowerNode(const svNode& node)
{
    // NOTE: a reference like VREF is usually a signal, which must be shown with its wires
    static const std::set<wxString> names = { "VSS", "VEE", "VBAT", "POWER", "+V", "-V" };
    const wxString name = wxString(node).Upper();
    return name.StartsWith("VCC") || name.StartsWith("VDD") || names.contains(name);
}

svNetRouteArray routeNets(const svBaseDeviceArray& devices)
{
    svNetRouteArray nets = getNets(devices);
    return nets.empty() ? nets : Router(devices, std::move(nets)).route();
}

svNetRouteArray updateRoutes(const svBaseDeviceArray& devices, const svNetRouteArray& previous)
{
    svNetRouteArray nets = getNets(devices);
    return nets.empty() ? nets : Router(devices, std::move(nets)).update(previous);
}
