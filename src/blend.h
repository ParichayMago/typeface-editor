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
} Blend;

/* Starts from one outline: it is the light master, and the heavy master is
 * derived from it by moving its edges outwards. The weight starts at 0. */
Blend *blend_new(const Glyph *light);
void blend_free(Blend *blend);

/* The whole blend as the text of a document (both masters, the view box,
 * the fill rule and the weight), and a blend rebuilt from such text. The
 * outlines and the weight read back exactly. */
char *blend_serialize(const Blend *blend);
Blend *blend_parse(const char *text, GError **error);

void blend_set_weight(Blend *blend, double weight);

/* Moves a point of the instance to target, changing the masters as little
 * as that takes: at either end of the weight range only that master moves,
 * and in between each takes a share that grows as the weight nears it. */
void blend_move_point(Blend *blend, gsize index, GlyphPoint target);

/* Puts a point back where it was in each master. */
void blend_restore_point(Blend *blend, gsize index, GlyphPoint light, GlyphPoint heavy);

/* Splits an edge a fraction t of the way along it, in both masters, and
 * returns the new point's index. */
gsize blend_insert_point(Blend *blend, gsize edge, double t);

/* Removes a point from both masters; see glyph_delete_point. */
gboolean blend_delete_point(Blend *blend, gsize index);

#endif
