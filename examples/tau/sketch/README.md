# sketch

A small editor for drawing GPU matrix-multiplication schematics - the kind of
figure that explains GEMM tiling, warp/block decomposition and
shared-memory reuse (row of A times column of B, highlighted blocks, arrows
between regions). Think of it as a mini PowerPoint whose shape set is tuned
for matmul diagrams, written in Mulang on top of `gui.imgui`.

```
bin/tau run --manifest-path examples/tau/sketch/tau.toml
```

## Shapes

| kind   | created with | editable                                        |
|--------|--------------|-------------------------------------------------|
| matrix | matrix tool  | rows, cols, label, base fill, highlight ranges  |
| arrow  | arrow tool   | ink color, endpoints, dashed                    |
| line   | line tool    | ink color, endpoints, dashed (no arrowhead)     |
| text   | text tool    | label, font size, ink                           |
| rect   | rect tool    | fill, ink, dashed                               |

Arrows, rects and matrix outlines take a *dashed* toggle (segment length
8); dashed shapes export as `dashed evenly` in MetaPost.

Matrix **highlights** are colored cell ranges (`r0-r1 × c0-c1`, palette
color); overlapping ranges draw in list order, last wins. That single
primitive covers rows, columns, blocks and single cells.

## Working

- Left panel: tool selection (click a shape tool, drag on the canvas; the
  tool falls back to *select* after each placement), snap-to-5px toggle,
  object list, document save/load (JSON) and MetaPost export.
- Canvas: drag to create or move; the selected shape shows corner handles -
  drag the bottom-right handle to resize (for matrices this re-flows the
  cells). A selected arrow puts its handles on the start and end points
  themselves, so either tip can be dragged directly (snapped like moves).
- Right inspector: exact coordinates, matrix shape, labels, colors,
  highlight editor (r0/r1/c0/c1 + color + add, one remove button per
  range), duplicate / bring to front / delete.
- The gaps between the side panels and the canvas are draggable dividers;
  the panel edges highlight and the cursor turns into a double arrow while
  resizing. A panel grows only until its edge touches the neighbouring
  panel (the canvas collapses) - never past the host window or over
  another panel - and shrinking the host window refits both panels.
- `Esc` drops the selection, `Del` removes the selected shape (unless a
  text field is editing), `e` writes `sketch.mp`.
- The MetaPost export shares the canvas geometry (y-flipped), so the figure
  compiles with `mpost sketch.mp` exactly as drawn.

The app opens with a sample figure (`C[i,j]` = row i of A × col j of B);
the *sample* button restores it, *new* clears the board.

## Headless checks

`SKETCH_FRAMES` closes after N frames, `SKETCH_SCREENSHOT` writes a PNG on
exit, `SKETCH_EXPORT` / `SKETCH_SAVE` / `SKETCH_LOAD` run the exporters on
startup, `SKETCH_BLANK` starts with an empty document.
