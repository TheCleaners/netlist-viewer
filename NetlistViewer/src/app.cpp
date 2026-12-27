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
#include <wx/dcmemory.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/stdpaths.h>
#include <wx/filename.h>

#include "netlist.h"
#include "devices.h"
#include "ltspice.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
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
    "SPICE netlists (*.net;*.cir;*.ckt)|*.net;*.cir;*.ckt"
#define FILTER_ALL_FILES \
    "All files (*.*)|*.*"

#define FILTER_SPICENETLIST \
    FILTER_SPICENETLIST_FILES "|" \
    FILTER_ALL_FILES

#define FILTER_NETLISTVIEWERSCHEMATIC \
    FILTER_NETLISTVIEWERSCHEMATIC_FILES "|" \
    FILTER_ALL_FILES

static const unsigned int DEFAULT_GRID_SIZE = 40;

struct svHeadlessOptions
{
    wxString inputPath;
    wxString outputPath;
    wxString circuit;       // the circuit to show; if empty, it's chosen automatically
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
        wxT("  %s --input <netlist> --output <image.png|schematic.asc> [--circuit <name>]\n")
        wxT("  %s --help\n")
        wxT("\n")
        wxT("Options:\n")
        wxT("  -i, --input <netlist>    SPICE/PSpice netlist to render.\n")
        wxT("  -o, --output <file>      PNG image or LTspice schematic (.asc) to create.\n")
        wxT("  -c, --circuit <name>     Circuit or subcircuit to show, if there's more than one.\n")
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

//! Saves the given netlist as an image or as a LTspice schematic, according to the extension.
static bool ConvertNetlist(const wxString& inputPath,
                               const wxString& outputPath,
                               const wxString& circuitName,
                               wxString* error)
{
    wxFileName inputFile(inputPath);
    if (!inputFile.FileExists())
    {
        *error = wxString::Format(wxT("Input netlist does not exist: %s"), inputPath.c_str());
        return false;
    }

    svParserSPICE parser;
    svCircuitArray subcktArray;
    if (!parser.load(subcktArray, inputPath.ToStdString()))
    {
        *error = wxString::Format(wxT("Failed to parse netlist: %s"), inputPath.c_str());
        return false;
    }

    if (subcktArray.empty())
    {
        *error = wxString::Format(
            wxT("The netlist did not contain a drawable circuit: %s"), inputPath.c_str());
        return false;
    }

    const int index = circuitName.empty() ? (int)getMainCircuit(subcktArray) : findCircuit(subcktArray, circuitName);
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

    svCircuit& circuit = subcktArray[index];
    warnAboutGenericDevices(circuit);
    if (circuit.getDevices().empty())
    {
        *error = wxT("The netlist circuit does not contain any supported devices.");
        return false;
    }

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
    SpiceViewer_ShowGrid = wxID_HIGHEST+1,
    SpiceViewer_OpenNVS,
    SpiceViewer_PasteNetlist,
    SpiceViewer_Export,
    SpiceViewer_ExportLTspice,
    SpiceViewer_OpenNetlist = wxID_OPEN,
    SpiceViewer_Quit = wxID_EXIT,

    SpiceViewer_Help = wxID_HELP,
    SpiceViewer_About = wxID_ABOUT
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

// define a scrollable canvas for displaying the schematic
class SpiceViewerCanvas: public wxScrolledCanvas
{
public:
    SpiceViewerCanvas(wxFrame *parent);

    void OnPaint(wxPaintEvent &event);
    void OnMouseMove(wxMouseEvent &event);
    void OnMouseDown(wxMouseEvent &event);
    void OnMouseUp(wxMouseEvent &event);
    void OnMouseWheel(wxMouseEvent &event);
    void OnDoubleClick(wxMouseEvent &event);

    //! Sets the function called when the user double clicks the instance of a subcircuit.
    void SetSubcircuitHandler(std::function<void(const wxString&)> handler)
        { m_subcircuitHandler = std::move(handler); }

    void SetCircuit(const svCircuit& ckt)
    { 
        // the device being dragged (if any) is going to be deleted
        m_pDraggedDev = nullptr;
        m_idxDraggedDev = wxNOT_FOUND;

        m_ckt = ckt; 
        UpdateVirtualSize();
        UpdateGraphics();
    }

    const svCircuit& GetCircuit() const
        { return m_ckt; }

    //! Updates all graphic objects cached in the current circuit (sub)objects.
    //! This function needs to be called only on new circuit (see SetCircuit())
    //! and in case the grid size has been changed (see OnMouseWheel()).
    void UpdateGraphics()
    {
        wxGraphicsContext *gc = wxGraphicsContext::Create(this);
        if (!gc)
            return;

        svDeviceFactory::initGraphics(gc, m_gridSize);
        delete gc;
    }

    void UpdateVirtualSize()
    {
        wxRect rc = m_ckt.getBoundingBox();
        SetVirtualSize((rc.x+rc.width+10)*m_gridSize,
                       (rc.y+rc.height+10)*m_gridSize);
    }

    void ShowGrid(bool b)
    {
        m_bShowGrid = b; 
        Refresh();
    }

private:        // misc vars
    std::function<void(const wxString&)> m_subcircuitHandler;
    svCircuit m_ckt;
    unsigned int m_gridSize;
    wxPen m_gridPen;
    bool m_bShowGrid;

    //! Moves the dragged device to the given grid position or to the closest one
    //! which keeps it inside the visible area.
    void MoveDraggedDevice(const wxPoint& gridPt);
    void StopDragging();

private:        // vars for dragging
    svBaseDevice* m_pDraggedDev;
    wxPoint m_ptDraggedDevOffset; // in pixel coords
    int m_idxDraggedDev;

    wxDECLARE_EVENT_TABLE();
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

    // event handlers (these functions should _not_ be virtual)
    void OnShowGrid(wxCommandEvent& event);
    void OnOpenNetlist(wxCommandEvent& event);
    void OnPasteNetlist(wxCommandEvent& event);
    void OnOpenNVS(wxCommandEvent& event);
    void OnExportNVS(wxCommandEvent& event);
    void OnExportLTspice(wxCommandEvent& event);
    void OnQuit(wxCommandEvent& event);

    void OnHelp(wxCommandEvent& event);
    void OnAbout(wxCommandEvent& event);

private:
    //! Shows the circuit parsed from a SPICE netlist; returns false (after logging
    //! an error) if the given array is empty.
    bool ShowParsedNetlist(svCircuitArray& subcktArray);

    //! Changes the list of the available circuits; then ShowCircuit() must be called.
    void SetCircuits(const svCircuitArray& circuits, bool placed);
    void ShowCircuit(size_t idx);

    svCircuitArray m_circuits;
    std::vector<bool> m_placed;     // the circuits whose devices were already placed
    int m_current = wxNOT_FOUND;
    wxChoice* m_choice = nullptr;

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
            ConvertNetlist(headlessOptions.inputPath, headlessOptions.outputPath, headlessOptions.circuit, &error);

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
    EVT_MENU(SpiceViewer_ShowGrid,    SpiceViewerFrame::OnShowGrid)
    EVT_MENU(SpiceViewer_OpenNetlist, SpiceViewerFrame::OnOpenNetlist)
    EVT_MENU(SpiceViewer_PasteNetlist, SpiceViewerFrame::OnPasteNetlist)
    EVT_MENU(SpiceViewer_OpenNVS,     SpiceViewerFrame::OnOpenNVS)
    EVT_MENU(SpiceViewer_Export,      SpiceViewerFrame::OnExportNVS)
    EVT_MENU(SpiceViewer_ExportLTspice, SpiceViewerFrame::OnExportLTspice)
    EVT_MENU(SpiceViewer_Quit,        SpiceViewerFrame::OnQuit)

    EVT_MENU(SpiceViewer_Help,        SpiceViewerFrame::OnHelp)
    EVT_MENU(SpiceViewer_About,       SpiceViewerFrame::OnAbout)
wxEND_EVENT_TABLE()

SpiceViewerFrame::SpiceViewerFrame(const wxString& title)
                            : wxFrame(nullptr, wxID_ANY, title)
{
    wxIconBundle bundle;
    bundle.AddIcon(wxIcon(icon_xpm));
    bundle.AddIcon(wxIcon(icon_small_xpm));
    SetIcons(bundle);

    auto *fileMenu = new wxMenu;
    fileMenu->AppendCheckItem(SpiceViewer_ShowGrid, "&Show grid", 
                              "Should the grid for the devices be shown?")->Check();
    fileMenu->Append(SpiceViewer_OpenNetlist, "&Open SPICE netlist...", "Open a SPICE netlist to view");
    fileMenu->Append(SpiceViewer_PasteNetlist, "&Paste SPICE netlist...\tCtrl-Shift-V", 
                     "Paste the text of a SPICE netlist to view");
    fileMenu->Append(SpiceViewer_OpenNVS, "Open NVS...", "Open a schematic in the native NetlistViewer format (NVS)");
    fileMenu->AppendSeparator();
    fileMenu->Append(SpiceViewer_Export, "Export to NVS...", "Export the schematic to a native NetlistViewer format (NVS)");
    fileMenu->Append(SpiceViewer_ExportLTspice, "Export to &LTspice...", "Export the schematic to the LTspice format (ASC)");
    fileMenu->AppendSeparator();
    fileMenu->Append(SpiceViewer_Quit, "E&xit\tAlt-X", "Quit this program");

        // TODO: export routine for gEDA: http://geda.seul.org/wiki/geda:file_format_spec

    auto *helpMenu = new wxMenu;
    helpMenu->Append(SpiceViewer_Help, "&Help...\tF1", "Show help page");
    helpMenu->Append(SpiceViewer_About, "&About...", "Show about dialog");

    // now append the freshly created menu to the menu bar...
    auto *menuBar = new wxMenuBar();
    menuBar->Append(fileMenu, "&File");
    menuBar->Append(helpMenu, "&Help");

    // ... and attach this menu bar to the frame
    SetMenuBar(menuBar);

    // create a status bar just for fun (by default with 1 pane only)
    CreateStatusBar(1);
    SetStatusText("Welcome to Netlist Viewer " SW_VERSION_STR "!");

    // create the main canvas of this application
    // (it will get automatically linked to this frame and its size will be
    //  adjusted to fill the entire window)
    m_canvas = new SpiceViewerCanvas(this);
    m_canvas->SetSubcircuitHandler([this](const wxString& name) {
        if (const int idx = findCircuit(m_circuits, name); idx != wxNOT_FOUND)
            ShowCircuit(idx);
        else
            SetStatusText("The subcircuit " + name + " is not defined in this netlist");
    });

    // the list of the circuits in the current netlist
    wxToolBar *toolBar = CreateToolBar();
    m_choice = new wxChoice(toolBar, wxID_ANY, wxDefaultPosition, wxSize(300, -1));
    m_choice->SetToolTip("The circuit to show; double click a subcircuit to open it");
    m_choice->Disable();
    m_choice->Bind(wxEVT_CHOICE, [this](wxCommandEvent& event) { ShowCircuit(event.GetSelection()); });
    toolBar->AddControl(m_choice);
    toolBar->Realize();
}

void SpiceViewerFrame::OnShowGrid(wxCommandEvent& event)
{
    if (m_canvas)
        m_canvas->ShowGrid(event.IsChecked());
}

void SpiceViewerFrame::OnOpenNetlist(wxCommandEvent& WXUNUSED(event))
{
    wxString defaultPath = wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath();
    wxFileDialog 
        openFileDialog(this, "Open SPICE netlist", defaultPath, "",
                       FILTER_SPICENETLIST, wxFD_OPEN|wxFD_FILE_MUST_EXIST);

    if (openFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...
    
    // proceed loading the file chosen by the user:
    svParserSPICE parser;
    svCircuitArray subcktArray; 
    if (!parser.load(subcktArray, openFileDialog.GetPath().ToStdString()))
    {
        wxLogError("Error while parsing the netlist file '%s'", openFileDialog.GetPath());
        return;
    }

    ShowParsedNetlist(subcktArray);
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

    SetCircuits(subcktArray, false);
    ShowCircuit(getMainCircuit(m_circuits));
    return true;
}

void SpiceViewerFrame::SetCircuits(const svCircuitArray& circuits, bool placed)
{
    m_circuits = circuits;
    m_placed.assign(circuits.size(), placed);
    m_current = wxNOT_FOUND;

    m_choice->Clear();
    for (const auto& circuit : circuits)
        m_choice->Append(circuit.getName());
    m_choice->Enable(circuits.size() > 1);
}

void SpiceViewerFrame::ShowCircuit(size_t idx)
{
    if (std::cmp_equal(idx, m_current))
        return;

    // the user may have moved some devices
    if (m_current != wxNOT_FOUND)
        m_circuits[m_current] = m_canvas->GetCircuit();
    m_current = idx;

    // there can be a lot of subcircuits: place their devices only when needed
    svCircuit& circuit = m_circuits[idx];
    if (!m_placed[idx])
    {
        circuit.placeDevices(SVPA_PLACE_NON_OVERLAPPED);
        m_placed[idx] = true;
        warnAboutGenericDevices(circuit);
    }

    m_canvas->SetCircuit(circuit);
    m_canvas->Scroll(0, 0);
    m_choice->SetSelection(idx);
    SetTitle(wxString::Format("Netlist Viewer [%s]", circuit.getName()));
    SetStatusText(m_circuits.size() > 1 ? wxString::Format("Circuit %zu of %zu", idx+1, m_circuits.size()) : wxString());
    Refresh();
}

void SpiceViewerFrame::OnOpenNVS(wxCommandEvent& WXUNUSED(event))
{
    wxString defaultPath = wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath();
    wxFileDialog 
        openFileDialog(this, "Open NetlistViewer schematic", defaultPath, "",
                       FILTER_NETLISTVIEWERSCHEMATIC, wxFD_OPEN|wxFD_FILE_MUST_EXIST);

    if (openFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...

    // proceed loading the file chosen by the user:
    std::ifstream ifs((const char*)openFileDialog.GetPath());
    if (!ifs.fail())
    {
        try {
            boost::archive::text_iarchive ia(ifs);
            svDeviceFactory::registerAllDevicesForSerialization(ia);

            // read class state from archive
            svCircuit ckt;
            ia >> ckt;
            SetCircuits({ ckt }, true);
            ShowCircuit(0);
        } 
        catch (const std::exception& e)
        {
            wxLogError("Error while importing the NVS file: %s", e.what());
        }
    }
    else
    {
        wxLogError("Error while trying to open the NVS file '%s'", openFileDialog.GetPath());
        return;
    }
}

void SpiceViewerFrame::OnExportNVS(wxCommandEvent& WXUNUSED(event))
{
    wxFileDialog 
        saveFileDialog(this, "Save NetlistViewer schematic", "", "",
                       "NetlistViewer schematic (*.nvs)|*.nvs", wxFD_SAVE|wxFD_OVERWRITE_PROMPT);

    if (saveFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...

    // save data to archive
    std::ofstream ofs((const char*)saveFileDialog.GetPath());
    if (!ofs.fail())
    {
        try {
            boost::archive::text_oarchive oa(ofs);
            svDeviceFactory::registerAllDevicesForSerialization(oa);

            // write class instance to archive
            oa << m_canvas->GetCircuit();
        }
        catch (const boost::archive::archive_exception& e)
        {
            // NOTE: this is typically a logic error in the program!
            wxLogError("Error while exporting in NVS format: %s", e.what());
        }
    }
    else
    {
        wxLogError("Error while saving the NVS file '%s'", saveFileDialog.GetPath());
        return;
    }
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
        saveFileDialog(this, "Export LTspice schematic", "", circuit.getName() + ".asc",
                       "LTspice schematic (*.asc)|*.asc", wxFD_SAVE|wxFD_OVERWRITE_PROMPT);
    if (saveFileDialog.ShowModal() == wxID_CANCEL)
        return;     // the user changed idea...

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

wxBEGIN_EVENT_TABLE(SpiceViewerCanvas, wxScrolledCanvas)
    EVT_PAINT(SpiceViewerCanvas::OnPaint)

    EVT_MOUSEWHEEL(SpiceViewerCanvas::OnMouseWheel)
    EVT_MOTION(SpiceViewerCanvas::OnMouseMove)

    // left&right mouse buttons:
    EVT_LEFT_DOWN(SpiceViewerCanvas::OnMouseDown)
    EVT_LEFT_DCLICK(SpiceViewerCanvas::OnDoubleClick)
    EVT_LEFT_UP(SpiceViewerCanvas::OnMouseUp)
    EVT_RIGHT_UP(SpiceViewerCanvas::OnMouseUp)
wxEND_EVENT_TABLE()

SpiceViewerCanvas::SpiceViewerCanvas(wxFrame *parent)
        : wxScrolledCanvas(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                           wxHSCROLL | wxVSCROLL | wxFULL_REPAINT_ON_RESIZE)
{
    m_pDraggedDev = nullptr;
    m_idxDraggedDev = wxNOT_FOUND;
    m_gridSize = DEFAULT_GRID_SIZE;
    m_gridPen = wxPen(*wxLIGHT_GREY, 1, wxPENSTYLE_DOT);
    m_bShowGrid = true;

    SetScrollRate(m_gridSize/10, m_gridSize/10);
    SetCursor(wxCURSOR_CROSS);
    SetBackgroundStyle(wxBG_STYLE_CUSTOM);
}

void SpiceViewerCanvas::OnPaint(wxPaintEvent &WXUNUSED(event))
{
#if 1
    wxPaintDC dc(this);
    DoPrepareDC(dc);
#else
    wxBufferedPaintDC dc(this, wxBUFFER_VIRTUAL_AREA);
#endif

    // clear our background
    dc.SetBackground(*wxWHITE_BRUSH);
    dc.SetBackgroundMode(wxSOLID);
    dc.SetPen(*wxTRANSPARENT_PEN);
    //dc.Clear();  -- doesn't clear all the virtual area!
    dc.DrawRectangle(wxPoint(0,0), GetVirtualSize()+wxSize(1,1));

    // draw the grid
    if (m_bShowGrid)
    {
        dc.SetPen(m_gridPen);
        wxSize sz = GetVirtualSize();
        for (int xx=m_gridSize; xx<sz.GetWidth(); xx+=m_gridSize)
            dc.DrawLine(xx, 0, xx, sz.GetHeight());
        for (int yy=m_gridSize; yy<sz.GetHeight(); yy+=m_gridSize)
            dc.DrawLine(0, yy, sz.GetWidth(), yy);
    }

    const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc)
        return;

    // draw the schematic currently loaded
    m_ckt.draw(gc.get(), m_gridSize, m_pDraggedDev ? m_idxDraggedDev : wxNOT_FOUND);
}

void SpiceViewerCanvas::OnMouseDown(wxMouseEvent &event)
{
    if (m_pDraggedDev != nullptr || !event.LeftDown())
        return;

    wxClientDC dc(this);
    DoPrepareDC(dc);

    wxPoint click(event.GetLogicalPosition(dc));
    int idx = m_ckt.hitTest(click, m_gridSize, m_gridSize/5 /* tolerance in px */);
    if (idx == wxNOT_FOUND)
        return;

    // the device we're dragging:
    m_pDraggedDev = m_ckt.getDevices().at(idx);
    m_idxDraggedDev = idx;
    m_ckt.setFastRouting(true);

    // the offset (in pixel) between the clicked point and the reference node of the dragged device
    m_ptDraggedDevOffset = m_pDraggedDev->getGridPosition()*m_gridSize - click;

    Refresh();
}

void SpiceViewerCanvas::OnMouseMove(wxMouseEvent &event)
{
    if (!m_pDraggedDev)
        return;

    if (!event.LeftIsDown())
    {
        // we missed the button release event, e.g. because a dialog was opened
        StopDragging();
        return;
    }

    wxClientDC dc(this);
    DoPrepareDC(dc);
    wxPoint click(event.GetLogicalPosition(dc));

    // compute the delta of the distance (in grid units) from the original
    // dragged device's position
    double dx = double(click.x + m_ptDraggedDevOffset.x)/m_gridSize - m_pDraggedDev->getGridPosition().x;
    double dy = double(click.y + m_ptDraggedDevOffset.y)/m_gridSize - m_pDraggedDev->getGridPosition().y;

    // are we closer to another grid point?
    if (fabs(dx)>0.5 || fabs(dy)>0.5)
    {
        // get the position of the closest grid point
        wxPoint newGridPt = m_pDraggedDev->getGridPosition() + wxPoint(wxRound(dx),wxRound(dy));

        MoveDraggedDevice(newGridPt);
    }
}

void SpiceViewerCanvas::MoveDraggedDevice(const wxPoint& gridPt)
{
    // NOTE: the canvas cannot be scrolled to negative coordinates
    m_pDraggedDev->setGridPosition(
        wxPoint(wxMax(gridPt.x, 1 - m_pDraggedDev->getLeftmostGridNodePosition()),
                wxMax(gridPt.y, 1 - m_pDraggedDev->getTopmostGridNodePosition())));

    // update&refresh
    m_ckt.updateBoundingBox();
    UpdateVirtualSize();
    Refresh();
}

void SpiceViewerCanvas::StopDragging()
{
    m_pDraggedDev = nullptr;
    m_ckt.setFastRouting(false);
    Refresh();
}

void SpiceViewerCanvas::OnMouseUp(wxMouseEvent &event)
{
    if (event.LeftUp())
        StopDragging();
    else if (event.RightUp() && m_pDraggedDev)
    {
        // rotate the device being dragged
        m_pDraggedDev->rotateClockwise();
        MoveDraggedDevice(m_pDraggedDev->getGridPosition());
    }
}

void SpiceViewerCanvas::OnDoubleClick(wxMouseEvent &event)
{
    wxClientDC dc(this);
    DoPrepareDC(dc);

    const int idx = m_ckt.hitTest(event.GetLogicalPosition(dc), m_gridSize, m_gridSize/5 /* tolerance in px */);
    if (idx == wxNOT_FOUND || !m_subcircuitHandler)
        return;

    const auto* block = dynamic_cast<const svBlock*>(m_ckt.getDevices().at(idx));
    if (!block || block->getSubcircuitName().empty())
        return;

    // NOTE: the handler can replace the current circuit
    StopDragging();
    m_subcircuitHandler(block->getSubcircuitName());
}

void SpiceViewerCanvas::OnMouseWheel(wxMouseEvent &event)
{
    if (!event.ControlDown())
    {
        wxPoint offset;
        if (event.GetWheelAxis() == 0)      // vertical
            offset = wxPoint(0, -2*event.GetWheelRotation()/event.GetWheelDelta());
        else if (event.GetWheelAxis() == 1)      // horizontal
            offset = wxPoint(-2*event.GetWheelRotation()/event.GetWheelDelta(), 0);

        Scroll(GetViewStart() + offset);

        return;
    }

    // zoom!
    m_gridSize += 2*event.GetWheelRotation()/event.GetWheelDelta();
    if (m_gridSize < 10)
        m_gridSize = 10;
    else if (m_gridSize > 150)
        m_gridSize = 150;

    UpdateGraphics();
    UpdateVirtualSize();
    Refresh();
}
