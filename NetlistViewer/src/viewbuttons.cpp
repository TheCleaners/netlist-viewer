/////////////////////////////////////////////////////////////////////////////
// Name:        viewbuttons.cpp
// Purpose:     The buttons drawn over the schematic
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wx.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "viewbuttons.h"

namespace
{

//! Draws the icon in a square with the given center; r is half of its side.
void drawIcon(wxGraphicsContext* gc, svCommand command, double x, double y, double r)
{
    const auto line = [&](double x1, double y1, double x2, double y2) {
        gc->StrokeLine(x + x1*r, y + y1*r, x + x2*r, y + y2*r);
    };

    switch (command)
    {
    case svCommand::ZoomIn:
        line(0, -1, 0, 1);
        [[fallthrough]];
    case svCommand::ZoomOut:
        line(-1, 0, 1, 0);
        break;

    case svCommand::ResetView:          // the corners of a frame
        for (const int sx : { -1, 1 })
            for (const int sy : { -1, 1 })
            {
                line(sx, sy, sx*0.35, sy);
                line(sx, sy, sx, sy*0.35);
            }
        break;

    case svCommand::ToggleFlat:         // some boxes connected in the same sheet
        for (const auto& [left, top] : { std::pair(-1.0, -1.0), std::pair(0.2, -1.0), std::pair(-0.4, 0.2) })
            gc->DrawRectangle(x + left*r, y + top*r, 0.8*r, 0.8*r);
        line(-0.2, -0.6, 0.2, -0.6);
        break;

    case svCommand::ToggleGrid:
        for (const double d : { -1.0, -1.0/3, 1.0/3, 1.0 })
        {
            line(d, -1, d, 1);
            line(-1, d, 1, d);
        }
        break;

    case svCommand::Back:
        line(1, 0, -1, 0);
        line(-1, 0, -0.3, -0.7);
        line(-1, 0, -0.3, 0.7);
        break;

    case svCommand::Up:
        line(0, 1, 0, -1);
        line(0, -1, -0.7, -0.3);
        line(0, -1, 0.7, -0.3);
        break;

    case svCommand::Preferences:        // a gear
        gc->DrawEllipse(x - 0.62*r, y - 0.62*r, 1.24*r, 1.24*r);
        gc->DrawEllipse(x - 0.22*r, y - 0.22*r, 0.44*r, 0.44*r);
        for (int i=0; i<8; i++)
        {
            const double angle = i*std::numbers::pi/4;
            line(0.62*std::cos(angle), 0.62*std::sin(angle), std::cos(angle), std::sin(angle));
        }
        break;

    default:
        wxFAIL_MSG("no icon for this command");
    }
}

} // namespace

void svViewButtons::setLayout(const wxSize& window, int size)
{
    m_window = window;
    m_size = size;
}

wxRect svViewButtons::getRect(size_t idx) const
{
    const int gap = m_size/6, margin = m_size/2;
    const int fromBottom = int(m_commands.size() - idx);
    return wxRect(m_window.x - margin - m_size, m_window.y - margin - fromBottom*m_size - (fromBottom-1)*gap,
                  m_size, m_size);
}

wxRect svViewButtons::getArea() const
{
    if (m_commands.empty())
        return wxRect();
    return getRect(0).Union(getRect(m_commands.size()-1)).Inflate(2);
}

std::optional<svCommand> svViewButtons::hitTest(const wxPoint& pt) const
{
    for (size_t i=0; i<m_commands.size(); i++)
        if (getRect(i).Contains(pt))
            return m_commands[i];
    return std::nullopt;
}

void svViewButtons::draw(wxGraphicsContext* gc, double opacity, std::optional<svCommand> hovered) const
{
    for (size_t i=0; i<m_commands.size(); i++)
    {
        const bool hover = hovered == m_commands[i];
        const double alpha = std::clamp(opacity * (hover ? 1.0 : 0.6), 0.0, 1.0);
        const auto colour = [&](int red, int green, int blue) {
            return wxColour(red, green, blue, int(alpha*255));
        };
        if (alpha <= 0)
            continue;

        const wxRect rc = getRect(i);
        gc->SetPen(wxPen(colour(150, 150, 150), 1));
        gc->SetBrush(wxBrush(hover ? colour(215, 230, 250) : colour(245, 245, 245)));
        gc->DrawRoundedRectangle(rc.x, rc.y, rc.width, rc.height, m_size/6.0);

        gc->SetPen(wxPen(colour(40, 40, 40), std::max(1, m_size/16)));
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        drawIcon(gc, m_commands[i], rc.x + rc.width/2.0, rc.y + rc.height/2.0, m_size*0.26);
    }
}
