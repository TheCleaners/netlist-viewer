/////////////////////////////////////////////////////////////////////////////
// Name:        settings.h
// Purpose:     Settings of the user interface
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _SETTINGS_H_
#define _SETTINGS_H_

#include <array>
#include <functional>
#include <optional>

#include <wx/confbase.h>
#include <wx/dialog.h>
#include <wx/event.h>

//! The commands which can be associated to a key.
enum class svCommand
{
    ZoomIn, ZoomOut, ResetView, ActualSize,
    PanLeft, PanRight, PanUp, PanDown,
    ToggleGrid, ToggleFlat, Up, Back, OpenNetlist, Preferences, Undo, Redo, Arrange,
    COUNT
};

constexpr size_t SV_COMMAND_COUNT = size_t(svCommand::COUNT);

struct svCommandInfo
{
    const char* id;             //!< The name in the configuration file.
    const char* description;
    const char* defaultKey;
};

const svCommandInfo& getCommandInfo(svCommand command);

//! A key with its modifiers.
struct svKey
{
    int code = 0;               //!< Zero means no key.
    int modifiers = 0;          //!< A combination of wxMOD_* values.

    bool operator==(const svKey&) const = default;
    bool isValid() const
        { return code != 0; }

    //! Returns something like "Ctrl+Shift+Home", which can be parsed by fromString().
    wxString toString() const;
    static std::optional<svKey> fromString(const wxString& text);

    //! Different keys which have the same meaning, e.g. those of the numeric keypad, are
    //! considered the same one. Returns an invalid key if it can't be used for a command.
    static svKey fromEvent(const wxKeyEvent& event);
};

//! When the mouse wheel zooms instead of scrolling the schematic.
enum class svWheelZoom
{
    ShiftOrCtrl,
    Ctrl,               //!< SHIFT scrolls horizontally.
    Always              //!< CTRL scrolls.
};

//! What must be held to move the schematic with the left mouse button.
enum class svPanModifier { Shift, Ctrl, Alt, None };

//! When the buttons over the schematic are shown.
enum class svButtonsMode { Always, Fade, Never };

struct svSettings
{
    svWheelZoom wheelZoom = svWheelZoom::ShiftOrCtrl;
    bool invertZoom = false;
    svPanModifier panModifier = svPanModifier::Shift;
    bool panEmptyArea = true;       //!< Also dragging a point without devices moves the schematic.
    svButtonsMode buttons = svButtonsMode::Always;
    bool showGrid = true;

    // these ones are not in the preferences: they are just what was used the last time
    bool flat = false;              //!< Shows also the contents of the subcircuits.
    wxString layout;                //!< The position of the panels, as saved by wxAuiManager.
    wxString folder;                //!< The folder of the last file.

    std::array<svKey, SV_COMMAND_COUNT> keys;

    svSettings();                   //!< Sets the default keys.
    bool operator==(const svSettings&) const = default;

    //! The values which are missing or not valid are replaced by the default ones.
    static svSettings load(const wxConfigBase& config);
    void save(wxConfigBase& config) const;

    svKey& getKey(svCommand command)
        { return keys[size_t(command)]; }
    const svKey& getKey(svCommand command) const
        { return keys[size_t(command)]; }
    std::optional<svCommand> findCommand(const svKey& key) const;

    //! Changes a key, removing it from the command which was using it (if any), which is returned.
    std::optional<svCommand> assignKey(svCommand command, const svKey& key);
};

//! Waits for the new key of a command and shows it while it's pressed. The keys which are not
//! used by other commands are accepted immediately, the others must be confirmed.
class svShortcutDialog : public wxDialog
{
public:
    svShortcutDialog(wxWindow* parent, const svSettings& settings, svCommand command);

    //! Returns the chosen key, which is not valid if the shortcut must be removed.
    //! It's meaningful only if ShowModal() returned wxID_OK.
    const svKey& getKey() const
        { return m_key; }

private:
    void onKey(wxKeyEvent& event);
    void onPaint();
    void setMessage(const wxString& message);
    void accept(const svKey& key);

    const svSettings m_settings;
    const svCommand m_command;
    svKey m_key;                    //!< The key which was pressed.
    int m_modifiers = 0;            //!< Those held now, before pressing a key.
    bool m_accepted = false;

    class wxPanel* m_preview;
    class wxStaticText* m_message;
    class wxButton* m_replace;
};

//! A window which applies each change immediately, so that it can be tried on the schematic.
class svPreferencesDialog : public wxDialog
{
public:
    using Handler = std::function<void(const svSettings&)>;

    svPreferencesDialog(wxWindow* parent, const svSettings& settings, Handler onChange);

    //! Updates the controls after that the settings were changed elsewhere.
    void setSettings(const svSettings& settings);

private:
    void updateControls();
    void changed();
    void setKey(svCommand command, const svKey& key);
    void editSelectedKey();
    std::optional<svCommand> getSelectedCommand() const;

    svSettings m_settings;
    Handler m_onChange;

    class wxChoice *m_wheel, *m_pan, *m_buttons;
    class wxCheckBox *m_invert, *m_empty, *m_grid;
    class wxDataViewListCtrl* m_keys;           //!< A row for each command, in the same order.
};

#endif      // _SETTINGS_H_
