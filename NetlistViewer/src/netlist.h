/////////////////////////////////////////////////////////////////////////////
// Name:        netlist.h
// Purpose:     SPICE netlist parsing & processing
// Author:      Francesco Montorsi
// Created:     30/05/2010
// Copyright:   (c) 2010 Francesco Montorsi
// Licence:     GPL licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _NETLIST_H_
#define _NETLIST_H_

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------
 
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <optional>
#include <string>
#include <set>
#include <map>

#include <wx/graphics.h>

#include <boost/functional/hash.hpp>
#include <boost/graph/adjacency_matrix.hpp>
#include <boost/archive/text_oarchive.hpp>
#include <boost/archive/text_iarchive.hpp>
#include <boost/serialization/set.hpp>
#include <boost/serialization/vector.hpp>
#include <boost/serialization/base_object.hpp>
#include <boost/serialization/version.hpp>

// ----------------------------------------------------------------------------
// typedefs & enums
// ----------------------------------------------------------------------------

class svBaseDevice;
class svCircuit;
struct svNetRoute;
struct svTextPlacement;

using svUGraph = boost::adjacency_matrix<boost::undirectedS>;
using svNode = std::string;
using svBaseDeviceArray = std::vector<svBaseDevice*>;
using svCircuitArray = std::vector<svCircuit>;

//! Maps the (uppercase) name of each SPICE model to its (uppercase) type, e.g. "PNP".
using svModelMap = std::map<std::string, std::string>;

//! Maps the (uppercase) name of each subcircuit to the names of its external nodes.
using svSubcircuitMap = std::map<std::string, std::vector<std::string>>;

enum svRotation
{
    SVR_0 = 0,      //!< no rotation.
    SVR_90 = 1,     //!< 90 degrees clockwise rotation.
    SVR_180 = 2,    //!< 180 degrees clockwise rotation.
    SVR_270 = 3     //!< 270 degrees clockwise rotation.
};

enum svPlaceAlgorithm
{
    SVPA_PLACE_NON_OVERLAPPED,
    SVPA_KAMADA_KAWAI,
    SVPA_HEURISTIC_1
};

// globals:

extern wxPoint svInvalidPoint;
extern svNode svGroundNode;

// ----------------------------------------------------------------------------
// helper functions
// ----------------------------------------------------------------------------
 
//! Graphic helper; draws a straight line on the given graphic path.
static void drawLine(wxGraphicsPath& path, const wxRealPoint& pt1, const wxRealPoint& pt2)
{
    path.MoveToPoint(pt1.x, pt1.y);
    path.AddLineToPoint(pt2.x, pt2.y);
}

//! Graphic helper; draws a straight line on the given graphic path.
static void drawLine(wxGraphicsContext* gc, const wxRealPoint& pt1, const wxRealPoint& pt2)
{
    gc->StrokeLine(pt1.x, pt1.y, pt2.x, pt2.y);
}

//! Graphic helper; optimized rotation for a rectangle around origin.
static wxRect2DDouble rotateRect(const wxRect2DDouble& r, svRotation rot)
{
    wxRect2DDouble ret;
    switch (rot)
    {
    case SVR_0:
        ret = r;
        break;
    case SVR_90:
        ret.SetLeftTop(wxPoint2DDouble(-r.GetBottom(), r.GetLeft()));
        ret.SetRightBottom(wxPoint2DDouble(-r.GetTop(), r.GetRight()));
        break;
    case SVR_180:
        ret.SetLeftTop(wxPoint2DDouble(-r.GetRight(), -r.GetBottom()));
        ret.SetRightBottom(wxPoint2DDouble(-r.GetLeft(), -r.GetTop()));
        break;
    case SVR_270:
        ret.SetLeftTop(wxPoint2DDouble(r.GetTop(), -r.GetRight()));
        ret.SetRightBottom(wxPoint2DDouble(r.GetBottom(), -r.GetLeft()));
        break;
    }

    ret.m_width = fabs(ret.m_width);
    ret.m_height = fabs(ret.m_height);

    return ret;
}

//! Returns the font for the texts of the schematic, whose size depends on the zoom.
//! It's the default font of the system when the grid spacing is 40 pixels.
wxFont getSchematicFont(unsigned int gridSpacing, bool isSmall = false);

namespace boost {
namespace serialization {
    // NOTE: when the class Archive corresponds to an output archive, the
    // & operator is defined similar to <<.  Likewise, when the class Archive
    // is a type of input archive the & operator is defined similar to >>.

    template<class Archive>
    void serialize(Archive& ar, wxRect& r, const unsigned int WXUNUSED(version))
    {
        ar & r.x; ar & r.y; ar & r.width; ar & r.height;
    }

    template<class Archive>
    void serialize(Archive& ar, wxPoint& p, const unsigned int WXUNUSED(version))
    {
        ar & p.x; ar & p.y;
    }
} // namespace serialization
} // namespace boost


// ----------------------------------------------------------------------------
// helper classes
// ----------------------------------------------------------------------------
 
//! An extension of the standard string class to handle some SPICE-specific parsing.
class svString : public wxString
{
public:
    svString() = default;
    svString(const wxString& str) : wxString(str) {}
    svString(const char* str) : wxString(str) {}

    //! Parses this string as if it contains a SPICE value.
    //! SPICE values are written either in scientific format (xxxEyyy)
    //! or using unit multipliers (xxxU). Returns false if this string isn't a value.
    bool getValue(double* res) const;

    //! Returns a string containing a number formatted in engineering format.
    static svString formatValue(double value);
};




// ----------------------------------------------------------------------------
// svCircuit
// ----------------------------------------------------------------------------

//! The devices of a subcircuit whose contents were moved in another circuit.
//! They are drawn inside a frame.
struct svDeviceGroup
{
    std::string name;
    std::vector<size_t> devices;        //!< The indexes of the devices.

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & name; ar & devices; }
};

//! The parts of the .SUBCKT block which don't describe devices.
struct svSubcircuitDefinition
{
    std::string parameters;                 //!< The default values, e.g. "a=1 b=2".
    std::vector<std::string> directives;
};

//! A generic electrical network.
//! In SPICE terms, this class represents a subcircuit.
class svCircuit
{
    //! The name of this circuit.
    std::string m_name;

    //! The array of electrical (internal) nodes.
    //! Each node is connected to one or more device nodes.
    std::set<svNode> m_nodes;

    //! The bounding box for the grid where the devices of this circuit are placed.
    //! This member variable is updated only by the placeDevices() function.
    wxRect m_bb;

    //! The array of devices.
    //! Each device has two or more nodes connected with the elements of the m_nodes array.
    std::vector<svBaseDevice*> m_devices;

    //! The statements of the netlist which do not describe devices, e.g. the models.
    std::vector<std::string> m_directives;

    //! The groups of devices with a frame.
    std::vector<svDeviceGroup> m_groups;

    //! The definition of this subcircuit; it's not saved in the NVS files, which contain a single circuit.
    svSubcircuitDefinition m_definition;

    //! The wires computed by the last call to getRoutes() and the position of the
    //! devices at that time.
    mutable std::vector<svNetRoute> m_routes;
    mutable std::vector<int> m_routedPositions;

    //! What depends on the wires: it's computed by getRoutes() too.
    mutable std::vector<svTextPlacement> m_textPlacements;
    mutable std::vector<wxRect2DDouble> m_groupAreas;
    mutable size_t m_badTexts = 0;      //!< How many texts are over something else.
    void placeTexts() const;
    void updateGroupAreas() const;

    //! Are m_routes the best ones or just the result of a fast update?
    mutable bool m_bestRoutes = false;
    bool m_fastRouting = false;

    //! The ground symbol.
    static wxGraphicsPath s_pathGround;

    void assign(const svCircuit& tocopy);
    void release();

    //! Throws an archive_exception if the devices just loaded from an archive are not valid.
    void checkLoadedDevices();
    void forgetDevices()
        { m_devices.clear(); }

private:     // serialization functions

    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int version)
    {
        ar & m_name;
        ar & m_nodes;
        ar & m_bb;

        // NOTE: nothing can be read after the devices: they are deleted by Boost if it fails
        if (version >= 1)
            ar & m_directives;
        if (version >= 2)
            ar & m_groups;

        try {
            ar & m_devices;
        }
        catch (...)
        {
            // when loading a corrupted archive we don't know which pointers are valid:
            // leak these devices rather than risk to delete an invalid pointer
            if (Archive::is_loading::value)
                forgetDevices();
            throw;
        }

        if (Archive::is_loading::value)
            checkLoadedDevices();
    }

public:
    // NOTE: these are not inline because svNetRoute is an incomplete type here
    svCircuit(const std::string& name = "");
    svCircuit(const svCircuit& tocopy);
    ~svCircuit();

    svCircuit& operator=(const svCircuit& value)
    {
        assign(value);
        return *this;
    }

public:     // node & device management functions

    //! Adds an external node to this subcircuit.
    //! An external node can be connected to the network outside the subcircuit;
    //! all other internal nodes cannot be connected to an external network.
    void addExternalNode(const svNode& extNode);

    //! Adds an internal node to this subcircuit (unless a node with the same name already exists!).
    void addNode(const svNode& name)
        { m_nodes.insert(name); }

    //! Adds the given device to this subcircuit.
    //! Note that this object will take the ownership of the given pointer.
    void addDevice(svBaseDevice* dev)
        { m_devices.push_back(dev); }

    const std::set<svNode>& getNodes() const
        { return m_nodes; }
    const std::vector<svBaseDevice*>& getDevices() const
        { return m_devices; }

    //! Returns an array of positions of the device nodes connected with the
    //! the given one.
    std::vector<wxPoint> getDeviceNodesConnectedTo(const svNode& node) const;

    //! Sets the statements which do not describe devices, e.g. models and analyses.
    void setDirectives(const std::vector<std::string>& directives)
        { m_directives = directives; }
    const std::vector<std::string>& getDirectives() const
        { return m_directives; }

    void setGroups(const std::vector<svDeviceGroup>& groups)
        { m_groups = groups; m_routedPositions.clear(); }
    const std::vector<svDeviceGroup>& getGroups() const
        { return m_groups; }

    //! Returns the areas (in grid units) of the frames of the groups.
    const std::vector<wxRect2DDouble>& getGroupAreas() const
        { getRoutes(); return m_groupAreas; }

    //! Returns where to write the text of each device, so that it isn't crossed by the wires.
    const std::vector<svTextPlacement>& getTextPlacements() const
        { getRoutes(); return m_textPlacements; }

    void setDefinition(const svSubcircuitDefinition& definition)
        { m_definition = definition; }
    const svSubcircuitDefinition& getDefinition() const
        { return m_definition; }

public:     // misc functions

    void setName(const std::string& name)
        { m_name = name; }
    std::string getName() const
        { return m_name; }

    //! FIXME
    svUGraph buildGraph() const;

    //! Updates the devices' positions (in the virtual grid) using the 
    //! specified algorithm. Returns the bounding box of the circuit.
    const wxRect& placeDevices(svPlaceAlgorithm ag);

    //! Places the devices like in another schematic, given the positions of their pins (one item for
    //! each device; the unknown positions are allowed) in any unit of measure.
    void placeDevicesLike(const std::vector<std::vector<std::optional<wxPoint>>>& pins);

    //! Returns true if the devices already have a position.
    bool isPlaced() const
        { return m_bb != wxRect(0, 0, 0, 0); }

    //! Returns the wires which connect the devices in their current position.
    const std::vector<svNetRoute>& getRoutes() const;

    //! Enables a faster but less accurate computation of the wires, to be used
    //! while the user is moving the devices.
    void setFastRouting(bool enable)
        { m_fastRouting = enable; }

public:     // drawing functions

    //! Updates the internal bouding box. Call this function after e.g.
    //! changing the position of one of the circuit's devices.
    void updateBoundingBox();

    //! Returns the area (in grid units) used by the devices, their texts and the wires.
    wxRect2DDouble getDrawnArea() const;

    //! Returns the bounding box for the devices of this circuit
    //! as grid coordinates.
    const wxRect& getBoundingBox() const
        { return m_bb; }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing);

    static void releaseGraphics()
        { s_pathGround.UnRef(); }

    //! Draws this circuit on the given DC, with the given grid size
    //! (in pixels).
    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, 
              const std::set<size_t>& selectedDevices = {}) const;

    //! Returns the index of the first device whose (absolute) center point
    //! lies in the given rectangle.
    int hitTest(const wxPoint& gridPt, unsigned int gridSize, unsigned int tolerance) const;

public:     // parser functions

    //! Parses the given lines as a SPICE description of a SUBCKT.
    bool parseSPICESubCkt(const wxArrayString& lines, 
                          size_t startIdx, size_t endIdx);

    //! Informs all devices about the models defined in the netlist.
    void setModels(const svModelMap& models);

    //! Informs all devices about the subcircuits defined in the netlist.
    void setSubcircuits(const svSubcircuitMap& subcircuits);
};



BOOST_CLASS_VERSION(svCircuit, 2)

// ----------------------------------------------------------------------------
// svParserSPICE
// ----------------------------------------------------------------------------

//! The parser class for SPICE netlists.
class svParserSPICE
{
public:
    svParserSPICE() = default;
    
    //! Loads a SPICE netlist; see parse().
    bool load(svCircuitArray& ret, const std::string& filename);

    //! Parses the text of a SPICE netlist and returns its circuits: the top-level one, with the
    //! given name, followed by all the subcircuits.
    //! The statements outside the .SUBCKT blocks are ignored if they are just some leftovers, i.e.
    //! if they don't use any subcircuit and there isn't the .END statement.
    bool parse(svCircuitArray& ret, const wxString& netlist, const wxString& name = "netlist");
};


//! Returns the types of the models defined by the given statements.
svModelMap getModels(const std::vector<std::string>& directives);

//! Returns the index of the subcircuit with the given name, or wxNOT_FOUND.
int findCircuit(const svCircuitArray& circuits, const wxString& name);

//! Adds a circuit with only the external pins for each subcircuit which is used but not defined,
//! so that the user can see how it's connected. Returns the number of these circuits, which are
//! the last ones of the array.
size_t addMissingSubcircuits(svCircuitArray& circuits);

//! An instance of a circuit inside the others.
struct svHierarchyItem
{
    size_t circuit;             //!< The index of the circuit.
    std::string instance;       //!< The name of the device, e.g. "X1"; it's empty for the roots.
    int parent;                 //!< The index of the parent item or wxNOT_FOUND.
};

//! Returns all the instances of the circuits; each item follows its parent, and the first one is the
//! top-level circuit. The circuits which are not used by the others are roots as well.
std::vector<svHierarchyItem> buildHierarchy(const svCircuitArray& circuits);

//! Warns the user about the devices of the given circuit which are not completely supported.
void warnAboutGenericDevices(const svCircuit& circuit);

#endif      // _NETLIST_H_
