/////////////////////////////////////////////////////////////////////////////
// Name:        viewbuttons.h
// Purpose:     The buttons drawn over the schematic
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _VIEWBUTTONS_H_
#define _VIEWBUTTONS_H_

#include <optional>
#include <vector>

#include <wx/graphics.h>

#include "settings.h"

//! A column of buttons in the bottom right corner of a window. They are drawn by the window
//! itself because not all the platforms support transparent child windows.
class svViewButtons
{
public:
    //! Sets the available buttons, from the top to the bottom.
    void setCommands(const std::vector<svCommand>& commands)
        { m_commands = commands; }

    //! Updates the position; the size of each button is in pixels.
    void setLayout(const wxSize& window, int size);

    std::optional<svCommand> hitTest(const wxPoint& pt) const;

    //! Returns the area used by all the buttons.
    wxRect getArea() const;

    //! Draws the buttons with the given opacity; the hovered one is always more visible.
    void draw(wxGraphicsContext* gc, double opacity, std::optional<svCommand> hovered) const;

private:
    wxRect getRect(size_t idx) const;

    std::vector<svCommand> m_commands;
    wxSize m_window;
    int m_size = 32;
};

#endif      // _VIEWBUTTONS_H_
