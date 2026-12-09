#ifndef BLEND_H
#define BLEND_H

#include "glyph.h"

/* A light and a heavy master with matching outlines, and the outline blended
 * between them at the current weight. The instance is the outline to draw
 * and pick from; the functions below carry edits to it back into the masters
 * and keep all three with the same contours and point order. */
typedef struct {
    Glyph *light;
    Glyph *heavy;
    Glyph *instance;
    double weight; /* 0 is the light master, 1 the heavy one */
    char *preview; /* the word the editor's preview strip is showing, or NULL */
} Blend;

/* Starts from one outline: it is the light master, and the heavy master is
 * derived from it by moving its edges outwards. The weight starts at 0. */
Blend *blend_new(const Glyph *light);
void blend_free(Blend *blend);

/* The whole blend as the text of a document (both masters, the view box,
 * the fill rule, the weight and the preview's word), and a blend rebuilt
 * from such text. The outlines, the weight and the word read back exactly.
 * A document without a word, as all were once, reads back with none. */
char *blend_serialize(const Blend *blend);
Blend *blend_parse(const char *text, GError **error);

void blend_set_weight(Blend *blend, double weight);

/* Keeps a copy of the word the preview strip is showing, which has no part
 * in the blend, so that it is saved and read back with it. NULL or an empty
 * word is no word. */
void blend_set_preview(Blend *blend, const char *word);

/* Moves a point of the instance to target, changing the masters as little
 * as that takes: at either end of the weight range only that master moves,
 * and in between each takes a share that grows as the weight nears it. A
 * corner takes the control points beside it along; a control point moves
 * alone. */
void blend_move_point(Blend *blend, gsize index, GlyphPoint target);

/* Puts both masters back as they were when copies of them were taken, which
 * undoes every move and insertion since. The copies become the blend's. */
void blend_restore_masters(Blend *blend, Glyph *light, Glyph *heavy);

/* Splits an edge at t, in both masters, and returns the new corner's index;
 * see glyph_insert_point. */
gsize blend_insert_point(Blend *blend, gsize edge, double t);

/* Makes a straight edge a curve in both masters; see glyph_make_curve. */
void blend_make_curve(Blend *blend, gsize edge);

/* What the instance needs a curve to be a curve for; see
 * glyph_need_for_curve. As with its points, the masters are not asked. */
GlyphNeed blend_need_for_curve(const Blend *blend, gsize edge);

/* Makes a curve a straight edge in both masters. When the instance needs
 * the curve, nothing changes and the result is FALSE. */
gboolean blend_make_straight(Blend *blend, gsize edge);

/* What the instance needs a corner's control points for; see
 * glyph_need_for_controls. The masters are not asked. */
GlyphNeed blend_need_for_controls(const Blend *blend, gsize corner);

/* Makes a corner plain in both masters by dropping its control points; see
 * glyph_make_plain. A curve left with neither of its control points in
 * either master becomes a straight edge, which moves the points after it
 * down by two. When the instance needs the control points, nothing changes
 * and the result is FALSE. */
gboolean blend_make_plain(Blend *blend, gsize corner);

/* What the instance needs a point for; see glyph_need_for_point. The
 * masters are not asked: a contour that can spare a point at the current
 * weight may be left flat without it in a master away from that weight. */
GlyphNeed blend_need_for_point(const Blend *blend, gsize index);

/* Removes a corner from both masters; see glyph_remove_point. When the
 * instance needs the point, nothing changes and the result is FALSE. */
gboolean blend_delete_point(Blend *blend, gsize index);

#endif
