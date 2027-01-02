# Plugins: design draft

Status: draft, nothing is implemented yet.

## Goal

Let users change how parts look, add commands which work on the schematic, and
read or write other formats, by writing JavaScript, without rebuilding the
program.

## Engine

[QuickJS-NG](https://github.com/quickjs-ng/quickjs) (MIT): small, written in C,
with memory and stack limits and an interrupt handler which stops scripts
running too long. Its core has no file, process or network access; those are in
the separate `quickjs-libc`, which we don't use.

Proposal: **include its amalgamated sources in the repository**, so Linux, macOS
and Windows run the same version. The alternative is to use packages (vcpkg has
`quickjs-ng`, Debian has `libqjs-dev`), with different versions on each system.

## What a plugin is

A folder in `<user data folder>/plugins/`:

```
zener/
  plugin.json    {"name": "Zener symbol", "version": "1.0", "api": 1, "main": "main.js"}
  main.js        an ES module
```

`api` is the version of the interface below; the program refuses a plugin asking
for a newer one. A new plugin is disabled until the user enables it in the
preferences.

## Principle: data goes in, data comes out

Scripts never get pointers to C++ objects or to wxWidgets. They receive plain
objects and return plain values; the program validates them and does the work.
So a wrong plugin can't corrupt the circuit, its changes can be undone, and the
host can be tested without a window.

## Stage 1: symbols

```js
export default function (app) {
  app.addSymbol({
    match: { type: "D", value: /^BZ/ },      // diodes with model BZ...
    draw(device) {
      const [a, k] = device.pins;            // {x, y, net}, in grid units
      const m = (a.y + k.y) / 2;
      return [
        { line: [a.x, a.y, a.x, m - 0.3] },
        { polygon: [[-0.4, m - 0.3], [0.4, m - 0.3], [0, m + 0.3]] },
        { line: [-0.4, m + 0.3, 0.4, m + 0.3] },
        { line: [-0.4, m + 0.3, -0.4, m + 0.5] },
        { line: [0.4, m + 0.3, 0.4, m + 0.1] },
        { line: [a.x, m + 0.3, k.x, k.y] },
      ];
    },
  });
}
```

- `draw()` returns shapes: `line`, `polygon`, `circle`, `arc`, `text`. The
  coordinates are those of the device before rotation; the program rotates,
  zooms and colours them (so the selection still shows).
- It runs when a circuit is loaded, **never while painting**, and the result is
  kept. Moving and zooming cost the same as now.
- The pins stay where the built-in symbol has them, and the shapes must fit its
  area (plus half a grid unit). Placement, wires and texts need no change.
- The symbols are not saved in the files. Without the plugin, a file opens with
  the built-in ones.

## Stage 2: commands

```js
app.addCommand({
  name: "Highlight supply nets",
  run(schematic) {
    return {
      highlight: schematic.devices.filter(d => d.pins.some(p => /^v(cc|dd)/i.test(p.net)))
                                  .map(d => d.name),
    };
  },
});
```

- Commands appear in a "Plugins" menu and can have a shortcut.
- The input is the shown circuit: devices (name, type, value, parameters, pins,
  position, rotation), groups, directives and the selection.
- The result may contain `select`, `highlight`, `annotate` (text near a device)
  and `move` (new position and rotation). Moves are a single undo step.
  Highlights and annotations disappear when another circuit is shown.
- Changing the netlist itself (adding parts, changing connections) is left out:
  the program is a viewer, and that would need routing and saving rules.

## Stage 3: import and export

```js
app.addExporter({ name: "Bill of materials", extension: "csv", run: circuits => "..." });
app.addImporter({ name: "...", extension: "...", run: text => "a SPICE netlist" });
```

The program shows the file dialog and reads or writes the file; the plugin only
converts text. An importer returns a SPICE netlist, which goes through the
existing parser. This covers text formats such as those of xschem or pcb-rnd,
to be checked against them when we get there.

## Limits and errors

- One QuickJS runtime for each plugin, so they can't see each other.
- 64 MB of memory; 100 ms for each `draw()` and 5 s for a command or a
  conversion (values to be tuned).
- An exception or an exceeded limit disables the plugin until the next start and
  reports the error. The program goes on with the built-in behaviour.
- Scripts run on the interface thread: a slow one freezes the window up to its
  time limit. Loading many devices with a slow symbol adds up, so there is also
  a total limit for each load.

A plugin has no access to files or network, but it is still code from someone
else run by a C engine: a bug in the engine could be exploited. Install plugins
you trust.

## In the code

- `src/plugin.{h,cpp}`: the host. Only this file includes QuickJS. It returns
  shapes as a `std::variant`, without depending on windows, so the tests can use
  it.
- `svBaseDevice::drawWithDesc()` draws the shapes in place of `draw()` when a
  symbol is set for the device.
- `app.cpp`: the menu, the preferences page, applying the results of commands.
- Tests: example plugins, invalid results, endless loop, memory exhaustion,
  exceptions.

Each stage is useful alone and can be released before the next one.

## Open questions

1. Include QuickJS-NG in the repository (proposed) or use packages?
2. Are the three stages in the right order for you?
3. Should symbols be able to move the pins or be bigger than the built-in ones?
   It's more flexible, but placement and routing would have to use them too.
