# Variable typeface editor

fixtures/glyph-A.svg is an original polygonal A with a closed outline and a counter.

The Linux desktop environment has GTK 3, Cairo and SDL2 development files. Xvfb and xdotool are installed for headless interaction tests.

## Glyph editor

`make run` builds the editor (C, GTK 3 and Cairo) and opens fixtures/glyph-A.svg. To open another polygonal SVG, or a glyph saved from the editor, run `./build/glyph-editor path/to/file` or `make run FILE=path/to/file`.

Each corner of the outline and the counter has a square handle:

- Drag a handle to move that corner; the fill follows.
- Click an edge to insert a corner there. Keep the button down to drag it straight away.
- Click a handle to select it, then press Delete or Backspace to remove it. A corner stays when deleting it would leave its contour enclosing nothing on screen: the contour is down to three corners, or the corner is the only one off a line through the rest. Only the blend on screen is checked, so a deletion made at one end of the slider can leave that contour flat in the other master. When a corner stays, the bell rings and a line at the top of the canvas says why, until the next click.
- Escape abandons the drag in progress.

The slider under the canvas sets the weight, blending between a light master at one end and a heavy master at the other, and the glyph redraws as it moves. With the slider focused, the arrow keys, Home and End move it too. Holding Shift while dragging the knob moves it more slowly, for fine adjustment. The number after the slider is the weight, from 0.00 at the light master to 1.00 at the heavy one, and it follows the slider as it is dragged. The number shows two decimals of a weight that is kept, and saved, as finely as the knob is placed. Only a knob left where the number would read 0.00 or 1.00 is taken to that end, so that a knob that reads as a master is exactly on it, not a little short. To go straight to a weight, click the number, type one over it, such as 0.35, and press Enter; a weight beyond either end goes to that end, and any other is kept exactly as typed, so 0.997 reads 1.00 and is still a little short of the heavy master. Escape, or a click on the canvas or the slider, gives up what was typed.

Between the canvas and the slider, a preview strip sets a short string in the current blend: the glyph four times, AAAA for the A, each as wide as the SVG's view box. It redraws with every change to the slider or a corner.

The Masters button at the end of the slider's row turns on thin grey outlines of the two masters on the canvas: the light one usually inside the fill and the heavy one outside it. They stay put as the slider moves and follow the edits that change their master. At an end of the slider the glyph is that master, so only the other one's outline shows. The button starts off each time the editor opens.

Opening an SVG starts a new glyph: its outline is the light master, and the slider starts there. The heavy master is derived from it by moving its edges outwards by 30% of the average stroke thickness, keeping its height.

Edits are made to the blend on screen and carried back to the masters:

- At either end of the slider a drag changes that master only. In between, both masters move, the nearer one more, by the least that puts the corner where it is dropped.
- Inserting or deleting a corner does so in both masters, so they always have the same corners.

Ctrl+S saves the glyph as one file holding both masters and the slider position. The first time, it asks where, offering `glyph-A.glyph` beside `glyph-A.svg`; after that it writes the same file without asking. Opening that file in the editor brings both masters and the slider back. The SVG is never written to.

Nothing is saved until Ctrl+S. A dot at the start of the window title marks unsaved changes, and closing the window with unsaved changes asks whether to save them.

The saved file is plain text: the view box, the fill rule, the weight from 0 to 1, and each master as SVG path data. A weight opens exactly as it is written there.

`make test` runs the outline and blend tests and a headless test that drags, inserts and deletes corners, moves the slider, watches the preview strip, and saves and reopens a glyph in the real window under Xvfb. The headless test works on copies of the fixture in a temporary folder.
