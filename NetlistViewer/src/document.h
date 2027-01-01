/////////////////////////////////////////////////////////////////////////////
// Name:        document.h
// Purpose:     The files in the native format (NVS)
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _DOCUMENT_H_
#define _DOCUMENT_H_

#include <expected>
#include <map>
#include <optional>
#include <string>

#include "netlist.h"

//! The part of the schematic which is shown, independent from the size of the window.
struct svView
{
    double gridSize = 0;            //!< The zoom.
    wxRealPoint center;             //!< The point at the center of the window, in grid units.

    bool operator==(const svView&) const = default;
};

//! Everything saved in a NVS file.
struct svDocument
{
    svCircuitArray circuits;
    std::map<size_t, svCircuit> flatCircuits;   //!< Those shown with their subcircuits, by index of the circuit.
    size_t missing = 0;             //!< The last circuits are those not defined in the netlist.
    size_t current = 0;             //!< The shown item of the hierarchy.
    bool flat = false;
    std::optional<svView> view;     //!< Not set if the whole schematic is shown.

    //! The old files contain only the circuit which was shown, without anything about the view.
    bool oldFormat = false;
};

//! Returns the contents of a NVS file.
std::string saveDocument(const svDocument& document);

//! Reads the contents of a NVS file, also of the old versions.
std::expected<svDocument, wxString> loadDocument(const std::string& contents);

#endif      // _DOCUMENT_H_
