> :warning: **This project is looking for maintainers / developers. The original author is not using this since a long time and is just doing some basic maintainance. The software still needs quite a bit of work to get into a truly usable status. Please consider contributing if you find this software useful. Thanks.**

# Netlist Viewer

Netlist Viewer is a tool capable of loading SPICE netlists and convert them in a schematic (i.e. graphical) format.
The graphical representations helps to understand the electrical/electronic circuit represented by the SPICE netlist, and save some tedious work.

<a href="https://raw.githubusercontent.com/wiki/TheCleaners/netlist-viewer/img/scrot1.png"><img src="https://raw.githubusercontent.com/wiki/TheCleaners/netlist-viewer/img/scrot1.png" width="700" alt="The schematic of a voltage regulator, with the preferences window"></a>

# Features

* Open a SPICE netlist from a file or paste its text (`File -> Paste SPICE netlist...`).
* Automatic placement of the devices and routing of the wires. Different nets never overlap: they can only cross at a right angle, and connections are marked with a dot.
* Move the devices with the left mouse button; click the right one while dragging to rotate them. To move more devices together, select them by drawing a rectangle around them, or with CTRL and a click.
* Scroll with the mouse wheel and zoom with SHIFT (or CTRL) and the wheel; move the schematic with SHIFT and the left mouse button, or with the middle one. The buttons over the schematic zoom, show it all and open the preferences.
* Undo and redo the changes to the positions of the devices (`Edit -> Undo`, `Edit -> Redo`).
* Change the behavior of the mouse, the keys and the buttons (`View -> Preferences...`): to change a shortcut, double click it and press the new keys. The panels can be moved, stacked and detached. The window, the panels, the last folder and the choice to show everything in one sheet are remembered.
* Save and load all the circuits in the native NVS format, with the moved devices, the shown circuit, the zoom and the flat view. The files of the old versions can still be opened; the old versions can't open the new ones.
* Render a netlist to a PNG image from the command line:

```
NetlistViewer --input circuit.cir --output circuit.png
```

* Browse the subcircuits: choose one from the tree on the left, or double click its box in the schematic; the buttons over the schematic go up to the parent circuit or back to the previous one. The subcircuits which are not defined in the netlist show only their pins. From the command line, use `--circuit <name>`.
* Put the contents of all the subcircuits in one sheet, connected together (`View -> Everything in one sheet`, or `--flat`).
* Export the schematic to LTspice (`File -> Export to LTspice...`), with the original values, models and analyses. From the command line, use an output file with the `.asc` extension:

```
NetlistViewer --input circuit.cir --output circuit.asc
```

LTspice schematics can also be opened, like the netlists: the devices keep their original positions, unless you use `Edit -> Arrange automatically` (or `--arrange`). The symbols are searched next to the schematic and in the library of LTspice, if it's installed (also with Wine); the most common ones are always available.

The symbols which are not available in LTspice, e.g. the ones of the subcircuits, are saved as `.asy` files next to the `.asc` one: keep them together.

Subcircuit instances (`X`) are drawn as boxes, with the names of the pins when the `.SUBCKT` definition is in the same netlist. The operational amplifiers are drawn as triangles, if their pins have the usual names (e.g. `in+ in- vcc vee out`; the power supplies are optional). The voltage-controlled voltage sources (`E`) with a gain of at least 1000, or with `opamp` in their name, are drawn in the same way, because they are ideal amplifiers; the pin below the triangle is the reference of their output.
The devices without a specific symbol, e.g. switches and transmission lines, are drawn as boxes too. The couplings between inductors (`K`) are not drawn.

The automatic placement and the PNG export are based on the work of [Zeyad Abbas](https://github.com/ZeyadAbbas/netlist-viewer).

# What is a netlist?

A [circuit diagram](https://en.wikipedia.org/wiki/Circuit_diagram) can be represented in a very compact form using a [netlist](https://en.wikipedia.org/wiki/Netlist). Wikipedia's definition of the netlist is "a list of the electronic components in a circuit and a list of the nodes they are connected to".
An example of how a netlist actually looks like is:

```
.SUBCKT test_misc1 IN OUT

V1 0 IN DC=4V
R1 IN 2 
Q1 3 2 0 NPNstd
M1 OUT 3 0 NMOSstd
D1 OUT 0 DIODEstd

.ENDS
```

# Screenshots

![1](https://github.com/f18m/netlist-viewer/assets/9748595/ff8c1017-f92b-4f33-b399-36a6affe25de)
![2](https://github.com/f18m/netlist-viewer/assets/9748595/9a7054e3-cc1b-469b-82e9-95874dc7773a)

# Binaries

You can download binaries from [Github releases](https://github.com/f18m/netlist-viewer/releases).
These binaries are not garantueed to work on your system. 

## Windows

Note that if NetListViewer fails to start after installing with the Windows Installer and complains
about DLL dependencies named `VCRUNTIME<something>.dll`, it means that your Windows installation
is lacking the VC++ redistributable package.
You can install the latest VC Redistributable package following [https://vcredist.com/quick/](https://vcredist.com/quick/).

## Linux

A better way to distribute applications for Linux would be using [Flatpak](https://github.com/f18m/netlist-viewer/issues/6).
If you are interested in such work, please open an issue/PR.

# Past versions of Netlist-viewer

Past versions, namely version 0.1 and version 0.2, were hosted in Sourceforge, see https://sourceforge.net/projects/netlistviewer/.
All new developments have been moved into this Github project.

# How to build from sources

NetListViewer is a pretty simple application with 2 main dependencies: [wxWidgets](https://www.wxwidgets.org/) and [Boost](https://www.boost.org/).
A compiler with C++23 support, wxWidgets and Boost are required.

Some simple notes on how to build NetListViewer for:

* [Windows](NetlistViewer/build/win/README.md) 
* [Linux](NetlistViewer/build/linux/README.md) 
* [MacOS](NetlistViewer/build/macos/README.md)

are available.

# Status

The software is usable even if it could be improved very much.
Since the creation of the project (2010) I have not been using this tool anymore (I'm not doing any HW design anymore) so this software will not be further improved unless someone else wants to step up to improve it.
Pull requests are of course welcome anyhow.
