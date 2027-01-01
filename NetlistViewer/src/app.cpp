/////////////////////////////////////////////////////////////////////////////
// Name:        app.cpp
// Purpose:     Spice Viewer application entry point
// Author:      Francesco Montorsi
// Created:     28/05/2010
// Copyright:   (c) Francesco Montorsi
// Licence:     GPL license
/////////////////////////////////////////////////////////////////////////////

// ============================================================================
// declarations
// ============================================================================

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------
 
// For compilers that support precompilation, includes "wx/wx.h".
#include "wx/wxprec.h"


// for all others, include the necessary headers (this file is usually all you
// need because it includes almost all "standard" wxWidgets headers)
#ifndef WX_PRECOMP
    #include "wx/wx.h"
#endif

#include <wx/aboutdlg.h>
#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/file.h>
#include <wx/dcmemory.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/stdpaths.h>
#include <wx/filename.h>

#include "netlist.h"
#include "devices.h"
#include "document.h"
#include "flatten.h"
#include "ltspice.h"
#include "settings.h"
#include "viewbuttons.h"
#include <wx/aui/framemanager.h>
#include <wx/config.h>
#include <wx/treectrl.h>
#include <wx/stopwatch.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

#define SW_VERSION_STR         "0.4"
#define SW_COPYRIGHT_STR       "(C) 2010-2025"
#define HELP_PAGE              "https://github.com/f18m/netlist-viewer/issues"

// file dialog filters
#define FILTER_NETLISTVIEWERSCHEMATIC_FILES \
    "NetlistViewer schematic (*.nvs)|*.nvs"
#define FILTER_SPICENETLIST_FILES \
    "Netlists and LTspice schematics (*.net;*.cir;*.ckt;*.asc)|*.net;*.cir;*.ckt;*.asc"
#define FILTER_ALL_FILES \
    "All files (*.*)|*.*"

#define FILTER_SPICENETLIST \
    FILTER_SPICENETLIST_FILES "|" \
    FILTER_ALL_FILES

#define FILTER_NETLISTVIEWERSCHEMATIC \
    FILTER_NETLISTVIEWERSCHEMATIC_FILES "|" \
    FILTER_ALL_FILES

static const unsigned int DEFAULT_GRID_SIZE = 40;
static constexpr int MIN_GRID_SIZE = 4;
static constexpr int MAX_GRID_SIZE = 200;
static constexpr double ZOOM_STEP = 1.15;
static constexpr int PAN_STEP = 60;             // in pixels
static constexpr int FADE_DELAY = 1500;         // in milliseconds

struct svHeadlessOptions
{
    wxString inputPath;
    wxString outputPath;
    wxString circuit;       // the circuit to show; if empty, it's chosen automatically
    bool flat = false;      // put the contents of the subcircuits in the same sheet
    bool arrange = false;   // ignore the original positions
    bool showHelp = false;

    svHeadlessOptions() = default;
};

class svScopedLogTarget
{
    wxLog* m_previous;

public:
    explicit svScopedLogTarget(wxLog* target)
        : m_previous(wxLog::SetActiveTarget(target))
    {
    }

    ~svScopedLogTarget()
    {
        wxLog::SetActiveTarget(m_previous);
    }
};

static bool HasHeadlessCommandLineArguments(int argc, wxChar** argv)
{
    for (int i=1; i<argc; i++)
    {
        const wxString arg(argv[i]);
        if (arg == wxT("-i") || arg == wxT("--input") ||
            arg == wxT("-o") || arg == wxT("--output") ||
            arg == wxT("-h") || arg == wxT("--help"))
        {
            return true;
        }
    }

    return false;
}

static void PrintCommandLineUsage(FILE* stream, const wxString& programName)
{
    wxFprintf(stream,
        wxT("Netlist Viewer\n")
        wxT("Usage:\n")
        wxT("  %s\n")
        wxT("  %s --input <netlist> --output <image.png|schematic.asc> [--circuit <name>] [--flat]\n")
        wxT("  %s --help\n")
        wxT("\n")
        wxT("Options:\n")
        wxT("  -i, --input <netlist>    SPICE/PSpice netlist to render.\n")
        wxT("  -a, --arrange            Ignore the original positions of a LTspice schematic.\n")
        wxT("  -o, --output <file>      PNG image or LTspice schematic (.asc) to create.\n")
        wxT("  -c, --circuit <name>     Circuit or subcircuit to show, if there's more than one.\n")
        wxT("  -f, --flat               Put the contents of the subcircuits in the same sheet.\n")
        wxT("  -h, --help               Show this help.\n"),
        programName.c_str(), programName.c_str(), programName.c_str());
}

static bool ParseHeadlessCommandLine(int argc, wxChar** argv,
                                     svHeadlessOptions* options,
                                     wxString* error)
{
    for (int i = 1; i < argc; ++i)
    {
        const wxString arg(argv[i]);

        if (arg == wxT("-h") || arg == wxT("--help"))
        {
            options->showHelp = true;
        }
        else if (arg == wxT("-i") || arg == wxT("--input"))
        {
            if (!options->inputPath.empty())
            {
                *error = wxT("The input path was specified more than once.");
                return false;
            }
            if (++i >= argc)
            {
                *error = wxT("Missing path after --input.");
                return false;
            }
            options->inputPath = argv[i];
        }
        else if (arg == wxT("-o") || arg == wxT("--output"))
        {
            if (!options->outputPath.empty())
            {
                *error = wxT("The output path was specified more than once.");
                return false;
            }
            if (++i >= argc)
            {
                *error = wxT("Missing path after --output.");
                return false;
            }
            options->outputPath = argv[i];
        }
        else if (arg == wxT("-f") || arg == wxT("--flat"))
            options->flat = true;
        else if (arg == wxT("-a") || arg == wxT("--arrange"))
            options->arrange = true;
        else if (arg == wxT("-c") || arg == wxT("--circuit"))
        {
            if (++i >= argc)
            {
                *error = wxT("Missing name after --circuit.");
                return false;
            }
            options->circuit = argv[i];
        }
        else
        {
            *error = wxString::Format(wxT("Unknown option: %s"), arg.c_str());
            return false;
        }
    }

    if (options->showHelp)
        return true;

    if (options->inputPath.empty() || options->outputPath.empty())
    {
        *error = wxT("Headless rendering requires both --input and --output.");
        return false;
    }

    wxFileName outputFile(options->outputPath);
    if (outputFile.GetExt().CmpNoCase(wxT("png")) != 0 && outputFile.GetExt().CmpNoCase(wxT("asc")) != 0)
    {
        *error = wxT("The output path must use the .png or .asc extension.");
        return false;
    }

    return true;
}

//! Loads a netlist or a LTspice schematic.
static std::expected<svCircuitArray, wxString> LoadCircuits(const wxString& path)
{
    if (wxFileName(path).GetExt().IsSameAs("asc", false))
        return loadLTspice(path);

    svCircuitArray ret;
    if (!svParserSPICE().load(ret, path.ToStdString()))
        return std::unexpected("Error while parsing the netlist file '" + path + "'");
    return ret;
}

//! Saves the given netlist as an image or as a LTspice schematic, according to the extension.
static bool ConvertNetlist(const wxString& inputPath,
                               const wxString& outputPath,
                               const wxString& circuitName,
                               bool flat,
                               bool arrange,
                               wxString* error)
{
    wxFileName inputFile(inputPath);
    if (!inputFile.FileExists())
    {
        *error = wxString::Format(wxT("Input netlist does not exist: %s"), inputPath.c_str());
        return false;
    }

    svCircuitArray subcktArray;
    if (const auto result = LoadCircuits(inputPath); result)
        subcktArray = *result;
    else
    {
        *error = result.error();
        return false;
    }
    if (arrange)
        for (svCircuit& circuit : subcktArray)
            circuit.placeDevices(SVPA_PLACE_NON_OVERLAPPED);

    if (subcktArray.empty())
    {
        *error = wxString::Format(
            wxT("The netlist did not contain a drawable circuit: %s"), inputPath.c_str());
        return false;
    }

    const int index = circuitName.empty() ? 0 : findCircuit(subcktArray, circuitName);
    if (index == wxNOT_FOUND || (circuitName.empty() && subcktArray.size() > 1))
    {
        wxString names;
        for (const auto& item : subcktArray)
            names += wxT("\n  ") + wxString(item.getName());
        if (index == wxNOT_FOUND)
        {
            *error = wxString::Format(wxT("There's no circuit named '%s'. The available ones are:%s"), circuitName, names);
            return false;
        }
        wxFprintf(stderr, wxT("Showing the circuit '%s'. Use --circuit to choose another one:%s\n"),
                  wxString(subcktArray[index].getName()), names);
    }

    svCircuit circuit = flat ? flattenCircuit(subcktArray, index) : subcktArray[index];
    warnAboutGenericDevices(circuit);
    if (circuit.getDevices().empty())
    {
        *error = wxT("The netlist circuit does not contain any supported devices.");
        return false;
    }

    if (!circuit.isPlaced())
        circuit.placeDevices(SVPA_PLACE_NON_OVERLAPPED);

    if (wxFileName(outputPath).GetExt().CmpNoCase(wxT("asc")) == 0)
    {
        const auto result = saveAsLTspice(circuit, outputPath);
        if (!result)
            *error = result.error();
        return result.has_value();
    }

    const wxRect bounds = circuit.getBoundingBox();

    // Device bounds deliberately stay cheap to compute, while wires, junction
    // trunks, rail markers and horizontal annotations can extend past them.
    // Give the renderer a generous safety border here, then let the pixel crop
    // below remove the unused white area from the exported PNG.
    const int width = (bounds.x + bounds.width + 10) * DEFAULT_GRID_SIZE;
    const int height = (bounds.y + bounds.height + 10) * DEFAULT_GRID_SIZE;
    if (width <= 0 || height <= 0)
    {
        *error = wxT("Automatic placement produced an invalid image size.");
        return false;
    }

    wxBitmap bitmap(width, height, 32);
    if (!bitmap.IsOk())
    {
        *error = wxString::Format(
            wxT("Could not allocate an image of %d x %d pixels."), width, height);
        return false;
    }

    wxMemoryDC dc;
    dc.SelectObject(bitmap);
    dc.SetBackground(*wxWHITE_BRUSH);
    dc.Clear();

    wxGraphicsContext* gc = wxGraphicsContext::Create(dc);
    if (!gc)
    {
        dc.SelectObject(wxNullBitmap);
        *error = wxT("Could not create an off-screen graphics context.");
        return false;
    }

    svDeviceFactory::initGraphics(gc, DEFAULT_GRID_SIZE);
    circuit.draw(gc, DEFAULT_GRID_SIZE);
    delete gc;

    dc.SelectObject(wxNullBitmap);

    wxImage image = bitmap.ConvertToImage();
    if (!image.IsOk())
    {
        *error = wxT("Could not convert the rendered schematic to an image.");
        return false;
    }

    // Tighten headless output around the actual schematic. Placement uses
    // generous virtual margins so routing and labels never clip, but exported
    // figures should not carry a large empty canvas into reports.
    const unsigned char* pixels = image.GetData();
    if (pixels)
    {
        int minX = image.GetWidth();
        int minY = image.GetHeight();
        int maxX = -1;
        int maxY = -1;

        for (int y=0; y<image.GetHeight(); y++)
        {
            for (int x=0; x<image.GetWidth(); x++)
            {
                const int idx = (y*image.GetWidth() + x) * 3;
                if (pixels[idx] < 245 ||
                    pixels[idx+1] < 245 ||
                    pixels[idx+2] < 245)
                {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }

        if (maxX >= minX && maxY >= minY)
        {
            const int padding = 24;
            minX = std::max(0, minX-padding);
            minY = std::max(0, minY-padding);
            maxX = std::min(image.GetWidth()-1, maxX+padding);
            maxY = std::min(image.GetHeight()-1, maxY+padding);
            image = image.GetSubImage(
                wxRect(minX, minY, maxX-minX+1, maxY-minY+1));
        }
    }

    if (!image.SaveFile(outputPath, wxBITMAP_TYPE_PNG))
    {
        *error = wxString::Format(wxT("Could not save PNG image: %s"), outputPath.c_str());
        return false;
    }

    return true;
}

// IDs for the controls and the menu commands
enum
{
    SpiceViewer_OpenNVS = wxID_HIGHEST+1,
    SpiceViewer_ShowTree,
    SpiceViewer_PasteNetlist,
    SpiceViewer_Export,
    SpiceViewer_ExportLTspice,
    SpiceViewer_OpenNetlist = wxID_OPEN,
    SpiceViewer_Quit = wxID_EXIT,
    SpiceViewer_Preferences = wxID_PREFERENCES,

    SpiceViewer_Help = wxID_HELP,
    SpiceViewer_About = wxID_ABOUT,

    // the commands of the View menu; one for each svCommand
    SpiceViewer_FirstCommand = wxID_HIGHEST+100
};

// ----------------------------------------------------------------------------
// resources
// ----------------------------------------------------------------------------

#include "icon.xpm"
#include "icon_small.xpm"


// ----------------------------------------------------------------------------
// private classes
// ----------------------------------------------------------------------------

// main application class
class SpiceViewerApp : public wxApp
{
public:
    SpiceViewerApp() = default;

    bool OnInit() override;
    int OnRun() override;
    int OnExit() override;

private:
    bool m_headless = false;
    bool m_devicesRegistered = false;
    int m_headlessExitCode = 0;
};

// the window displaying the schematic
//! Where the user put a device.
struct svPlacement
{
    wxPoint pos;
    svRotation rotation = SVR_0;

    bool operator==(const svPlacement&) const = default;
};

//! The placements of some devices, by their index in the circuit.
using svPlacements = std::vector<std::pair<size_t, svPlacement>>;

class SpiceViewerCanvas: public wxWindow
{
public:
    SpiceViewerCanvas(wxFrame *parent, const svSettings& settings);

    void SetCircuit(const svCircuit& ckt)
    { 
        // the device being dragged (if any) is going to be deleted
        StopDragging();

        m_selection.clear();
        m_ckt = ckt; 
        ResetView();
    }

    const svCircuit& GetCircuit() const
        { return m_ckt; }

    void SetSettings(const svSettings& settings);

    //! Shows/hides the buttons to go to the parent circuit, to the previous one and to put
    //! everything in a single sheet.
    void ShowNavigationButtons(bool up, bool back, bool flat);

    //! Shows the whole schematic; it's not enlarged if it's smaller than the window.
    void ResetView();

    //! Changes the zoom keeping the given point (in window coordinates) in the same place.
    void ZoomTo(double gridSize, const wxPoint& pt);
    void ZoomBy(double factor)
        { ZoomTo(m_zoom*factor, wxPoint(GetClientSize().x/2, GetClientSize().y/2)); }
    void Pan(const wxPoint& delta);

    //! Sets the function called with the name of the instance when the user double clicks a subcircuit.
    void SetSubcircuitHandler(std::function<void(const wxString&)> handler)
        { m_subcircuitHandler = std::move(handler); }

    //! Sets the function called when the user clicks one of the buttons.
    void SetCommandHandler(std::function<void(svCommand)> handler)
        { m_commandHandler = std::move(handler); }

    //! Sets the function called after the user moved or rotated some devices, with the old and the new placements.
    void SetMoveHandler(std::function<void(const svPlacements&, const svPlacements&)> handler)
        { m_moveHandler = std::move(handler); }

    //! Moves some devices, given by their indexes, and makes sure that they are visible.
    void PlaceDevices(const svPlacements& placements);

    void SelectAll();
    void ClearSelection();

    //! Returns what is shown; it's not set if the whole schematic is.
    std::optional<svView> GetView() const;
    void SetView(const svView& view);

    //! Ends any operation with the mouse.
    void StopDragging();

private:        // event handlers
    void OnPaint(wxPaintEvent &event);
    void OnSize(wxSizeEvent &event);
    void OnMouseMove(wxMouseEvent &event);
    void OnMouseDown(wxMouseEvent &event);
    void OnMiddleDown(wxMouseEvent &event);
    void OnMouseUp(wxMouseEvent &event);
    void OnMouseLeave(wxMouseEvent &event);
    void OnMouseWheel(wxMouseEvent &event);
    void OnDoubleClick(wxMouseEvent &event);
    void OnCaptureLost(wxMouseCaptureLostEvent &event);
    void OnFadeTimer(wxTimerEvent &event);

private:        // misc vars
    std::function<void(const wxString&)> m_subcircuitHandler;
    std::function<void(svCommand)> m_commandHandler;
    std::function<void(const svPlacements&, const svPlacements&)> m_moveHandler;
    svSettings m_settings;
    svCircuit m_ckt;
    wxPen m_gridPen;

private:        // the view
    double m_zoom = DEFAULT_GRID_SIZE;              // the exact grid size
    unsigned int m_gridSize = DEFAULT_GRID_SIZE;    // in pixels
    wxPoint m_offset;                               // the origin of the grid in the window
    bool m_automaticView = true;                    // until the user moves or zooms the schematic

    //! Converts a point from window coordinates to those used to draw the circuit.
    wxPoint ToSchematic(const wxPoint& pt) const
        { return pt - m_offset; }
    int HitTest(const wxPoint& pt) const
        { return m_ckt.hitTest(ToSchematic(pt), m_gridSize, m_gridSize/5 /* tolerance in px */); }

    void SetZoom(double gridSize);

private:        // the buttons
    svViewButtons m_buttons;
    std::optional<svCommand> m_hovered, m_pressed;
    double m_opacity = 1;
    wxTimer m_fadeTimer;
    wxStopWatch m_idleTime;         // since the last movement of the mouse

    void SetHovered(std::optional<svCommand> command);
    void ShowButtons();

private:        // vars for dragging
    svBaseDevice* m_pDraggedDev = nullptr;
    wxPoint m_ptDraggedDevOffset; // in pixel coords
    int m_idxDraggedDev = wxNOT_FOUND;
    svPlacements m_dragStart;       // where the selected devices were
    bool m_panning = false;
    wxPoint m_lastPanPoint;

    //! Moves all the selected devices by the given distance in grid units, or by the closest valid one.
    void MoveSelection(wxPoint delta);

    //! Rotates all the selected devices around the dragged one.
    void RotateSelection();
    void StartPanning(const wxPoint& pt);

private:        // the selection
    std::set<size_t> m_selection;           // indexes of the devices
    bool m_selecting = false;               // is the user drawing a rectangle?
    wxPoint m_selectionStart, m_selectionEnd;       // its corners, in window coordinates
    std::set<size_t> m_previousSelection;   // the devices to select besides those in the rectangle

    void UpdateSelection();
    svPlacements GetSelectionPlacements() const;
};

// dialog where the user can paste (or type) the text of a SPICE netlist
class PasteNetlistDialog : public wxDialog
{
public:
    PasteNetlistDialog(wxWindow* parent);

    wxString GetNetlist() const
        { return m_text->GetValue(); }

private:
    wxTextCtrl* m_text;
};

// main application frame
class SpiceViewerFrame : public wxFrame
{
public:
    SpiceViewerFrame(const wxString& title);

    ~SpiceViewerFrame() override
        { m_panels.UnInit(); }

    // event handlers (these functions should _not_ be virtual)
    void OnOpenNetlist(wxCommandEvent& event);
    void OnPasteNetlist(wxCommandEvent& event);
    void OnOpenNVS(wxCommandEvent& event);
    void OnExportNVS(wxCommandEvent& event);

    //! Reads or writes a file in the native format; returns false after showing an error.
    bool OpenDocument(const wxString& path);
    bool SaveDocument(const wxString& path);
    void OnExportLTspice(wxCommandEvent& event);
    void OnQuit(wxCommandEvent& event);

    void OnHelp(wxCommandEvent& event);
    void OnAbout(wxCommandEvent& event);

private:
    //! Shows the circuit parsed from a SPICE netlist; returns false (after logging
    //! an error) if the given array is empty.
    bool ShowParsedNetlist(svCircuitArray& subcktArray);

    //! Changes the available circuits and shows the first one; the last ones, if missing is not
    //! zero, are those which are used but not defined.
    void SetCircuits(const svCircuitArray& circuits, bool placed, size_t missing = 0,
                     std::map<size_t, svCircuit> flatCircuits = {}, size_t current = 0);

    //! Shows the circuit of the given item of the hierarchy.
    void ShowCircuit(int item, bool addToHistory = true);
    void DisplayCurrentCircuit();
    void SaveCurrentCircuit();
    bool IsFlat() const;            //!< Is the current circuit shown with the contents of its subcircuits?

    //! Reverts the last change, or repeats the last reverted one.
    void UndoRedo(bool undo);

    void Execute(svCommand command);
    void SetSettings(const svSettings& settings);

    //! The next dialogs will start from the folder of the given file.
    void RememberFolder(const wxString& path);
    void OnKey(wxKeyEvent& event);

    svCircuitArray m_circuits;
    std::map<size_t, svCircuit> m_flatCircuits;     // those already shown in this way, by index
    std::vector<bool> m_placed;     // the circuits whose devices were already placed
    size_t m_firstMissing = 0;      // the first circuit which isn't defined
    std::vector<svHierarchyItem> m_hierarchy;
    std::vector<wxTreeItemId> m_treeItems;      // one for each item of the hierarchy
    std::vector<int> m_history;     // the items shown before the current one
    int m_current = wxNOT_FOUND;    // the current item of the hierarchy

    struct Move
    {
        int item;                   // of the hierarchy
        bool flat;
        svPlacements from, to;
    };
    void AddMove(Move move);

    //! Places all the devices of the current circuit automatically.
    void Arrange();
    std::vector<Move> m_moves;      // all the changes made by the user, in any circuit
    size_t m_movesDone = 0;         // the next ones were reverted

    wxAuiManager m_panels;
    wxTreeCtrl* m_tree = nullptr;
    svSettings m_settings;
    svPreferencesDialog* m_preferences = nullptr;

    SpiceViewerCanvas* m_canvas;

    wxDECLARE_EVENT_TABLE();
};

// ============================================================================
// implementation
// ============================================================================

// ----------------------------------------------------------------------------
// SpiceViewerApp - the application class
// ----------------------------------------------------------------------------

wxIMPLEMENT_APP(SpiceViewerApp);

bool SpiceViewerApp::OnInit()
{
    svHeadlessOptions headlessOptions;
    const wxString programName = wxFileName(argv[0]).GetFullName();
    if (HasHeadlessCommandLineArguments(argc, argv))
    {
        m_headless = true;

        wxString error;
        if (!ParseHeadlessCommandLine(argc, argv, &headlessOptions, &error))
        {
            wxFprintf(stderr, wxT("Error: %s\n\n"), error.c_str());
            PrintCommandLineUsage(stderr, programName);
            m_headlessExitCode = 2;
            return true;
        }

        if (headlessOptions.showHelp)
        {
            PrintCommandLineUsage(stdout, programName);
            return true;
        }
    }
    else
    {
        // Call the base class initialization method for normal GUI startup.
        if (!wxApp::OnInit())
            return false;
    }

    svDeviceFactory::registerAllDevices();
    m_devicesRegistered = true;
    setlocale(LC_NUMERIC, "C");

    if (m_headless)
    {
        wxLogStderr stderrLog;
        svScopedLogTarget logTarget(&stderrLog);

        wxInitAllImageHandlers();

        wxString error;
        const bool rendered =
            ConvertNetlist(headlessOptions.inputPath, headlessOptions.outputPath, headlessOptions.circuit,
                           headlessOptions.flat, headlessOptions.arrange, &error);

        if (!rendered)
        {
            wxFprintf(stderr, wxT("Error: %s\n"), error.c_str());
            m_headlessExitCode = 1;
            return true;
        }

        wxFprintf(stdout, wxT("Rendered %s to %s\n"),
                  headlessOptions.inputPath.c_str(),
                  headlessOptions.outputPath.c_str());
        return true;
    }

    // on Linux keep the settings in ~/.config
    SetAppName("NetlistViewer");
    wxStandardPaths::Get().SetFileLayout(wxStandardPaths::FileLayout_XDG);

    // create the main application window
    auto *frame = new SpiceViewerFrame("Netlist viewer");

    // and show it (the frames, unlike simple controls, are not shown when
    // created initially)
    frame->Show(true);

    // success: wxApp::OnRun() will be called which will enter the main message
    // loop and the application will run. If we returned false here, the
    // application would exit immediately.
    return true;
}

int SpiceViewerApp::OnRun()
{
    if (m_headless)
        return m_headlessExitCode;

    return wxApp::OnRun();
}

int SpiceViewerApp::OnExit()
{
    if (m_devicesRegistered)
    {
        svDeviceFactory::unregisterAllDevices();
        svDeviceFactory::releaseGraphics();
    }

    return wxApp::OnExit();
}

// ----------------------------------------------------------------------------
// PasteNetlistDialog
// ----------------------------------------------------------------------------

PasteNetlistDialog::PasteNetlistDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, "Paste SPICE netlist", wxDefaultPosition, wxDefaultSize,
               wxDEFAULT_DIALOG_STYLE|wxRESIZE_BORDER)
{
    m_text = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxSize(600, 400),
                            wxTE_MULTILINE|wxTE_DONTWRAP);
    m_text->SetFont(wxFont(wxFontInfo(GetFont().GetPointSize()).Family(wxFONTFAMILY_TELETYPE)));

    auto* sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(new wxStaticText(this, wxID_ANY, 
                                "Paste a SPICE netlist:"),
               wxSizerFlags().Border());
    sizer->Add(m_text, wxSizerFlags(1).Expand().Border(wxLEFT|wxRIGHT));
    sizer->Add(CreateButtonSizer(wxOK|wxCANCEL), wxSizerFlags().Expand().Border());
    SetSizerAndFit(sizer);

    m_text->SetFocus();
}

// ----------------------------------------------------------------------------
// SpiceViewerFrame - main frame
// ----------------------------------------------------------------------------

wxBEGIN_EVENT_TABLE(SpiceViewerFrame, wxFrame)
    EVT_MENU(SpiceViewer_OpenNetlist, SpiceViewerFrame::OnOpenNetlist)
    EVT_MENU(SpiceViewer_PasteNetlist, SpiceViewerFrame::OnPasteNetlist)
    EVT_MENU(SpiceViewer_OpenNVS,     SpiceViewerFrame::OnOpenNVS)
    EVT_MENU(SpiceViewer_Export,      SpiceViewerFrame::OnExportNVS)
    EVT_MENU(SpiceViewer_ExportLTspice, SpiceViewerFrame::OnExportLTspice)
    EVT_MENU(SpiceViewer_Quit,        SpiceViewerFrame::OnQuit)

    EVT_MENU(SpiceViewer_Help,        SpiceViewerFrame::OnHelp)
    EVT_MENU(SpiceViewer_About,       SpiceViewerFrame::OnAbout)
wxEND_EVENT_TABLE()

namespace
{

//! Keeps the position and the size of the window in the settings.
#if wxCHECK_VERSION(3, 4, 0)
class WindowGeometry : public wxTopLevelWindow::GeometryStore
{
public:
    bool SaveValue(const wxString& name, int value) override
        { return IsIgnored(name) || wxConfigBase::Get()->Write("Window/" + name, value); }
    bool RestoreValue(const wxString& name, int* value) const override
        { return !IsIgnored(name) && wxConfigBase::Get()->Read("Window/" + name, value); }

    // needed only by Wayland
    bool SaveString(const wxString& name, const wxString& value) override
        { return wxConfigBase::Get()->Write("Window/" + name, value); }
    bool RestoreString(const wxString& name, wxString* value) const override
        { return wxConfigBase::Get()->Read("Window/" + name, value); }
#else
class WindowGeometry : public wxTopLevelWindow::GeometrySerializer
{
public:
    bool SaveField(const wxString& name, int value) const override
        { return IsIgnored(name) || wxConfigBase::Get()->Write("Window/" + name, value); }
    bool RestoreField(const wxString& name, int* value) override
        { return !IsIgnored(name) && wxConfigBase::Get()->Read("Window/" + name, value); }
#endif

private:
    //! The program must never start minimized.
    static bool IsIgnored(const wxString& name)
        { return name.Lower().Contains("iconized"); }
};

} // namespace

SpiceViewerFrame::SpiceViewerFrame(const wxString& title)
                            : wxFrame(nullptr, wxID_ANY, title)
{
    wxIconBundle bundle;
    bundle.AddIcon(wxIcon(icon_xpm));
    bundle.AddIcon(wxIcon(icon_small_xpm));
    SetIcons(bundle);

    auto *fileMenu = new wxMenu;
    fileMenu->Append(SpiceViewer_OpenNetlist, "&Open...", "Open a SPICE netlist or a LTspice schematic");
    fileMenu->Append(SpiceViewer_PasteNetlist, "&Paste SPICE netlist...\tCtrl-Shift-V", 
                     "Paste the text of a SPICE netlist to view");
    fileMenu->Append(SpiceViewer_OpenNVS, "Open NVS...", "Open a schematic in the native NetlistViewer format (NVS)");
    fileMenu->AppendSeparator();
    fileMenu->Append(SpiceViewer_Export, "Export to NVS...", "Save all the circuits and the view in the native format (NVS)");
    fileMenu->Append(SpiceViewer_ExportLTspice, "Export to &LTspice...", "Export the schematic to the LTspice format (ASC)");
    fileMenu->AppendSeparator();
    fileMenu->Append(SpiceViewer_Quit, "E&xit\tAlt-X", "Quit this program");

        // TODO: export routine for gEDA: http://geda.seul.org/wiki/geda:file_format_spec

    auto *editMenu = new wxMenu;
    for (const svCommand command : { svCommand::Undo, svCommand::Redo, svCommand::SelectAll, svCommand::Arrange })
    {
        const int id = SpiceViewer_FirstCommand + int(command);
        editMenu->Append(id, getCommandInfo(command).description);
        Bind(wxEVT_MENU, [this, command](wxCommandEvent&) { Execute(command); }, id);
        Bind(wxEVT_UPDATE_UI, [this, command](wxUpdateUIEvent& event) {
            event.Enable(command == svCommand::Undo ? m_movesDone > 0 :
                         command == svCommand::Redo ? m_movesDone < m_moves.size() :
                         command == svCommand::SelectAll ? m_current != wxNOT_FOUND :
                                                      m_current != wxNOT_FOUND && !IsFlat());
        }, id);
    }

    // the keys are not shown here because they would become fixed: see OnKey()
    auto *viewMenu = new wxMenu;
    for (const svCommand command : { svCommand::ZoomIn, svCommand::ZoomOut, svCommand::ActualSize, svCommand::ResetView,
                                     svCommand::Up, svCommand::Back, svCommand::ToggleFlat, svCommand::ToggleGrid })
    {
        const int id = SpiceViewer_FirstCommand + int(command);
        const bool check = command == svCommand::ToggleGrid || command == svCommand::ToggleFlat;
        viewMenu->Append(id, command == svCommand::ToggleGrid ? "Show the grid" : getCommandInfo(command).description, "",
                         check ? wxITEM_CHECK : wxITEM_NORMAL);
        Bind(wxEVT_MENU, [this, command](wxCommandEvent&) { Execute(command); }, id);
    }
    viewMenu->Append(SpiceViewer_ShowTree, "Show the panel with the circuits", "", wxITEM_CHECK);
    Bind(wxEVT_MENU, [this](wxCommandEvent& event) {
        m_panels.GetPane(m_tree).Show(event.IsChecked());
        m_panels.Update();
    }, SpiceViewer_ShowTree);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) {
        event.Check(m_panels.GetPane(m_tree).IsShown());
    }, SpiceViewer_ShowTree);
    viewMenu->AppendSeparator();
    viewMenu->Append(SpiceViewer_Preferences, "&Preferences...", "Change the mouse, the keys and the buttons");
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Execute(svCommand::Preferences); }, SpiceViewer_Preferences);

    auto *helpMenu = new wxMenu;
    helpMenu->Append(SpiceViewer_Help, "&Help...\tF1", "Show help page");
    helpMenu->Append(SpiceViewer_About, "&About...", "Show about dialog");

    // now append the freshly created menu to the menu bar...
    auto *menuBar = new wxMenuBar();
    menuBar->Append(fileMenu, "&File");
    menuBar->Append(editMenu, "&Edit");
    menuBar->Append(viewMenu, "&View");
    menuBar->Append(helpMenu, "&Help");

    // ... and attach this menu bar to the frame
    SetMenuBar(menuBar);

    // create a status bar just for fun (by default with 1 pane only)
    CreateStatusBar(1);
    SetStatusText("Welcome to Netlist Viewer " SW_VERSION_STR "!");

    // create the main canvas of this application
    // (it will get automatically linked to this frame and its size will be
    //  adjusted to fill the entire window)
    m_settings = svSettings::load(*wxConfigBase::Get());
    m_canvas = new SpiceViewerCanvas(this, m_settings);
    m_canvas->SetCommandHandler([this](svCommand command) { Execute(command); });
    m_canvas->SetMoveHandler([this](const svPlacements& from, const svPlacements& to) {
        AddMove({ m_current, IsFlat(), from, to });
    });
    m_canvas->SetSubcircuitHandler([this](const wxString& instance) {
        const auto it = std::ranges::find_if(m_hierarchy, [&](const svHierarchyItem& item) {
            return item.parent == m_current && instance == wxString(item.instance);
        });
        if (it != m_hierarchy.end())
            ShowCircuit(it - m_hierarchy.begin());
    });

    m_tree = new wxTreeCtrl(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(220, 300)),
                            wxTR_HAS_BUTTONS | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxTR_SINGLE);
    m_tree->Bind(wxEVT_TREE_SEL_CHANGED, [this](wxTreeEvent& event) {
        const auto it = std::ranges::find(m_treeItems, event.GetItem());
        if (event.GetItem().IsOk() && it != m_treeItems.end())
            ShowCircuit(it - m_treeItems.begin());
    });

    // the panels can be moved, stacked and detached by the user
    m_panels.SetManagedWindow(this);
    m_panels.AddPane(m_canvas, wxAuiPaneInfo().Name("schematic").CenterPane().PaneBorder(false));
    m_panels.AddPane(m_tree, wxAuiPaneInfo().Name("circuits").Caption("Circuits").Left().MaximizeButton(false)
                                            .BestSize(FromDIP(wxSize(220, 300))).MinSize(FromDIP(wxSize(120, 80))));
    if (!m_settings.layout.empty())
        m_panels.LoadPerspective(m_settings.layout, false);
    m_panels.GetPane(m_canvas).Show();
    m_panels.Update();
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& event) {
        m_settings.layout = m_panels.SavePerspective();
        m_settings.save(*wxConfigBase::Get());
        WindowGeometry geometry;
        SaveGeometry(geometry);
        wxConfigBase::Get()->Flush();
        event.Skip();
    });

    Bind(wxEVT_CHAR_HOOK, &SpiceViewerFrame::OnKey, this);
    SetSettings(m_settings);
    SetClientSize(FromDIP(wxSize(1000, 700)));
    WindowGeometry geometry;
    if (RestoreToGeometry(geometry) && wxDisplay::GetFromWindow(this) == wxNOT_FOUND)
        Centre();       // that monitor is not connected anymore
    m_canvas->SetFocus();
}

void SpiceViewerFrame::SetSettings(const svSettings& settings)
{
    m_settings = settings;
    m_canvas->SetSettings(settings);
    GetMenuBar()->Check(SpiceViewer_FirstCommand + int(svCommand::ToggleGrid), settings.showGrid);
    GetMenuBar()->Check(SpiceViewer_FirstCommand + int(svCommand::ToggleFlat), settings.flat);
    if (m_preferences)
        m_preferences->setSettings(settings);
    settings.save(*wxConfigBase::Get());
}

void SpiceViewerFrame::RememberFolder(const wxString& path)
{
    m_settings.folder = wxFileName(path).GetPath();
    SetSettings(m_settings);
}

void SpiceViewerFrame::Execute(svCommand command)
{
    switch (command)
    {
    case svCommand::ZoomIn:      return m_canvas->ZoomBy(ZOOM_STEP*ZOOM_STEP);
    case svCommand::ZoomOut:     return m_canvas->ZoomBy(1/(ZOOM_STEP*ZOOM_STEP));
    case svCommand::ResetView:   return m_canvas->ResetView();
    case svCommand::ActualSize:
        return m_canvas->ZoomTo(DEFAULT_GRID_SIZE, wxPoint(m_canvas->GetClientSize().x/2, m_canvas->GetClientSize().y/2));

    // NOTE: the schematic moves in the opposite direction of the view
    case svCommand::PanLeft:     return m_canvas->Pan(wxPoint(PAN_STEP, 0));
    case svCommand::PanRight:    return m_canvas->Pan(wxPoint(-PAN_STEP, 0));
    case svCommand::PanUp:       return m_canvas->Pan(wxPoint(0, PAN_STEP));
    case svCommand::PanDown:     return m_canvas->Pan(wxPoint(0, -PAN_STEP));

    case svCommand::ToggleGrid:
    {
        svSettings settings(m_settings);
        settings.showGrid = !settings.showGrid;
        return SetSettings(settings);
    }
    case svCommand::ToggleFlat:
        SaveCurrentCircuit();
        m_settings.flat = !m_settings.flat;
        SetSettings(m_settings);
        if (m_current != wxNOT_FOUND)
            DisplayCurrentCircuit();
        return;
    case svCommand::Up:
        if (m_current != wxNOT_FOUND && m_hierarchy[m_current].parent != wxNOT_FOUND)
            ShowCircuit(m_hierarchy[m_current].parent);
        return;
    case svCommand::Back:
        if (!m_history.empty())
        {
            const int item = m_history.back();
            m_history.pop_back();
            ShowCircuit(item, false);
        }
        return;
    case svCommand::OpenNetlist:
    {
        wxCommandEvent event;
        return OnOpenNetlist(event);
    }
    case svCommand::Preferences:
        // it's not modal: the changes can be tried immediately on the schematic
        if (!m_preferences)
            m_preferences = new svPreferencesDialog(this, m_settings, [this](const svSettings& settings) {
                SetSettings(settings);
            });
        m_preferences->Show();
        m_preferences->Raise();
        return;
    case svCommand::SelectAll:   return m_canvas->SelectAll();
    case svCommand::Undo:        return UndoRedo(true);
    case svCommand::Redo:        return UndoRedo(false);
    case svCommand::Arrange:     return Arrange();
    case svCommand::COUNT:
        break;
    }
}

void SpiceViewerFrame::UndoRedo(bool undo)
{
    m_canvas->StopDragging();       // this can add another change
    if (undo ? m_movesDone == 0 : m_movesDone == m_moves.size())
        return;
    const Move move = m_moves[undo ? --m_movesDone : m_movesDone++];

    // show the circuit which is going to change; the instances of a subcircuit share the same one
    if (m_hierarchy[m_current].circuit != m_hierarchy[move.item].circuit)
        ShowCircuit(move.item);
    if (IsFlat() != move.flat)
        Execute(svCommand::ToggleFlat);
    m_canvas->PlaceDevices(undo ? move.from : move.to);
}

void SpiceViewerFrame::AddMove(Move move)
{
    m_moves.resize(m_movesDone);
    m_moves.push_back(std::move(move));
    m_movesDone++;
}

void SpiceViewerFrame::Arrange()
{
    m_canvas->StopDragging();
    if (m_current == wxNOT_FOUND || IsFlat())
        return;

    const auto getPlacements = [](const svCircuit& circuit) {
        svPlacements ret;
        for (const auto* device : circuit.getDevices())
            ret.push_back({ ret.size(), { device->getGridPosition(), device->getRotation() } });
        return ret;
    };
    svCircuit circuit(m_canvas->GetCircuit());
    const auto before = getPlacements(circuit);
    circuit.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
    const auto after = getPlacements(circuit);
    if (before == after)
        return;
    AddMove({ m_current, false, before, after });
    m_canvas->PlaceDevices(after);
}

void SpiceViewerFrame::OnKey(wxKeyEvent& event)
{
    // some keys are needed to use the tree
    const svKey key = svKey::fromEvent(event);
    const bool isTreeKey = key.modifiers == 0 && key.code >= WXK_START;     // e.g. the arrows
    const auto command = m_tree->HasFocus() && isTreeKey ? std::nullopt : m_settings.findCommand(key);
    if (command)
        Execute(*command);
    else if (event.GetKeyCode() == WXK_ESCAPE)
        m_canvas->ClearSelection();
    else
        event.Skip();
}

void SpiceViewerFrame::OnOpenNetlist(wxCommandEvent& WXUNUSED(event))
{
    wxFileDialog 
        openFileDialog(this, "Open a SPICE netlist or a LTspice schematic", m_settings.folder, "",
                       FILTER_SPICENETLIST, wxFD_OPEN|wxFD_FILE_MUST_EXIST);

    if (openFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...
    RememberFolder(openFileDialog.GetPath());
    
    // proceed loading the file chosen by the user:
    auto circuits = LoadCircuits(openFileDialog.GetPath());
    if (circuits)
        ShowParsedNetlist(*circuits);
    else
        wxLogError("%s", circuits.error());
}

void SpiceViewerFrame::OnPasteNetlist(wxCommandEvent& WXUNUSED(event))
{
    PasteNetlistDialog dlg(this);

    // in case of errors show the dialog again, so that the user can fix the text
    while (dlg.ShowModal() == wxID_OK)
    {
        svParserSPICE parser;
        svCircuitArray subcktArray; 
        if (!parser.parse(subcktArray, dlg.GetNetlist()))
            wxLogError("Error while parsing the pasted netlist");
        else if (ShowParsedNetlist(subcktArray))
            return;

        // show the errors now rather than on top of the reopened dialog
        wxLog::FlushActive();
    }
}

bool SpiceViewerFrame::ShowParsedNetlist(svCircuitArray& subcktArray)
{
    if (subcktArray.size() == 0)
    {
        wxLogError("The netlist didn't contain any circuit");
        return false;
    }

    const size_t missing = addMissingSubcircuits(subcktArray);
    SetCircuits(subcktArray, false, missing);
    return true;
}

void SpiceViewerFrame::SetCircuits(const svCircuitArray& circuits, bool placed, size_t missing,
                                  std::map<size_t, svCircuit> flatCircuits, size_t current)
{
    m_canvas->StopDragging();
    m_moves.clear();
    m_movesDone = 0;

    m_circuits = circuits;
    m_placed.assign(circuits.size(), placed);
    m_firstMissing = circuits.size() - missing;
    m_hierarchy = buildHierarchy(circuits);
    m_history.clear();
    m_flatCircuits = std::move(flatCircuits);
    m_current = wxNOT_FOUND;

    // each item follows its parent
    m_treeItems.clear();
    m_tree->DeleteAllItems();
    const wxTreeItemId root = m_tree->AddRoot("");
    for (const auto& [circuit, instance, parent] : m_hierarchy)
    {
        wxString label(m_circuits[circuit].getName());
        if (!instance.empty())
            label = wxString(instance) + ": " + label;
        if (circuit >= m_firstMissing)
            label += " (not defined)";
        m_treeItems.push_back(m_tree->AppendItem(parent == wxNOT_FOUND ? root : m_treeItems[parent], label));
    }
    if (!m_treeItems.empty())
        m_tree->Expand(m_treeItems[0]);
    const int item = current < m_hierarchy.size() ? int(current) : 0;
    ShowCircuit(item);
    m_tree->EnsureVisible(m_treeItems[item]);
}

void SpiceViewerFrame::ShowCircuit(int item, bool addToHistory)
{
    if (item == m_current)
        return;

    if (m_current != wxNOT_FOUND)
    {
        SaveCurrentCircuit();
        if (addToHistory)
            m_history.push_back(m_current);
    }
    m_current = item;
    m_tree->SelectItem(m_treeItems[item]);      // NOTE: calls this function again
    DisplayCurrentCircuit();
}

bool SpiceViewerFrame::IsFlat() const
{
    // the circuits without subcircuits are always the same
    return m_settings.flat && std::ranges::any_of(m_hierarchy, [this](const svHierarchyItem& item) {
        return item.parent == m_current;
    });
}

void SpiceViewerFrame::SaveCurrentCircuit()
{
    if (m_current == wxNOT_FOUND)
        return;
    m_canvas->StopDragging();

    // the user may have moved some devices
    const size_t idx = m_hierarchy[m_current].circuit;
    (IsFlat() ? m_flatCircuits[idx] : m_circuits[idx]) = m_canvas->GetCircuit();
}

void SpiceViewerFrame::DisplayCurrentCircuit()
{
    const int item = m_current;

    // there can be a lot of subcircuits: place their devices only when needed
    const size_t idx = m_hierarchy[item].circuit;
    svCircuit& circuit = m_circuits[idx];
    if (!m_placed[idx])
    {
        if (!circuit.isPlaced())        // e.g. it's not a LTspice schematic
            circuit.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
        m_placed[idx] = true;
        warnAboutGenericDevices(circuit);
    }

    const bool flat = IsFlat();
    if (flat && !m_flatCircuits.contains(idx))
    {
        const wxBusyCursor wait;
        m_flatCircuits[idx] = flattenCircuit(m_circuits, idx);
    }

    m_canvas->SetCircuit(flat ? m_flatCircuits[idx] : circuit);
    m_canvas->ShowNavigationButtons(m_hierarchy[item].parent != wxNOT_FOUND, !m_history.empty(), m_hierarchy.size() > 1);
    SetTitle(wxString::Format("Netlist Viewer [%s]", circuit.getName()));

    // show where we are, e.g. "amplifier > X1: OPAMP"
    wxString path;
    for (int i=item; i != wxNOT_FOUND; i=m_hierarchy[i].parent)
        path = m_tree->GetItemText(m_treeItems[i]) + (path.empty() ? "" : " > ") + path;
    SetStatusText(path + (flat ? " (with the contents of its subcircuits)" : ""));
}

void SpiceViewerFrame::OnOpenNVS(wxCommandEvent& WXUNUSED(event))
{
    wxFileDialog 
        openFileDialog(this, "Open NetlistViewer schematic", m_settings.folder, "",
                       FILTER_NETLISTVIEWERSCHEMATIC, wxFD_OPEN|wxFD_FILE_MUST_EXIST);

    if (openFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...
    RememberFolder(openFileDialog.GetPath());

    OpenDocument(openFileDialog.GetPath());
}

bool SpiceViewerFrame::OpenDocument(const wxString& path)
{
    wxFile file(path);
    std::string contents;
    if (file.IsOpened() && file.Length() > 0)
    {
        contents.resize(file.Length());
        if (file.Read(contents.data(), contents.size()) != ssize_t(contents.size()))
            contents.clear();
    }
    if (contents.empty())
    {
        wxLogError("Error while trying to open the NVS file '%s'", path);
        return false;
    }

    auto document = loadDocument(contents);
    if (!document)
    {
        wxLogError("Error while importing the NVS file: %s", document.error());
        return false;
    }

    if (document->oldFormat)
    {
        SetCircuits(document->circuits, true);
        return true;
    }

    m_settings.flat = document->flat;
    SetSettings(m_settings);
    SetCircuits(document->circuits, false, document->missing, std::move(document->flatCircuits), document->current);
    if (document->view)
        m_canvas->SetView(*document->view);
    return true;
}

void SpiceViewerFrame::OnExportNVS(wxCommandEvent& WXUNUSED(event))
{
    wxFileDialog 
        saveFileDialog(this, "Save NetlistViewer schematic", m_settings.folder, "",
                       "NetlistViewer schematic (*.nvs)|*.nvs", wxFD_SAVE|wxFD_OVERWRITE_PROMPT);

    if (saveFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...
    RememberFolder(saveFileDialog.GetPath());

    SaveDocument(saveFileDialog.GetPath());
}

bool SpiceViewerFrame::SaveDocument(const wxString& path)
{
    if (m_current == wxNOT_FOUND)
        return false;
    SaveCurrentCircuit();

    svDocument document;
    document.circuits = m_circuits;
    document.flatCircuits = m_flatCircuits;
    document.missing = m_circuits.size() - m_firstMissing;
    document.current = m_current;
    document.flat = m_settings.flat;
    document.view = m_canvas->GetView();

    // the previous file is replaced only if everything is written
    const std::string contents = saveDocument(document);
    wxTempFile file(path);
    if (!file.IsOpened() || !file.Write(contents.data(), contents.size()) || !file.Commit())
    {
        wxLogError("Error while saving the NVS file '%s'", path);
        return false;
    }
    return true;
}

void SpiceViewerFrame::OnExportLTspice(wxCommandEvent& WXUNUSED(event))
{
    const svCircuit& circuit = m_canvas->GetCircuit();
    if (circuit.getDevices().empty())
    {
        wxLogError("There's no circuit to export");
        return;
    }

    wxFileDialog 
        saveFileDialog(this, "Export LTspice schematic", m_settings.folder, circuit.getName() + ".asc",
                       "LTspice schematic (*.asc)|*.asc", wxFD_SAVE|wxFD_OVERWRITE_PROMPT);
    if (saveFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...
    RememberFolder(saveFileDialog.GetPath());

    if (const auto result = saveAsLTspice(circuit, saveFileDialog.GetPath()); !result)
        wxLogError("Error while exporting the LTspice schematic: %s", result.error());
}

void SpiceViewerFrame::OnQuit(wxCommandEvent& WXUNUSED(event))
{
    Close(true /* force the frame to close */);
}

void SpiceViewerFrame::OnHelp(wxCommandEvent& WXUNUSED(event))
{
    if (!wxLaunchDefaultBrowser(HELP_PAGE))
        wxLogError("Could not open the URL '%s'... please open it manually.", HELP_PAGE);
}

void SpiceViewerFrame::OnAbout(wxCommandEvent& WXUNUSED(event))
{
    wxAboutDialogInfo aboutInfo;
    aboutInfo.SetName("Netlist Viewer");
    aboutInfo.SetVersion(SW_VERSION_STR);
    aboutInfo.SetDescription("SPICE netlist viewer. This program converts a SPICE text netlist to a graphical schematic.");
    aboutInfo.SetCopyright(SW_COPYRIGHT_STR);
    aboutInfo.SetWebSite("https://github.com/f18m/netlist-viewer");
    aboutInfo.AddDeveloper("Francesco Montorsi <francesco.montorsi@gmail.com>");

    wxAboutBox(aboutInfo);
}

// ----------------------------------------------------------------------------
// SpiceViewerCanvas
// ----------------------------------------------------------------------------

SpiceViewerCanvas::SpiceViewerCanvas(wxFrame *parent, const svSettings& settings)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS),
          m_settings(settings), m_fadeTimer(this)
{
    m_gridPen = wxPen(*wxLIGHT_GREY, 1, wxPENSTYLE_DOT);

    SetCursor(wxCURSOR_CROSS);
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    ShowNavigationButtons(false, false, false);

    Bind(wxEVT_PAINT, &SpiceViewerCanvas::OnPaint, this);
    Bind(wxEVT_SIZE, &SpiceViewerCanvas::OnSize, this);
    Bind(wxEVT_MOTION, &SpiceViewerCanvas::OnMouseMove, this);
    Bind(wxEVT_LEFT_DOWN, &SpiceViewerCanvas::OnMouseDown, this);
    Bind(wxEVT_LEFT_DCLICK, &SpiceViewerCanvas::OnDoubleClick, this);
    Bind(wxEVT_MIDDLE_DOWN, &SpiceViewerCanvas::OnMiddleDown, this);
    Bind(wxEVT_LEFT_UP, &SpiceViewerCanvas::OnMouseUp, this);
    Bind(wxEVT_MIDDLE_UP, &SpiceViewerCanvas::OnMouseUp, this);
    Bind(wxEVT_RIGHT_UP, &SpiceViewerCanvas::OnMouseUp, this);
    Bind(wxEVT_LEAVE_WINDOW, &SpiceViewerCanvas::OnMouseLeave, this);
    Bind(wxEVT_MOUSEWHEEL, &SpiceViewerCanvas::OnMouseWheel, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, &SpiceViewerCanvas::OnCaptureLost, this);
    Bind(wxEVT_TIMER, &SpiceViewerCanvas::OnFadeTimer, this);
}

void SpiceViewerCanvas::SetSettings(const svSettings& settings)
{
    m_settings = settings;
    ShowButtons();
    Refresh();
}

void SpiceViewerCanvas::ShowNavigationButtons(bool up, bool back, bool flat)
{
    std::vector<svCommand> commands = { svCommand::ZoomIn, svCommand::ZoomOut, svCommand::ResetView,
                                        svCommand::ToggleGrid, svCommand::Preferences };
    if (flat)
        commands.insert(commands.begin(), svCommand::ToggleFlat);
    if (back)
        commands.insert(commands.begin(), svCommand::Back);
    if (up)
        commands.insert(commands.begin(), svCommand::Up);
    m_buttons.setCommands(commands);
    SetHovered(std::nullopt);
    Refresh();
}

// ----------------------------------------------------------------------------
// the view
// ----------------------------------------------------------------------------

void SpiceViewerCanvas::SetZoom(double gridSize)
{
    m_zoom = std::clamp<double>(gridSize, MIN_GRID_SIZE, MAX_GRID_SIZE);
    const auto rounded = (unsigned int)wxRound(m_zoom);

    // update all the graphic objects, which depend on the size of the grid
    m_gridSize = rounded;
    if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(this)); gc)
        svDeviceFactory::initGraphics(gc.get(), m_gridSize);
    Refresh();
}

void SpiceViewerCanvas::ZoomTo(double gridSize, const wxPoint& pt)
{
    const wxPoint point = ToSchematic(pt);
    const double previous = m_gridSize;
    SetZoom(gridSize);
    m_offset = pt - wxPoint(wxRound(point.x*m_gridSize/previous), wxRound(point.y*m_gridSize/previous));
    m_automaticView = false;
}

void SpiceViewerCanvas::Pan(const wxPoint& delta)
{
    m_offset += delta;
    m_automaticView = false;
    Refresh();
}

void SpiceViewerCanvas::ResetView()
{
    m_automaticView = true;

    wxRect2DDouble area = m_ckt.getDrawnArea();
    area.Inset(-1, -1);
    wxSize size = GetClientSize();
    if (m_settings.buttons != svButtonsMode::Never)
        size.x = std::max(1, size.x - 3*FromDIP(32)/2);     // don't put anything under the buttons
    SetZoom(std::min({ (double)DEFAULT_GRID_SIZE, std::floor(size.x/area.m_width), std::floor(size.y/area.m_height) }));
    m_offset = wxPoint(wxRound((size.x - area.m_width*m_gridSize)/2 - area.m_x*m_gridSize),
                       wxRound((size.y - area.m_height*m_gridSize)/2 - area.m_y*m_gridSize));
}

void SpiceViewerCanvas::OnSize(wxSizeEvent &event)
{
    m_buttons.setLayout(GetClientSize(), FromDIP(32));
    if (m_automaticView)
        ResetView();
    event.Skip();
}

void SpiceViewerCanvas::OnPaint(wxPaintEvent &WXUNUSED(event))
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(*wxWHITE_BRUSH);
    dc.Clear();

    const wxSize size = GetClientSize();
    if (m_settings.showGrid && m_gridSize >= 8)
    {
        // draw only the visible part of the grid
        const int grid = m_gridSize;
        const auto first = [grid](int offset) { return (offset%grid + grid) % grid; };
        dc.SetPen(m_gridPen);
        for (int x=first(m_offset.x); x<size.x; x+=grid)
            dc.DrawLine(x, 0, x, size.y);
        for (int y=first(m_offset.y); y<size.y; y+=grid)
            dc.DrawLine(0, y, size.x, y);
    }

    // draw the schematic currently loaded
    // NOTE: the devices reset the transformation of the graphics context, not the one of the DC
    dc.SetDeviceOrigin(m_offset.x, m_offset.y);
    if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc)); gc)
        m_ckt.draw(gc.get(), m_gridSize, m_selection);

    dc.SetDeviceOrigin(0, 0);
    if (m_selecting)
        if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc)); gc)
        {
            const wxRect area(m_selectionStart, m_selectionEnd);
            gc->SetPen(wxPen(wxColour(50, 110, 200), 1));
            gc->SetBrush(wxBrush(wxColour(50, 110, 200, 40)));
            gc->DrawRectangle(area.x, area.y, area.width, area.height);
        }
    if (m_settings.buttons != svButtonsMode::Never && m_opacity > 0)
        if (const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc)); gc)
            m_buttons.draw(gc.get(), m_opacity, m_hovered);
}

std::optional<svView> SpiceViewerCanvas::GetView() const
{
    if (m_automaticView)
        return std::nullopt;
    const wxSize size = GetClientSize();
    return svView{ m_zoom, wxRealPoint((size.x/2.0 - m_offset.x)/m_gridSize, (size.y/2.0 - m_offset.y)/m_gridSize) };
}

void SpiceViewerCanvas::SetView(const svView& view)
{
    SetZoom(view.gridSize);
    const wxSize size = GetClientSize();
    m_offset = wxPoint(wxRound(size.x/2.0 - view.center.x*m_gridSize), wxRound(size.y/2.0 - view.center.y*m_gridSize));
    m_automaticView = false;
}

// ----------------------------------------------------------------------------
// the buttons
// ----------------------------------------------------------------------------

void SpiceViewerCanvas::SetHovered(std::optional<svCommand> command)
{
    if (m_hovered == command)
        return;

    m_hovered = command;
    SetCursor(command ? wxCURSOR_HAND : wxCURSOR_CROSS);
    if (command)
    {
        const wxString key = m_settings.getKey(*command).toString();
        SetToolTip(wxString(getCommandInfo(*command).description) + (key.empty() ? key : " (" + key + ")"));
    }
    else
        UnsetToolTip();
    RefreshRect(m_buttons.getArea());
}

void SpiceViewerCanvas::ShowButtons()
{
    m_idleTime.Start();
    if (m_opacity < 1)
    {
        m_opacity = 1;
        RefreshRect(m_buttons.getArea());
    }
    if (m_settings.buttons != svButtonsMode::Fade)
        m_fadeTimer.Stop();
    else if (!m_fadeTimer.IsRunning())
        m_fadeTimer.Start(50);
}

void SpiceViewerCanvas::OnFadeTimer(wxTimerEvent &WXUNUSED(event))
{
    if (m_hovered || m_idleTime.Time() < FADE_DELAY)
        return;

    m_opacity = std::max(0.0, m_opacity - 0.1);
    if (m_opacity == 0)
        m_fadeTimer.Stop();
    RefreshRect(m_buttons.getArea());
}

// ----------------------------------------------------------------------------
// the mouse
// ----------------------------------------------------------------------------

void SpiceViewerCanvas::StartPanning(const wxPoint& pt)
{
    m_panning = true;
    m_lastPanPoint = pt;
    SetCursor(wxCURSOR_SIZING);
    if (!HasCapture())
        CaptureMouse();
}

void SpiceViewerCanvas::OnMiddleDown(wxMouseEvent &event)
{
    if (!m_pDraggedDev && !m_panning && !m_selecting)
        StartPanning(event.GetPosition());
}

void SpiceViewerCanvas::OnMouseDown(wxMouseEvent &event)
{
    SetFocus();
    if (m_pDraggedDev || m_panning || m_selecting)
        return;

    if (m_settings.buttons != svButtonsMode::Never)
        if (m_pressed = m_buttons.hitTest(event.GetPosition()); m_pressed)
            return;

    const bool modifier = (m_settings.panModifier == svPanModifier::Shift && event.ShiftDown()) ||
                          (m_settings.panModifier == svPanModifier::Ctrl && event.ControlDown()) ||
                          (m_settings.panModifier == svPanModifier::Alt && event.AltDown());
    if (modifier)
    {
        StartPanning(event.GetPosition());
        return;
    }

    // CTRL adds to the selection, unless it moves the schematic
    const bool extend = m_settings.panModifier == svPanModifier::Ctrl ? event.ShiftDown() : event.ControlDown();
    const int idx = HitTest(event.GetPosition());
    if (idx == wxNOT_FOUND)
    {
        m_previousSelection = extend ? m_selection : std::set<size_t>();
        m_selecting = true;
        m_selectionStart = m_selectionEnd = event.GetPosition();
        if (!HasCapture())
            CaptureMouse();
        UpdateSelection();
        return;
    }
    if (extend)
    {
        if (m_selection.erase(idx) == 0)
            m_selection.insert(idx);
        Refresh();
        return;
    }
    if (!m_selection.contains(idx))
        m_selection = { size_t(idx) };

    // the device we're dragging:
    m_pDraggedDev = m_ckt.getDevices().at(idx);
    m_idxDraggedDev = idx;
    m_dragStart = GetSelectionPlacements();
    m_ckt.setFastRouting(true);
    if (!HasCapture())
        CaptureMouse();

    // the offset (in pixel) between the clicked point and the reference node of the dragged device
    m_ptDraggedDevOffset = m_pDraggedDev->getGridPosition()*m_gridSize - ToSchematic(event.GetPosition());

    Refresh();
}

void SpiceViewerCanvas::OnMouseMove(wxMouseEvent &event)
{
    ShowButtons();
    if (m_panning)
    {
        if (!event.LeftIsDown() && !event.MiddleIsDown())
        {
            StopDragging();
            return;
        }
        Pan(event.GetPosition() - m_lastPanPoint);
        m_lastPanPoint = event.GetPosition();
        return;
    }

    if (m_selecting)
    {
        if (!event.LeftIsDown())
        {
            StopDragging();
            return;
        }
        m_selectionEnd = event.GetPosition();
        UpdateSelection();
        return;
    }

    if (!m_pDraggedDev)
    {
        SetHovered(m_settings.buttons != svButtonsMode::Never ? m_buttons.hitTest(event.GetPosition()) : std::nullopt);
        return;
    }

    if (!event.LeftIsDown())
    {
        // we missed the button release event, e.g. because a dialog was opened
        StopDragging();
        return;
    }

    // compute the delta of the distance (in grid units) from the original
    // dragged device's position
    const wxPoint click = ToSchematic(event.GetPosition());
    const double dx = double(click.x + m_ptDraggedDevOffset.x)/m_gridSize - m_pDraggedDev->getGridPosition().x;
    const double dy = double(click.y + m_ptDraggedDevOffset.y)/m_gridSize - m_pDraggedDev->getGridPosition().y;

    // are we closer to another grid point?
    if (fabs(dx)>0.5 || fabs(dy)>0.5)
        MoveSelection(wxPoint(wxRound(dx), wxRound(dy)));
}

void SpiceViewerCanvas::MoveSelection(wxPoint delta)
{
    // NOTE: the names of the nets are not drawn at negative coordinates
    for (const size_t i : m_selection)
    {
        const svBaseDevice* device = m_ckt.getDevices().at(i);
        delta.x = std::max(delta.x, 1 - device->getLeftmostGridNodePosition() - device->getGridPosition().x);
        delta.y = std::max(delta.y, 1 - device->getTopmostGridNodePosition() - device->getGridPosition().y);
    }
    for (const size_t i : m_selection)
    {
        svBaseDevice* device = m_ckt.getDevices().at(i);
        device->setGridPosition(device->getGridPosition() + delta);
    }

    m_ckt.updateBoundingBox();
    m_automaticView = false;        // the schematic must not move under the mouse
    Refresh();
}

void SpiceViewerCanvas::RotateSelection()
{
    const wxPoint center = m_pDraggedDev->getGridPosition();
    for (const size_t i : m_selection)
    {
        svBaseDevice* device = m_ckt.getDevices().at(i);
        const wxPoint pos = device->getGridPosition() - center;
        device->setGridPosition(center + wxPoint(-pos.y, pos.x));
        device->rotateClockwise();
    }
    MoveSelection(wxPoint(0, 0));       // they must be in a valid position
}

void SpiceViewerCanvas::UpdateSelection()
{
    wxRect area(m_selectionStart, m_selectionEnd);
    area.Offset(-m_offset);
    m_selection = m_previousSelection;
    for (size_t i=0; i<m_ckt.getDevices().size(); i++)
    {
        // some symbols are just a line
        wxRect device = m_ckt.getDevices()[i]->getRealBoundingBox(m_gridSize);
        device.Inflate(1);
        if (m_selectionStart != m_selectionEnd && device.Intersects(area))
            m_selection.insert(i);
    }
    Refresh();
}

void SpiceViewerCanvas::SelectAll()
{
    StopDragging();
    for (size_t i=0; i<m_ckt.getDevices().size(); i++)
        m_selection.insert(i);
    Refresh();
}

void SpiceViewerCanvas::ClearSelection()
{
    StopDragging();
    m_selection.clear();
    Refresh();
}

svPlacements SpiceViewerCanvas::GetSelectionPlacements() const
{
    svPlacements ret;
    for (const size_t i : m_selection)
    {
        const svBaseDevice* device = m_ckt.getDevices().at(i);
        ret.push_back({ i, { device->getGridPosition(), device->getRotation() } });
    }
    return ret;
}

void SpiceViewerCanvas::StopDragging()
{
    if (HasCapture())
        ReleaseMouse();
    if (m_panning)
        SetCursor(wxCURSOR_CROSS);

    m_idxDraggedDev = wxNOT_FOUND;
    const bool dragged = std::exchange(m_pDraggedDev, nullptr) != nullptr;
    m_panning = m_selecting = false;
    m_pressed.reset();
    m_ckt.setFastRouting(false);
    Refresh();

    if (dragged && m_moveHandler)
        if (const svPlacements end = GetSelectionPlacements(); end != m_dragStart)
            m_moveHandler(m_dragStart, end);
}

void SpiceViewerCanvas::PlaceDevices(const svPlacements& placements)
{
    StopDragging();

    for (const auto& [idx, placement] : placements)
    {
        svBaseDevice* device = m_ckt.getDevices().at(idx);
        device->setRotation(placement.rotation);
        device->setGridPosition(placement.pos);
    }
    m_ckt.updateBoundingBox();
    if (placements.size() > 1 && placements.size() == m_ckt.getDevices().size())
    {
        ResetView();
        return;
    }
    m_automaticView = false;

    const svBaseDevice* device = m_ckt.getDevices().at(placements[0].first);
    const wxPoint center = wxPoint(device->getGridCenterPoint()*m_gridSize) + m_offset;
    const wxSize size = GetClientSize();
    if (!wxRect(size).Contains(center))
        Pan(wxPoint(size.x/2, size.y/2) - center);
    Refresh();
}

void SpiceViewerCanvas::OnMouseUp(wxMouseEvent &event)
{
    if (event.RightUp())
    {
        // rotate the devices being dragged
        if (m_pDraggedDev)
            RotateSelection();
        return;
    }
    if (event.MiddleUp() && (m_pDraggedDev || m_selecting))
        return;

    // a click on one of the selected devices, without moving them, selects only that one
    if (event.LeftUp() && m_pDraggedDev && GetSelectionPlacements() == m_dragStart)
    {
        m_selection = { size_t(m_idxDraggedDev) };
        m_dragStart = GetSelectionPlacements();
    }

    const auto pressed = event.LeftUp() ? m_pressed : std::nullopt;
    StopDragging();
    if (pressed && m_buttons.hitTest(event.GetPosition()) == pressed && m_commandHandler)
        m_commandHandler(*pressed);
}

void SpiceViewerCanvas::OnMouseLeave(wxMouseEvent &WXUNUSED(event))
{
    if (!m_panning && !m_pDraggedDev && !m_selecting)
        SetHovered(std::nullopt);
}

void SpiceViewerCanvas::OnCaptureLost(wxMouseCaptureLostEvent &WXUNUSED(event))
{
    StopDragging();
}

void SpiceViewerCanvas::OnDoubleClick(wxMouseEvent &event)
{
    // two fast clicks on a button are just two clicks
    if (m_settings.buttons != svButtonsMode::Never && m_buttons.hitTest(event.GetPosition()))
    {
        OnMouseDown(event);
        return;
    }

    const int idx = HitTest(event.GetPosition());
    if (idx == wxNOT_FOUND || !m_subcircuitHandler)
        return;

    const auto* block = dynamic_cast<const svBlock*>(m_ckt.getDevices().at(idx));
    if (!block || block->getSubcircuitName().empty())
        return;

    // NOTE: the handler can replace the current circuit
    StopDragging();
    m_subcircuitHandler(block->getReference());
}

void SpiceViewerCanvas::OnMouseWheel(wxMouseEvent &event)
{
    // NOTE: this can also be a fraction, e.g. with a touchpad
    const double steps = double(event.GetWheelRotation())/event.GetWheelDelta();
    const bool horizontal = event.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL;

    // NOTE: with SHIFT some platforms already convert the vertical movements to horizontal ones
    const bool shiftZooms = m_settings.wheelZoom == svWheelZoom::ShiftOrCtrl && event.ShiftDown();
    const bool zoom = shiftZooms ||
                      (!horizontal && event.ControlDown() != (m_settings.wheelZoom == svWheelZoom::Always));
    if (zoom)
        ZoomTo(m_zoom*std::pow(ZOOM_STEP, m_settings.invertZoom ? -steps : steps), event.GetPosition());
    else if (m_panning || m_pDraggedDev)
        return;         // the schematic is already moved by the mouse
    else if (horizontal)
        Pan(wxPoint(wxRound(-steps*PAN_STEP), 0));
    else
        Pan(event.ShiftDown() ? wxPoint(wxRound(steps*PAN_STEP), 0) : wxPoint(0, wxRound(steps*PAN_STEP)));

    // the point under the mouse is different now
    if (m_pDraggedDev)
        m_ptDraggedDevOffset = m_pDraggedDev->getGridPosition()*m_gridSize - ToSchematic(event.GetPosition());
}
