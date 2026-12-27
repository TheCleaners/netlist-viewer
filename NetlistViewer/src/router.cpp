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
#include <functional>
#include <map>
#include <queue>

#include "router.h"
#include "devices.h"

namespace
{

const wxPoint DIRECTIONS[4] = { wxPoint(1,0), wxPoint(0,1), wxPoint(-1,0), wxPoint(0,-1) };
const int NO_DIRECTION = 4;

// the special owners of points and edges; values >= 0 are the indexes of the nets
const int FREE = -1;
const int BLOCKED = -2;

// the cost of the wires
const int COST_STEP = 10;
const int COST_BEND = 25;
const int COST_CROSSING = 30;
const int COST_WRONG_EXIT = 15;     // the wire does not leave a pin in its natural direction
const int COST_NEAR_PIN = 20;       // the wire passes in front of a pin of another net
const int COST_NEAR_TEXT = 25;      // the wire passes over the description of a device

// free space left around the devices for the wires, in grid units
const int MARGIN = 8;

const int MAX_ATTEMPTS = 12;

//! The Lee algorithm: nets are routed one at a time; the wires of a net are found with a
//! shortest path search and then become obstacles for the following nets.
class Router
{
    wxPoint m_origin;
    int m_width, m_height;

    // the fixed obstacles; there are two edges for each point: the right one and the bottom one
    std::vector<int> m_pointOwner;
    std::vector<int> m_pointCost;
    std::vector<bool> m_edgeBlocked;

    //! The net whose wire uses each edge.
    std::vector<int> m_wires;

    //! The natural directions of the wires for the terminals.
    std::map<int, int> m_exits;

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

    static int directionIndex(const wxPoint& dir)
    {
        for (int i=0; i<4; i++)
            if (DIRECTIONS[i] == dir)
                return i;
        return NO_DIRECTION;
    }

    //! Returns the net which owns the wire leaving the given point.
    int wireAt(int pt, int dir) const
        { return contains(point(pt) + DIRECTIONS[dir]) ? m_wires[edge(pt, dir)] : FREE; }

    bool hasOtherWires(int pt, int net) const
    {
        for (int d=0; d<4; d++)
        {
            const int w = wireAt(pt, d);
            if (w != FREE && w != net)
                return true;
        }
        return false;
    }

    //! Returns true if a wire can go straight through the given point crossing at a right
    //! angle the wire of another net.
    bool canCross(int pt, int dir) const
    {
        const int side1 = wireAt(pt, (dir+1)%4), side2 = wireAt(pt, (dir+3)%4);
        return side1 != FREE && side1 == side2 &&
               wireAt(pt, dir) == FREE && wireAt(pt, (dir+2)%4) == FREE;
    }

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

    void addCost(const wxPoint& pt, int cost)
    {
        if (contains(pt))
            m_pointCost[index(pt)] += cost;
    }

    void addDevice(const svBaseDevice* dev);
    bool connectNearest(int net, std::set<int>& tree, std::set<int>& targets);

public:
    Router(const svBaseDeviceArray& devices, const svNetRouteArray& nets);

    //! Routes all nets in the given order; returns the index of the first net for which
    //! it's not possible to connect all terminals or wxNOT_FOUND.
    int route(const std::vector<int>& order, svNetRouteArray& nets);
};

Router::Router(const svBaseDeviceArray& devices, const svNetRouteArray& nets)
{
    wxPoint tl(INT_MAX, INT_MAX), br(INT_MIN, INT_MIN);
    for (size_t i=0; i<devices.size(); i++)
        for (unsigned int j=0; j<devices[i]->getNodesCount(); j++)
        {
            const wxPoint pt = devices[i]->getGridPosition() + devices[i]->getRelativeGridNodePosition(j);
            tl = wxPoint(std::min(tl.x, pt.x), std::min(tl.y, pt.y));
            br = wxPoint(std::max(br.x, pt.x), std::max(br.y, pt.y));
        }

    // NOTE: negative coordinates are not visible, thus avoid them unless there are devices there
    m_origin = wxPoint(std::min(tl.x, std::max(0, tl.x-MARGIN)), std::min(tl.y, std::max(0, tl.y-MARGIN)));
    m_width = br.x + MARGIN - m_origin.x + 1;
    m_height = br.y + MARGIN - m_origin.y + 1;

    m_pointOwner.assign(m_width*m_height, FREE);
    m_pointCost.assign(m_width*m_height, 0);
    m_edgeBlocked.assign(2*m_width*m_height, false);

    for (size_t i=0; i<nets.size(); i++)
        for (size_t j=0; j<nets[i].terminals.size(); j++)
        {
            const svWireTerminal& t = nets[i].terminals[j];
            m_pointOwner[index(t.pos)] = i;
            m_exits[index(t.pos)] = directionIndex(t.direction);
            addCost(t.pos + t.direction, COST_NEAR_PIN);
        }

    for (size_t i=0; i<devices.size(); i++)
        addDevice(devices[i]);
}

void Router::addDevice(const svBaseDevice* dev)
{
    const wxPoint pos = dev->getGridPosition();
    const wxPoint first = pos + dev->getRelativeGridNodePosition(0u);

    // the body of the device
    if (dev->getNodesCount() == 1)
        blockEdge(first, first - dev->getRelativeGridNodeDirection(0));
    else if (dev->getNodesCount() == 2)
    {
        const wxPoint second = pos + dev->getRelativeGridNodePosition(1u);
        blockEdge(first, second);
        if (first.x == second.x)        // the description is on the right
        {
            addCost(first + wxPoint(1,0), COST_NEAR_TEXT);
            addCost(second + wxPoint(1,0), COST_NEAR_TEXT);
        }
        else                            // the description is above
        {
            addCost(first - wxPoint(0,1), COST_NEAR_TEXT);
            addCost(second - wxPoint(0,1), COST_NEAR_TEXT);
        }
    }
    else
    {
        const wxPoint gate = pos + dev->getRelativeGridNodePosition(1u);
        const wxPoint last = pos + dev->getRelativeGridNodePosition(2u);
        const wxPoint center((first.x+last.x)/2, (first.y+last.y)/2);
        blockPoint(center);
        blockEdge(first, center);
        blockEdge(center, last);
        blockEdge(gate, center);
        addCost(center + wxPoint(1,0), COST_NEAR_TEXT);
    }

    // the markers of ground and power supplies
    for (unsigned int i=0; i<dev->getNodesCount(); i++)
        if (dev->getNode(i) == svGroundNode || isPowerNode(dev->getNode(i)))
        {
            const wxPoint pt = pos + dev->getRelativeGridNodePosition(i);
            const wxPoint marker = pt + dev->getRelativeGridNodeDirection(i);
            blockPoint(pt);
            blockPoint(marker);
            blockEdge(pt, marker);
        }
}

//! Finds the shortest path from any point of the given tree to any of the given targets,
//! then moves the target found (and the points of the path) in the tree.
bool Router::connectNearest(int net, std::set<int>& tree, std::set<int>& targets)
{
    // a state is composed by a point and by the direction used to reach it
    typedef std::pair<int, int> QueueItem;      // cost, state
    std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<QueueItem> > queue;
    std::vector<int> cost(m_width*m_height*5, INT_MAX);
    std::vector<int> parent(cost.size(), wxNOT_FOUND);

    for (std::set<int>::const_iterator i=tree.begin(); i != tree.end(); i++)
        if (!hasOtherWires(*i, net))       // a junction over a crossing would connect the two nets
        {
            cost[*i*5 + NO_DIRECTION] = 0;
            queue.push(QueueItem(0, *i*5 + NO_DIRECTION));
        }

    int found = wxNOT_FOUND;
    while (!queue.empty())
    {
        const QueueItem item = queue.top();
        queue.pop();

        const int state = item.second, pt = state/5, dir = state%5;
        if (item.first > cost[state])
            continue;       // a better path to this state was already found
        if (targets.count(pt))
        {
            found = state;
            break;
        }

        const bool crossing = hasOtherWires(pt, net);
        const std::map<int,int>::const_iterator exit = m_exits.find(pt);
        for (int d=0; d<4; d++)
        {
            if (dir != NO_DIRECTION && (d == (dir+2)%4 || (crossing && d != dir)))
                continue;

            const wxPoint nextPt = point(pt) + DIRECTIONS[d];
            if (!contains(nextPt))
                continue;

            const int next = index(nextPt), e = edge(pt, d);
            if (m_edgeBlocked[e] || m_wires[e] != FREE)
                continue;
            if (m_pointOwner[next] != FREE && m_pointOwner[next] != net)
                continue;

            int c = item.first + COST_STEP;
            if (hasOtherWires(next, net))
            {
                if (!canCross(next, d))
                    continue;
                c += COST_CROSSING;
            }
            if (dir != NO_DIRECTION && d != dir)
                c += COST_BEND;
            if (exit != m_exits.end() && exit->second != d)
                c += COST_WRONG_EXIT;

            const std::map<int,int>::const_iterator nextExit = m_exits.find(next);
            if (nextExit != m_exits.end() && m_pointOwner[next] == net)
            {
                if (nextExit->second != (d+2)%4)
                    c += COST_WRONG_EXIT;
            }
            else
                c += m_pointCost[next];

            const int nextState = next*5 + d;
            if (c < cost[nextState])
            {
                cost[nextState] = c;
                parent[nextState] = state;
                queue.push(QueueItem(c, nextState));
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
            m_wires[edge(parent[s]/5, s%5)] = net;
    }
    return true;
}

int Router::route(const std::vector<int>& order, svNetRouteArray& nets)
{
    int failed = wxNOT_FOUND;
    m_wires.assign(m_edgeBlocked.size(), FREE);
    for (size_t i=0; i<order.size(); i++)
    {
        svNetRoute& net = nets[order[i]];
        net.edges.clear();
        net.unrouted.clear();

        std::set<int> tree, targets;
        for (size_t j=0; j<net.terminals.size(); j++)
            targets.insert(index(net.terminals[j].pos));

        const wxPoint start = net.terminals[0].pos;
        tree.insert(index(start));
        targets.erase(index(start));

        // passing in front of a pin is a problem only for the other nets
        for (size_t j=0; j<net.terminals.size(); j++)
            addCost(net.terminals[j].pos + net.terminals[j].direction, -COST_NEAR_PIN);

        while (!targets.empty())
            if (!connectNearest(order[i], tree, targets))
            {
                if (failed == wxNOT_FOUND)
                    failed = order[i];

                // continue from this terminal, so that at least the others get connected
                const int isolated = *targets.begin();
                net.unrouted.push_back(svGridEdge(start, point(isolated)));
                tree.insert(isolated);
                targets.erase(isolated);
            }

        for (size_t j=0; j<net.terminals.size(); j++)
            addCost(net.terminals[j].pos + net.terminals[j].direction, COST_NEAR_PIN);
    }

    for (size_t e=0; e<m_wires.size(); e++)
        if (m_wires[e] != FREE)
        {
            const wxPoint pt = point(e/2);
            nets[m_wires[e]].edges.insert(svGridEdge(pt, pt + DIRECTIONS[e%2]));
        }

    return failed;
}

//! Functor used to route first the nets with the shortest wires.
struct NetSizeLess
{
    const svNetRouteArray& nets;
    NetSizeLess(const svNetRouteArray& n) : nets(n) {}

    int size(int i) const
    {
        wxRect rc(nets[i].terminals[0].pos, wxSize(1,1));
        for (size_t j=1; j<nets[i].terminals.size(); j++)
            rc.Union(wxRect(nets[i].terminals[j].pos, wxSize(1,1)));
        return rc.width + rc.height;
    }

    bool operator()(int a, int b) const
        { return size(a) < size(b); }
};

size_t countUnrouted(const svNetRouteArray& nets)
{
    size_t ret = 0;
    for (size_t i=0; i<nets.size(); i++)
        ret += nets[i].unrouted.size();
    return ret;
}

} // namespace

bool isPowerNode(const svNode& node)
{
    const wxString name = wxString(node).Upper();
    return name.StartsWith("VCC") || name.StartsWith("VDD") ||
           name == "VSS" || name == "VEE" || name == "VBAT" || name == "VREF" ||
           name == "POWER" || name == "+V" || name == "-V";
}

svNetRouteArray routeNets(const svBaseDeviceArray& devices)
{
    std::map<svNode, svNetRoute> byNode;
    for (size_t i=0; i<devices.size(); i++)
        for (unsigned int j=0; j<devices[i]->getNodesCount(); j++)
        {
            const svNode& node = devices[i]->getNode(j);
            if (node == svGroundNode || isPowerNode(node))
                continue;

            svWireTerminal t;
            t.pos = devices[i]->getGridPosition() + devices[i]->getRelativeGridNodePosition(j);
            t.direction = devices[i]->getRelativeGridNodeDirection(j);
            t.externalPin = devices[i]->getSPICEid() == 0;
            byNode[node].node = node;
            byNode[node].terminals.push_back(t);
        }

    svNetRouteArray nets;
    std::vector<int> order;
    for (std::map<svNode, svNetRoute>::const_iterator i=byNode.begin(); i != byNode.end(); i++)
    {
        order.push_back(nets.size());
        nets.push_back(i->second);
    }
    if (nets.empty())
        return nets;

    std::stable_sort(order.begin(), order.end(), NetSizeLess(nets));

    // when a net cannot be routed because of the wires of the others, start again from it
    Router router(devices, nets);
    svNetRouteArray best;
    for (int attempt=0; attempt<MAX_ATTEMPTS; attempt++)
    {
        const int failed = router.route(order, nets);
        if (best.empty() || countUnrouted(nets) < countUnrouted(best))
            best = nets;
        if (failed == wxNOT_FOUND || order[0] == failed)
            break;

        order.erase(std::find(order.begin(), order.end(), failed));
        order.insert(order.begin(), failed);
    }
    return best;
}
