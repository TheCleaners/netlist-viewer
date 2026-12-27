/////////////////////////////////////////////////////////////////////////////
// Name:        settings.cpp
// Purpose:     Settings of the user interface
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wx.h>
#include <wx/dataview.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/notebook.h>

#include <algorithm>
#include <deque>
#include <memory>
#include <utility>
#include <vector>

#include "settings.h"

namespace
{

constexpr std::array<svCommandInfo, SV_COMMAND_COUNT> COMMANDS =
{{
    { "ZoomIn",      "Zoom in",                 "+" },
    { "ZoomOut",     "Zoom out",                "-" },
    { "ResetView",   "Reset the view",          "0" },
    { "ActualSize",  "Actual size",             "1" },
    { "PanLeft",     "Move left",               "Left" },
    { "PanRight",    "Move right",              "Right" },
    { "PanUp",       "Move up",                 "Up" },
    { "PanDown",     "Move down",               "Down" },
    { "ToggleGrid",  "Show/hide the grid",      "G" },
    { "ToggleFlat",  "Everything in one sheet", "F" },
    { "Up",          "Up to the parent circuit", "Backspace" },
    { "Back",        "Back to the previous circuit", "Alt+Left" },
    { "OpenNetlist", "Open a netlist",          "Ctrl+O" },
    { "Preferences", "Preferences",             "Ctrl+," },
    { "Undo",        "Undo",                    "Ctrl+Z" },
    { "Redo",        "Redo",                    "Ctrl+Shift+Z" },
    { "Arrange",     "Arrange automatically",   "Ctrl+L" }
}};

constexpr std::array<std::pair<int, const char*>, 12> KEY_NAMES =
{{
    { WXK_LEFT, "Left" }, { WXK_RIGHT, "Right" }, { WXK_UP, "Up" }, { WXK_DOWN, "Down" },
    { WXK_HOME, "Home" }, { WXK_END, "End" }, { WXK_PAGEUP, "PageUp" }, { WXK_PAGEDOWN, "PageDown" },
    { WXK_INSERT, "Insert" }, { WXK_DELETE, "Delete" }, { WXK_BACK, "Backspace" }, { WXK_SPACE, "Space" }
}};

constexpr std::array<std::pair<int, const char*>, 3> MODIFIER_NAMES =
    {{ { wxMOD_CONTROL, "Ctrl" }, { wxMOD_SHIFT, "Shift" }, { wxMOD_ALT, "Alt" } }};

//! The keys used by the menus.
bool isReserved(const svKey& key)
{
    return key == svKey{ WXK_F1, 0 } || key == svKey{ 'X', wxMOD_ALT } ||
           key == svKey{ 'V', wxMOD_CONTROL | wxMOD_SHIFT };
}

template<class Enum>
void readEnum(const wxConfigBase& config, const char* name, Enum& value, Enum last)
{
    if (long n; config.Read(name, &n) && n >= 0 && n <= long(last))
        value = Enum(n);
}

} // namespace

const svCommandInfo& getCommandInfo(svCommand command)
{
    return COMMANDS[size_t(command)];
}

// ----------------------------------------------------------------------------
// svKey
// ----------------------------------------------------------------------------

wxString svKey::toString() const
{
    if (!isValid())
        return "";

    wxString ret;
    for (const auto& [flag, name] : MODIFIER_NAMES)
        if (modifiers & flag)
            ret += wxString(name) + "+";

    if (const auto it = std::ranges::find(KEY_NAMES, code, [](const auto& item) { return item.first; });
        it != KEY_NAMES.end())
        return ret + it->second;
    if (code >= WXK_F1 && code <= WXK_F24)
        return ret + wxString::Format("F%d", code - WXK_F1 + 1);
    return ret + wxString(wxUniChar(code));
}

std::optional<svKey> svKey::fromString(const wxString& text)
{
    svKey ret;
    wxString rest(text);
    for (const auto& [flag, name] : MODIFIER_NAMES)
        if (const wxString prefix = wxString(name) + "+"; rest.Upper().StartsWith(prefix.Upper()))
        {
            ret.modifiers |= flag;
            rest = rest.Mid(prefix.size());
        }

    if (const auto it = std::ranges::find_if(KEY_NAMES, [&](const auto& item) { return rest.IsSameAs(item.second, false); });
        it != KEY_NAMES.end())
        ret.code = it->first;
    else if (long n; rest.size() > 1 && rest.Upper().StartsWith("F") && rest.Mid(1).ToLong(&n) && n >= 1 && n <= 24)
        ret.code = WXK_F1 + n - 1;
    else if (rest.size() == 1 && rest[0].GetValue() > ' ' && rest[0].GetValue() < 127)
        ret.code = wxToupper(rest[0]);
    else
        return std::nullopt;
    return ret;
}

svKey svKey::fromEvent(const wxKeyEvent& event)
{
    svKey ret{ event.GetKeyCode(), event.GetModifiers() & (wxMOD_CONTROL | wxMOD_SHIFT | wxMOD_ALT) };

    static constexpr std::array<std::pair<int, int>, 14> equivalent =
    {{
        { WXK_NUMPAD_ADD, '+' }, { '=', '+' }, { WXK_NUMPAD_SUBTRACT, '-' }, { '_', '-' },
        { WXK_NUMPAD_LEFT, WXK_LEFT }, { WXK_NUMPAD_RIGHT, WXK_RIGHT }, { WXK_NUMPAD_UP, WXK_UP },
        { WXK_NUMPAD_DOWN, WXK_DOWN }, { WXK_NUMPAD_HOME, WXK_HOME }, { WXK_NUMPAD_END, WXK_END },
        { WXK_NUMPAD_PAGEUP, WXK_PAGEUP }, { WXK_NUMPAD_PAGEDOWN, WXK_PAGEDOWN },
        { WXK_NUMPAD_INSERT, WXK_INSERT }, { WXK_NUMPAD_DELETE, WXK_DELETE }
    }};
    if (ret.code >= WXK_NUMPAD0 && ret.code <= WXK_NUMPAD9)
        ret.code = '0' + ret.code - WXK_NUMPAD0;
    else if (const auto it = std::ranges::find(equivalent, ret.code, [](const auto& item) { return item.first; });
             it != equivalent.end())
        ret.code = it->second;

    // whether SHIFT is needed for these ones depends on the layout of the keyboard
    if (ret.code == '+' || ret.code == '-')
        ret.modifiers &= ~wxMOD_SHIFT;

    // discard everything else, e.g. the modifiers alone
    if (const auto parsed = fromString(ret.toString()); !parsed || *parsed != ret)
        return {};
    return ret;
}

// ----------------------------------------------------------------------------
// svSettings
// ----------------------------------------------------------------------------

svSettings::svSettings()
{
    for (size_t i=0; i<SV_COMMAND_COUNT; i++)
        keys[i] = svKey::fromString(COMMANDS[i].defaultKey).value_or(svKey());
}

svSettings svSettings::load(const wxConfigBase& config)
{
    svSettings ret;
    config.Read("View/InvertZoom", &ret.invertZoom);
    config.Read("View/PanEmptyArea", &ret.panEmptyArea);
    config.Read("View/ShowGrid", &ret.showGrid);
    config.Read("View/Layout", &ret.layout);
    config.Read("View/Flat", &ret.flat);
    config.Read("View/Folder", &ret.folder);
    readEnum(config, "View/WheelZoom", ret.wheelZoom, svWheelZoom::Always);
    readEnum(config, "View/PanModifier", ret.panModifier, svPanModifier::None);
    readEnum(config, "View/Buttons", ret.buttons, svButtonsMode::Never);

    for (size_t i=0; i<SV_COMMAND_COUNT; i++)
        if (wxString text; config.Read(wxString("Keys/") + COMMANDS[i].id, &text))
        {
            if (text.empty())
                ret.keys[i] = svKey();          // removed by the user
            else if (const auto key = svKey::fromString(text))
                ret.keys[i] = *key;
        }
    return ret;
}

void svSettings::save(wxConfigBase& config) const
{
    config.Write("View/WheelZoom", long(wheelZoom));
    config.Write("View/InvertZoom", invertZoom);
    config.Write("View/PanEmptyArea", panEmptyArea);
    config.Write("View/ShowGrid", showGrid);
    config.Write("View/Layout", layout);
    config.Write("View/Flat", flat);
    config.Write("View/Folder", folder);
    config.Write("View/PanModifier", long(panModifier));
    config.Write("View/Buttons", long(buttons));
    for (size_t i=0; i<SV_COMMAND_COUNT; i++)
        config.Write(wxString("Keys/") + COMMANDS[i].id, keys[i].toString());
    config.Flush();
}

std::optional<svCommand> svSettings::findCommand(const svKey& key) const
{
    if (!key.isValid())
        return std::nullopt;
    const auto it = std::ranges::find(keys, key);
    return it != keys.end() ? std::optional(svCommand(it - keys.begin())) : std::nullopt;
}

std::optional<svCommand> svSettings::assignKey(svCommand command, const svKey& key)
{
    const auto previous = findCommand(key);
    if (previous == command)
        return std::nullopt;
    if (previous)
        getKey(*previous) = svKey();
    getKey(command) = key;
    return previous;
}

// ----------------------------------------------------------------------------
// svShortcutDialog
// ----------------------------------------------------------------------------

svShortcutDialog::svShortcutDialog(wxWindow* parent, const svSettings& settings, svCommand command)
    : wxDialog(parent, wxID_ANY, "Set shortcut"), m_settings(settings), m_command(command)
{
    const int margin = FromDIP(18), gap = FromDIP(12);
    auto *top = new wxBoxSizer(wxVERTICAL);

    top->Add(new wxStaticText(this, wxID_ANY, "Press the new shortcut for:"), wxSizerFlags().Center());
    auto *name = new wxStaticText(this, wxID_ANY, getCommandInfo(command).description);
    name->SetFont(name->GetFont().Bold().Larger());
    top->Add(name, wxSizerFlags().Center().Border(wxTOP, gap/2));

    // the keys are received by this panel, because the buttons would use some of them
    m_preview = new wxPanel(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(380, 76)), wxWANTS_CHARS);
    m_preview->SetBackgroundStyle(wxBG_STYLE_PAINT);
    m_preview->Bind(wxEVT_PAINT, [this](wxPaintEvent&) { onPaint(); });
    top->Add(m_preview, wxSizerFlags().Expand().Border(wxTOP | wxBOTTOM, gap));

    m_message = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                                 wxALIGN_CENTER_HORIZONTAL | wxST_NO_AUTORESIZE);
    top->Add(m_message, wxSizerFlags().Expand());

    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    auto *remove = new wxButton(this, wxID_ANY, "Remove shortcut");
    remove->Enable(settings.getKey(command).isValid());
    remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { accept({}); });
    m_replace = new wxButton(this, wxID_ANY, "Replace");
    m_replace->Disable();
    m_replace->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { accept(m_key); });
    buttons->Add(remove);
    buttons->AddStretchSpacer();
    buttons->Add(new wxButton(this, wxID_CANCEL), wxSizerFlags().Border(wxLEFT, gap));
    buttons->Add(m_replace, wxSizerFlags().Border(wxLEFT, gap/2));
    top->Add(buttons, wxSizerFlags().Expand().Border(wxTOP, margin));

    auto *outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(top, wxSizerFlags(1).Expand().Border(wxALL, margin));
    setMessage("Press Esc to cancel.");
    SetSizerAndFit(outer);
    CentreOnParent();

    Bind(wxEVT_CHAR_HOOK, &svShortcutDialog::onKey, this);
    m_preview->Bind(wxEVT_KEY_UP, [this](wxKeyEvent& event) {
        const int key = event.GetKeyCode();
        m_modifiers &= ~(key == WXK_CONTROL ? wxMOD_CONTROL : key == WXK_SHIFT ? wxMOD_SHIFT : key == WXK_ALT ? wxMOD_ALT : 0);
        m_preview->Refresh();
    });
    m_preview->SetFocus();
}

void svShortcutDialog::onKey(wxKeyEvent& event)
{
    const int code = event.GetKeyCode();
    const int held = event.GetModifiers() & (wxMOD_CONTROL | wxMOD_SHIFT | wxMOD_ALT);
    const bool useDialog = code == WXK_ESCAPE || code == WXK_TAB || code == WXK_RETURN || code == WXK_NUMPAD_ENTER;
    if (useDialog && (held & ~wxMOD_SHIFT) == 0)
    {
        // ENTER confirms the replacement
        if (code != WXK_ESCAPE && code != WXK_TAB && m_replace->IsEnabled() && m_preview->HasFocus())
            accept(m_key);
        else
            event.Skip();
        return;
    }

    // the state of the modifiers can be the one before this event
    if (code == WXK_CONTROL || code == WXK_SHIFT || code == WXK_ALT)
    {
        m_modifiers = held | (code == WXK_CONTROL ? wxMOD_CONTROL : code == WXK_SHIFT ? wxMOD_SHIFT : wxMOD_ALT);
        m_key = {};
        m_replace->Disable();
        m_preview->Refresh();
        return;
    }

    // SPACE is also needed to press the buttons
    if (code == WXK_SPACE && held == 0 && !m_preview->HasFocus() && dynamic_cast<wxButton*>(FindFocus()))
    {
        event.Skip();
        return;
    }

    m_modifiers = 0;
    m_key = svKey::fromEvent(event);
    m_replace->Disable();
    m_preview->Refresh();

    if (!m_key.isValid())
        setMessage("This key can't be used as a shortcut.");
    else if (isReserved(m_key))
        setMessage(m_key.toString() + " is always used by the menu: choose another one.");
    else if (const auto other = m_settings.findCommand(m_key); other && other != m_command)
    {
        setMessage(m_key.toString() + " is already used for \"" + getCommandInfo(*other).description +
                   "\".\nIf you replace it, that command will have no shortcut.");
        m_replace->Enable();
        m_preview->SetFocus();
    }
    else
        accept(m_key);
}

void svShortcutDialog::setMessage(const wxString& message)
{
    // always two lines, so that the window doesn't change its size
    m_message->SetLabel(message.Contains("\n") ? message : message + "\n");
    Layout();
}

void svShortcutDialog::accept(const svKey& key)
{
    m_key = key;
    m_accepted = true;
    if (IsModal())
        EndModal(wxID_OK);
}

void svShortcutDialog::onPaint()
{
    wxAutoBufferedPaintDC dc(m_preview);
    dc.SetBackground(GetBackgroundColour());
    dc.Clear();
    const std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc)
        return;

    // before pressing anything show the current shortcut
    const bool pressed = m_key.isValid() || m_modifiers != 0;
    const svKey key = m_key.isValid() ? m_key : pressed ? svKey{ 0, m_modifiers } : m_settings.getKey(m_command);
    std::deque<wxString> names;      // NOTE: a std::vector<wxString> does not link with Visual C++
    for (const auto& [flag, name] : MODIFIER_NAMES)
        if (key.modifiers & flag)
            names.push_back(name);
    if (key.isValid())
        names.push_back(svKey{ key.code, 0 }.toString());

    const wxSize size = m_preview->GetClientSize();
    const wxColour textColour = wxSystemSettings::GetColour(pressed ? wxSYS_COLOUR_WINDOWTEXT : wxSYS_COLOUR_GRAYTEXT);
    wxFont font = GetFont();
    font.SetPointSize(font.GetPointSize() + 3);
    gc->SetFont(font, textColour);

    if (names.empty())
    {
        wxDouble w = 0, h = 0;
        gc->GetTextExtent("No shortcut", &w, &h);
        gc->DrawText("No shortcut", (size.x - w)/2, (size.y - h)/2);
        return;
    }

    // each key is drawn as a rounded rectangle, with a "+" between them
    const double padding = FromDIP(14), gap = FromDIP(24), height = FromDIP(44), radius = FromDIP(6);
    std::vector<double> widths;
    double total = gap*double(names.size() - 1), textHeight = 0;
    for (const wxString& name : names)
    {
        wxDouble w = 0, h = 0;
        gc->GetTextExtent(name, &w, &h);
        widths.push_back(std::max(height, w + 2*padding));
        total += widths.back();
        textHeight = std::max(textHeight, h);
    }

    double x = (size.x - total)/2;
    const double y = (size.y - height)/2;
    const auto drawCentered = [&](const wxString& text, double center) {
        wxDouble w = 0, h = 0;
        gc->GetTextExtent(text, &w, &h);
        gc->DrawText(text, center - w/2, (size.y - textHeight)/2);
    };
    for (size_t i=0; i<names.size(); i++)
    {
        if (i > 0)
        {
            drawCentered("+", x + gap/2);
            x += gap;
        }
        gc->SetPen(wxPen(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW), FromDIP(1)));
        gc->SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW)));
        gc->DrawRoundedRectangle(x, y, widths[i], height, radius);
        drawCentered(names[i], x + widths[i]/2);
        x += widths[i];
    }
}

// ----------------------------------------------------------------------------
// svPreferencesDialog
// ----------------------------------------------------------------------------

svPreferencesDialog::svPreferencesDialog(wxWindow* parent, const svSettings& settings, Handler onChange)
    : wxDialog(parent, wxID_ANY, "Preferences", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      m_settings(settings), m_onChange(std::move(onChange))
{
    const int margin = FromDIP(18), gap = FromDIP(12), small_gap = FromDIP(6);
    auto *top = new wxBoxSizer(wxVERTICAL);
    auto *pages = new wxNotebook(this, wxID_ANY);

    // the first page
    auto *view = new wxPanel(pages);
    auto *viewSizer = new wxBoxSizer(wxVERTICAL);
    const auto addSection = [&](const wxString& text) {
        auto *title = new wxStaticText(view, wxID_ANY, text);
        title->SetFont(title->GetFont().Bold());
        viewSizer->Add(title, wxSizerFlags().Border(wxTOP, viewSizer->IsEmpty() ? 0 : margin));
        auto *grid = new wxFlexGridSizer(2, gap, margin);
        grid->AddGrowableCol(1);
        viewSizer->Add(grid, wxSizerFlags().Expand().Border(wxLEFT | wxTOP, gap));
        return grid;
    };
    const auto addChoice = [&](wxSizer* sizer, const wxString& label, const std::initializer_list<wxString>& items) {
        sizer->Add(new wxStaticText(view, wxID_ANY, label), wxSizerFlags().CenterVertical());
        auto *choice = new wxChoice(view, wxID_ANY);
        for (const auto& item : items)
            choice->Append(item);
        choice->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { changed(); });
        sizer->Add(choice, wxSizerFlags().Expand());
        return choice;
    };
    const auto addCheckBox = [&](const wxString& label) {
        auto *check = new wxCheckBox(view, wxID_ANY, label);
        check->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { changed(); });
        viewSizer->Add(check, wxSizerFlags().Border(wxLEFT | wxTOP, gap));
        return check;
    };

    // NOTE: the items are in the same order of the enums
    auto *mouse = addSection("Mouse");
    m_wheel = addChoice(mouse, "Wheel", { "Scroll; zoom with Shift or Ctrl", "Scroll; zoom with Ctrl", "Zoom; scroll with Ctrl" });
    m_pan = addChoice(mouse, "Move the schematic by dragging with", { "Shift", "Ctrl", "Alt", "Only the middle button" });
    m_empty = addCheckBox("Dragging an empty area moves the schematic too");
    m_invert = addCheckBox("Invert the direction of the zoom");
    auto *appearance = addSection("Appearance");
    m_buttons = addChoice(appearance, "Buttons over the schematic", { "Always visible", "Fade out when the mouse is still", "Hidden" });
    m_grid = addCheckBox("Show the grid");

    auto *viewOuter = new wxBoxSizer(wxVERTICAL);
    viewOuter->Add(viewSizer, wxSizerFlags(1).Expand().Border(wxALL, margin));
    view->SetSizer(viewOuter);
    pages->AddPage(view, "View");

    // the page with the shortcuts
    auto *shortcuts = new wxPanel(pages);
    auto *keysSizer = new wxBoxSizer(wxVERTICAL);
    m_keys = new wxDataViewListCtrl(shortcuts, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(440, 300)), wxDV_SINGLE | wxDV_ROW_LINES);
    m_keys->AppendTextColumn("Command", wxDATAVIEW_CELL_INERT, FromDIP(260));
    m_keys->AppendTextColumn("Shortcut", wxDATAVIEW_CELL_INERT, FromDIP(150));
    for (const auto& command : COMMANDS)
    {
        wxVector<wxVariant> row;
        row.push_back(wxVariant(command.description));
        row.push_back(wxVariant(""));
        m_keys->AppendItem(row);
    }
    m_keys->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED, [this](wxDataViewEvent&) { editSelectedKey(); });
    keysSizer->Add(m_keys, wxSizerFlags(1).Expand());

    auto *keyButtons = new wxBoxSizer(wxHORIZONTAL);
    const auto addKeyButton = [&](const wxString& label, std::function<void(svCommand)> action, std::function<bool(svCommand)> isEnabled) {
        auto *button = new wxButton(shortcuts, wxID_ANY, label);
        button->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) {
            if (const auto command = getSelectedCommand())
                action(*command);
        });
        button->Bind(wxEVT_UPDATE_UI, [this, isEnabled](wxUpdateUIEvent& event) {
            const auto command = getSelectedCommand();
            event.Enable(command && isEnabled(*command));
        });
        keyButtons->Add(button, wxSizerFlags().Border(wxRIGHT, small_gap));
    };
    const auto getDefault = [](svCommand command) {
        return svKey::fromString(getCommandInfo(command).defaultKey).value_or(svKey());
    };
    addKeyButton("Change...", [this](svCommand) { editSelectedKey(); }, [](svCommand) { return true; });
    addKeyButton("Remove", [this](svCommand command) { setKey(command, {}); },
                 [this](svCommand command) { return m_settings.getKey(command).isValid(); });
    addKeyButton("Reset", [this, getDefault](svCommand command) { setKey(command, getDefault(command)); },
                 [this, getDefault](svCommand command) { return m_settings.getKey(command) != getDefault(command); });
    keysSizer->Add(keyButtons, wxSizerFlags().Border(wxTOP, gap));

    auto *keysOuter = new wxBoxSizer(wxVERTICAL);
    keysOuter->Add(keysSizer, wxSizerFlags(1).Expand().Border(wxALL, margin));
    shortcuts->SetSizer(keysOuter);
    pages->AddPage(shortcuts, "Shortcuts");
    top->Add(pages, wxSizerFlags(1).Expand());

    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    auto *defaults = new wxButton(this, wxID_ANY, "Restore all defaults");
    defaults->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        svSettings restored;
        restored.flat = m_settings.flat;
        restored.layout = m_settings.layout;
        restored.folder = m_settings.folder;
        m_settings = restored;
        updateControls();
        m_onChange(m_settings);
    });
    auto *close = new wxButton(this, wxID_CLOSE);
    close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Hide(); });
    buttons->Add(defaults);
    buttons->AddStretchSpacer();
    buttons->Add(close);
    top->Add(buttons, wxSizerFlags().Expand().Border(wxTOP, gap));

    auto *outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(top, wxSizerFlags(1).Expand().Border(wxALL, gap));

    SetEscapeId(wxID_CLOSE);
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { Hide(); });
    updateControls();
    m_keys->SelectRow(0);
    SetSizerAndFit(outer);
    CentreOnParent();
}

void svPreferencesDialog::setSettings(const svSettings& settings)
{
    m_settings = settings;
    updateControls();
}

void svPreferencesDialog::updateControls()
{
    m_wheel->SetSelection(int(m_settings.wheelZoom));
    m_pan->SetSelection(int(m_settings.panModifier));
    m_buttons->SetSelection(int(m_settings.buttons));
    m_empty->SetValue(m_settings.panEmptyArea);
    m_invert->SetValue(m_settings.invertZoom);
    m_grid->SetValue(m_settings.showGrid);
    for (size_t i=0; i<SV_COMMAND_COUNT; i++)
        if (const wxString text = m_settings.keys[i].toString(); m_keys->GetTextValue(i, 1) != text)
            m_keys->SetTextValue(text, i, 1);
}

void svPreferencesDialog::changed()
{
    m_settings.wheelZoom = svWheelZoom(m_wheel->GetSelection());
    m_settings.panModifier = svPanModifier(m_pan->GetSelection());
    m_settings.buttons = svButtonsMode(m_buttons->GetSelection());
    m_settings.panEmptyArea = m_empty->GetValue();
    m_settings.invertZoom = m_invert->GetValue();
    m_settings.showGrid = m_grid->GetValue();
    m_onChange(m_settings);
}

std::optional<svCommand> svPreferencesDialog::getSelectedCommand() const
{
    const int row = m_keys->GetSelectedRow();
    return row >= 0 && row < int(SV_COMMAND_COUNT) ? std::optional(svCommand(row)) : std::nullopt;
}

void svPreferencesDialog::setKey(svCommand command, const svKey& key)
{
    m_settings.assignKey(command, key);
    updateControls();
    m_onChange(m_settings);
}

void svPreferencesDialog::editSelectedKey()
{
    const auto command = getSelectedCommand();
    if (!command)
        return;

    svShortcutDialog dialog(this, m_settings, *command);
    if (dialog.ShowModal() == wxID_OK)
        setKey(*command, dialog.getKey());
}
