/////////////////////////////////////////////////////////////////////////////
// Name:        devices.h
// Purpose:     supported SPICE devices
// Author:      Francesco Montorsi
// Created:     Oct 2017
// Copyright:   (c) 2010 Francesco Montorsi
// Licence:     GPL licence
/////////////////////////////////////////////////////////////////////////////

#ifndef DEVICES_H_
#define DEVICES_H_

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------

#include <algorithm>
#include <utility>
#include <array>
#include <cctype>
#include <cmath>
#include <string_view>

#include "netlist.h"


// ----------------------------------------------------------------------------
// svBaseDevice
// ----------------------------------------------------------------------------

//! The side of a device where its name and its value are written.
enum class svTextSide { Above, Below, Right, Left };

struct svTextPlacement
{
    svTextSide side = svTextSide::Above;
    int shift = 0;      //!< Moves the text along that side: -1 is left/up, 1 is right/down.

    bool operator==(const svTextPlacement&) const = default;

    bool isHorizontal() const
        { return side == svTextSide::Above || side == svTextSide::Below; }

    //! Returns how to align the lines: 0 is left, 0.5 is center, 1 is right.
    double getAlignment() const
        { return isHorizontal() ? 0.5 - 0.5*shift : side == svTextSide::Left ? 1 : 0; }

    //! Returns the top left corner of a text with the given size near the given area.
    wxPoint2DDouble getPosition(const wxRect2DDouble& anchor, double width, double height, double gap, double grid) const
    {
        if (!isHorizontal())
            return wxPoint2DDouble(side == svTextSide::Right ? anchor.GetRight() + gap : anchor.GetLeft() - gap - width,
                                   anchor.GetTop() + (anchor.m_height - height)/2 + shift*grid*0.5);

        // when it's shifted, the text doesn't touch a vertical wire at the end of the device
        const double inside = 0.15*grid;
        const double x = shift == 0 ? anchor.GetLeft() + (anchor.m_width - width)/2 :
                         shift > 0 ? anchor.GetLeft() + inside : anchor.GetRight() - inside - width;
        return wxPoint2DDouble(x, side == svTextSide::Above ? anchor.GetTop() - gap - height : anchor.GetBottom() + gap);
    }
};

//! A basic SPICE device.
class svBaseDevice
{
protected:
    //! The nodes connected with this device.
    std::vector<svNode> m_nodes;

    //! The name of this device.
    std::string m_name;

    //! The original text which follows the nodes in the netlist.
    std::string m_parameters;

    //! The position of this device in the grid
    //! (see the drawing functions).
    //! NOTE: the contained coordinates can be negative.
    wxPoint m_position;

    //! The rotation of this device respect its standard orientation.
    svRotation m_rotation;

    //! Truncates texts too long for a schematic, e.g. the definition of a PWL source.
    static wxString shortenText(const wxString& text)
        { return text.size() > 24 ? text.Left(22) + "..." : text; }

    //! Utility used by draw() functions of derived classes to setup the transformation
    //! matrix on the graphic context to use for painting.
    void setupGC(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const
    {
        gc->SetPen(pen);

        // create the transformation matrix for the translation & rotation required
        // by this specific instance:
        wxGraphicsMatrix m = gc->CreateMatrix();
        m.Translate(m_position.x*gridSpacing, m_position.y*gridSpacing);
        m.Rotate(int(m_rotation)*M_PI/2);
        gc->SetTransform(m);
    }

    wxRect getRealBoundingBoxFromPath(const wxGraphicsPath& path, unsigned int gridSpacing) const
        {
            if (path.IsNull())
                return wxRect(m_position*gridSpacing, wxSize(0,0));

            wxRect2DDouble r = path.GetBox();
            r = rotateRect(r, m_rotation);
            r.Offset(m_position*gridSpacing);
            return wxRect(r.m_x, r.m_y, r.m_width, r.m_height);
        }

    //! Rotates an axis-aligned direction using the same convention as the
    //! device graphics and relative node positions.
    wxPoint rotateGridDirection(const wxPoint& direction) const
    {
        switch (m_rotation)
        {
        case SVR_0:   return direction;
        case SVR_90:  return wxPoint(-direction.y, direction.x);
        case SVR_180: return wxPoint(-direction.x, -direction.y);
        case SVR_270: return wxPoint(direction.y, -direction.x);
        }

        return direction;
    }

private:     // serialization functions

    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int version)
    {
        ar & m_nodes;
        ar & m_name;
        ar & m_position;

        if (version >= 1)
            ar & m_parameters;

        int rotation = m_rotation;
        ar & rotation;
        if (rotation < SVR_0 || rotation > SVR_270)
            throw boost::archive::archive_exception(boost::archive::archive_exception::input_stream_error);
        m_rotation = svRotation(rotation);
    }

public:
    svBaseDevice()
        {
            m_rotation = SVR_0;
        }

    virtual ~svBaseDevice() = default;

public:     // misc functions

    //! Returns an uppercase string with a human-readable description of this device.
    virtual std::string getHumanReadableDesc() const = 0;

    //! Returns the full name of this device in the netlist, e.g. "R1".
    wxString getReference() const
        { return getSPICEid() ? wxString(wxUniChar(getSPICEid())) + m_name : wxString(m_name); }

    //! Returns the text to show below the name of this device, e.g. its value or its model.
    virtual wxString getDescription() const
        { return ""; }

    //! Clones this instance and returns the just allocated object.
    virtual svBaseDevice* clone() const = 0;

    //! Sets the name of this device.
    void setName(const std::string& name)
        { m_name = name; }

    //! Returns the name of this device.
    std::string getName() const
        { return m_name; }

public:     // node management functions

    //! Adds the given node name to the list of nodes connected to this device.
    void addNode(const svNode& newnode)
        {
            m_nodes.push_back(newnode);
            wxASSERT(m_nodes.size() <= getNodesCount());
        }

    //! Returns the nodes to which this device is connected.
    const std::vector<svNode>& getNodes() const
        { return m_nodes; }

    //! Returns the i-th node.
    const svNode& getNode(unsigned int i) const
        { return m_nodes[i]; }

    //! Returns true if this device is connected to the given node.
    bool isConnectedTo(const svNode& node, unsigned int* idx = nullptr) const
        {
            auto it = std::ranges::find(m_nodes, node);
            if (it != m_nodes.end())
            {
                if (idx) *idx = it - m_nodes.begin();
                return true;
            }

            return false;
        }

    //! Returns the number of nodes to which this device is connected
    //! (which corresponds to the number of "pins" of this device).
    virtual unsigned int getNodesCount() const = 0;

    //! Returns the number of nodes that this device takes from the given arguments, which are
    //! those following its name in the SPICE netlist. Returns 0 if they are not valid.
    virtual unsigned int parseNodesCount(const wxArrayString& args) const
        { return args.size() >= getNodesCount() ? getNodesCount() : 0; }

public:     // SPICE parsing functions

    //! Returns the character which characterizes the device in a SPICE netlist
    //! like 'C' for capacitors or 'R' for resistors.
    virtual char getSPICEid() const = 0;

    //! Parses the given string as a property for this device
    //! (which occurs as the j-th argument on the SPICE netlist).
    //! FIXME FIXME:
    //!   convert this to a parseProperties(const wxArrayString& props);
    //!   which receives all the strings listed after the component's node connections
    virtual bool parseSPICEProperty(unsigned int j, const std::string& prop) = 0;

    //! Sets the original text of all the properties.
    void setParameters(const std::string& parameters)
        { m_parameters = parameters; }

    //! Returns the original text of all the properties; it's empty for the devices loaded
    //! from the NVS files of old versions.
    const std::string& getParameters() const
        { return m_parameters; }

    //! Informs this device about the models defined in the netlist.
    //! This function is called after all properties have been parsed.
    virtual void setModels(const svModelMap& WXUNUSED(models)) {}

    //! Informs this device about the subcircuits defined in the netlist.
    //! This function is called after all properties have been parsed.
    virtual void setSubcircuits(const svSubcircuitMap& WXUNUSED(subcircuits)) {}

    //! Returns true if there's no specific symbol for this device.
    virtual bool isGeneric() const
        { return false; }

public:     // drawing functions

    // IMPORTANT: wxPoint containing 'grid positions' are points containing integer
    //            coordinates eventually negative. wxPoint containing 'pixel positions'
    //            are instead points referred to a specific grid spacing and are always
    //            positive.

    //! Draws this device on the given GC placing the first node of the device at
    //! the given grid position. Note that the conversion between the grid position 'x'
    //! and the pixel position 'y' is computed as: <tt>y = x*gridSpacing</tt>.
    virtual void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const = 0;

    //! Returns the area (in grid units, relative to the first node) around which the text is written.
    virtual wxRect2DDouble getTextAnchor() const
        {
            const int left = getLeftmostGridNodePosition(), top = getTopmostGridNodePosition();
            return wxRect2DDouble(left, top, getRightmostGridNodePosition() - left, getBottommostGridNodePosition() - top);
        }

    //! Returns the area in pixels around which the text is drawn.
    virtual wxRect2DDouble getDrawnTextAnchor(unsigned int gridSpacing) const
        {
            const wxRect bb = getRealBoundingBox(gridSpacing);
            return wxRect2DDouble(bb.x, bb.y, bb.width, bb.height);
        }

    //! Returns the areas (in grid units, relative to the first node) which can't be under a text.
    virtual std::vector<wxRect2DDouble> getTextObstacles() const
        {
            wxRect2DDouble area = getTextAnchor();
            area.Inset(area.m_width > 0 ? 0 : -0.25, area.m_height > 0 ? 0 : -0.25);
            return { area };
        }

    //! Returns the best place for the text, when there's nothing else around.
    virtual svTextPlacement getDefaultTextPlacement() const
        {
            // Tall parts read best with their annotation on the right.
            // Horizontal parts keep the annotation centered above.
            const wxRect2DDouble anchor = getTextAnchor();
            return { anchor.m_height >= anchor.m_width ? svTextSide::Right : svTextSide::Above, 0 };
        }

    //! Returns the area (in grid units) used by the text written by drawWithDesc().
    wxRect2DDouble getTextRect() const
        { return getTextRect(getDefaultTextPlacement()); }
    wxRect2DDouble getTextRect(const svTextPlacement& placement) const
        {
            // the real size depends on the font: this is an approximation
            const double height = 1;
            const double width = 0.19 * std::max(getReference().size(), getDescription().size());

            wxRect2DDouble anchor = getTextAnchor();
            anchor.Offset(wxPoint2DDouble(m_position.x, m_position.y));
            const wxPoint2DDouble pt = placement.getPosition(anchor, width, height, 0.3, 1);
            return wxRect2DDouble(pt.m_x, pt.m_y, width, height);
        }

    //! Draws this device annotating next to it also its value.
    //! Returns the area used by the text.
    wxRect2DDouble drawWithDesc(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen,
                                const svTextPlacement& placement) const
        {
            draw(gc, gridSpacing, pen);

            const wxString name = getReference();
            const wxString detail = getDescription();
            const bool showDetail = !detail.empty() && detail != name;
            if (name.empty() && !showDetail)
                return wxRect2DDouble(0, 0, 0, 0);

            // Keep schematic annotations horizontal regardless of component
            // orientation. This is easier to scan than rotating values with
            // the symbol body and matches conventional schematics.
            gc->SetTransform(gc->CreateMatrix());
            wxFont nameFont = getSchematicFont(gridSpacing);
            nameFont.SetWeight(wxFONTWEIGHT_BOLD);
            const wxFont detailFont = getSchematicFont(gridSpacing, true);

            wxDouble nameW = 0, nameH = 0, detailW = 0, detailH = 0;
            wxDouble descent = 0, externalLeading = 0;
            if (!name.empty())
            {
                gc->SetFont(nameFont, *wxBLACK);
                gc->GetTextExtent(name, &nameW, &nameH,
                                  &descent, &externalLeading);
            }
            if (showDetail)
            {
                gc->SetFont(detailFont, *wxBLACK);
                gc->GetTextExtent(detail, &detailW, &detailH,
                                  &descent, &externalLeading);
            }

            const double lineGap = showDetail && !name.empty() ? 1.0 : 0.0;
            const double textW = std::max(nameW, detailW);
            const double textH = nameH + lineGap + detailH;

            // Leave enough white space that ref/value text never visually
            // merges with a component lead or body at the normal 40 px grid.
            const double gap = gridSpacing / 5.0;
            const auto [x, top] = [&] {
                const wxPoint2DDouble pt = placement.getPosition(getDrawnTextAnchor(gridSpacing),
                                                                 textW, textH, gap, gridSpacing);
                return std::pair(pt.m_x, pt.m_y);
            }();

            // the small texts are blurred if they are not aligned with the pixels
            double y = std::round(top);
            const wxRect2DDouble area(x, y, textW, textH);
            if (!name.empty())
            {
                gc->SetFont(nameFont, *wxBLACK);
                const double lineX = x + (textW-nameW)*placement.getAlignment();
                gc->DrawText(name, std::round(lineX), y);
                y = std::round(y + nameH + lineGap);
            }
            if (showDetail)
            {
                gc->SetFont(detailFont, *wxBLACK);
                const double lineX = x + (textW-detailW)*placement.getAlignment();
                gc->DrawText(detail, std::round(lineX), y);
            }
            return area;
        }

    //! Returns the grid position (relative to zero-th node) for the given node index
    //! (which should always be < getNodesCount()).
    //! The grid position for the zero-th node is always (0,0).
    //! Note that the values returned by this function define the (default) orientation
    //! of the component.
    virtual wxPoint getRelativeGridNodePosition(unsigned int nodeIdx) const = 0;

    //! Returns the direction in which a wire should leave the given terminal.
    //! The result is one axis-aligned grid step pointing away from the body of
    //! the component, including the current device rotation.
    virtual wxPoint getRelativeGridNodeDirection(unsigned int nodeIdx) const = 0;

    //! @overload
    //! Returns the grid position for the given node. If this device is
    //! not attached to it, then the function returns ::svInvalidPoint.
    wxPoint getRelativeGridNodePosition(const svNode& node) const
        {
            for (size_t i=0; i<m_nodes.size(); i++)
                if (m_nodes[i] == node)
                    return getRelativeGridNodePosition(i);
            return svInvalidPoint;
        }

    //! Returns the points (relative to the zero-th node) covered by the body of this device,
    //! excluding its nodes. Wires cannot pass there.
    virtual std::vector<wxPoint> getBodyPoints() const
        { return {}; }

    virtual int getTopmostGridNodePosition() const = 0;
    virtual int getLeftmostGridNodePosition() const = 0;
    virtual int getRightmostGridNodePosition() const = 0;
    virtual int getBottommostGridNodePosition() const = 0;

    //! Returns a value between 0 and 1 which indicates the caller the "predisposition"
    //! of this device to be drawn with the given rotation.
    //! A return value of zero means that it cannot be drawn rotated.
    //! A return value of one means that given rotation is ok.
    //! If the device returns the same value for multiple rotation values, it means that it's
    //! equally ok to draw the device in those rotation values.
    virtual double getRotationPredisposition(svRotation /*rot*/) const
        { return 1; }

    //! Returns the rotation value for this device.
    svRotation getRotation() const
        { return m_rotation; }

    //! Sets the rotation value for this device.
    void setRotation(svRotation rot)
        { m_rotation=rot; }

    //! Rotates this device clockwise.
    void rotateClockwise()
        {
            if (m_rotation == SVR_270)
                m_rotation = SVR_0;
            else
                m_rotation = svRotation(int(m_rotation)+1);
        }

    //! Rotates this device counter clockwise.
    void rotateCounterClockwise()
        {
            if (m_rotation == SVR_0)
                m_rotation = SVR_270;
            else
                m_rotation = svRotation(int(m_rotation)-1);
        }

    //! Returns the current position of this device in the grid
    //! (the position returned is the position of the reference node = first node).
    wxPoint getGridPosition() const
        { return m_position; }

    //! Sets the position of this device in the grid.
    void setGridPosition(const wxPoint& pt)
        { m_position=pt; }

    //! Returns the absolute position of the center of this device
    //! (which typically does NOT coincide with the reference's node position).
    wxRealPoint getGridCenterPoint() const
        {
            wxPoint acc;
            for (size_t i=0; i<getNodesCount(); i++)
                acc += getRelativeGridNodePosition(i);

            wxRealPoint center(m_position.x, m_position.y);
            center.x += double(acc.x)/getNodesCount();
            center.y += double(acc.y)/getNodesCount();
            return center;
        }

    //! Returns the bounding box for the devices of this circuit
    //! as relative grid coordinates.
    wxRect getRelativeBoundingBox() const
        {
            wxRect bb;
            bb.SetLeft(getLeftmostGridNodePosition());
            bb.SetRight(getRightmostGridNodePosition());
            bb.SetTop(getTopmostGridNodePosition());
            bb.SetBottom(getBottommostGridNodePosition());
            return bb;
        }

    //! Returns the bounding box for the devices of this circuit
    //! as absolute pixel coordinates.
    virtual wxRect getRealBoundingBox(unsigned int gridSpacing) const = 0;
};

// ----------------------------------------------------------------------------
// external pin device
// ----------------------------------------------------------------------------

class svExternalPin : public svBaseDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svBaseDevice>(*this); }

public:
    svExternalPin(const svNode& node = "")
        { addNode(node); m_name = node; }

    //! Returns nothing because the node name to which this pin is attached is already
    //! printed by the draw() routine of svCircuit!
    wxString getDescription() const override
        { return ""; }

    unsigned int getNodesCount() const override { return 1; }

    wxPoint getRelativeGridNodePosition(unsigned int nodeIdx) const override
    {
        wxASSERT(nodeIdx == 0);
        if (nodeIdx == 0)
            return wxPoint(0,0);
        return svInvalidPoint;
    }

    wxPoint getRelativeGridNodeDirection(unsigned int nodeIdx) const override
    {
        wxASSERT(nodeIdx == 0);
        return rotateGridDirection(wxPoint(0, 1));
    }

    int getTopmostGridNodePosition() const override { return 0; }
    int getLeftmostGridNodePosition() const override { return 0; }
    int getRightmostGridNodePosition() const override { return 0; }
    int getBottommostGridNodePosition() const override { return 0; }

    bool parseSPICEProperty(unsigned int WXUNUSED(j), const std::string& WXUNUSED(prop)) override
    {
        return false;
    }

    char getSPICEid() const override { return 0; }
    std::string getHumanReadableDesc() const override { return "EXTERNAL PIN"; }

    //! The text is near the circle, never over the wire which begins on the other side.
    wxRect2DDouble getTextAnchor() const override
        { return rotateRect(wxRect2DDouble(-0.25, -0.75, 0.5, 0.75), m_rotation); }
    svTextPlacement getDefaultTextPlacement() const override
        { return { getRelativeGridNodeDirection(0u).x != 0 ? svTextSide::Above : svTextSide::Right, 0 }; }
    svBaseDevice* clone() const override { return new svExternalPin(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        wxRealPoint nodePos(0,0);
        double l = gridSpacing/4.0;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        // draw wires
        drawLine(s_path, nodePos, nodePos + wxRealPoint(0, -l));
        s_path.AddCircle(nodePos.x, nodePos.y-2*l, l);
    }

    static void releaseGraphics()
        { s_path.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

// ----------------------------------------------------------------------------
// passive devices
// ----------------------------------------------------------------------------

//! Abstract class which represents two-poles devices.
class svTwoPolesDevice : public svBaseDevice
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svBaseDevice>(*this); }

protected:
    // functions used by static initGraphics() functions of derived classes...
    // i.e. these ones do not need to take the rotation in account
    // (rotations are handled by draw() functions!)
    static wxRealPoint getFirstGridNodePosition() { return wxRealPoint(0,0); }
    static wxRealPoint getSecondGridNodePosition() { return wxRealPoint(0,1); }

public:
    unsigned int getNodesCount() const override { return 2; }

    wxPoint getRelativeGridNodePosition(unsigned int nodeIdx) const override
    {
        // default orientation: vertical
        wxASSERT(nodeIdx <= 1);
        if (nodeIdx == 0) return wxPoint(0,0);
        if (nodeIdx == 1)
        {
            switch (m_rotation)
            {
            case SVR_0: return wxPoint(0,1);
            case SVR_90: return wxPoint(-1,0);
            case SVR_180: return wxPoint(0,-1);
            case SVR_270: return wxPoint(1,0);
            }
        }
        return svInvalidPoint;
    }

    wxPoint getRelativeGridNodeDirection(unsigned int nodeIdx) const override
    {
        wxASSERT(nodeIdx <= 1);
        if (nodeIdx == 0)
            return rotateGridDirection(wxPoint(0, -1));
        if (nodeIdx == 1)
            return rotateGridDirection(wxPoint(0, 1));
        return wxPoint(0, 0);
    }

    int getTopmostGridNodePosition() const override { return m_rotation == SVR_180 ? -1 : 0; }
    int getLeftmostGridNodePosition() const override { return m_rotation == SVR_90 ? -1 : 0; }
    int getRightmostGridNodePosition() const override { return m_rotation == SVR_270 ? +1 : 0; }
    int getBottommostGridNodePosition() const override { return m_rotation == SVR_0 ? +1 : 0; }
};

//! Abstract class which represents resistors, capacitors, inductors.
class svPassiveDevice : public svTwoPolesDevice
{
protected:
    //! The characteristic value of this device (e.g. resistance or capacitance).
    double m_value;

    //! The initial condition for this device.
    double m_ic;

    //! The model name for this device.
    std::string m_modelName;

private:     // serialization functions

    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
    {
        // serialize base class information
        ar & boost::serialization::base_object<svTwoPolesDevice>(*this);

        ar & m_value;
        ar & m_ic;
        ar & m_modelName;
    }

public:
    svPassiveDevice()
    {
        m_value = m_ic = 0;
    }

    wxString getDescription() const override
        {
            if (m_value != 0)
                return svString::formatValue(m_value) + getUnit();
            return m_modelName;
        }

    //! Returns the measurement unit to show after the value.
    virtual wxString getUnit() const
        { return ""; }

    // SPICE line for such kind of devices is something like:
    //   L|C|R{name} {+node} {-node} [model] {value} [IC={initial}]
    bool parseSPICEProperty(unsigned int j, const std::string& prop) override
    {
        wxString strtemp;
        svString str(prop);
        double temp;

        if (str.Upper().StartsWith("IC=", &strtemp))
        {
            // this must be the initial condition property...
            if (!svString(strtemp).getValue(&temp))
            {
                wxLogError("Invalid initial condition for %s: %s", getHumanReadableDesc(), strtemp);
                return false;
            }

            m_ic = temp;
            return true;
        }

        // the value can be written also as e.g. "R=1k"
        if (str.Upper().StartsWith(wxString::Format("%c=", getSPICEid())))
            str = str.Mid(2);
        else if (str.Contains("="))
            return true;            // some other property, e.g. a temperature coefficient

        if (str.getValue(&temp))
        {
            // this must be the {value} property...
            if (m_value == 0)
                m_value = temp;
        }
        else if (j == 0)            // is this the first property after the node list?
            m_modelName = str.ToStdString();

        return true;
    }
};

class svCapacitor : public svPassiveDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svPassiveDevice>(*this); }

public:
    svCapacitor() = default;

    wxString getUnit() const override { return "F"; }

    char getSPICEid() const override { return 'C'; }
    std::string getHumanReadableDesc() const override { return "CAPACITOR"; }
    svBaseDevice* clone() const override { return new svCapacitor(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& firstNodePos = getFirstGridNodePosition();
        const wxRealPoint& secondNodePos = getSecondGridNodePosition()*gridSpacing;
        double w = gridSpacing/4,
               l = 2*gridSpacing/5;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        // draw wires
        drawLine(s_path, firstNodePos, firstNodePos + wxRealPoint(0, l));
        drawLine(s_path, secondNodePos, secondNodePos + wxRealPoint(0, -l));

        // draw plates
        drawLine(s_path, firstNodePos + wxRealPoint(-w, l), firstNodePos + wxRealPoint(w, l));
        drawLine(s_path, secondNodePos + wxRealPoint(-w, -l), secondNodePos + wxRealPoint(w, -l));
    }

    static void releaseGraphics()
        { s_path.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

class svResistor : public svPassiveDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svPassiveDevice>(*this); }

public:
    svResistor() = default;

    char getSPICEid() const override { return 'R'; }
    std::string getHumanReadableDesc() const override { return "RESISTOR"; }
    svBaseDevice* clone() const override { return new svResistor(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& firstNodePos = getFirstGridNodePosition();
        const wxRealPoint& secondNodePos = getSecondGridNodePosition()*gridSpacing;
        double w = gridSpacing/7.0,
               l = gridSpacing/9.0;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        drawLine(s_path, firstNodePos, firstNodePos + wxRealPoint(0, l));
        drawLine(s_path, firstNodePos + wxRealPoint(0, l), firstNodePos + wxRealPoint(w, 2*l));
        drawLine(s_path, firstNodePos + wxRealPoint(w, 2*l), firstNodePos + wxRealPoint(-w, 3*l));
        drawLine(s_path, firstNodePos + wxRealPoint(-w, 3*l), firstNodePos + wxRealPoint(w, 4*l));
        drawLine(s_path, firstNodePos + wxRealPoint(w, 4*l), firstNodePos + wxRealPoint(-w, 5*l));
        drawLine(s_path, firstNodePos + wxRealPoint(-w, 5*l), firstNodePos + wxRealPoint(w, 6*l));
        drawLine(s_path, firstNodePos + wxRealPoint(w, 6*l), firstNodePos + wxRealPoint(-w, 7*l));
        drawLine(s_path, firstNodePos + wxRealPoint(-w, 7*l), firstNodePos + wxRealPoint(0, 8*l));
        drawLine(s_path, firstNodePos + wxRealPoint(0, 8*l), secondNodePos);
    }

    static void releaseGraphics()
        { s_path.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

class svInductor : public svPassiveDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svPassiveDevice>(*this); }

public:
    svInductor() = default;

    wxString getUnit() const override { return "H"; }

    char getSPICEid() const override { return 'L'; }
    std::string getHumanReadableDesc() const override { return "INDUCTOR"; }
    svBaseDevice* clone() const override { return new svInductor(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& firstNodePos = getFirstGridNodePosition();
        const wxRealPoint& secondNodePos = getSecondGridNodePosition()*gridSpacing;
        double l = gridSpacing/4.5;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        // wire lines are automatically drawn together with the two arcs:
        s_path.MoveToPoint(firstNodePos.x, firstNodePos.y);
        s_path.AddArc(firstNodePos.x, firstNodePos.y + 1.5*l, 0.5*l, 3*M_PI/2, M_PI/2, true);
        s_path.MoveToPoint(secondNodePos.x, secondNodePos.y);
        s_path.AddArc(secondNodePos.x, secondNodePos.y - 1.5*l, 0.5*l, M_PI/2, 3*M_PI/2, false);

        // add final arc:
        s_path.MoveToPoint(firstNodePos.x, (firstNodePos.y+secondNodePos.y)/2 + 0.5*l);
        s_path.AddArc(firstNodePos.x, (firstNodePos.y+secondNodePos.y)/2, 0.5*l, M_PI/2, 3*M_PI/2, false);
    }

    static void releaseGraphics()
        { s_path.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

class svDiode : public svPassiveDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svPassiveDevice>(*this); }

public:
    svDiode() = default;

    // SPICE line for such kind of devices is something like:
    //   D{name} {+node} {-node} {model} [{area}] [OFF] [IC={initial}]
    bool parseSPICEProperty(unsigned int j, const std::string& prop) override
    {
        if (j == 0)
            m_modelName = prop;     // NOTE: it may look like a value, e.g. "1N"
        else if (wxString(prop).Upper().StartsWith("IC="))
            return svPassiveDevice::parseSPICEProperty(j, prop);

        return true;
    }

    char getSPICEid() const override { return 'D'; }
    std::string getHumanReadableDesc() const override { return "DIODE"; }
    svBaseDevice* clone() const override { return new svDiode(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& firstNodePos = getFirstGridNodePosition();
        double w = gridSpacing/3.0,
               l = gridSpacing/3.0;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        drawLine(s_path, firstNodePos, firstNodePos + wxRealPoint(0, l));
        drawLine(s_path, firstNodePos + wxRealPoint(-w, l), firstNodePos + wxRealPoint(w, l));
        drawLine(s_path, firstNodePos + wxRealPoint(-w, l), firstNodePos + wxRealPoint(0, 2*l));
        drawLine(s_path, firstNodePos + wxRealPoint(w, l), firstNodePos + wxRealPoint(0, 2*l));
        drawLine(s_path, firstNodePos + wxRealPoint(-w, 2*l), firstNodePos + wxRealPoint(w, 2*l));
        drawLine(s_path, firstNodePos + wxRealPoint(0, 2*l), firstNodePos + wxRealPoint(0, 3*l));
    }

    static void releaseGraphics()
        { s_path.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

// ----------------------------------------------------------------------------
// transistors
// ----------------------------------------------------------------------------

//! Abstract class which represents MOS, BJTs, JFETs.
class svTransistorDevice : public svBaseDevice
{
protected:
    //! The model name for this device.
    std::string m_modelName;

    //! Is the channel type of this transistor P or N ?
    bool m_bNChannel;

    // functions used by static initGraphics() functions of derived classes...
    // i.e. these ones do not need to take the rotation in account
    // (rotations are handled by draw() functions!)
    static wxRealPoint getDrainGridNodePosition() { return wxRealPoint(0,0); }
    static wxRealPoint getGateGridNodePosition() { return wxRealPoint(-1,1); }
    static wxRealPoint getSourceGridNodePosition() { return wxRealPoint(0,2); }

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        {
            ar & boost::serialization::base_object<svBaseDevice>(*this);
            ar & m_modelName;
            ar & m_bNChannel;
        }

public:
    svTransistorDevice()
    {
        m_bNChannel = true;
    }

    wxString getDescription() const override
        { return m_modelName; }

    //! Returns true if the parameters begin with the bulk/substrate node.
    bool hasExtraNode() const
        { return !m_parameters.empty() && m_modelName != m_parameters.substr(0, m_parameters.find(' ')); }

    //! Returns true for N-channel (or NPN) transistors.
    bool isNChannel() const
        { return m_bNChannel; }

    unsigned int getNodesCount() const override { return 3; }

    std::vector<wxPoint> getBodyPoints() const override
        { return { (getRelativeGridNodePosition(0u) + getRelativeGridNodePosition(2u)) / 2 }; }

    wxPoint getRelativeGridNodePosition(unsigned int nodeIdx) const override
    {
        // NOTE:
        // node 0 == drain/collector
        // node 1 == gate/base
        // node 2 == source/emitter

        // default orientation: vertical
        wxASSERT(nodeIdx <= 2);
        if (nodeIdx == 0)
            return wxPoint(0,0);
        if (nodeIdx == 1)
        {
            switch (m_rotation)
            {
            case SVR_0:   return wxPoint(-1,+1);
            case SVR_90:  return wxPoint(-1,-1);
            case SVR_180: return wxPoint(+1,-1);
            case SVR_270: return wxPoint(+1,+1);
            }
        }
        if (nodeIdx == 2)
        {
            switch (m_rotation)
            {
            case SVR_0:   return wxPoint(+0,+2);
            case SVR_90:  return wxPoint(-2,+0);
            case SVR_180: return wxPoint(+0,-2);
            case SVR_270: return wxPoint(+2,+0);
            }
        }
        return svInvalidPoint;
    }

    wxPoint getRelativeGridNodeDirection(unsigned int nodeIdx) const override
    {
        wxASSERT(nodeIdx <= 2);
        if (nodeIdx == 0)
            return rotateGridDirection(wxPoint(0, -1));
        if (nodeIdx == 1)
            return rotateGridDirection(wxPoint(-1, 0));
        if (nodeIdx == 2)
            return rotateGridDirection(wxPoint(0, 1));
        return wxPoint(0, 0);
    }

    int getTopmostGridNodePosition() const override
        {
            switch (m_rotation)
            {
            case SVR_0:   return 0;
            case SVR_90:  return -1;
            case SVR_180: return -2;
            case SVR_270: return 0;
            }
            return 0;
        }
    int getLeftmostGridNodePosition() const override
        {
            switch (m_rotation)
            {
            case SVR_0:   return -1;
            case SVR_90:  return -2;
            case SVR_180: return 0;
            case SVR_270: return 0;
            }
            return 0;
        }
    int getRightmostGridNodePosition() const override
        {
            switch (m_rotation)
            {
            case SVR_0:   return 0;
            case SVR_90:  return 0;
            case SVR_180: return +1;
            case SVR_270: return +2;
            }
            return 0;
        }
    int getBottommostGridNodePosition() const override
        {
            switch (m_rotation)
            {
            case SVR_0:   return +2;
            case SVR_90:  return 0;
            case SVR_180: return 0;
            case SVR_270: return +1;
            }
            return 0;
        }

    // SPICE line for such kind of devices is something like:
    //    J{name} {d} {g} {s} {model} [{area]}
    //    M{name} {d} {g} {s} {sub} {mdl}  [L={value}]  [W={value}]
    //    Q{name} {c} {b} {e} [{subs}] {model} [{area}]
    bool parseSPICEProperty(unsigned int j, const std::string& prop) override
    {
        double temp;
        const wxString str(prop);

        // the first property is the model name or, if there's another name after it,
        // the bulk/substrate node
        if (j == 0)
            m_modelName = prop;
        else if (j == 1 && !str.Contains("=") && str.Upper() != "OFF" && !svString(str).getValue(&temp))
            m_modelName = prop;

        return true;
    }

    void setModels(const svModelMap& models) override
    {
        const wxString name = wxString(m_modelName).Upper();
        const auto it = models.find(name.ToStdString());
        if (it != models.end())
        {
            const wxString type(it->second);
            m_bNChannel = !(type.StartsWith("P") || type == "LPNP");
        }
        else
        {
            // the model is not defined in this netlist: the best we can do is to look at its name
            m_bNChannel = !(name.Contains("PNP") || name.Contains("PMOS") ||
                            name.Contains("PJF") || name.Contains("PFET") || name.Contains("PCH"));
        }
    }
};

class svMOS : public svTransistorDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path, s_pathArrow;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svTransistorDevice>(*this); }

public:
    svMOS() = default;

    char getSPICEid() const override { return 'M'; }
    std::string getHumanReadableDesc() const override { return "MOSFET"; }
    svBaseDevice* clone() const override { return new svMOS(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& drainPos = getDrainGridNodePosition();
        const wxRealPoint& gatePos = getGateGridNodePosition()*gridSpacing;
        const wxRealPoint& sourcePos = getSourceGridNodePosition()*gridSpacing;
        double l = gridSpacing/3.0,
               oxw = gridSpacing/10.0;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        // the two vertical lines
        drawLine(s_path, gatePos + wxRealPoint(gridSpacing/2, -l), gatePos + wxRealPoint(gridSpacing/2, l));
        drawLine(s_path, gatePos + wxRealPoint(gridSpacing/2+oxw, -l-oxw), gatePos + wxRealPoint(gridSpacing/2+oxw, l+oxw));

        // the two horizontal lines
        drawLine(s_path, gatePos + wxRealPoint(gridSpacing/2+oxw, -l), wxRealPoint(drainPos.x, gatePos.y-l));
        drawLine(s_path, gatePos + wxRealPoint(gridSpacing/2+oxw, l), wxRealPoint(drainPos.x, gatePos.y+l));

        // wire lines
        drawLine(s_path, gatePos, gatePos + wxRealPoint(gridSpacing/2, 0));
        drawLine(s_path, drainPos, wxRealPoint(drainPos.x, gatePos.y-l));
        drawLine(s_path, sourcePos, wxRealPoint(sourcePos.x, gatePos.y+l));

        s_pathArrow = gc->CreatePath();
        wxASSERT(!s_pathArrow.IsNull());

        const double arrowSz = gridSpacing/10;
        s_pathArrow.MoveToPoint(-arrowSz,-arrowSz);
        s_pathArrow.AddLineToPoint(-arrowSz,arrowSz);
        s_pathArrow.AddLineToPoint(0,0);
        s_pathArrow.CloseSubpath();
    }

    static void releaseGraphics()
        { s_path.UnRef(); s_pathArrow.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        const wxRealPoint& gatePos = getGateGridNodePosition()*gridSpacing;
        const wxRealPoint& sourcePos = getSourceGridNodePosition()*gridSpacing;
        double l = gridSpacing/3.0,
               oxw = gridSpacing/10.0;

        // draw the symbol
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);

        // draw the arrow
        wxGraphicsMatrix m = gc->GetTransform();
        gc->SetBrush(wxBrush(pen.GetColour()));
        if (m_bNChannel)
        {
            m.Translate(sourcePos.x, gatePos.y+l);
            gc->SetTransform(m);

            gc->FillPath(s_pathArrow, wxODDEVEN_RULE);
        }
        else
        {
            m.Translate(gatePos.x+gridSpacing/2+oxw, gatePos.y+l);
            m.Rotate(M_PI);
            gc->SetTransform(m);

            gc->FillPath(s_pathArrow, wxODDEVEN_RULE);
        }
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

class svBJT : public svTransistorDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path, s_pathArrow;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svTransistorDevice>(*this); }

public:
    svBJT() = default;

    char getSPICEid() const override { return 'Q'; }
    std::string getHumanReadableDesc() const override { return "BJT"; }
    svBaseDevice* clone() const override { return new svBJT(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& collectorPos = getDrainGridNodePosition();
        const wxRealPoint& basePos = getGateGridNodePosition()*gridSpacing;
        const wxRealPoint& emitterPos = getSourceGridNodePosition()*gridSpacing;
        double w = 2*gridSpacing/3.0, l = gridSpacing/3.0;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        // draw wires toward nodes
        drawLine(s_path, basePos, basePos + wxRealPoint(w, 0));
        drawLine(s_path, collectorPos, collectorPos + wxRealPoint(0, w));
        drawLine(s_path, emitterPos, emitterPos + wxRealPoint(0, -w));

        // draw the symbol itself
        drawLine(s_path, basePos + wxRealPoint(w, -l), basePos + wxRealPoint(w, l));
        drawLine(s_path, basePos + wxRealPoint(w, 0), collectorPos + wxRealPoint(0, w));
        drawLine(s_path, basePos + wxRealPoint(w, 0), emitterPos + wxRealPoint(0, -w));

        s_pathArrow = gc->CreatePath();
        wxASSERT(!s_pathArrow.IsNull());

        const double arrowSz = gridSpacing/10;
        s_pathArrow.MoveToPoint(-arrowSz*2,-arrowSz);
        s_pathArrow.AddLineToPoint(-arrowSz*2,+arrowSz);
        s_pathArrow.AddLineToPoint(0,0);
        s_pathArrow.CloseSubpath();
    }

    static void releaseGraphics()
        { s_path.UnRef(); s_pathArrow.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        const wxRealPoint& basePos = getGateGridNodePosition()*gridSpacing;
        const wxRealPoint& emitterPos = getSourceGridNodePosition()*gridSpacing;
        double w = 2*gridSpacing/3.0;

        // draw the symbol
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);

        // draw the arrow
        wxGraphicsMatrix m = gc->GetTransform();
        gc->SetBrush(wxBrush(pen.GetColour()));
        if (m_bNChannel)
        {
            m.Translate(emitterPos.x, emitterPos.y-w);
            m.Rotate(M_PI/4);
            gc->SetTransform(m);

            gc->FillPath(s_pathArrow, wxODDEVEN_RULE);
        }
        else
        {
            m.Translate(basePos.x+w, basePos.y);
            m.Rotate(5*M_PI/4);
            gc->SetTransform(m);

            gc->FillPath(s_pathArrow, wxODDEVEN_RULE);
        }
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

class svJFET : public svTransistorDevice
{
    //! The graphics path. Filled by initGraphics(), it's used by draw() for painting.
    static wxGraphicsPath s_path, s_pathArrow;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svTransistorDevice>(*this); }

public:
    svJFET() = default;

    char getSPICEid() const override { return 'J'; }
    std::string getHumanReadableDesc() const override { return "JFET"; }
    svBaseDevice* clone() const override { return new svJFET(*this); }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& drainPos = getDrainGridNodePosition();
        const wxRealPoint& gatePos = getGateGridNodePosition()*gridSpacing;
        const wxRealPoint& sourcePos = getSourceGridNodePosition()*gridSpacing;
        double w = gridSpacing/2.0, l = gridSpacing/3.0,
               ext = gridSpacing/10.0;

        s_path = gc->CreatePath();
        wxASSERT(!s_path.IsNull());

        // the channel
        drawLine(s_path, gatePos + wxRealPoint(w, -l-ext), gatePos + wxRealPoint(w, l+ext));

        // the two horizontal lines
        drawLine(s_path, gatePos + wxRealPoint(w, -l), wxRealPoint(drainPos.x, gatePos.y-l));
        drawLine(s_path, gatePos + wxRealPoint(w, l), wxRealPoint(sourcePos.x, gatePos.y+l));

        // wire lines
        drawLine(s_path, gatePos, gatePos + wxRealPoint(w, 0));
        drawLine(s_path, drainPos, wxRealPoint(drainPos.x, gatePos.y-l));
        drawLine(s_path, sourcePos, wxRealPoint(sourcePos.x, gatePos.y+l));

        s_pathArrow = gc->CreatePath();
        wxASSERT(!s_pathArrow.IsNull());

        const double arrowSz = gridSpacing/10.0;
        s_pathArrow.MoveToPoint(-arrowSz*2,-arrowSz);
        s_pathArrow.AddLineToPoint(-arrowSz*2,+arrowSz);
        s_pathArrow.AddLineToPoint(0,0);
        s_pathArrow.CloseSubpath();
    }

    static void releaseGraphics()
        { s_path.UnRef(); s_pathArrow.UnRef(); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        const wxRealPoint& gatePos = getGateGridNodePosition()*gridSpacing;
        double w = gridSpacing/2.0;

        // draw the symbol
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_path);

        // draw the arrow on the gate; it points toward the channel for N-channel devices
        wxGraphicsMatrix m = gc->GetTransform();
        gc->SetBrush(wxBrush(pen.GetColour()));
        if (m_bNChannel)
            m.Translate(gatePos.x+w, gatePos.y);
        else
        {
            m.Translate(gatePos.x+w-gridSpacing/5.0, gatePos.y);
            m.Rotate(M_PI);
        }
        gc->SetTransform(m);
        gc->FillPath(s_pathArrow, wxODDEVEN_RULE);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_path, gridSpacing); }
};

// ----------------------------------------------------------------------------
// independent sources
// ----------------------------------------------------------------------------

class svSource : public svTwoPolesDevice
{
protected:
    //! The graphics paths. Filled by initGraphics(), they're used by draw() for painting.
    static wxGraphicsPath s_pathIndipendent,    // a circle
                          s_pathDipendent,      // a rombo
                          s_pathCurrentArrow,
                          s_pathVoltageSigns;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svTwoPolesDevice>(*this); }

public:

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing)
    {
        const wxRealPoint& plusPos = getFirstGridNodePosition();
        const wxRealPoint& minusPos = getSecondGridNodePosition()*gridSpacing;
        double r = gridSpacing/4,
               w = gridSpacing/12.0;
        double arrowSz = gridSpacing/10.0;

        s_pathIndipendent = gc->CreatePath();
        wxASSERT(!s_pathIndipendent.IsNull());
        drawLine(s_pathIndipendent, plusPos, plusPos + wxRealPoint(0,r));
        drawLine(s_pathIndipendent, minusPos, minusPos + wxRealPoint(0,-r));
        s_pathIndipendent.AddCircle(plusPos.x, (plusPos.y+minusPos.y)/2, r);

        s_pathDipendent = gc->CreatePath();
        wxASSERT(!s_pathDipendent.IsNull());
        drawLine(s_pathDipendent, plusPos, plusPos + wxRealPoint(0,r));
        drawLine(s_pathDipendent, minusPos, minusPos + wxRealPoint(0,-r));
        drawLine(s_pathDipendent, plusPos + wxRealPoint(0,r), plusPos + wxRealPoint(r,2*r));
        drawLine(s_pathDipendent, plusPos + wxRealPoint(0,r), plusPos + wxRealPoint(-r,2*r));
        drawLine(s_pathDipendent, minusPos + wxRealPoint(0,-r), minusPos + wxRealPoint(r,-2*r));
        drawLine(s_pathDipendent, minusPos + wxRealPoint(0,-r), minusPos + wxRealPoint(-r,-2*r));

        s_pathCurrentArrow = gc->CreatePath();
        wxASSERT(!s_pathCurrentArrow.IsNull());
        // in SPICE the current flows from the first node to the second one through the source
        s_pathCurrentArrow.MoveToPoint(minusPos.x-arrowSz,minusPos.y-r-w-arrowSz);
        s_pathCurrentArrow.AddLineToPoint(minusPos.x+arrowSz,minusPos.y-r-w-arrowSz);
        s_pathCurrentArrow.AddLineToPoint(minusPos.x,minusPos.y-r-w);
        s_pathCurrentArrow.CloseSubpath();

        s_pathVoltageSigns = gc->CreatePath();
        wxASSERT(!s_pathVoltageSigns.IsNull());

        // draw the plus
        drawLine(s_pathVoltageSigns, plusPos + wxRealPoint(-w,1.7*r), plusPos + wxRealPoint(w,1.7*r));
        drawLine(s_pathVoltageSigns, plusPos + wxRealPoint(0,1.7*r - w), plusPos + wxRealPoint(0,1.7*r + w));

        // draw the minus
        drawLine(s_pathVoltageSigns, minusPos + wxRealPoint(-w,-1.5*r), minusPos + wxRealPoint(w,-1.5*r));
    }

    static void releaseGraphics()
    {
        s_pathIndipendent.UnRef();
        s_pathDipendent.UnRef();
        s_pathCurrentArrow.UnRef();
        s_pathVoltageSigns.UnRef();
    }

public:
    //! Returns true if the given property is the beginning of the definition of a
    //! controlled source which is not linear, e.g. "VALUE={...}" or "POLY(2)".
    static bool isExpression(const wxString& prop)
    {
        static constexpr std::array keywords = { "VALUE", "TABLE", "LAPLACE", "FREQ", "POLY" };
        return std::ranges::any_of(keywords, [&](const char* keyword) {
            wxString rest;
            return prop.Upper().StartsWith(keyword, &rest) &&
                   (rest.empty() || rest[0] == '=' || rest[0] == '(' || rest[0] == '{');
        });
    }

    void drawCurrentArrow(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const
    {
        gc->SetBrush(wxBrush(pen.GetColour()));
        gc->FillPath(s_pathCurrentArrow, wxODDEVEN_RULE);

        const wxRealPoint& plusPos = getFirstGridNodePosition();
        const wxRealPoint& minusPos = getSecondGridNodePosition()*gridSpacing;
        double r = gridSpacing/4.0,
               w = gridSpacing/12.0;
        drawLine(gc, plusPos + wxRealPoint(0,r+w), minusPos + wxRealPoint(0,-r-w));
    }
};

/*
   EXPONENTIAL
    EXP( {v1} {v2} {trise_delay} {tau_rise} {tfall_delay} {tau_fall) )
   PULSE
    PULSE( {v1} {v2} {tdelay} {trise} {tfall} {width} {period} )
   PIECE WISE LINEAR
    PWL( {time1} {v1} {time2} {v2} ... {time3} {v3} )
   SINGLE FREQUENCY FM
    SFFM( {voffset} {vpeak} {fcarrier} {mod_index} {fsignal} )
   SINE WAVE
    SIN( {voffset} {vpeak} {freq} {tdelay} {damp_factor} {phase} )
*/
class svIndipendentSource : public svSource
{
    //! The DC value; it's valid only if m_bHasValue is true.
    double m_value;
    bool m_bHasValue;

    //! The rest of the definition of this source, e.g. "AC 1" or "SIN(0 1 1k)".
    std::string m_waveform;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int version)
        {
            ar & boost::serialization::base_object<svSource>(*this);
            ar & m_value;
            if (version >= 1)
            {
                ar & m_bHasValue;
                ar & m_waveform;
            }
        }

public:
    svIndipendentSource() { m_value = 0; m_bHasValue = false; }

    wxString getDescription() const override
        {
            wxString ret;
            if (m_bHasValue)
                ret = svString::formatValue(m_value) + (getSPICEid() == 'I' ? "A" : "V");
            if (!ret.empty() && !m_waveform.empty())
                ret += " ";
            return shortenText(ret + m_waveform);
        }

    // SPICE line for such kind of devices is something like:
    // I|V{name} {+node} {-node} [[DC] {value}] [AC {mag} [{phase}]]
    // I|V{name} {+node} {-node} [[DC] {value}] {waveform}
    bool parseSPICEProperty(unsigned int WXUNUSED(j), const std::string& prop) override
    {
        svString str(prop);
        double temp;

        if (m_waveform.empty() && !m_bHasValue)
        {
            if (str.Upper() == "DC")
                return true;
            if (str.Upper().StartsWith("DC="))
                str = str.Mid(3);
            if (str.getValue(&temp))
            {
                m_value = temp;
                m_bHasValue = true;
                return true;
            }
        }

        // this is an expression, the AC keyword or a waveform like SIN(...):
        // we don't need to understand it, just to show it
        if (!m_waveform.empty())
            m_waveform += " ";
        m_waveform += str.ToStdString();

        return true;
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_pathIndipendent, gridSpacing); }
};

class svISource : public svIndipendentSource
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svIndipendentSource>(*this); }

public:
    svISource() = default;

    char getSPICEid() const override { return 'I'; }
    std::string getHumanReadableDesc() const override { return "CURRENT SOURCE"; }
    svBaseDevice* clone() const override { return new svISource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->SetBrush(*wxWHITE_BRUSH);
        gc->StrokePath(s_pathIndipendent);
        drawCurrentArrow(gc, gridSpacing, pen);
    }
};

class svVSource : public svIndipendentSource
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svIndipendentSource>(*this); }

public:
    svVSource() = default;

    char getSPICEid() const override { return 'V'; }
    std::string getHumanReadableDesc() const override { return "VOLTAGE SOURCE"; }
    svBaseDevice* clone() const override { return new svVSource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->SetBrush(*wxWHITE_BRUSH);
        gc->StrokePath(s_pathIndipendent);
        gc->StrokePath(s_pathVoltageSigns);
    }
};

// ----------------------------------------------------------------------------
// controlled sources
// ----------------------------------------------------------------------------
/*
E device - Voltage Controlled Voltage Source  VCVS.
   E{name} {+node} {-node} {+cntrl} {-cntrl} {gain}
   E{name} {+node} {-node} POLY({value}) {{+cntrl} {-cntrl}}* {{coeff}}*
    Examples:
    EBUFF   1   2  10  11  1.0
    EAMP   13   0  POLY(1)  26  0  500

G device - Voltage Controlled Current Source  VCCS.
    G{name} {+node} {-node} {+control} {-control} {gain}
    Examples:
    GBUFF   1   2  10  11  1.0


VALUE
   E|G{name} {+node} {-node} VALUE {expression}
    Examples:
    GMULT 1 0 VALUE = { V(3)*V(5,6)*100 }
    ERES 1 3 VALUE = { I(VSENSE)*10K }

TABLE
   E|G{name} {+node} {-node} TABLE {expression} = (invalue, outvalue)*
    Examples:
    ECOMP 3 0 TABLE {V(1,2)} = (-1MV 0V) (1MV, 10V)
LAPLACE
   E|G{name} {+node} {-node} LAPLACE {expression} {s expression}
    Examples:
    ELOPASS 4 0 LAPLACE {V(1)} {10 / (s/6800 + 1)}
FREQ
   E|G{name} {+node} {-node} FREQ  {expression} (freq, gain, phase)*
    Examples:
    EAMP 5 0 FREQ {V(1)} (1KZ, 10DB, 0DEG) (10KHZ, 0DB, -90DEG)
POLY
 E|G{name} {+node} {-node} POLY(dim) {inputs X} {coeff k0,k1,...} [IC=value]
    Examples:
    EAMP 3 0 POLY(1) (2,0)  0 500
    EMULT2 3 0 POLY(2) (1,0) (2,0)  0 0 0 0 1
    ESUM3 6 0 POLY(3) (3,0) (4,0) (5,0)  0 1.2 0.5 1.2
     COEFFICIENTS
    POLY(1)
    y = k0  +  k1*X1  +  k2*X1*X1  +   k3*X1*X1*X1  + ...
    POLY(2)
    y = k0    + k1*X1        +  k2*X2       +
              + k3*X1*X1     +  k4*X2*X1    +  k5*X2*X2    +
          + k6*X1*X1*X1  +  k7*X2*X1*X1 +  k8*X2*X2*X1 +
          + k9*X2*X2*X2  +  ...
    POLY(3)
    y = k0    + k1*X1     +  k2*X2     +  k3*X3    +
          + k4*X1*X1  +  k5*X2*X1  +  k6*X3*X1 +
          + k7*X2*X2  +  k8*X2*X3  +  k9*X3*X3 + ...

F device - Current Controlled Current Source  CCCS.
    F{name} {+node} {-node} {vsource name} {gain}
    Examples:
    FSENSE  1   2  VSENSE  10.0

H device - Current Controlled Voltage Source CCVS.
   H{name} {+node} {-node} {vsource name} {gain}
   H{name} {+node} {-node} POLY({value}) { {vsource name} }* {{coeff}}*

*/
class svVoltageControlledSource : public svSource
{
    double m_gain;
    std::string m_value;
    std::string m_ctrlNode1;
    std::string m_ctrlNode2;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        {
            ar & boost::serialization::base_object<svSource>(*this);
            ar & m_gain;
            ar & m_value;
            ar & m_ctrlNode1;
            ar & m_ctrlNode2;
        }

public:
    svVoltageControlledSource() { m_gain = 0; }

    wxString getDescription() const override
        {
            if (!m_value.empty())
                return shortenText(m_value);
            if (m_ctrlNode1.empty() || m_ctrlNode2.empty())
                return "";

            // the control nodes are not drawn, thus show them here
            const wxString ctrl = wxString::Format("V(%s,%s)", m_ctrlNode1, m_ctrlNode2);
            return m_gain != 0 ? svString::formatValue(m_gain) + "*" + ctrl : ctrl;
        }

    // SPICE line for such kind of devices is something like:
    //  E|G{name} {+node} {-node} {+cntrl} {-cntrl} {gain}
    //  E|G{name} {+node} {-node} VALUE {expression}
    //  E|G{name} {+node} {-node} TABLE {expression} = (invalue, outvalue)*
    //  E|G{name} {+node} {-node} LAPLACE {expression} {s expression}
    //  E|G{name} {+node} {-node} FREQ  {expression} (freq, gain, phase)*
    //  E|G{name} {+node} {-node} POLY(dim) {inputs X} {coeff k0,k1,...} [IC=value]
    bool parseSPICEProperty(unsigned int j, const std::string& prop) override
    {
        svString str(prop);

        if (!m_value.empty())
            return true;       // discard every other property: this is not a linear source

        if (j == 0)
        {
            if (isExpression(str))
                m_value = prop;
            else
                m_ctrlNode1 = prop;
        }
        else if (j == 1)
            m_ctrlNode2 = prop;
        else if (j == 2)
            str.getValue(&m_gain);      // it may also be an expression: in that case it's ignored

        return true;
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_pathDipendent, gridSpacing); }
};

class svESource : public svVoltageControlledSource
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svVoltageControlledSource>(*this); }
public:
    svESource() = default;

    char getSPICEid() const override { return 'E'; }
    std::string getHumanReadableDesc() const override { return "VOLTAGE-CONTROLLED VOLTAGE SOURCE"; }
    svBaseDevice* clone() const override { return new svESource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->SetBrush(*wxWHITE_BRUSH);
        gc->StrokePath(s_pathDipendent);
        gc->StrokePath(s_pathVoltageSigns);
    }
};

class svGSource : public svVoltageControlledSource
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svVoltageControlledSource>(*this); }

public:
    svGSource() = default;

    char getSPICEid() const override { return 'G'; }
    std::string getHumanReadableDesc() const override { return "VOLTAGE-CONTROLLED CURRENT SOURCE"; }
    svBaseDevice* clone() const override { return new svGSource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->SetBrush(*wxWHITE_BRUSH);
        gc->StrokePath(s_pathDipendent);
        drawCurrentArrow(gc, gridSpacing, pen);
    }
};

//! Abstract class for the sources controlled by the current which flows in a voltage source.
class svCurrentControlledSource : public svSource
{
    double m_gain = 0;
    std::string m_value;
    std::string m_ctrlSource;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        {
            ar & boost::serialization::base_object<svSource>(*this);
            ar & m_gain;
            ar & m_value;
            ar & m_ctrlSource;
        }

public:
    wxString getDescription() const override
        {
            if (!m_value.empty())
                return shortenText(m_value);
            if (m_ctrlSource.empty())
                return "";

            const wxString ctrl = wxString::Format("I(%s)", m_ctrlSource);
            return m_gain != 0 ? svString::formatValue(m_gain) + "*" + ctrl : ctrl;
        }

    // SPICE line for such kind of devices is something like:
    //  F|H{name} {+node} {-node} {vsource name} {gain}
    //  F|H{name} {+node} {-node} POLY(dim) {vsource names} {coeff k0,k1,...}
    bool parseSPICEProperty(unsigned int j, const std::string& prop) override
    {
        if (!m_value.empty())
            return true;       // discard every other property: this is not a linear source

        if (j == 0)
            (isExpression(prop) ? m_value : m_ctrlSource) = prop;
        else if (j == 1)
            svString(prop).getValue(&m_gain);   // it may also be an expression: in that case it's ignored
        return true;
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_pathDipendent, gridSpacing); }
};

class svFSource : public svCurrentControlledSource
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svCurrentControlledSource>(*this); }

public:
    char getSPICEid() const override { return 'F'; }
    std::string getHumanReadableDesc() const override { return "CURRENT-CONTROLLED CURRENT SOURCE"; }
    svBaseDevice* clone() const override { return new svFSource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_pathDipendent);
        drawCurrentArrow(gc, gridSpacing, pen);
    }
};

class svHSource : public svCurrentControlledSource
{
private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        { ar & boost::serialization::base_object<svCurrentControlledSource>(*this); }

public:
    char getSPICEid() const override { return 'H'; }
    std::string getHumanReadableDesc() const override { return "CURRENT-CONTROLLED VOLTAGE SOURCE"; }
    svBaseDevice* clone() const override { return new svHSource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_pathDipendent);
        gc->StrokePath(s_pathVoltageSigns);
    }
};

//! A source defined by an expression:  B{name} {+node} {-node} I|V={expression}
class svBehavioralSource : public svSource
{
    std::string m_expression;

    bool isCurrent() const
        { return !m_expression.empty() && std::toupper((unsigned char)m_expression[0]) == 'I'; }

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
        {
            ar & boost::serialization::base_object<svSource>(*this);
            ar & m_expression;
        }

public:
    wxString getDescription() const override
        { return shortenText(m_expression); }

    bool parseSPICEProperty(unsigned int j, const std::string& prop) override
    {
        m_expression += (j > 0 ? " " : "") + prop;
        return true;
    }

    char getSPICEid() const override { return 'B'; }
    std::string getHumanReadableDesc() const override { return "BEHAVIORAL SOURCE"; }
    svBaseDevice* clone() const override { return new svBehavioralSource(*this); }

    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override
    {
        setupGC(gc, gridSpacing, pen);
        gc->StrokePath(s_pathDipendent);
        if (isCurrent())
            drawCurrentArrow(gc, gridSpacing, pen);
        else
            gc->StrokePath(s_pathVoltageSigns);
    }

    wxRect getRealBoundingBox(unsigned int gridSpacing) const override
        { return getRealBoundingBoxFromPath(s_pathDipendent, gridSpacing); }
};

// ----------------------------------------------------------------------------
// blocks
// ----------------------------------------------------------------------------

//! A box with a pin for each node: it's used for the instances of subcircuits (X) and for the
//! devices without a specific symbol.
class svBlock : public svBaseDevice
{
    char m_id;

    //! The name of the subcircuit or all the properties of the other devices.
    std::string m_text;

    //! The names of the pins; if empty, their numbers are used.
    std::vector<std::string> m_pinNames;

    //! The positions of the pins with SVR_0, computed when needed by getPins().
    mutable std::vector<wxPoint> m_pins;

    //! True if it's drawn as a triangle; computed by getPins().
    mutable bool m_opAmp = false;

    //! The width of the body with SVR_0, including the pins; computed by getPins().
    mutable int m_width = 0;

    const std::vector<wxPoint>& getPins() const;

    //! Returns the width of the body, including the pins, with SVR_0.
    int getWidth() const;

    //! Returns the number of rows of the body with SVR_0.
    int getRows() const;

    //! Converts a position with SVR_0 to one with the current rotation, relative to the zero-th node.
    wxRealPoint transform(double x, double y) const;
    wxRect2DDouble transform(const wxRect2DDouble& rect) const;

    //! Returns the area with all the pins, relative to the zero-th node.
    struct Extents { int left, top, right, bottom; };
    Extents getExtents() const;

private:     // serialization functions
    friend class boost::serialization::access;

    template<class Archive>
    void serialize(Archive & ar, const unsigned int WXUNUSED(version))
    {
        ar & boost::serialization::base_object<svBaseDevice>(*this);

        int id = m_id;
        ar & id;
        ar & m_text;
        ar & m_pinNames;
        if (id < 'A' || id > 'Z' || m_nodes.empty() ||
            (!m_pinNames.empty() && m_pinNames.size() != m_nodes.size()))
            throw boost::archive::archive_exception(boost::archive::archive_exception::input_stream_error);
        m_id = id;
        m_pins.clear();
    }

public:
    //! The devices drawn as blocks, besides the instances of subcircuits.
    static constexpr std::string_view GENERIC_IDS = "ANOPSTUWYZ";

    explicit svBlock(char id = 'X') : m_id(id) {}

    unsigned int getNodesCount() const override { return m_nodes.size(); }
    unsigned int parseNodesCount(const wxArrayString& args) const override;
    bool parseSPICEProperty(unsigned int j, const std::string& prop) override;
    void setSubcircuits(const svSubcircuitMap& subcircuits) override;

    wxString getDescription() const override;
    char getSPICEid() const override { return m_id; }
    std::string getHumanReadableDesc() const override;
    bool isGeneric() const override { return !isSubcircuit() && !isOpAmp(); }
    svBaseDevice* clone() const override { return new svBlock(*this); }

    //! Returns the name of the subcircuit; it's empty for the other devices.
    std::string getSubcircuitName() const
        { return isSubcircuit() ? m_text : ""; }

    bool isSubcircuit() const
        { return m_id == 'X'; }

    //! Returns true if a voltage-controlled voltage source is the model of an ideal operational
    //! amplifier: in this case svBlock('E') should be used instead of svESource.
    //! The arguments are those which follow the name in the netlist.
    static bool isIdealOpAmp(const wxString& name, const wxArrayString& args);

    //! Returns the (eventually shortened) name of the given pin.
    wxString getPinName(size_t idx) const;

    //! Returns true if this is an operational amplifier (or a comparator), according to the names of its pins.
    bool isOpAmp() const;

    //! Returns the body with the current rotation, relative to the zero-th node, in grid units.
    wxRect2DDouble getBodyRect() const;

    //! Returns the direction of the given pin with SVR_0.
    wxPoint getPinDirection(unsigned int nodeIdx) const;

    //! Returns true if the given pin is on the right side with SVR_0.
    bool isRightPin(unsigned int nodeIdx) const { return getPinDirection(nodeIdx).x > 0; }

    wxPoint getRelativeGridNodePosition(unsigned int nodeIdx) const override;
    wxPoint getRelativeGridNodeDirection(unsigned int nodeIdx) const override;
    std::vector<wxPoint> getBodyPoints() const override;

    int getTopmostGridNodePosition() const override { return getExtents().top; }
    int getLeftmostGridNodePosition() const override { return getExtents().left; }
    int getRightmostGridNodePosition() const override { return getExtents().right; }
    int getBottommostGridNodePosition() const override { return getExtents().bottom; }

    wxRect2DDouble getTextAnchor() const override;
    wxRect2DDouble getDrawnTextAnchor(unsigned int gridSpacing) const override;
    std::vector<wxRect2DDouble> getTextObstacles() const override;
    svTextPlacement getDefaultTextPlacement() const override;
    void draw(wxGraphicsContext* gc, unsigned int gridSpacing, const wxPen& pen) const override;
    wxRect getRealBoundingBox(unsigned int gridSpacing) const override;
};

// version 1: added svIndipendentSource::m_bHasValue and m_waveform
BOOST_CLASS_VERSION(svIndipendentSource, 1)
BOOST_CLASS_VERSION(svBaseDevice, 1)






// ----------------------------------------------------------------------------
// device factory
// ----------------------------------------------------------------------------

class svDeviceFactory
{
    static svBaseDeviceArray s_registered;

public:
    static void registerDevice(svBaseDevice* dev)
        { s_registered.push_back(dev); }

    //! Returns a device with an identifier matching the given character.
    //! Note that the ownership of the pointer is transferred to the caller.
    static svBaseDevice* getDeviceMatchingIdentifier(wxUniChar dev);

    static void registerAllDevices();

    template<class Archive>
    static void registerAllDevicesForSerialization(Archive& ar)
    {
        ar.template register_type<svExternalPin>();
        ar.template register_type<svCapacitor>();
        ar.template register_type<svResistor>();
        ar.template register_type<svInductor>();
        ar.template register_type<svDiode>();
        ar.template register_type<svISource>();
        ar.template register_type<svVSource>();
        ar.template register_type<svMOS>();
        ar.template register_type<svBJT>();
        ar.template register_type<svJFET>();
        ar.template register_type<svGSource>();
        ar.template register_type<svESource>();

        // NOTE: the order is part of the file format: append the new devices here
        ar.template register_type<svFSource>();
        ar.template register_type<svHSource>();
        ar.template register_type<svBehavioralSource>();
        ar.template register_type<svBlock>();
    }

    static void initGraphics(wxGraphicsContext* gc, unsigned int gridSpacing);
    static void releaseGraphics();
    static void unregisterAllDevices();
};

#endif          // DEVICES_H_
