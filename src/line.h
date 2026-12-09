#ifndef LINE_H
#define LINE_H

#include "blend.h"

/* The line of letters the editor's preview strip sets in a blend, and that
 * line as an SVG for other programs to open. The editor has the one glyph,
 * so the line sets it once for every letter of its text, whichever letter
 * it is, each as wide as the glyph's view box. */

/* What the line sets until a word is typed: the glyph four times. */
#define LINE_UNTYPED "AAAA"

/* A space in the text, as a share of the glyph's width. */
#define LINE_SPACE (1.0 / 3)

/* The text a blend's line is set from: its preview word, or LINE_UNTYPED
 * while it has none. */
const char *line_text(const Blend *blend);

/* Whether the line sets the glyph for a character of its text. Marks that
 * only join onto a letter set nothing more. */
gboolean line_sets_glyph(gunichar c);

/* How far a character of the text moves along the line, in widths of the
 * glyph. */
double line_advance(gunichar c);

/* Whether text would put any glyph in the line. */
gboolean line_sets_any(const char *text);

/* The line as the text of an SVG document, at the blend's current weight: a
 * <path> for every letter, in the order they are set, each filled on its
 * own as the strip fills them. The coordinates are the glyph's own, with
 * each letter moved along by the letters and spaces before it, so a letter
 * with none before it is the blend's instance exactly as glyph_path_data
 * writes it.
 *
 * The view box is the line's: as wide as its letters and spaces, and as
 * tall as the glyph's. Where a letter reaches past that, the view box grows
 * to hold it, so that nothing is cut off.
 *
 * The paths are all there is in it. It is for handing on, and says nothing
 * of the word, the weight or the masters the letters were made from.
 *
 * NULL when the text sets no glyph, which leaves nothing to export. */
char *line_svg(const Blend *blend);

#endif
