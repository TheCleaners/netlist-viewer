/////////////////////////////////////////////////////////////////////////////
// Name:        flatten.h
// Purpose:     Expansion of the subcircuits
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _FLATTEN_H_
#define _FLATTEN_H_

#include "netlist.h"

//! Returns the given circuit with the contents of all its subcircuits, connected together and
//! already placed: each subcircuit keeps its own layout, inside a frame. The names inside the
//! subcircuits get a suffix, e.g. "R1" of the instance "X2" becomes "R1_x2", and the parameters
//! are replaced by their values.
//! The subcircuits which are not defined, or which contain themselves, are left as they are.
svCircuit flattenCircuit(const svCircuitArray& circuits, size_t root);

#endif      // _FLATTEN_H_
