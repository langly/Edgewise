# Edgewise

A fast waveform viewer for VCD (Value Change Dump) files, written in C++17 with Qt 6 Widgets.

![Edgewise showing a 7.8M-change dump zoomed in around the cursor](doc/big_zoomed.png)

## Build

Needs CMake 3.16+ and Qt 6.3+ (`apt install qt6-base-dev`, `brew install qt`, or the Qt online installer).

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release      # add -DCMAKE_PREFIX_PATH=<Qt dir> if needed
cmake --build build -j
./build/edgewise sample/sample.vcd
./build/edgewise sample/demo.vcdsession            # opens a saved layout
```

Tests (built when Qt6 Test is available): `cd build && ctest --output-on-failure`

Command line: `edgewise [file.vcd | file.vcdsession] [--view T0 T1] [--cursor T] [--screenshot out.png]`

## Features

**Signals**
- Scope tree with a filter box (plain text or `*`/`?` wildcards).
- Drag signals or whole scopes into the wave view (drop where you want them), or double-click / "Add to view".
- Small dumps (64 signals or fewer) show every signal on load.

**Wave view**
- Click a name to select it; Ctrl-click / Shift-click for multiple, Ctrl+A for all, Up/Down to move
  the selection. Drag names to reorder (dragging a selected row moves the whole selection). Del removes.
- Right-click a name: radix (hex, unsigned, signed, binary), expand/collapse bits, remove.
- Named spacers: right-click in the name column > Add spacer (inserted above the clicked row, or at the end).
  Right-click a spacer > Rename spacer, or double-click it. Spacers reorder, remove and save like signals.
- Double-click a bus (or press E) to expand it into individual bits.
- Values at the cursor are shown next to each name in that row's radix.
- Drag the edge of the name column to resize it.

**Custom expressions**: right-click in the name column > Add expression (or View > Add Expression,
Ctrl+Shift+E) to add a derived row such as `valid & ready`. The expression starts out as the selected
signals joined with `&`. Double-click an expression row (or right-click > Edit expression) to change it.
Expression rows draw, expand, show cursor values and work with edge jumps like any signal.
- Verilog-style operators: `~ ! - & | ^` (unary `& | ^` are reductions), `* + - << >>`,
  `< <= > >= == !=`, `& ^ |`, `&& ||`, `?:`; bit select `a[3]`, slice `a[7:4]` (bit 0 is the LSB), concatenation `{a, b}`.
- Constants: `42`, `8'h3c`, `4'b10x1`, `'hff`, and `'0 '1 'x 'z`, which fill to the width they're used at.
- Signal names: a unique leaf (`valid`), the full name without its range (`top.bus.valid`),
  or a quoted exact name (`"top.bus.data [3]"`). The dialog autocompletes names and accepts signals dragged from the tree or rows dragged out of the wave view.
- 4-state like Verilog: `0 & x = 0`, `1 | x = 1`, z acts as x. Any x/z in an arithmetic
  or comparison operand gives x. `+`/`-` widen by one bit to keep the carry, `*` by the sum of the widths.
- Real signals can't be used in expressions yet.

**Navigation** (single-key shortcuts work while the wave view has focus, so they don't
interfere with typing in the filter box or marker table; click the waves first)

| Action | Input |
|---|---|
| Zoom at mouse | Mouse wheel |
| Zoom in / out / fit | `+` (or `=`) / `-` / `F` |
| Zoom to a time range | Middle-button drag (or Shift+drag) across the waves (Esc cancels) |
| Pan | Drag in the waves, horizontal wheel, or the bottom scrollbar (stays within 0 and the end of the dump) |
| Scroll rows | Wheel over the names, Shift+wheel, or the right scrollbar |
| Place cursor | Click in the waves |
| Next / previous edge | Right / Left, or `>` / `<` (on selected rows, or all rows if none selected) |
| Go to time | Ctrl+G |
| Add marker at cursor | `M` (or right-click > Add marker here) |

All keyboard shortcuts can be changed in File > Settings (on macOS: Edgewise > Settings, Cmd+,).
Each action has a shortcut and an alternate; clashes are flagged, and Restore Defaults resets them.

**Markers** panel: rename or retime markers inline, see cursor-to-marker and marker-to-marker
deltas, double-click a delta to jump there. The status bar shows the delta from the nearest
marker before the cursor.

**Sessions** (`.vcdsession`, JSON): File > Save Session stores the VCD path (relative to the
session file), rows with radix and expansion, spacers, custom expressions, markers, view range, cursor and name column width.
File > Reload VCD (F5; Cmd+R on macOS) re-reads the dump after a new simulation run and keeps your layout;
expressions are re-evaluated on the new data.

## Performance

Measured on a 110 MB generated dump (7.8M value changes), Release build, Linux:

| | |
|---|---|
| Parse | 0.5-0.65 s across runs (memory-mapped, background thread with progress + cancel) |
| Stored data | 78 MB (values packed at 2 bits per bit) |
| Peak process memory | ~275 MB (includes the mapped file pages) |
| Repaint, fully zoomed out | 4.7 ms |
| Repaint, zoomed in | 1.9 ms |

Repaint times are for a 1500x800 view with all 9 signals plus every bus expanded into bits
(68 rows, about 30 of them on screen), rendered offscreen.

Drawing cost depends on pixels, not on the number of changes in view: runs of changes narrower
than a pixel or two merge into a "busy" block, and the renderer skips ahead with a galloping
search instead of visiting every change.

## Layout

```
src/VcdData.*      parser + compact storage (Signal, Data, extractBit)
src/ValueFormat.*  radix formatting and x/z classification
src/Expr.*         custom expressions: parser + 4-state evaluator producing a Signal
src/ExpressionDialog.*  add/edit expression dialog (completion, live errors)
src/SettingsDialog.*    settings window (keyboard shortcuts)
src/WaveView.*     the waveform widget (rendering, selection, drag/drop, markers, navigation)
src/SignalTree.*   scope tree + filter, drag source
src/MarkerPanel.*  marker table
src/MainWindow.*   menus, docks, async loading, sessions
tests/             Qt Test suite (parser, radix, reorder, drop, edges, expand, expressions, session round-trip)
sample/            gen_sample.py, sample.vcd, demo.vcdsession
```

## Known limits / ideas

- Change times are stored as plain uint64 (8 bytes each). For multi-GB dumps, delta-encoding
  them in blocks would roughly halve memory again.
- The whole file is parsed up front; very large dumps could load only the signals in view (GTKWave's FST format exists for this).
- Real signals are drawn as value boxes; an analog line plot would be nicer.
- Times are shown in raw timescale units (no automatic ns/us/ms scaling yet).
- No signal groups/folders, colors per signal, or search by value yet.
