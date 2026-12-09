# Variable typeface editor

fixtures/glyph-A.svg is an original polygonal A with a closed outline and a counter.

The Linux desktop environment has GTK 3, Cairo and SDL2 development files. Xvfb and xdotool are installed for headless interaction tests.

## Glyph editor

`make run` builds the editor (C, GTK 3 and Cairo) and opens fixtures/glyph-A.svg. To open another SVG whose path is made of straight lines, with or without cubic curves (M, L, H, V, C and Z), or a glyph saved from the editor, run `./build/glyph-editor path/to/file` or `make run FILE=path/to/file`.

Each corner of the outline and the counter has a square handle:

- Drag a handle to move that corner; the fill follows.
- Click an edge to insert a corner there. Keep the button down to drag it straight away.
- Click a handle to select it, then press Delete or Backspace to remove it. A corner stays when deleting it would leave its contour enclosing nothing on screen: fewer than three points would be left, or the corner is the only point off a line through the rest. A curve's handles count as points, so two corners joined by a curve are enough. Only the blend on screen is checked, so a deletion made at one end of the slider can leave that contour flat in the other master. When a corner stays, the bell rings and a line at the top of the canvas says why, until the next click.
- Escape abandons the drag in progress.

Any straight edge can be made a curve, to be bent by handles of its own. The A's apex, the edge between its two top corners, is one to try it on:

- Hold Ctrl and click an edge to make it a curve. It gets two round handles, each tied by a thin line to the corner at its end of the curve. They start out on the edge, a third of the way in from each corner, so the curve is as straight as the edge was until one is pulled away. While Ctrl is held, an edge under the pointer shows where the two would go.
- Drag a round handle to bend the curve. The curve leaves each corner heading for that corner's handle, and the further off the handle is, the longer it keeps to that heading before it turns towards the other corner. It does not reach the handles.
- Dragging a corner takes its curve's handle along, so the curve still leaves it the same way.
- Click the curve to insert a corner on it, as on a straight edge. The curve keeps its shape and becomes two curves, and the new corner has a handle for each. Deleting that corner again leaves the one curve as it was.
- Hold Ctrl and click a curve to make it a straight edge again, without its handles. A curve stays a curve when its contour would enclose nothing on screen without it, as a corner stays: the bell rings and the notice says why.
- Hold Ctrl and click a corner that has round handles to drop them, which leaves a plain corner. A curve that ends there stays a curve, bent only by the handle at its other end, and a curve with no handle left at either end becomes a straight edge again. The handles stay when the corner's contour would enclose nothing on screen without them: the bell rings and the notice says why. The only way to give a plain corner its handles back is to make its curve straight and then a curve again, which starts both handles afresh.
- A round handle cannot be deleted, because a curve needs both: the bell rings and the notice says so. Deleting a corner at the end of a curve leaves the curve and its handles, and the curve then runs to the next corner along instead.
- Escape abandons a handle's drag like a corner's, and puts back a handle that a dragged corner took along.

The slider under the canvas sets the weight, blending between a light master at one end and a heavy master at the other, and the glyph redraws as it moves. With the slider focused, the arrow keys, Home and End move it too. Holding Shift while dragging the knob moves it more slowly, for fine adjustment. The number after the slider is the weight, from 0.00 at the light master to 1.00 at the heavy one, and it follows the slider as it is dragged. The number shows two decimals of a weight that is kept, and saved, as finely as the knob is placed. Only a knob left where the number would read 0.00 or 1.00 is taken to that end, so that a knob that reads as a master is exactly on it, not a little short. To go straight to a weight, click the number, type one over it, such as 0.35, and press Enter; a weight beyond either end goes to that end, and any other is kept exactly as typed, so 0.997 reads 1.00 and is still a little short of the heavy master. Escape, or a click on the canvas or the slider, gives up what was typed.

Above the canvas, a preview strip sets a short string in the current blend, large enough to judge the letterform by: the glyph four times, AAAA for the A, each as wide as the SVG's view box. It redraws with every change to the slider or a corner.

To judge the glyph's spacing over a word, type one in the Preview box over the strip. The editor has one glyph, so the strip sets it once for every letter typed, whichever letter it is: HELLO is the glyph five times. A space leaves a gap a third as wide as the glyph. A line too long to fit across the strip is set smaller, so that all of it shows; a wider window gives it more room. The strip follows as the text is typed. Emptying the box, or leaving only spaces in it, keeps the last word typed in the strip until a new one is typed. That word is the text as it stood the last time something was added to it, so a word taken back a letter at a time comes back whole when the last letter goes. The glyph four times is only what the strip starts with.

Enter or Escape in the box, or a click on the canvas or the slider, hands the keyboard back, so that Delete is about corners again. The word in the strip is saved with the glyph: opening the saved file brings it back, in the strip and in the box. A different word is a change to save, like a move of the slider.

The Masters button at the end of the slider's row turns on thin grey outlines of the two masters on the canvas: the light one usually inside the fill and the heavy one outside it. They stay put as the slider moves and follow the edits that change their master. At an end of the slider the glyph is that master, so only the other one's outline shows. The button starts off each time the editor opens.

Opening an SVG starts a new glyph: its outline is the light master, and the slider starts there. The heavy master is derived from it by moving its edges outwards by 30% of the average stroke thickness, keeping its height. A curve's handles move out with the edges.

Edits are made to the blend on screen and carried back to the masters:

- At either end of the slider a drag changes that master only. In between, both masters move, the nearer one more, by the least that puts the corner or the curve's handle where it is dropped.
- Inserting or deleting a corner, and making an edge a curve or straight again, does so in both masters, so they always have the same corners and curves.

Ctrl+S saves the glyph as one file holding both masters, the slider position and the preview's word. The first time, it asks where, offering `glyph-A.glyph` beside `glyph-A.svg`; after that it writes the same file without asking. Opening that file in the editor brings both masters, the slider and the word back. The SVG is never written to.

Nothing is saved until Ctrl+S. A dot at the start of the window title marks unsaved changes, and closing the window with unsaved changes asks whether to save them.

The saved file is plain text: the view box, the fill rule, the weight from 0 to 1, each master as SVG path data and, once one has been typed, the preview's word. A file saved before the word was kept has none, and opens with the glyph four times. A weight opens exactly as it is written there.

To take the letters into another program, press Ctrl+E or the Export SVG button at the end of the Preview box's row. It writes the line in the preview strip as an SVG, at the weight on screen: the glyph once for every letter of the word, HELLO as five, or four times while no word has been typed. Each time it asks where, offering a name made of the glyph's and the weight, such as `glyph-A-0.35.svg`, beside the glyph the first time and after that wherever the last export went. Another name can be typed over the one offered, and `.svg` is added to one typed without it. A glyph started from an export, whose name ends in that export's weight, is offered its name with the new weight in place of the old.

- Every letter is a `<path>` of its own, filled black, so one can be picked out of the line where a single letter is wanted. Curves stay curves.
- The letters keep the strip's spacing, in the glyph's own units: each a view box's width after the last, and a third of that for a space.
- The SVG's view box is the line's, as wide as its letters and spaces and as tall as the glyph's, and its size is one pixel to the unit. Where a letter has been drawn out past its view box, the SVG's grows to hold it.
- An export is not a save. It leaves the masters and the title's dot as they are, and it will not write over the saved glyph or the SVG the glyph was started from: the chooser says so and stays up for another name.

The export is for handing on, and holds the letters' outlines and nothing else: nothing of the word, the weight or the masters. Opened in the editor it is an SVG like any other, its first letter the outline a new glyph starts from. The glyph itself, to come back to, is what Ctrl+S saves.

`make test` runs the outline, blend and export tests and a headless test that drags, inserts and deletes corners, makes the apex a curve and bends it by its handles, moves the slider, watches the preview strip, types a word into it, exports its letters, and saves and reopens a glyph in the real window under Xvfb. The headless test works on copies of the fixture in a temporary folder.
