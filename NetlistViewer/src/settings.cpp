/////////////////////////////////////////////////////////////////////////////
// Name:        settings.cpp
// Purpose:     Settings of the user interface
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wx.h>
#include <wx/statline.h>

#include <algorithm>
#include <utility>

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
// svPreferencesDialog
// ----------------------------------------------------------------------------

svPreferencesDialog::svPreferencesDialog(wxWindow* parent, const svSettings& settings, Handler onChange)
    : wxDialog(parent, wxID_ANY, "Preferences", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      m_settings(settings), m_onChange(std::move(onChange))
{
    const int border = FromDIP(6);
    auto *top = new wxBoxSizer(wxVERTICAL);

    const auto addTitle = [&](const wxString& text) {
        auto *title = new wxStaticText(this, wxID_ANY, text);
        title->SetFont(title->GetFont().Bold());
        top->Add(title, wxSizerFlags().Border(wxALL, border));
    };
    const auto addChoice = [&](wxSizer* sizer, const wxString& label, const std::initializer_list<wxString>& items) {
        sizer->Add(new wxStaticText(this, wxID_ANY, label), wxSizerFlags().CenterVertical());
        auto *choice = new wxChoice(this, wxID_ANY);
        for (const auto& item : items)
            choice->Append(item);
        choice->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { changed(); });
        sizer->Add(choice, wxSizerFlags().Expand());
        return choice;
    };
    const auto addCheckBox = [&](const wxString& label) {
        auto *check = new wxCheckBox(this, wxID_ANY, label);
        check->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { changed(); });
        top->Add(check, wxSizerFlags().Border(wxLEFT | wxRIGHT | wxTOP, border));
        return check;
    };

    // NOTE: the items are in the same order of the enums
    addTitle("Mouse and view");
    auto *grid = new wxFlexGridSizer(2, border, 2*border);
    grid->AddGrowableCol(1);
    m_wheel = addChoice(grid, "Mouse wheel:", { "Scroll; zoom with Shift or Ctrl", "Scroll; zoom with Ctrl", "Zoom; scroll with Ctrl" });
    m_pan = addChoice(grid, "Move the schematic by dragging with:", { "Shift", "Ctrl", "Alt", "Only the middle button" });
    m_buttons = addChoice(grid, "Buttons over the schematic:", { "Always visible", "Fade out when the mouse is still", "Hidden" });
    top->Add(grid, wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, border));
    m_empty = addCheckBox("Dragging an empty area moves the schematic too");
    m_invert = addCheckBox("Invert the direction of the zoom");
    m_grid = addCheckBox("Show the grid");

    addTitle("Keys");
    auto *keys = new wxFlexGridSizer(4, border, 2*border);
    keys->AddGrowableCol(1);
    keys->AddGrowableCol(3);
    for (size_t i=0; i<SV_COMMAND_COUNT; i++)
    {
        keys->Add(new wxStaticText(this, wxID_ANY, COMMANDS[i].description), wxSizerFlags().CenterVertical());
        m_keys[i] = new wxTextCtrl(this, wxID_ANY);
        m_keys[i]->Bind(wxEVT_CHAR_HOOK, [this, i](wxKeyEvent& event) { onKey(svCommand(i), event); });
        keys->Add(m_keys[i], wxSizerFlags().Expand());
    }
    top->Add(keys, wxSizerFlags(1).Expand().Border(wxLEFT | wxRIGHT, border));
    m_message = new wxStaticText(this, wxID_ANY, "Click a field and press the new key; Shift+Delete removes it.");
    top->Add(m_message, wxSizerFlags().Expand().Border(wxALL, border));

    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    auto *defaults = new wxButton(this, wxID_ANY, "Restore defaults");
    defaults->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const wxString layout = m_settings.layout;
        m_settings = svSettings();
        m_settings.layout = layout;
        updateControls();
        m_onChange(m_settings);
    });
    auto *close = new wxButton(this, wxID_CLOSE);
    close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Hide(); });
    buttons->Add(defaults);
    buttons->AddStretchSpacer();
    buttons->Add(close);
    top->Add(buttons, wxSizerFlags().Expand().Border(wxALL, border));

    SetEscapeId(wxID_CLOSE);
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { Hide(); });
    updateControls();
    SetSizerAndFit(top);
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
        m_keys[i]->ChangeValue(m_settings.keys[i].toString());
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

void svPreferencesDialog::onKey(svCommand command, wxKeyEvent& event)
{
    // these ones are needed to use the dialog
    if (event.GetKeyCode() == WXK_TAB || event.GetKeyCode() == WXK_ESCAPE)
    {
        event.Skip();
        return;
    }

    svKey key = svKey::fromEvent(event);
    if (!key.isValid())
        return;

    wxString message;
    if (key == svKey{ WXK_DELETE, wxMOD_SHIFT })
        key = svKey();
    if (isReserved(key))
        message = key.toString() + " is used by the menu.";
    else
    {
        const auto previous = m_settings.assignKey(command, key);
        if (previous)
            message = key.toString() + " was used for: " + getCommandInfo(*previous).description;
        updateControls();
        m_onChange(m_settings);
    }
    m_message->SetLabel(message);
}
