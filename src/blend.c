#include "blend.h"

#include <math.h>
#include <string.h>

/* How far the heavy master's edges sit from the light master's, as a
 * fraction of the light master's mean stroke thickness. A stroke gains this
 * on both sides, so 0.3 makes the heavy strokes about 60% thicker. */
#define WEIGHT_STEP 0.3

/* Longest reach of a corner, in edge offsets, before it is cut short. */
#define MITER_LIMIT 4.0

static gsize contour_next(const Glyph *g, gsize contour, gsize i)
{
    return i + 1 < glyph_contour_end(g, contour) ? i + 1 : g->contour_starts[contour];
}

static gsize contour_prev(const Glyph *g, gsize contour, gsize i)
{
    return i > g->contour_starts[contour] ? i - 1 : glyph_contour_end(g, contour) - 1;
}

static gboolean filled_at(const Glyph *g, double x, double y)
{
    int crossings = 0, winding = 0;
    for (gsize c = 0; c < g->n_contours; c++) {
        for (gsize i = g->contour_starts[c]; i < glyph_contour_end(g, c); i++) {
            GlyphPoint a = g->points[i];
            GlyphPoint b = g->points[contour_next(g, c, i)];
            if ((a.y <= y) == (b.y <= y))
                continue;
            if (a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x) > x) {
                crossings++;
                winding += b.y > a.y ? 1 : -1;
            }
        }
    }
    return g->even_odd ? crossings % 2 != 0 : winding != 0;
}

/* Which side of a contour is filled, found by testing either side of its
 * longest edge. Returns 1 when the fill is to the left of the direction of
 * travel, -1 when to the right, and 0 when the contour does not separate
 * filled from empty there. */
static int contour_fill_side(const Glyph *g, gsize contour, double probe)
{
    gsize longest = g->contour_starts[contour];
    double longest_length = -1;
    for (gsize i = g->contour_starts[contour]; i < glyph_contour_end(g, contour); i++) {
        GlyphPoint a = g->points[i];
        GlyphPoint b = g->points[contour_next(g, contour, i)];
        double length = hypot(b.x - a.x, b.y - a.y);
        if (length > longest_length) {
            longest_length = length;
            longest = i;
        }
    }
    if (longest_length <= 0)
        return 0;

    GlyphPoint a = g->points[longest];
    GlyphPoint b = g->points[contour_next(g, contour, longest)];
    double left_x = -(b.y - a.y) / longest_length * probe;
    double left_y = (b.x - a.x) / longest_length * probe;
    double mid_x = (a.x + b.x) / 2, mid_y = (a.y + b.y) / 2;
    gboolean left = filled_at(g, mid_x + left_x, mid_y + left_y);
    gboolean right = filled_at(g, mid_x - left_x, mid_y - left_y);
    return left == right ? 0 : left ? 1 : -1;
}

static double contour_signed_area(const Glyph *g, gsize contour)
{
    double twice = 0;
    for (gsize i = g->contour_starts[contour]; i < glyph_contour_end(g, contour); i++) {
        GlyphPoint a = g->points[i];
        GlyphPoint b = g->points[contour_next(g, contour, i)];
        twice += a.x * b.y - b.x * a.y;
    }
    return twice / 2;
}

/* Unit vector along the edge that leaves (step = next) or reaches
 * (step = prev) point i, skipping neighbours that coincide with it. */
static gboolean edge_direction(const Glyph *g, gsize contour, gsize i,
                               gsize (*step)(const Glyph *, gsize, gsize), double sign,
                               double *dx, double *dy)
{
    GlyphPoint p = g->points[i];
    for (gsize j = step(g, contour, i); j != i; j = step(g, contour, j)) {
        double x = (g->points[j].x - p.x) * sign, y = (g->points[j].y - p.y) * sign;
        double length = hypot(x, y);
        if (length > 0) {
            *dx = x / length;
            *dy = y / length;
            return TRUE;
        }
    }
    return FALSE;
}

/* For each point, the step that takes the outline to its heavy master.
 * Every edge moves away from the fill by a fraction of the mean stroke
 * thickness, then the result is squeezed back to the outline's height, so
 * that the masters differ in stroke weight and width but stand on the same
 * lines.
 *
 * A curve is taken for the three lines through its control points, here and
 * in what this is worked out from: a curve whose control points move out
 * with those lines moves out with them, near enough to start a master from. */
static void weight_delta(const Glyph *g, GlyphPoint *delta)
{
    double x0 = G_MAXDOUBLE, x1 = -G_MAXDOUBLE, y0 = G_MAXDOUBLE, y1 = -G_MAXDOUBLE;
    for (gsize i = 0; i < g->n_points; i++) {
        delta[i] = (GlyphPoint){0, 0};
        x0 = MIN(x0, g->points[i].x);
        x1 = MAX(x1, g->points[i].x);
        y0 = MIN(y0, g->points[i].y);
        y1 = MAX(y1, g->points[i].y);
    }

    int *fill_side = g_new(int, g->n_contours);
    double area = 0, perimeter = 0;
    for (gsize c = 0; c < g->n_contours; c++) {
        fill_side[c] = contour_fill_side(g, c, hypot(x1 - x0, y1 - y0) * 1e-4);
        /* A contour with the fill on its inside adds area; a hole removes it. */
        double signed_area = contour_signed_area(g, c);
        gboolean inside_is_left = signed_area > 0;
        if (fill_side[c] != 0)
            area += (fill_side[c] > 0) == inside_is_left ? fabs(signed_area) : -fabs(signed_area);
        for (gsize i = g->contour_starts[c]; i < glyph_contour_end(g, c); i++) {
            GlyphPoint a = g->points[i];
            GlyphPoint b = g->points[contour_next(g, c, i)];
            perimeter += hypot(b.x - a.x, b.y - a.y);
        }
    }

    /* A stroke's area is about its length times its thickness, and its
     * outline runs along both sides of it. */
    double offset = area > 0 ? WEIGHT_STEP * 2 * area / perimeter : 0;

    double heavy_y0 = G_MAXDOUBLE, heavy_y1 = -G_MAXDOUBLE;
    for (gsize c = 0; c < g->n_contours; c++) {
        for (gsize i = g->contour_starts[c]; i < glyph_contour_end(g, c); i++) {
            double in_x, in_y, out_x, out_y;
            if (fill_side[c] != 0 && offset > 0 &&
                edge_direction(g, c, i, contour_prev, -1, &in_x, &in_y) &&
                edge_direction(g, c, i, contour_next, 1, &out_x, &out_y)) {
                /* Normals of the two edges at this corner, pointing away from the fill. */
                double away = -fill_side[c];
                double n1x = -in_y * away, n1y = in_x * away;
                double n2x = -out_y * away, n2y = out_x * away;
                /* The corner goes where the two moved edges meet again. */
                double sum_x = n1x + n2x, sum_y = n1y + n2y;
                double spread = 1 + n1x * n2x + n1y * n2y;
                double sum_length = hypot(sum_x, sum_y);
                if (spread >= 2 / (MITER_LIMIT * MITER_LIMIT)) {
                    delta[i].x = offset * sum_x / spread;
                    delta[i].y = offset * sum_y / spread;
                } else if (sum_length > 1e-9) {
                    delta[i].x = offset * MITER_LIMIT * sum_x / sum_length;
                    delta[i].y = offset * MITER_LIMIT * sum_y / sum_length;
                }
            }
            heavy_y0 = MIN(heavy_y0, g->points[i].y + delta[i].y);
            heavy_y1 = MAX(heavy_y1, g->points[i].y + delta[i].y);
        }
    }
    g_free(fill_side);

    if (heavy_y1 > heavy_y0 && y1 > y0) {
        double squeeze = (y1 - y0) / (heavy_y1 - heavy_y0);
        for (gsize i = 0; i < g->n_points; i++) {
            double heavy_y = g->points[i].y + delta[i].y;
            delta[i].y = y0 + (heavy_y - heavy_y0) * squeeze - g->points[i].y;
        }
    }
}

static void update_instance(Blend *blend)
{
    double t = blend->weight;
    for (gsize i = 0; i < blend->instance->n_points; i++) {
        GlyphPoint light = blend->light->points[i], heavy = blend->heavy->points[i];
        blend->instance->points[i].x = (1 - t) * light.x + t * heavy.x;
        blend->instance->points[i].y = (1 - t) * light.y + t * heavy.y;
    }
}

Blend *blend_new(const Glyph *light)
{
    Blend *blend = g_new0(Blend, 1);
    blend->light = glyph_copy(light);
    blend->heavy = glyph_copy(light);
    blend->instance = glyph_copy(light);
    blend->weight = 0;

    GlyphPoint *delta = g_new(GlyphPoint, light->n_points);
    weight_delta(light, delta);
    for (gsize i = 0; i < light->n_points; i++) {
        blend->heavy->points[i].x += delta[i].x;
        blend->heavy->points[i].y += delta[i].y;
    }
    g_free(delta);

    update_instance(blend);
    return blend;
}

#define DOCUMENT_GROUP "glyph"

char *blend_serialize(const Blend *blend)
{
    const Glyph *g = blend->light;
    GKeyFile *file = g_key_file_new();
    char number[G_ASCII_DTOSTR_BUF_SIZE];

    GString *view_box = g_string_new(NULL);
    const double box[] = {g->view_x, g->view_y, g->view_w, g->view_h};
    for (gsize k = 0; k < G_N_ELEMENTS(box); k++) {
        glyph_format_number(number, sizeof number, box[k]);
        g_string_append_printf(view_box, k == 0 ? "%s" : " %s", number);
    }
    g_key_file_set_string(file, DOCUMENT_GROUP, "viewbox", view_box->str);
    g_string_free(view_box, TRUE);
    g_key_file_set_string(file, DOCUMENT_GROUP, "fill-rule", g->even_odd ? "evenodd" : "nonzero");

    glyph_format_number(number, sizeof number, blend->weight);
    g_key_file_set_string(file, DOCUMENT_GROUP, "weight", number);

    char *light = glyph_path_data(blend->light);
    char *heavy = glyph_path_data(blend->heavy);
    g_key_file_set_string(file, DOCUMENT_GROUP, "light", light);
    g_key_file_set_string(file, DOCUMENT_GROUP, "heavy", heavy);
    g_free(light);
    g_free(heavy);
    if (blend->preview != NULL)
        g_key_file_set_string(file, DOCUMENT_GROUP, "preview", blend->preview);

    g_key_file_set_comment(file, NULL, NULL,
                           " A glyph-editor document: the light and heavy masters of one glyph\n"
                           " as SVG path data, where the weight slider was left and, once one\n"
                           " has been typed, the word in the preview strip.",
                           NULL);
    char *text = g_key_file_to_data(file, NULL, NULL);
    g_key_file_free(file);
    return text;
}

static gboolean read_view_box(GKeyFile *file, Glyph *glyph, GError **error)
{
    char *text = g_key_file_get_string(file, DOCUMENT_GROUP, "viewbox", error);
    if (text == NULL)
        return FALSE;

    double box[4];
    const char *p = text;
    gboolean ok = TRUE;
    for (int k = 0; ok && k < 4; k++) {
        char *end;
        box[k] = g_ascii_strtod(p, &end);
        ok = end != p && isfinite(box[k]);
        p = end;
    }
    while (ok && g_ascii_isspace(*p))
        p++;
    ok = ok && *p == '\0' && box[2] > 0 && box[3] > 0;
    if (ok) {
        glyph->view_x = box[0];
        glyph->view_y = box[1];
        glyph->view_w = box[2];
        glyph->view_h = box[3];
    } else {
        g_set_error(error, GLYPH_ERROR, 0, "viewbox \"%s\" is not four numbers with a positive size",
                    text);
    }
    g_free(text);
    return ok;
}

static gboolean read_fill_rule(GKeyFile *file, Glyph *glyph, GError **error)
{
    char *text = g_key_file_get_string(file, DOCUMENT_GROUP, "fill-rule", error);
    if (text == NULL)
        return FALSE;

    gboolean ok = strcmp(text, "evenodd") == 0 || strcmp(text, "nonzero") == 0;
    if (ok)
        glyph->even_odd = strcmp(text, "evenodd") == 0;
    else
        g_set_error(error, GLYPH_ERROR, 0, "fill-rule \"%s\" is neither evenodd nor nonzero", text);
    g_free(text);
    return ok;
}

static gboolean read_weight(GKeyFile *file, Blend *blend, GError **error)
{
    GError *read_error = NULL;
    blend->weight = g_key_file_get_double(file, DOCUMENT_GROUP, "weight", &read_error);
    if (read_error != NULL) {
        g_propagate_error(error, read_error);
        return FALSE;
    }
    if (!(blend->weight >= 0 && blend->weight <= 1)) {
        g_set_error(error, GLYPH_ERROR, 0, "weight %g is not between 0 and 1", blend->weight);
        return FALSE;
    }
    return TRUE;
}

static gboolean read_master(GKeyFile *file, const char *key, Glyph *master, GError **error)
{
    char *path_data = g_key_file_get_string(file, DOCUMENT_GROUP, key, error);
    if (path_data == NULL)
        return FALSE;
    gboolean ok = glyph_set_path_data(master, path_data, error);
    if (!ok)
        g_prefix_error(error, "%s master: ", key);
    g_free(path_data);
    return ok;
}

Blend *blend_parse(const char *text, GError **error)
{
    Blend *blend = g_new0(Blend, 1);
    blend->light = g_new0(Glyph, 1);

    GKeyFile *file = g_key_file_new();
    gboolean ok = g_key_file_load_from_data(file, text, (gsize)-1, G_KEY_FILE_NONE, error) &&
                  read_view_box(file, blend->light, error) &&
                  read_fill_rule(file, blend->light, error) &&
                  read_weight(file, blend, error) &&
                  read_master(file, "light", blend->light, error);
    if (ok) {
        blend->heavy = glyph_copy(blend->light);
        ok = read_master(file, "heavy", blend->heavy, error);
    }
    if (ok) {
        /* The word is only something to look at: a document with none, or
         * with one that cannot be read, still opens. */
        char *word = g_key_file_get_string(file, DOCUMENT_GROUP, "preview", NULL);
        blend_set_preview(blend, word);
        g_free(word);
    }
    g_key_file_free(file);

    if (ok) {
        const Glyph *l = blend->light, *h = blend->heavy;
        gboolean matched = l->n_points == h->n_points && l->n_contours == h->n_contours;
        for (gsize c = 0; matched && c < l->n_contours; c++)
            matched = l->contour_starts[c] == h->contour_starts[c];
        for (gsize i = 0; matched && i < l->n_points; i++)
            matched = l->control[i] == h->control[i];
        if (!matched) {
            g_set_error_literal(error, GLYPH_ERROR, 0,
                                "the light and heavy masters do not have the same contours, points and curves");
            ok = FALSE;
        }
    }
    if (!ok) {
        blend_free(blend);
        return NULL;
    }

    blend->instance = glyph_copy(blend->light);
    update_instance(blend);
    return blend;
}

void blend_free(Blend *blend)
{
    if (blend == NULL)
        return;
    glyph_free(blend->light);
    glyph_free(blend->heavy);
    glyph_free(blend->instance);
    g_free(blend->preview);
    g_free(blend);
}

void blend_set_preview(Blend *blend, const char *word)
{
    char *copy = word != NULL && *word != '\0' ? g_strdup(word) : NULL;
    g_free(blend->preview);
    blend->preview = copy;
}

void blend_set_weight(Blend *blend, double weight)
{
    blend->weight = CLAMP(weight, 0.0, 1.0);
    update_instance(blend);
}

void blend_move_point(Blend *blend, gsize index, GlyphPoint target)
{
    /* The instance moves by (1 - t) * light's move + t * heavy's move. Of
     * all the pairs of moves that add up to the one asked for, this is the
     * smallest. */
    double t = blend->weight;
    double norm = (1 - t) * (1 - t) + t * t;
    double dx = target.x - blend->instance->points[index].x;
    double dy = target.y - blend->instance->points[index].y;

    /* A corner takes the control points beside it along, by as much. */
    gsize moved[3] = {index};
    gsize n_moved = 1;
    if (!blend->instance->control[index])
        n_moved += glyph_corner_controls(blend->instance, index, &moved[1]);

    GlyphPoint from = blend->instance->points[index];
    for (gsize k = 0; k < n_moved; k++) {
        gsize i = moved[k];
        blend->light->points[i].x += dx * (1 - t) / norm;
        blend->light->points[i].y += dy * (1 - t) / norm;
        blend->heavy->points[i].x += dx * t / norm;
        blend->heavy->points[i].y += dy * t / norm;
        /* As far from the target as it was from the point, so that a
         * control point dropped on its corner is on it still. */
        blend->instance->points[i].x = target.x + (blend->instance->points[i].x - from.x);
        blend->instance->points[i].y = target.y + (blend->instance->points[i].y - from.y);
    }
}

void blend_restore_masters(Blend *blend, Glyph *light, Glyph *heavy)
{
    glyph_free(blend->light);
    glyph_free(blend->heavy);
    glyph_free(blend->instance);
    blend->light = light;
    blend->heavy = heavy;
    blend->instance = glyph_copy(light);
    update_instance(blend);
}

gsize blend_insert_point(Blend *blend, gsize edge, double t)
{
    glyph_insert_point(blend->light, edge, t);
    glyph_insert_point(blend->heavy, edge, t);
    return glyph_insert_point(blend->instance, edge, t);
}

void blend_make_curve(Blend *blend, gsize edge)
{
    glyph_make_curve(blend->light, edge);
    glyph_make_curve(blend->heavy, edge);
    glyph_make_curve(blend->instance, edge);
}

GlyphNeed blend_need_for_curve(const Blend *blend, gsize edge)
{
    return glyph_need_for_curve(blend->instance, edge);
}

gboolean blend_make_straight(Blend *blend, gsize edge)
{
    if (blend_need_for_curve(blend, edge) != GLYPH_NEED_NONE)
        return FALSE;
    glyph_make_straight(blend->light, edge);
    glyph_make_straight(blend->heavy, edge);
    glyph_make_straight(blend->instance, edge);
    return TRUE;
}

GlyphNeed blend_need_for_controls(const Blend *blend, gsize corner)
{
    return glyph_need_for_controls(blend->instance, corner);
}

/* Whether an edge is a curve with both control points dropped in both
 * masters: a straight edge with two points too many. */
static gboolean curve_is_bare(const Blend *blend, gsize edge)
{
    const Glyph *masters[] = {blend->light, blend->heavy};
    for (gsize m = 0; m < G_N_ELEMENTS(masters); m++) {
        if (!glyph_edge_is_curve(masters[m], edge) ||
            !glyph_control_is_dropped(masters[m], edge + 1) ||
            !glyph_control_is_dropped(masters[m], edge + 2))
            return FALSE;
    }
    return TRUE;
}

gboolean blend_make_plain(Blend *blend, gsize corner)
{
    if (blend_need_for_controls(blend, corner) != GLYPH_NEED_NONE)
        return FALSE;
    glyph_make_plain(blend->light, corner);
    glyph_make_plain(blend->heavy, corner);
    glyph_make_plain(blend->instance, corner);

    /* A curve that this leaves bare is made the straight edge it looks
     * like, where its contour can spare the points. The edge that leaves
     * the corner goes first. The one that reaches it starts further on only
     * when it closes the contour, and then moves down with the points that
     * go from the first. */
    gsize leaving = corner, reaching = glyph_edge_before(blend->instance, corner);
    if (curve_is_bare(blend, leaving) && blend_make_straight(blend, leaving) && reaching > leaving)
        reaching -= 2;
    if (reaching != leaving && curve_is_bare(blend, reaching))
        blend_make_straight(blend, reaching);
    return TRUE;
}

GlyphNeed blend_need_for_point(const Blend *blend, gsize index)
{
    return glyph_need_for_point(blend->instance, index);
}

gboolean blend_delete_point(Blend *blend, gsize index)
{
    /* The outline on screen decides for both masters, so that they keep the
     * same corners. */
    if (blend_need_for_point(blend, index) != GLYPH_NEED_NONE)
        return FALSE;
    glyph_remove_point(blend->light, index);
    glyph_remove_point(blend->heavy, index);
    glyph_remove_point(blend->instance, index);
    /* Each master joins up its own curves, and the instance is their blend. */
    update_instance(blend);
    return TRUE;
}
