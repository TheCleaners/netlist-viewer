/////////////////////////////////////////////////////////////////////////////
// Name:        router.h
// Purpose:     automatic routing of the wires of a schematic
// Licence:     GPL
/////////////////////////////////////////////////////////////////////////////

#ifndef _ROUTER_H_
#define _ROUTER_H_

#include <set>
#include <utility>
#include <vector>

#include "netlist.h"

// NOTE: everything in this file uses grid coordinates and does not need a graphic context

struct svGridPointLess
{
    bool operator()(const wxPoint& a, const wxPoint& b) const
        { return a.x != b.x ? a.x < b.x : a.y < b.y; }
};

//! A segment between two grid points; for the edges of a wire these are always adjacent points,
//! and the first one is the leftmost/topmost.
using svGridEdge = std::pair<wxPoint, wxPoint>;

struct svGridEdgeLess
{
    bool operator()(const svGridEdge& a, const svGridEdge& b) const
    {
        svGridPointLess less;
        if (a.first != b.first)
            return less(a.first, b.first);
        return less(a.second, b.second);
    }
};

using svGridEdgeSet = std::set<svGridEdge, svGridEdgeLess>;

//! A device pin which must be connected to a wire.
struct svWireTerminal
{
    wxPoint pos;            //!< The position of the pin.
    wxPoint direction;      //!< The direction in which the wire should leave the pin.
    bool externalPin;       //!< Does this terminal belong to an external pin?

    bool operator==(const svWireTerminal&) const = default;
};

//! The wires connecting all the terminals of a node.
struct svNetRoute
{
    svNode node;
    std::vector<svWireTerminal> terminals;

    //! The wires. They touch the wires of other nets only to cross them at a right angle.
    svGridEdgeSet edges;

    //! Pairs of terminals for which it was not possible to find a path.
    std::vector<svGridEdge> unrouted;
};

using svNetRouteArray = std::vector<svNetRoute>;

//! Returns true if the given node is a power supply. The terminals connected to such nodes
//! are drawn with a marker, like it happens for the ground, rather than with wires.
bool isPowerNode(const svNode& node);

//! Computes the wires for all nodes except the ground and the power supplies.
svNetRouteArray routeNets(const svBaseDeviceArray& devices);

//! Like routeNets() but much faster: keeps the previous wires which are still valid after
//! that some devices were moved.
svNetRouteArray updateRoutes(const svBaseDeviceArray& devices, const svNetRouteArray& previous);

#endif      // _ROUTER_H_
