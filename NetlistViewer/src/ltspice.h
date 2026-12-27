/////////////////////////////////////////////////////////////////////////////
// Name:        ltspice.h
// Purpose:     Export and import of the LTspice schematics
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _LTSPICE_H_
#define _LTSPICE_H_

#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlist.h"

//! The files of a LTspice schematic.
struct svLTspiceSchematic
{
    std::string asc;                                //!< The contents of the .asc file.
    std::map<std::string, std::string> symbols;     //!< The contents of the .asy files, by name.

    //! The devices whose exact values are unknown: they come from old NVS files.
    wxString incomplete;
};

//! Converts the given circuit, with the devices in their current position.
//! The names of the symbols which are not available in LTspice begin with the given prefix.
//! Returns the description of the problem if some devices or wires of different nets touch
//! each other: they would be connected together by LTspice.
std::expected<svLTspiceSchematic, wxString> convertToLTspice(const svCircuit& ckt, const wxString& prefix);

//! Saves the given circuit as a .asc file; its symbols are saved in the same folder.
std::expected<void, wxString> saveAsLTspice(const svCircuit& ckt, const wxString& filename);

//! Returns the contents of a file, given its name; it's near the schematic or in the library of LTspice.
using svLTspiceLoader = std::function<std::optional<wxString>(const wxString& name, bool library)>;

//! A LTspice schematic converted to a netlist.
struct svLTspiceImport
{
    wxString netlist;

    //! The original positions of the pins, by lowercase name of the subcircuit (empty for the main
    //! circuit) and by uppercase name of the device; those of the external pins begin with '>'.
    std::map<wxString, std::map<wxString, std::vector<std::optional<wxPoint>>>> pins;

    svSubcircuitMap pinNames;           //!< The names of the pins of the symbols, by subcircuit.
    // NOTE: with Visual C++ a std::vector<wxString> does not link with the DLL of wxWidgets
    std::deque<wxString> ports;        //!< The external nodes of the main circuit.
    std::deque<wxString> missing;      //!< The symbols which were not found.
};

std::expected<svLTspiceImport, wxString> convertFromLTspice(const wxString& contents, const wxString& name,
                                                            const svLTspiceLoader& loader);

//! Returns the circuits of a LTspice schematic, with the devices placed like the original ones.
std::expected<svCircuitArray, wxString> importLTspice(const wxString& contents, const wxString& name,
                                                      const svLTspiceLoader& loader);
std::expected<svCircuitArray, wxString> loadLTspice(const wxString& filename);

#endif      // _LTSPICE_H_
