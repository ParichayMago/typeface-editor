#include "glyph.h"

#include <math.h>
#include <string.h>

G_DEFINE_QUARK(glyph-error-quark, glyph_error)

typedef struct {
    GArray *points;
    GArray *control; /* a gboolean for each point */
    GArray *starts;
    gboolean open;   /* a contour is being collected */
    gboolean curved; /* and it has a curve in it */
    gboolean exact;  /* keep every point as written */
} PathBuilder;

static void builder_add(PathBuilder *b, GlyphPoint at, gboolean control)
{
    g_array_append_val(b->points, at);
    g_array_append_val(b->control, control);
}

static void builder_begin(PathBuilder *b, GlyphPoint at)
{
    gsize start = b->points->len;
    g_array_append_val(b->starts, start);
    builder_add(b, at, FALSE);
    b->open = TRUE;
    b->curved = FALSE;
}

static void builder_drop_last(PathBuilder *b)
{
    g_array_set_size(b->points, b->points->len - 1);
    g_array_set_size(b->control, b->control->len - 1);
}

/* Whether the contour being collected has come back to its first corner:
 * its last point is a corner too, and lies on the first. */
static gboolean builder_is_back_at_start(const PathBuilder *b, gsize start)
{
    gsize last = b->points->len - 1;
    if (last <= start || g_array_index(b->control, gboolean, last))
        return FALSE;
    GlyphPoint first = g_array_index(b->points, GlyphPoint, start);
    GlyphPoint end = g_array_index(b->points, GlyphPoint, last);
    return end.x == first.x && end.y == first.y;
}

static void builder_end(PathBuilder *b)
{
    if (!b->open)
        return;
    b->open = FALSE;
    gsize start = g_array_index(b->starts, gsize, b->starts->len - 1);

    if (b->exact) {
        /* See glyph_path_data for what is written this way. */
        if (b->curved && builder_is_back_at_start(b, start))
            builder_drop_last(b);
        return;
    }

    /* A contour that returns to its start before closing would otherwise
     * leave two handles on top of each other. The control points of a curve
     * that returns there stay: it is the closing edge. */
    while (builder_is_back_at_start(b, start))
        builder_drop_last(b);

    /* Too few points enclose nothing. */
    if (b->points->len - start < GLYPH_MIN_CONTOUR_POINTS) {
        g_array_set_size(b->points, start);
        g_array_set_size(b->control, start);
        g_array_set_size(b->starts, b->starts->len - 1);
    }
}

static void skip_separators(const char **p)
{
    while (g_ascii_isspace(**p) || **p == ',')
        (*p)++;
}

static gboolean read_number(const char **p, double *out)
{
    skip_separators(p);
    const char *s = *p;
    const char *digits = (*s == '+' || *s == '-') ? s + 1 : s;
    if (!g_ascii_isdigit(*digits) && !(*digits == '.' && g_ascii_isdigit(digits[1])))
        return FALSE;

    char *end;
    double value = g_ascii_strtod(s, &end);
    if (end == s || !isfinite(value))
        return FALSE;
    *p = end;
    *out = value;
    return TRUE;
}

static gboolean parse_path(const char *d, PathBuilder *b, GError **error)
{
    const char *p = d;
    char command = 0;
    GlyphPoint current = {0, 0};
    GlyphPoint start = {0, 0};

    for (;;) {
        skip_separators(&p);
        if (*p == '\0')
            break;

        if (g_ascii_isalpha(*p)) {
            command = *p++;
            if (command == 'Z' || command == 'z') {
                builder_end(b);
                current = start;
                continue;
            }
            if (strchr("MmLlHhVvCc", command) == NULL) {
                g_set_error(error, GLYPH_ERROR, 0,
                            "path command '%c' is not supported; only straight "
                            "segments and cubic curves (M, L, H, V, C, Z) are", command);
                return FALSE;
            }
        } else if (command == 0 || command == 'Z' || command == 'z') {
            g_set_error(error, GLYPH_ERROR, 0,
                        "expected a path command at \"%.12s\"", p);
            return FALSE;
        }

        gboolean relative = g_ascii_islower(command);
        GlyphPoint next = current;
        GlyphPoint controls[2] = {current, current};
        gboolean ok;
        double value = 0;

        switch (g_ascii_toupper(command)) {
        case 'C': {
            /* Two control points and the corner the curve ends at. Relative
             * ones are all three from where the curve starts. */
            GlyphPoint *const into[] = {&controls[0], &controls[1], &next};
            ok = TRUE;
            for (gsize k = 0; ok && k < G_N_ELEMENTS(into); k++) {
                double x = 0, y = 0;
                ok = read_number(&p, &x) && read_number(&p, &y);
                into[k]->x = relative ? current.x + x : x;
                into[k]->y = relative ? current.y + y : y;
            }
            break;
        }
        case 'H':
            ok = read_number(&p, &value);
            next.x = relative ? current.x + value : value;
            break;
        case 'V':
            ok = read_number(&p, &value);
            next.y = relative ? current.y + value : value;
            break;
        default: {
            double x = 0, y = 0;
            ok = read_number(&p, &x) && read_number(&p, &y);
            next.x = relative ? current.x + x : x;
            next.y = relative ? current.y + y : y;
            break;
        }
        }
        if (!ok) {
            g_set_error(error, GLYPH_ERROR, 0,
                        "expected a number after '%c' at \"%.12s\"", command, p);
            return FALSE;
        }

        if (command == 'M' || command == 'm') {
            builder_end(b);
            builder_begin(b, next);
            start = next;
            /* Further coordinate pairs after a moveto are linetos. */
            command = relative ? 'l' : 'L';
        } else {
            if (!b->open)
                builder_begin(b, current);
            if (command == 'C' || command == 'c') {
                builder_add(b, controls[0], TRUE);
                builder_add(b, controls[1], TRUE);
                b->curved = TRUE;
            }
            builder_add(b, next, FALSE);
        }
        current = next;
    }

    builder_end(b);
    return TRUE;
}

/* Replaces the glyph's points and contours with those of the path data.
 * An exact reading keeps every point as glyph_path_data wrote it, where the
 * default tidies up closing points and drops contours that cannot be
 * filled. */
static gboolean set_outline(Glyph *glyph, const char *path_data, gboolean exact, GError **error)
{
    PathBuilder builder = {
        .points = g_array_new(FALSE, FALSE, sizeof(GlyphPoint)),
        .control = g_array_new(FALSE, FALSE, sizeof(gboolean)),
        .starts = g_array_new(FALSE, FALSE, sizeof(gsize)),
        .exact = exact,
    };
    gboolean ok = parse_path(path_data, &builder, error);
    if (ok && builder.starts->len == 0) {
        g_set_error_literal(error, GLYPH_ERROR, 0, "the path has no outline to fill");
        ok = FALSE;
    }
    for (guint c = 0; ok && c < builder.starts->len; c++) {
        gsize start = g_array_index(builder.starts, gsize, c);
        gsize end = c + 1 < builder.starts->len ? g_array_index(builder.starts, gsize, c + 1)
                                                : builder.points->len;
        if (end - start < GLYPH_MIN_CONTOUR_POINTS) {
            g_set_error(error, GLYPH_ERROR, 0, "contour %u has fewer than %d points", c + 1,
                        GLYPH_MIN_CONTOUR_POINTS);
            ok = FALSE;
        }
    }
    if (!ok) {
        g_array_free(builder.points, TRUE);
        g_array_free(builder.control, TRUE);
        g_array_free(builder.starts, TRUE);
        return FALSE;
    }

    g_free(glyph->points);
    g_free(glyph->control);
    g_free(glyph->contour_starts);
    glyph->n_points = builder.points->len;
    glyph->n_contours = builder.starts->len;
    glyph->points = (GlyphPoint *)g_array_free(builder.points, FALSE);
    glyph->control = (gboolean *)g_array_free(builder.control, FALSE);
    glyph->contour_starts = (gsize *)g_array_free(builder.starts, FALSE);
    return TRUE;
}

typedef struct {
    gboolean have_view_box;
    double view_box[4];
    char *path_data;
    gboolean even_odd;
} SvgContents;

static const char *local_name(const char *name)
{
    const char *colon = strrchr(name, ':');
    return colon ? colon + 1 : name;
}

static void svg_start_element(GMarkupParseContext *context, const char *element_name,
                              const char **attribute_names,
                              const char **attribute_values, gpointer user_data,
                              GError **error)
{
    SvgContents *svg = user_data;
    const char *element = local_name(element_name);

    if (strcmp(element, "svg") == 0 && !svg->have_view_box) {
        for (int i = 0; attribute_names[i]; i++) {
            if (strcmp(attribute_names[i], "viewBox") != 0)
                continue;
            const char *p = attribute_values[i];
            for (int k = 0; k < 4; k++) {
                if (!read_number(&p, &svg->view_box[k])) {
                    g_set_error(error, GLYPH_ERROR, 0, "malformed viewBox \"%s\"",
                                attribute_values[i]);
                    return;
                }
            }
            if (svg->view_box[2] <= 0 || svg->view_box[3] <= 0) {
                g_set_error(error, GLYPH_ERROR, 0, "viewBox \"%s\" has no area",
                            attribute_values[i]);
                return;
            }
            svg->have_view_box = TRUE;
        }
    } else if (strcmp(element, "path") == 0 && svg->path_data == NULL) {
        for (int i = 0; attribute_names[i]; i++) {
            if (strcmp(attribute_names[i], "d") == 0)
                svg->path_data = g_strdup(attribute_values[i]);
            else if (strcmp(attribute_names[i], "fill-rule") == 0)
                svg->even_odd = strcmp(attribute_values[i], "evenodd") == 0;
        }
    }
}

Glyph *glyph_parse_svg(const char *text, gssize length, GError **error)
{
    static const GMarkupParser parser = {.start_element = svg_start_element};
    SvgContents svg = {0};
    Glyph *glyph = NULL;

    GMarkupParseContext *context = g_markup_parse_context_new(&parser, 0, &svg, NULL);
    gboolean parsed = g_markup_parse_context_parse(context, text, length, error) &&
                      g_markup_parse_context_end_parse(context, error);
    g_markup_parse_context_free(context);
    if (!parsed)
        goto out;

    if (svg.path_data == NULL) {
        g_set_error_literal(error, GLYPH_ERROR, 0, "no <path> element with outline data");
        goto out;
    }

    glyph = g_new0(Glyph, 1);
    glyph->even_odd = svg.even_odd;
    if (!set_outline(glyph, svg.path_data, FALSE, error)) {
        g_free(glyph);
        glyph = NULL;
        goto out;
    }

    if (svg.have_view_box) {
        glyph->view_x = svg.view_box[0];
        glyph->view_y = svg.view_box[1];
        glyph->view_w = svg.view_box[2];
        glyph->view_h = svg.view_box[3];
    } else {
        double x0 = glyph->points[0].x, x1 = x0;
        double y0 = glyph->points[0].y, y1 = y0;
        for (gsize i = 1; i < glyph->n_points; i++) {
            x0 = MIN(x0, glyph->points[i].x);
            x1 = MAX(x1, glyph->points[i].x);
            y0 = MIN(y0, glyph->points[i].y);
            y1 = MAX(y1, glyph->points[i].y);
        }
        glyph->view_x = x0;
        glyph->view_y = y0;
        glyph->view_w = MAX(x1 - x0, 1.0);
        glyph->view_h = MAX(y1 - y0, 1.0);
    }

out:
    g_free(svg.path_data);
    return glyph;
}

Glyph *glyph_load_svg(const char *filename, GError **error)
{
    char *text;
    gsize length;
    if (!g_file_get_contents(filename, &text, &length, error))
        return NULL;
    Glyph *glyph = glyph_parse_svg(text, (gssize)length, error);
    g_free(text);
    return glyph;
}

Glyph *glyph_copy(const Glyph *glyph)
{
    Glyph *copy = g_memdup2(glyph, sizeof(Glyph));
    copy->points = g_memdup2(glyph->points, glyph->n_points * sizeof(GlyphPoint));
    copy->control = g_memdup2(glyph->control, glyph->n_points * sizeof(gboolean));
    copy->contour_starts = g_memdup2(glyph->contour_starts, glyph->n_contours * sizeof(gsize));
    return copy;
}

void glyph_format_number(char *buffer, gsize size, double value)
{
    for (int digits = 15; digits <= 17; digits++) {
        char format[8];
        g_snprintf(format, sizeof format, "%%.%dg", digits);
        g_ascii_formatd(buffer, (int)size, format, value);
        if (g_ascii_strtod(buffer, NULL) == value)
            break;
    }
}

static void append_number(GString *out, double value)
{
    char buffer[G_ASCII_DTOSTR_BUF_SIZE];
    glyph_format_number(buffer, sizeof buffer, value);
    g_string_append(out, buffer);
}

static void append_point(GString *out, const char *before, GlyphPoint point)
{
    g_string_append(out, before);
    append_number(out, point.x);
    g_string_append_c(out, ' ');
    append_number(out, point.y);
}

char *glyph_path_data(const Glyph *glyph)
{
    GString *out = g_string_new(NULL);
    for (gsize c = 0; c < glyph->n_contours; c++) {
        gsize start = glyph->contour_starts[c], end = glyph_contour_end(glyph, c);
        GlyphPoint first = glyph->points[start];
        gboolean curved = FALSE;

        append_point(out, out->len > 0 ? " M" : "M", first);
        for (gsize i = start + 1; i < end; i++) {
            if (!glyph->control[i]) {
                append_point(out, " L", glyph->points[i]);
                continue;
            }
            /* Two control points, and the corner the curve ends at: the
             * next one, or for the closing edge the first. */
            curved = TRUE;
            append_point(out, " C", glyph->points[i]);
            append_point(out, " ", glyph->points[i + 1]);
            i += 2;
            append_point(out, " ", i < end ? glyph->points[i] : first);
        }

        GlyphPoint last = glyph->points[end - 1];
        if (curved && !glyph->control[end - 1] && end - 1 > start && last.x == first.x &&
            last.y == first.y)
            append_point(out, " L", first);
        g_string_append(out, " Z");
    }
    return g_string_free(out, FALSE);
}

gboolean glyph_set_path_data(Glyph *glyph, const char *path_data, GError **error)
{
    return set_outline(glyph, path_data, TRUE, error);
}

void glyph_free(Glyph *glyph)
{
    if (glyph == NULL)
        return;
    g_free(glyph->points);
    g_free(glyph->control);
    g_free(glyph->contour_starts);
    g_free(glyph);
}

gsize glyph_contour_end(const Glyph *glyph, gsize contour)
{
    return contour + 1 < glyph->n_contours ? glyph->contour_starts[contour + 1]
                                           : glyph->n_points;
}

gboolean glyph_nearest_point(const Glyph *glyph, double x, double y,
                             double max_distance, gsize *index)
{
    gboolean found = FALSE;
    double best = max_distance;
    for (gsize i = 0; i < glyph->n_points; i++) {
        if (glyph->control[i] && glyph_control_is_dropped(glyph, i))
            continue;
        double distance = hypot(glyph->points[i].x - x, glyph->points[i].y - y);
        if (distance <= best) {
            best = distance;
            *index = i;
            found = TRUE;
        }
    }
    return found;
}

gsize glyph_contour_of(const Glyph *glyph, gsize index)
{
    gsize contour = 0;
    while (contour + 1 < glyph->n_contours && glyph->contour_starts[contour + 1] <= index)
        contour++;
    return contour;
}

/* The point after, or before, a point of a contour, going round from its
 * last point to its first. */
static gsize point_after(const Glyph *glyph, gsize contour, gsize index)
{
    return index + 1 < glyph_contour_end(glyph, contour) ? index + 1
                                                         : glyph->contour_starts[contour];
}

static gsize point_before(const Glyph *glyph, gsize contour, gsize index)
{
    return index > glyph->contour_starts[contour] ? index - 1
                                                  : glyph_contour_end(glyph, contour) - 1;
}

gsize glyph_corner_controls(const Glyph *glyph, gsize corner, gsize controls[2])
{
    gsize contour = glyph_contour_of(glyph, corner);
    gsize after = point_after(glyph, contour, corner);
    gsize before = point_before(glyph, contour, corner);
    gsize n = 0;
    if (glyph->control[after])
        controls[n++] = after;
    if (glyph->control[before])
        controls[n++] = before;
    return n;
}

gsize glyph_control_corner(const Glyph *glyph, gsize control)
{
    /* A curve's first control point follows the corner the curve leaves,
     * and its second comes before the one it reaches. */
    gsize contour = glyph_contour_of(glyph, control);
    gsize before = point_before(glyph, contour, control);
    return glyph->control[before] ? point_after(glyph, contour, control) : before;
}

gboolean glyph_control_is_dropped(const Glyph *glyph, gsize control)
{
    GlyphPoint corner = glyph->points[glyph_control_corner(glyph, control)];
    return glyph->points[control].x == corner.x && glyph->points[control].y == corner.y;
}

gboolean glyph_corner_is_plain(const Glyph *glyph, gsize corner)
{
    gsize controls[2];
    gsize n = glyph_corner_controls(glyph, corner, controls);
    for (gsize k = 0; k < n; k++) {
        if (!glyph_control_is_dropped(glyph, controls[k]))
            return FALSE;
    }
    return TRUE;
}

void glyph_make_plain(Glyph *glyph, gsize corner)
{
    gsize controls[2];
    gsize n = glyph_corner_controls(glyph, corner, controls);
    for (gsize k = 0; k < n; k++)
        glyph->points[controls[k]] = glyph->points[corner];
}

gsize glyph_edge_before(const Glyph *glyph, gsize corner)
{
    gsize contour = glyph_contour_of(glyph, corner);
    gsize before = point_before(glyph, contour, corner);
    if (glyph->control[before])
        before = point_before(glyph, contour, point_before(glyph, contour, before));
    return before;
}

static GlyphPoint between(GlyphPoint a, GlyphPoint b, double t)
{
    return (GlyphPoint){a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
}

/* An edge's ends and, for a curve, the control points between them. */
typedef struct {
    gboolean curve;
    GlyphPoint p[4]; /* a line has only the first and the last */
} Edge;

static Edge edge_of(const Glyph *glyph, gsize edge)
{
    gsize contour = glyph_contour_of(glyph, edge);
    gsize end = glyph_contour_end(glyph, contour);
    Edge e = {.curve = edge + 1 < end && glyph->control[edge + 1]};
    e.p[0] = glyph->points[edge];
    if (e.curve) {
        e.p[1] = glyph->points[edge + 1];
        e.p[2] = glyph->points[edge + 2];
    }
    gsize after = edge + (e.curve ? 3 : 1);
    e.p[3] = glyph->points[after < end ? after : glyph->contour_starts[contour]];
    return e;
}

/* A curve cut in two at t: the control points of each half, which meet at
 * half[0].p[3], the curve's own position there. */
static void split_curve(const Edge *e, double t, Edge half[2])
{
    GlyphPoint a = between(e->p[0], e->p[1], t);
    GlyphPoint b = between(e->p[1], e->p[2], t);
    GlyphPoint c = between(e->p[2], e->p[3], t);
    GlyphPoint ab = between(a, b, t), bc = between(b, c, t);
    GlyphPoint at = between(ab, bc, t);
    half[0] = (Edge){.curve = TRUE, .p = {e->p[0], a, ab, at}};
    half[1] = (Edge){.curve = TRUE, .p = {at, bc, c, e->p[3]}};
}

static GlyphPoint edge_at(const Edge *e, double t)
{
    if (!e->curve)
        return between(e->p[0], e->p[3], t);
    Edge half[2];
    split_curve(e, t, half);
    return half[0].p[3];
}

/* How many pieces a curve is looked at in to find where it comes closest to
 * a position, and how many times the piece it is closest in is narrowed. */
#define CURVE_PIECES 32
#define CURVE_NARROWINGS 40

/* Where along an edge it comes closest to (x, y), and how close that is. */
static double edge_closest(const Edge *e, double x, double y, double *distance)
{
    double t;
    if (!e->curve) {
        double dx = e->p[3].x - e->p[0].x, dy = e->p[3].y - e->p[0].y;
        double length2 = dx * dx + dy * dy;
        t = length2 > 0 ? ((x - e->p[0].x) * dx + (y - e->p[0].y) * dy) / length2 : 0;
        t = CLAMP(t, 0.0, 1.0);
    } else {
        int closest = 0;
        double best = G_MAXDOUBLE;
        for (int k = 0; k <= CURVE_PIECES; k++) {
            GlyphPoint at = edge_at(e, (double)k / CURVE_PIECES);
            double d = hypot(at.x - x, at.y - y);
            if (d < best) {
                best = d;
                closest = k;
            }
        }
        double low = MAX(closest - 1, 0) / (double)CURVE_PIECES;
        double high = MIN(closest + 1, CURVE_PIECES) / (double)CURVE_PIECES;
        for (int k = 0; k < CURVE_NARROWINGS; k++) {
            double a = low + (high - low) / 3, b = high - (high - low) / 3;
            GlyphPoint at_a = edge_at(e, a), at_b = edge_at(e, b);
            if (hypot(at_a.x - x, at_a.y - y) <= hypot(at_b.x - x, at_b.y - y))
                high = b;
            else
                low = a;
        }
        t = (low + high) / 2;
    }
    GlyphPoint at = edge_at(e, t);
    *distance = hypot(at.x - x, at.y - y);
    return t;
}

gboolean glyph_nearest_edge(const Glyph *glyph, double x, double y,
                            double max_distance, gsize *edge, double *t)
{
    gboolean found = FALSE;
    double best = max_distance;
    for (gsize i = 0; i < glyph->n_points; i++) {
        if (glyph->control[i])
            continue;
        Edge e = edge_of(glyph, i);
        double distance;
        double along = edge_closest(&e, x, y, &distance);
        if (distance <= best) {
            best = distance;
            *edge = i;
            *t = along;
            found = TRUE;
        }
    }
    return found;
}

GlyphPoint glyph_edge_point(const Glyph *glyph, gsize edge, double t)
{
    Edge e = edge_of(glyph, edge);
    return edge_at(&e, t);
}

/* Makes room for, or closes up, count points at index at. */
static void shift_points(Glyph *glyph, gsize at, gssize count)
{
    gsize from = count > 0 ? at : at - count;
    gsize moved = glyph->n_points - from;
    if (count > 0) {
        glyph->points = g_renew(GlyphPoint, glyph->points, glyph->n_points + count);
        glyph->control = g_renew(gboolean, glyph->control, glyph->n_points + count);
    }
    memmove(&glyph->points[from + count], &glyph->points[from], moved * sizeof(GlyphPoint));
    memmove(&glyph->control[from + count], &glyph->control[from], moved * sizeof(gboolean));
    glyph->n_points += count;
}

/* Makes room for, or closes up, count points after an edge's first corner,
 * in its contour. */
static void shift_points_after(Glyph *glyph, gsize edge, gssize count)
{
    shift_points(glyph, edge + 1, count);
    for (gsize c = 0; c < glyph->n_contours; c++) {
        if (glyph->contour_starts[c] > edge)
            glyph->contour_starts[c] += count;
    }
}

gsize glyph_insert_point(Glyph *glyph, gsize edge, double t)
{
    Edge e = edge_of(glyph, edge);
    gsize added = e.curve ? 3 : 1;
    gsize corner = edge + added;

    shift_points_after(glyph, edge, (gssize)added);

    if (e.curve) {
        /* The curve's own two control points, now after the room made for
         * the new corner and the two beside it, become those of its halves. */
        Edge half[2];
        split_curve(&e, t, half);
        const GlyphPoint points[] = {half[0].p[1], half[0].p[2], half[0].p[3],
                                     half[1].p[1], half[1].p[2]};
        for (gsize k = 0; k < G_N_ELEMENTS(points); k++) {
            glyph->points[edge + 1 + k] = points[k];
            glyph->control[edge + 1 + k] = edge + 1 + k != corner;
        }
    } else {
        glyph->points[corner] = edge_at(&e, t);
        glyph->control[corner] = FALSE;
    }
    return corner;
}

gboolean glyph_edge_is_curve(const Glyph *glyph, gsize edge)
{
    return edge_of(glyph, edge).curve;
}

void glyph_make_curve(Glyph *glyph, gsize edge)
{
    Edge e = edge_of(glyph, edge);
    g_return_if_fail(!e.curve);

    shift_points_after(glyph, edge, 2);
    glyph->points[edge + 1] = between(e.p[0], e.p[3], 1.0 / 3);
    glyph->points[edge + 2] = between(e.p[0], e.p[3], 2.0 / 3);
    glyph->control[edge + 1] = glyph->control[edge + 2] = TRUE;
}

void glyph_make_straight(Glyph *glyph, gsize edge)
{
    g_return_if_fail(glyph_edge_is_curve(glyph, edge));
    shift_points_after(glyph, edge, -2);
}

/* A point inserted on an edge is on it only to within rounding, so points
 * count as being on one line when none is further from it than this
 * fraction of the line's length. */
#define FLAT_TOLERANCE 1e-9

/* Whether a contour's points, control points included, all lie on one line,
 * so that it encloses nothing. */
static gboolean contour_is_flat(const Glyph *glyph, gsize contour)
{
    gsize start = glyph->contour_starts[contour], end = glyph_contour_end(glyph, contour);
    GlyphPoint a = glyph->points[start];

    /* The line runs from one point to the point furthest from it. */
    GlyphPoint b = a;
    double length = 0;
    for (gsize i = start; i < end; i++) {
        double distance = hypot(glyph->points[i].x - a.x, glyph->points[i].y - a.y);
        if (distance > length) {
            length = distance;
            b = glyph->points[i];
        }
    }
    if (length <= 0)
        return TRUE;

    for (gsize i = start; i < end; i++) {
        GlyphPoint p = glyph->points[i];
        double off = fabs((p.x - a.x) * (b.y - a.y) - (p.y - a.y) * (b.x - a.x)) / length;
        if (off > FLAT_TOLERANCE * length)
            return FALSE;
    }
    return TRUE;
}

/* What a contour needs for what it has in glyph and not in left, which is
 * glyph with some of that contour's points taken out or moved. Frees left. */
static GlyphNeed need_for_what_went(const Glyph *glyph, Glyph *left, gsize contour)
{
    GlyphNeed need = GLYPH_NEED_NONE;
    if (glyph_contour_end(left, contour) - left->contour_starts[contour] < GLYPH_MIN_CONTOUR_POINTS)
        need = GLYPH_NEED_CORNERS;
    else if (contour_is_flat(left, contour) && !contour_is_flat(glyph, contour))
        need = GLYPH_NEED_AREA;
    glyph_free(left);
    return need;
}

GlyphNeed glyph_need_for_point(const Glyph *glyph, gsize index)
{
    if (glyph->control[index])
        return GLYPH_NEED_CURVE;

    /* What matters is what would be left, and how much goes with a corner
     * depends on the edges that meet at it. */
    Glyph *left = glyph_copy(glyph);
    glyph_remove_point(left, index);
    return need_for_what_went(glyph, left, glyph_contour_of(glyph, index));
}

GlyphNeed glyph_need_for_controls(const Glyph *glyph, gsize corner)
{
    Glyph *left = glyph_copy(glyph);
    glyph_make_plain(left, corner);
    return need_for_what_went(glyph, left, glyph_contour_of(glyph, corner));
}

GlyphNeed glyph_need_for_curve(const Glyph *glyph, gsize edge)
{
    Glyph *left = glyph_copy(glyph);
    glyph_make_straight(left, edge);
    return need_for_what_went(glyph, left, glyph_contour_of(glyph, edge));
}

gboolean glyph_can_delete_point(const Glyph *glyph, gsize index)
{
    return glyph_need_for_point(glyph, index) == GLYPH_NEED_NONE;
}

gboolean glyph_delete_point(Glyph *glyph, gsize index)
{
    if (!glyph_can_delete_point(glyph, index))
        return FALSE;
    glyph_remove_point(glyph, index);
    return TRUE;
}

/* Where a control point of half a curve has to be for the whole curve: on
 * the line from its corner through where it is, further out by as much as
 * the half is shorter than the whole. */
static GlyphPoint lengthened(GlyphPoint corner, GlyphPoint control, double share)
{
    return (GlyphPoint){corner.x + (control.x - corner.x) / share,
                        corner.y + (control.y - corner.y) / share};
}

void glyph_remove_point(Glyph *glyph, gsize index)
{
    g_return_if_fail(!glyph->control[index]);

    gsize contour = glyph_contour_of(glyph, index);
    gsize start = glyph->contour_starts[contour];
    gsize n = glyph_contour_end(glyph, contour) - start;
    GlyphPoint *points = &glyph->points[start];
    gboolean *control = &glyph->control[start];

    /* Positions in the contour, going round it. */
    gsize at = index - start;
    gsize before = (at + n - 1) % n, after = (at + 1) % n;
    gboolean *gone = g_new0(gboolean, n);
    gone[at] = TRUE;

    if (control[before] && control[after]) {
        /* Between two curves. One curve is left, from the corner before to
         * the corner after, with the control point next to each. */
        gsize first = (at + n - 2) % n, last = (at + 2) % n;
        GlyphPoint from = points[(at + n - 3) % n], to = points[(at + 3) % n];
        GlyphPoint in = {points[at].x - points[before].x, points[at].y - points[before].y};
        GlyphPoint out = {points[after].x - points[at].x, points[after].y - points[at].y};
        double in_length = hypot(in.x, in.y), out_length = hypot(out.x, out.y);
        double turn = fabs(in.x * out.y - in.y * out.x);
        gone[before] = gone[after] = TRUE;

        /* Halves of a split curve arrive and leave along one line, with
         * lengths in the proportion the curve was split in. */
        if (in_length > 0 && out_length > 0 && in.x * out.x + in.y * out.y > 0 &&
            turn <= FLAT_TOLERANCE * in_length * out_length) {
            double share = in_length / (in_length + out_length);
            points[first] = lengthened(from, points[first], share);
            points[last] = lengthened(to, points[last], 1 - share);
        }
    }

    /* What is left, from the first corner still there. */
    gsize first_kept = 0;
    while (first_kept < n && (gone[first_kept] || control[first_kept]))
        first_kept++;
    GlyphPoint *kept_points = g_new(GlyphPoint, n);
    gboolean *kept_control = g_new(gboolean, n);
    gsize kept = 0;
    for (gsize k = 0; k < n; k++) {
        gsize i = (first_kept + k) % n;
        if (!gone[i]) {
            kept_points[kept] = points[i];
            kept_control[kept] = control[i];
            kept++;
        }
    }
    memcpy(points, kept_points, kept * sizeof(GlyphPoint));
    memcpy(control, kept_control, kept * sizeof(gboolean));
    g_free(kept_points);
    g_free(kept_control);
    g_free(gone);

    shift_points(glyph, start + kept, -(gssize)(n - kept));
    for (gsize c = contour + 1; c < glyph->n_contours; c++)
        glyph->contour_starts[c] -= n - kept;
}
