/////////////////////////////////////////////////////////////////////////////
// Name:        ltspice.h
// Purpose:     Export of the circuits as LTspice schematics
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _LTSPICE_H_
#define _LTSPICE_H_

#include <expected>
#include <map>
#include <string>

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

#endif      // _LTSPICE_H_
