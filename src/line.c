#include "line.h"

#include <math.h>

const char *line_text(const Blend *blend)
{
    return blend->preview != NULL ? blend->preview : LINE_UNTYPED;
}

gboolean line_sets_glyph(gunichar c)
{
    return g_unichar_isgraph(c) && !g_unichar_ismark(c);
}

double line_advance(gunichar c)
{
    return line_sets_glyph(c) ? 1.0 : g_unichar_isspace(c) ? LINE_SPACE : 0.0;
}

gboolean line_sets_any(const char *text)
{
    for (const char *p = text; *p != '\0'; p = g_utf8_next_char(p)) {
        if (line_sets_glyph(g_utf8_get_char(p)))
            return TRUE;
    }
    return FALSE;
}

typedef struct {
    double x0, y0, x1, y1;
} Box;

static void box_add(Box *box, double x, double y)
{
    box->x0 = MIN(box->x0, x);
    box->x1 = MAX(box->x1, x);
    box->y0 = MIN(box->y0, y);
    box->y1 = MAX(box->y1, y);
}

/* One coordinate of a cubic curve at t. */
static double cubic_at(double p0, double p1, double p2, double p3, double t)
{
    double s = 1 - t;
    return s * s * s * p0 + 3 * s * s * t * p1 + 3 * s * t * t * p2 + t * t * t * p3;
}

/* Where between its ends one coordinate of a cubic curve turns back: the
 * roots of its derivative. Returns how many there are, none to two. */
static int cubic_turns(double p0, double p1, double p2, double p3, double turns[2])
{
    /* A third of the derivative is a t^2 + b t + c. */
    double a = p3 - p0 + 3 * (p1 - p2);
    double b = 2 * (p0 - 2 * p1 + p2);
    double c = p1 - p0;
    double discriminant = b * b - 4 * a * c;
    if (discriminant < 0)
        return 0;

    /* Dividing by q instead of by a for one of the roots loses no digits
     * when a is small, and still gives the one root when a is nothing. */
    double q = -0.5 * (b + copysign(sqrt(discriminant), b));
    double roots[2];
    int n_roots = 0, n = 0;
    if (a != 0)
        roots[n_roots++] = q / a;
    if (q != 0)
        roots[n_roots++] = c / q;
    for (int k = 0; k < n_roots; k++) {
        if (roots[k] > 0 && roots[k] < 1)
            turns[n++] = roots[k];
    }
    return n;
}

/* The box around what an outline fills: around its edges, and not around
 * the control points its curves stop short of. */
static Box outline_box(const Glyph *g)
{
    Box box = {G_MAXDOUBLE, G_MAXDOUBLE, -G_MAXDOUBLE, -G_MAXDOUBLE};
    for (gsize c = 0; c < g->n_contours; c++) {
        gsize start = g->contour_starts[c], end = glyph_contour_end(g, c);
        for (gsize i = start; i < end; i++) {
            GlyphPoint from = g->points[i];
            box_add(&box, from.x, from.y);
            if (i + 1 >= end || !g->control[i + 1])
                continue;

            /* A curve leaves this corner: its two control points, and the
             * corner it ends at, which for the closing edge is the first. */
            GlyphPoint first = g->points[i + 1], second = g->points[i + 2];
            GlyphPoint to = g->points[i + 3 < end ? i + 3 : start];
            double turns[2];
            int n = cubic_turns(from.x, first.x, second.x, to.x, turns);
            for (int k = 0; k < n; k++)
                box_add(&box, cubic_at(from.x, first.x, second.x, to.x, turns[k]), from.y);
            n = cubic_turns(from.y, first.y, second.y, to.y, turns);
            for (int k = 0; k < n; k++)
                box_add(&box, from.x, cubic_at(from.y, first.y, second.y, to.y, turns[k]));
            i += 2;
        }
    }
    return box;
}

static void append_attribute(GString *out, const char *name, double value)
{
    char number[G_ASCII_DTOSTR_BUF_SIZE];
    glyph_format_number(number, sizeof number, value);
    g_string_append_printf(out, " %s=\"%s\"", name, number);
}

/* Where along the line each of its letters is set: how far the glyph is
 * moved, in its own units. length receives how long the whole line is. */
static GArray *letter_offsets(const Blend *blend, double *length)
{
    GArray *offsets = g_array_new(FALSE, FALSE, sizeof(double));
    double x = 0;
    for (const char *p = line_text(blend); *p != '\0'; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (line_sets_glyph(c))
            g_array_append_val(offsets, x);
        x += line_advance(c) * blend->instance->view_w;
    }
    *length = x;
    return offsets;
}

char *line_svg(const Blend *blend)
{
    const Glyph *g = blend->instance;
    double length;
    GArray *offsets = letter_offsets(blend, &length);
    if (offsets->len == 0) {
        g_array_free(offsets, TRUE);
        return NULL;
    }
    double first = g_array_index(offsets, double, 0);
    double last = g_array_index(offsets, double, offsets->len - 1);

    Box ink = outline_box(g);
    double x0 = MIN(g->view_x, ink.x0 + first), x1 = MAX(g->view_x + length, ink.x1 + last);
    double y0 = MIN(g->view_y, ink.y0), y1 = MAX(g->view_y + g->view_h, ink.y1);

    GString *out = g_string_new("<svg xmlns=\"http://www.w3.org/2000/svg\"");
    char number[G_ASCII_DTOSTR_BUF_SIZE];
    const double view_box[] = {x0, y0, x1 - x0, y1 - y0};
    for (gsize k = 0; k < G_N_ELEMENTS(view_box); k++) {
        glyph_format_number(number, sizeof number, view_box[k]);
        g_string_append_printf(out, k == 0 ? " viewBox=\"%s" : " %s", number);
    }
    g_string_append_c(out, '"');
    /* A size, for the programs that would otherwise make one up: a unit of
     * the glyph to a pixel. */
    append_attribute(out, "width", x1 - x0);
    append_attribute(out, "height", y1 - y0);
    g_string_append(out, ">\n");

    /* Each letter is the instance moved along the line. */
    Glyph *letter = glyph_copy(g);
    for (guint k = 0; k < offsets->len; k++) {
        for (gsize i = 0; i < g->n_points; i++)
            letter->points[i].x = g->points[i].x + g_array_index(offsets, double, k);
        char *data = glyph_path_data(letter);
        g_string_append_printf(out, "  <path fill-rule=\"%s\" d=\"%s\"/>\n",
                               g->even_odd ? "evenodd" : "nonzero", data);
        g_free(data);
    }
    glyph_free(letter);
    g_array_free(offsets, TRUE);

    g_string_append(out, "</svg>\n");
    return g_string_free(out, FALSE);
}
