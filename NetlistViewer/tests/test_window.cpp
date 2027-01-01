/////////////////////////////////////////////////////////////////////////////
// Name:        test_window.cpp
// Purpose:     Tests of the window, with simulated mouse and keyboard events
// Licence:     MIT licence
//
// This test needs a display, which can be a virtual one, e.g.:  xvfb-run make check_window
/////////////////////////////////////////////////////////////////////////////

// everything used by app.cpp must be included before making its private members available
#include <wx/wx.h>
#include <wx/aui/framemanager.h>
#include <wx/cmdline.h>
#include <wx/config.h>
#include <wx/dataview.h>
#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/graphics.h>
#include <wx/memconf.h>
#include <wx/stdpaths.h>
#include <wx/stopwatch.h>
#include <wx/treectrl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <expected>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <boost/archive/text_iarchive.hpp>
#include <boost/archive/text_oarchive.hpp>
#include "netlist.h"
#include "devices.h"
#include "document.h"
#include "router.h"

// there's already a main() here
#undef wxIMPLEMENT_APP
#define wxIMPLEMENT_APP(app) wxIMPLEMENT_APP_NO_MAIN(app)
#define private public
#include "../src/app.cpp"
#undef private

static int g_failures = 0;

#define CHECK(cond) \
    do { if (!(cond)) { g_failures++; printf("%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static const char* const NETLIST =
    "* amplifier\nV1 in 0 1\nX1 in out amp\n"
    ".subckt amp a b\nQ1 b m e NPN\nR1 a m 1k\nR2 m 0 2k\nR3 e 0 3k\nC1 e 0 1u\nR4 b c 4k\nV2 c 0 5\n.ends\n.end\n";

constexpr size_t TOP_DEVICES = 2, INNER_DEVICES = 9 /* with 2 pins */, FLAT_DEVICES = 8;

class WindowTest
{
    SpiceViewerFrame* m_frame;
    SpiceViewerCanvas* m_canvas;

    static void processEvents(int ms = 60)
    {
        const wxStopWatch watch;
        while (watch.Time() < ms)
        {
            wxYield();
            wxMilliSleep(5);
        }
    }

    void mouse(wxEventType type, const wxPoint& pt, wxMouseButton button = wxMOUSE_BTN_NONE, int modifiers = 0)
    {
        wxMouseEvent event(type);
        event.SetPosition(pt);
        event.SetLeftDown(button == wxMOUSE_BTN_LEFT);
        event.SetMiddleDown(button == wxMOUSE_BTN_MIDDLE);
        event.SetShiftDown(modifiers & wxMOD_SHIFT);
        event.SetControlDown(modifiers & wxMOD_CONTROL);
        event.SetEventObject(m_canvas);
        m_canvas->HandleWindowEvent(event);
    }

    void wheel(const wxPoint& pt, int rotation, int modifiers = 0)
    {
        wxMouseEvent event(wxEVT_MOUSEWHEEL);
        event.SetPosition(pt);
        event.m_wheelRotation = rotation;
        event.m_wheelDelta = 120;
        event.SetShiftDown(modifiers & wxMOD_SHIFT);
        event.SetControlDown(modifiers & wxMOD_CONTROL);
        m_canvas->HandleWindowEvent(event);
    }

    void key(int code, int modifiers = 0)
    {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.m_keyCode = code;
        event.SetShiftDown(modifiers & wxMOD_SHIFT);
        event.SetControlDown(modifiers & wxMOD_CONTROL);
        event.SetAltDown(modifiers & wxMOD_ALT);
        m_frame->OnKey(event);
    }

    void undo() { key('Z', wxMOD_CONTROL); }
    void redo() { key('Z', wxMOD_CONTROL | wxMOD_SHIFT); }

    //! Clicks one of the buttons over the schematic; returns false if there isn't.
    bool click(svCommand command)
    {
        const wxSize size = m_canvas->GetClientSize();
        for (int y=0; y<size.y; y+=4)
            for (int x=size.x-1; x>size.x-100; x-=4)
                if (const wxPoint pt(x, y); m_canvas->m_buttons.hitTest(pt) == command)
                {
                    mouse(wxEVT_MOTION, pt);
                    mouse(wxEVT_LEFT_DOWN, pt, wxMOUSE_BTN_LEFT);
                    mouse(wxEVT_LEFT_UP, pt);
                    return true;
                }
        return false;
    }

    size_t count() const { return m_canvas->GetCircuit().getDevices().size(); }
    svBaseDevice* device(size_t i) const { return m_canvas->GetCircuit().getDevices().at(i); }

    wxPoint center(size_t i) const
    {
        const wxRect rect = device(i)->getRealBoundingBox(m_canvas->m_gridSize);
        return wxPoint(rect.x + rect.width/2, rect.y + rect.height/2) + m_canvas->m_offset;
    }

    void drag(size_t i, int steps, bool rotate = false, bool drop = true)
    {
        const wxPoint from = center(i), to = from + wxPoint(steps*int(m_canvas->m_gridSize), 0);
        mouse(wxEVT_LEFT_DOWN, from, wxMOUSE_BTN_LEFT);
        CHECK(m_canvas->m_idxDraggedDev == int(i));
        mouse(wxEVT_MOTION, to, wxMOUSE_BTN_LEFT);
        if (rotate)
            mouse(wxEVT_RIGHT_UP, to, wxMOUSE_BTN_LEFT);
        if (drop)
            mouse(wxEVT_LEFT_UP, to);
    }

    std::vector<svPlacement> placements() const
    {
        std::vector<svPlacement> ret;
        for (const auto* dev : m_canvas->GetCircuit().getDevices())
            ret.push_back({ dev->getGridPosition(), dev->getRotation() });
        return ret;
    }

    std::vector<svGridEdgeSet> wires() const
    {
        std::vector<svGridEdgeSet> ret;
        for (const auto& net : m_canvas->GetCircuit().getRoutes())
            ret.push_back(net.edges);
        return ret;
    }

    void open()
    {
        svCircuitArray circuits;
        CHECK(svParserSPICE().parse(circuits, NETLIST));
        m_frame->ShowParsedNetlist(circuits);
        processEvents();
    }

    void testCircuits();
    void testView();
    void testDragging();
    void testSelection();
    void testUndo();
    void testArrange();
    void testButtons();
    void testPreferences();
    void testMissingSubcircuit();
    void testDocument();

public:
    explicit WindowTest(SpiceViewerFrame* frame) : m_frame(frame), m_canvas(frame->m_canvas) {}
    void run();
};

void WindowTest::testCircuits()
{
    open();
    CHECK(m_frame->m_current == 0 && count() == TOP_DEVICES);

    // open the subcircuit and go back in all the possible ways
    mouse(wxEVT_LEFT_DCLICK, center(1), wxMOUSE_BTN_LEFT);
    CHECK(m_frame->m_current == 1 && count() == INNER_DEVICES);
    CHECK(click(svCommand::Up) && m_frame->m_current == 0);
    CHECK(click(svCommand::Back) && m_frame->m_current == 1);
    key(WXK_BACK);
    CHECK(m_frame->m_current == 0);
    key(WXK_LEFT, wxMOD_ALT);
    CHECK(m_frame->m_current == 1);
    m_frame->m_tree->SelectItem(m_frame->m_treeItems[0]);
    CHECK(m_frame->m_current == 0);

    // everything in one sheet; the subcircuit doesn't contain others
    CHECK(click(svCommand::ToggleFlat) && m_frame->IsFlat() && count() == FLAT_DEVICES);
    m_frame->ShowCircuit(1);
    CHECK(!m_frame->IsFlat() && count() == INNER_DEVICES);
    m_frame->ShowCircuit(0);
    CHECK(m_frame->IsFlat());
    key('F');
    CHECK(!m_frame->IsFlat() && count() == TOP_DEVICES);
}

void WindowTest::testView()
{
    open();
    m_frame->ShowCircuit(1);
    processEvents();

    // the whole schematic must be visible
    const wxRect2DDouble area = m_canvas->GetCircuit().getDrawnArea();
    const wxPoint offset = m_canvas->m_offset;
    const unsigned int grid = m_canvas->m_gridSize;
    CHECK(area.GetLeft()*grid + offset.x >= 0 && area.GetTop()*grid + offset.y >= 0);
    CHECK(area.GetRight()*grid + offset.x <= m_canvas->GetClientSize().x &&
          area.GetBottom()*grid + offset.y <= m_canvas->GetClientSize().y);

    // the wheel scrolls; with a modifier it zooms around the mouse
    const wxPoint pt(300, 200);
    wheel(pt, -120);
    CHECK(m_canvas->m_gridSize == grid && m_canvas->m_offset == offset + wxPoint(0, -PAN_STEP));
    const auto underMouse = [&] {
        return wxRealPoint(pt - m_canvas->m_offset)/double(m_canvas->m_gridSize);
    };
    const wxRealPoint before = underMouse();
    for (int i=0; i<4; i++)
        wheel(pt, 120, wxMOD_SHIFT);
    const unsigned int zoomed = m_canvas->m_gridSize;
    CHECK(zoomed > grid && std::hypot(underMouse().x - before.x, underMouse().y - before.y) < 0.2);
    wheel(pt, 120, wxMOD_CONTROL);
    CHECK(m_canvas->m_gridSize > zoomed);
    for (int i=0; i<90; i++)
        wheel(pt, -120, wxMOD_SHIFT);
    CHECK(m_canvas->m_gridSize == MIN_GRID_SIZE);
    for (int i=0; i<90; i++)
        wheel(pt, 120, wxMOD_SHIFT);
    CHECK(m_canvas->m_gridSize == MAX_GRID_SIZE);

    key('1');
    CHECK(m_canvas->m_gridSize == DEFAULT_GRID_SIZE);
    key('0');
    CHECK(m_canvas->m_offset == offset && m_canvas->m_gridSize == grid);
}

void WindowTest::testDragging()
{
    open();
    m_frame->ShowCircuit(1);
    const wxPoint offset = m_canvas->m_offset, pos = device(0)->getGridPosition(), pt = center(0), delta(70, 30);

    // SHIFT moves the sheet, not the device; the middle button does the same
    mouse(wxEVT_LEFT_DOWN, pt, wxMOUSE_BTN_LEFT, wxMOD_SHIFT);
    mouse(wxEVT_MOTION, pt + delta, wxMOUSE_BTN_LEFT, wxMOD_SHIFT);
    mouse(wxEVT_LEFT_UP, pt + delta);
    CHECK(m_canvas->m_offset == offset + delta && device(0)->getGridPosition() == pos && !m_canvas->HasCapture());
    mouse(wxEVT_MIDDLE_DOWN, pt, wxMOUSE_BTN_MIDDLE);
    mouse(wxEVT_MOTION, pt - delta, wxMOUSE_BTN_MIDDLE);
    mouse(wxEVT_MIDDLE_UP, pt - delta);
    CHECK(m_canvas->m_offset == offset);

    // the moved devices stay there when another circuit is shown
    drag(0, 3);
    CHECK(device(0)->getGridPosition() == pos + wxPoint(3, 0) && m_canvas->m_offset == offset);
    m_frame->ShowCircuit(0);
    m_frame->ShowCircuit(1);
    CHECK(device(0)->getGridPosition() == pos + wxPoint(3, 0));
}

void WindowTest::testSelection()
{
    open();
    m_frame->ShowCircuit(1);
    const auto original = placements();
    const wxPoint offset = m_canvas->m_offset;
    const auto& selection = m_canvas->m_selection;
    const wxSize size = m_canvas->GetClientSize();

    // dragging an empty area draws a rectangle, without moving anything
    const wxPoint corner(1, size.y - 2);
    CHECK(m_canvas->HitTest(corner) == wxNOT_FOUND && m_canvas->HitTest(wxPoint(1, 1)) == wxNOT_FOUND);
    mouse(wxEVT_LEFT_DOWN, corner, wxMOUSE_BTN_LEFT);
    mouse(wxEVT_MOTION, wxPoint(size.x - 2, 1), wxMOUSE_BTN_LEFT);
    processEvents();
    CHECK(m_canvas->m_selecting && selection.size() == count());
    mouse(wxEVT_MOTION, corner + wxPoint(2, -2), wxMOUSE_BTN_LEFT);
    CHECK(selection.empty());
    mouse(wxEVT_MOTION, wxPoint(size.x - 2, 1), wxMOUSE_BTN_LEFT);
    mouse(wxEVT_LEFT_UP, wxPoint(size.x - 2, 1));
    CHECK(!m_canvas->m_selecting && !m_canvas->HasCapture() && selection.size() == count());
    CHECK(m_canvas->m_offset == offset && placements() == original && m_frame->m_moves.empty());

    // CTRL changes the selection; a click selects only one device, or nothing
    mouse(wxEVT_LEFT_DOWN, center(0), wxMOUSE_BTN_LEFT, wxMOD_CONTROL);
    mouse(wxEVT_LEFT_UP, center(0));
    CHECK(selection.size() == count() - 1 && !selection.contains(0));
    drag(2, 0);
    CHECK(selection == std::set<size_t>{ 2 });
    mouse(wxEVT_LEFT_DOWN, center(0), wxMOUSE_BTN_LEFT, wxMOD_CONTROL);
    mouse(wxEVT_LEFT_UP, center(0));
    CHECK((selection == std::set<size_t>{ 0, 2 }));

    // move and rotate both with a single change
    drag(2, 3);
    auto moved = placements();
    for (size_t i=0; i<count(); i++)
        CHECK(moved[i].pos == original[i].pos + wxPoint(selection.contains(i) ? 3 : 0, 0));
    CHECK(m_frame->m_moves.size() == 1 && selection.size() == 2);
    drag(2, 6, true);
    moved = placements();
    const wxPoint before = original[0].pos - original[2].pos, after = moved[0].pos - moved[2].pos;
    CHECK(after == wxPoint(-before.y, before.x));
    CHECK(moved[0].rotation == (original[0].rotation + 1) % 4 && moved[1] == original[1]);
    undo();
    undo();
    CHECK(placements() == original && m_frame->m_movesDone == 0);

    // nothing can go outside of the sheet, and the distances don't change
    key('A', wxMOD_CONTROL);
    CHECK(selection.size() == count());
    drag(0, -40);
    moved = placements();
    for (size_t i=0; i<count(); i++)
    {
        CHECK(moved[i].pos - moved[0].pos == original[i].pos - original[0].pos);
        CHECK(moved[i].pos.x + device(i)->getLeftmostGridNodePosition() >= 1);
    }
    undo();

    key(WXK_ESCAPE);
    CHECK(selection.empty());
    key('A', wxMOD_CONTROL);
    m_frame->ShowCircuit(0);
    CHECK(selection.empty());
}

void WindowTest::testUndo()
{
    open();
    undo();         // there's nothing to do
    redo();
    m_frame->ShowCircuit(1);
    const auto original = placements();
    const auto originalWires = wires();
    drag(0, 0);
    CHECK(m_frame->m_moves.empty());

    drag(0, 3);
    drag(0, 2, true);
    const auto moved = placements();
    const auto movedWires = wires();
    CHECK(moved[0].pos == original[0].pos + wxPoint(5, 0) && moved[0].rotation != original[0].rotation);
    undo();
    CHECK(device(0)->getGridPosition() == original[0].pos + wxPoint(3, 0) && device(0)->getRotation() == original[0].rotation);

    // the circuit which changes must be shown again
    m_frame->ShowCircuit(0);
    key('F');
    undo();
    CHECK(m_frame->m_current == 1 && placements() == original && wires() == originalWires);
    for (int i=0; i<3; i++)
        redo();
    CHECK(placements() == moved && wires() == movedWires);

    // the same with the flat view
    m_frame->ShowCircuit(0);
    CHECK(m_frame->IsFlat());
    const auto flat = placements();
    drag(1, 2);
    key('F');
    undo();
    CHECK(m_frame->IsFlat() && placements() == flat);

    // a device which is still being dragged
    drag(1, 1, false, false);
    key('F');
    CHECK(!m_frame->IsFlat());
    undo();
    CHECK(m_frame->IsFlat() && placements() == flat);
    drag(1, 1, false, false);
    undo();
    CHECK(placements() == flat && !m_canvas->HasCapture());

    // the device must be visible
    drag(1, 1);
    m_canvas->Pan(wxPoint(5000, 5000));
    undo();
    CHECK(wxRect(m_canvas->GetClientSize()).Contains(center(1)));

    drag(1, 1, false, false);
    open();
    CHECK(m_frame->m_moves.empty() && m_frame->m_movesDone == 0);
    if (m_frame->m_settings.flat)
        key('F');
}

void WindowTest::testArrange()
{
    open();
    m_frame->ShowCircuit(1);
    const auto original = placements();
    key('L', wxMOD_CONTROL);
    CHECK(m_frame->m_moves.empty());        // it's already so

    drag(0, 4, true);
    const auto moved = placements();
    key('L', wxMOD_CONTROL);
    CHECK(placements() == original && m_frame->m_moves.size() == 2);
    undo();
    CHECK(placements() == moved);
    undo();
    CHECK(placements() == original);
}

void WindowTest::testButtons()
{
    open();
    svSettings settings = m_frame->m_settings;
    settings.buttons = svButtonsMode::Fade;
    m_frame->SetSettings(settings);
    mouse(wxEVT_MOTION, wxPoint(50, 50));
    CHECK(m_canvas->m_opacity == 1);
    processEvents(2800);
    CHECK(m_canvas->m_opacity == 0);
    mouse(wxEVT_MOTION, wxPoint(51, 50));
    CHECK(m_canvas->m_opacity == 1);

    settings.buttons = svButtonsMode::Always;
    m_frame->SetSettings(settings);
}

void WindowTest::testPreferences()
{
    key(',', wxMOD_CONTROL);
    CHECK(m_frame->m_preferences && m_frame->m_preferences->IsShown());
    if (!m_frame->m_preferences)
        return;

    // a key which is not used is accepted immediately...
    const auto press = [&](svShortcutDialog& dialog, int code, int modifiers = 0) {
        wxKeyEvent event(wxEVT_CHAR_HOOK);
        event.m_keyCode = code;
        event.SetShiftDown(modifiers & wxMOD_SHIFT);
        event.SetControlDown(modifiers & wxMOD_CONTROL);
        dialog.HandleWindowEvent(event);
        processEvents(20);
    };
    auto* preferences = m_frame->m_preferences;
    const auto shown = [&](svCommand command) { return preferences->m_keys->GetTextValue(int(command), 1); };
    {
        svShortcutDialog dialog(preferences, m_frame->m_settings, svCommand::ToggleGrid);
        dialog.Show();
        press(dialog, WXK_CONTROL);
        CHECK(!dialog.m_accepted && dialog.m_modifiers == wxMOD_CONTROL);
        press(dialog, WXK_F13 + 40);
        CHECK(!dialog.m_accepted);
        press(dialog, WXK_F1);              // used by the menu
        CHECK(!dialog.m_accepted && !dialog.m_replace->IsEnabled());
        press(dialog, 'Z', wxMOD_CONTROL);  // ...while the others must be confirmed
        CHECK(!dialog.m_accepted && dialog.m_replace->IsEnabled());
        press(dialog, 'H');
        CHECK(dialog.m_accepted && dialog.getKey() == svKey{ 'H' });
        preferences->setKey(svCommand::ToggleGrid, dialog.getKey());
    }
    CHECK(shown(svCommand::ToggleGrid) == "H");
    preferences->setKey(svCommand::ToggleFlat, svKey{ 'Z', wxMOD_CONTROL });
    CHECK(shown(svCommand::ToggleFlat) == "Ctrl+Z" && shown(svCommand::Undo).empty());
    preferences->setKey(svCommand::Undo, svKey{ 'Z', wxMOD_CONTROL });
    preferences->setKey(svCommand::ToggleFlat, svKey{ 'F' });

    const bool grid = m_frame->m_settings.showGrid;
    key('G');
    CHECK(m_frame->m_settings.showGrid == grid);
    key('H');
    CHECK(m_frame->m_settings.showGrid != grid);
    key('F');
    CHECK(m_frame->m_settings.flat);
    m_frame->RememberFolder(wxFileName::GetTempDir() + wxFileName::GetPathSeparator() + "a.cir");
    CHECK(!m_frame->m_settings.folder.empty());
    CHECK(svSettings::load(*wxConfigBase::Get()) == m_frame->m_settings);

    // a new window starts in the same way
    auto* other = new SpiceViewerFrame("test");
    CHECK(other->m_settings.flat && other->GetMenuBar()->IsChecked(SpiceViewer_FirstCommand + int(svCommand::ToggleFlat)));
    other->Destroy();
    key('F');
    preferences->Hide();
}

void WindowTest::testMissingSubcircuit()
{
    svCircuitArray circuits;
    CHECK(svParserSPICE().parse(circuits, "V1 a 0 1\nX1 a 0 b missing\n"));
    m_frame->ShowParsedNetlist(circuits);
    CHECK(m_frame->m_hierarchy.size() == 2);
    m_frame->ShowCircuit(1);
    processEvents();
    CHECK(m_frame->GetStatusBar()->GetStatusText().Contains("not defined"));
}

void WindowTest::testDocument()
{
    open();
    m_frame->ShowCircuit(1);
    processEvents();
    const wxString path = wxFileName::CreateTempFileName("netlistviewer");

    drag(0, 3);
    const auto moved = placements();
    m_canvas->ZoomTo(47, wxPoint(100, 100));
    m_canvas->Pan(wxPoint(-30, 20));
    const auto view = m_canvas->GetView();
    const wxPoint offset = m_canvas->m_offset;
    CHECK(view && m_frame->SaveDocument(path));

    open();
    CHECK(m_frame->m_current == 0 && !m_canvas->GetView());
    CHECK(m_frame->OpenDocument(path));
    CHECK(m_frame->m_current == 1 && placements() == moved && m_frame->m_moves.empty());
    CHECK(m_canvas->m_gridSize == 47 && m_canvas->m_offset == offset);

    // the devices moved in the flat view too
    open();
    key('F');
    CHECK(m_frame->IsFlat());
    drag(1, 2);
    const auto flat = placements();
    const auto flatView = m_canvas->GetView();
    CHECK(m_frame->SaveDocument(path));
    key('F');
    open();
    CHECK(m_frame->OpenDocument(path));
    CHECK(m_frame->IsFlat() && placements() == flat && m_canvas->GetView() == flatView);
    key('F');

    // the files of the old versions contain only one circuit
    {
        std::ofstream os(path.ToStdString());
        boost::archive::text_oarchive archive(os);
        svDeviceFactory::registerAllDevicesForSerialization(archive);
        archive << std::as_const(m_canvas->m_ckt);
    }
    const size_t devices = count();
    open();
    CHECK(m_frame->OpenDocument(path));
    CHECK(m_frame->m_hierarchy.size() == 1 && count() == devices);

    // nothing changes if the file can't be read
    wxFile(path, wxFile::write).Write("garbage");
    wxLogNull noLog;
    CHECK(!m_frame->OpenDocument(path) && count() == devices);
    wxRemoveFile(path);
}

void WindowTest::run()
{
    processEvents(300);
    testCircuits();
    testView();
    testDragging();
    testSelection();
    testUndo();
    testArrange();
    testButtons();
    testPreferences();
    testMissingSubcircuit();
    testDocument();
}

int main(int argc, char** argv)
{
    argc = 1;
    wxConfigBase::Set(new wxMemoryConfig);      // don't change the settings of the user
    if (!wxEntryStart(argc, argv) || !wxTheApp->CallOnInit())
    {
        printf("Cannot open the window: is there a display?\n");
        return 2;
    }
    delete wxLog::SetActiveTarget(new wxLogStderr);

    auto* frame = dynamic_cast<SpiceViewerFrame*>(wxTheApp->GetTopWindow());
    CHECK(frame && dynamic_cast<wxMemoryConfig*>(wxConfigBase::Get()));
    if (g_failures == 0)
    {
        WindowTest(frame).run();
        frame->Close(true);
        CHECK(wxConfigBase::Get()->HasGroup("Window"));     // its position and its size
        wxYield();
    }
    wxTheApp->OnExit();
    wxEntryCleanup();

    if (g_failures == 0)
        printf("All window tests passed\n");
    else
        printf("%d check(s) failed\n", g_failures);
    return g_failures != 0;
}
