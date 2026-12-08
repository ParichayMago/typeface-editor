#include "glyph.h"

#include <math.h>
#include <string.h>

G_DEFINE_QUARK(glyph-error-quark, glyph_error)

typedef struct {
    GArray *points;
    GArray *starts;
    gboolean open;  /* a contour is being collected */
    gboolean exact; /* keep every point as written */
} PathBuilder;

static void builder_begin(PathBuilder *b, GlyphPoint at)
{
    gsize start = b->points->len;
    g_array_append_val(b->starts, start);
    g_array_append_val(b->points, at);
    b->open = TRUE;
}

static void builder_end(PathBuilder *b)
{
    if (!b->open)
        return;
    b->open = FALSE;
    if (b->exact)
        return;

    gsize start = g_array_index(b->starts, gsize, b->starts->len - 1);
    GlyphPoint first = g_array_index(b->points, GlyphPoint, start);

    /* A contour that returns to its start before closing would otherwise
     * leave two handles on top of each other. */
    while (b->points->len - start > 1) {
        GlyphPoint last = g_array_index(b->points, GlyphPoint, b->points->len - 1);
        if (last.x != first.x || last.y != first.y)
            break;
        g_array_set_size(b->points, b->points->len - 1);
    }

    /* Too few corners enclose nothing. */
    if (b->points->len - start < GLYPH_MIN_CONTOUR_POINTS) {
        g_array_set_size(b->points, start);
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
            if (strchr("MmLlHhVv", command) == NULL) {
                g_set_error(error, GLYPH_ERROR, 0,
                            "path command '%c' is not supported; only straight "
                            "segments (M, L, H, V, Z) are", command);
                return FALSE;
            }
        } else if (command == 0 || command == 'Z' || command == 'z') {
            g_set_error(error, GLYPH_ERROR, 0,
                        "expected a path command at \"%.12s\"", p);
            return FALSE;
        }

        gboolean relative = g_ascii_islower(command);
        GlyphPoint next = current;
        gboolean ok;
        double value = 0;

        switch (g_ascii_toupper(command)) {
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
            g_array_append_val(b->points, next);
        }
        current = next;
    }

    builder_end(b);
    return TRUE;
}

/* Replaces the glyph's points and contours with those of the path data.
 * An exact reading keeps every point as written, where the default tidies
 * up closing points and drops contours that cannot be filled. */
static gboolean set_outline(Glyph *glyph, const char *path_data, gboolean exact, GError **error)
{
    PathBuilder builder = {
        .points = g_array_new(FALSE, FALSE, sizeof(GlyphPoint)),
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
        g_array_free(builder.starts, TRUE);
        return FALSE;
    }

    g_free(glyph->points);
    g_free(glyph->contour_starts);
    glyph->n_points = builder.points->len;
    glyph->n_contours = builder.starts->len;
    glyph->points = (GlyphPoint *)g_array_free(builder.points, FALSE);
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

char *glyph_path_data(const Glyph *glyph)
{
    GString *out = g_string_new(NULL);
    for (gsize c = 0; c < glyph->n_contours; c++) {
        for (gsize i = glyph->contour_starts[c]; i < glyph_contour_end(glyph, c); i++) {
            if (out->len > 0)
                g_string_append_c(out, ' ');
            g_string_append(out, i == glyph->contour_starts[c] ? "M" : "L");
            append_number(out, glyph->points[i].x);
            g_string_append_c(out, ' ');
            append_number(out, glyph->points[i].y);
        }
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

static GlyphPoint edge_end(const Glyph *glyph, gsize edge)
{
    gsize contour = glyph_contour_of(glyph, edge);
    gsize next = edge + 1 < glyph_contour_end(glyph, contour) ? edge + 1
                                                              : glyph->contour_starts[contour];
    return glyph->points[next];
}

gboolean glyph_nearest_edge(const Glyph *glyph, double x, double y,
                            double max_distance, gsize *edge, double *t)
{
    gboolean found = FALSE;
    double best = max_distance;
    for (gsize i = 0; i < glyph->n_points; i++) {
        GlyphPoint a = glyph->points[i];
        GlyphPoint b = edge_end(glyph, i);
        double dx = b.x - a.x, dy = b.y - a.y;
        double length2 = dx * dx + dy * dy;
        double along = length2 > 0 ? ((x - a.x) * dx + (y - a.y) * dy) / length2 : 0;
        along = CLAMP(along, 0.0, 1.0);
        double distance = hypot(a.x + along * dx - x, a.y + along * dy - y);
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
    GlyphPoint a = glyph->points[edge];
    GlyphPoint b = edge_end(glyph, edge);
    return (GlyphPoint){a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
}

gsize glyph_insert_point(Glyph *glyph, gsize edge, GlyphPoint point)
{
    gsize at = edge + 1;
    glyph->points = g_renew(GlyphPoint, glyph->points, glyph->n_points + 1);
    memmove(&glyph->points[at + 1], &glyph->points[at],
            (glyph->n_points - at) * sizeof(GlyphPoint));
    glyph->points[at] = point;
    glyph->n_points++;
    for (gsize c = 0; c < glyph->n_contours; c++) {
        if (glyph->contour_starts[c] > edge)
            glyph->contour_starts[c]++;
    }
    return at;
}

/* A point inserted on an edge is on it only to within rounding, so points
 * count as being on one line when none is further from it than this
 * fraction of the line's length. */
#define FLAT_TOLERANCE 1e-9

#define NO_POINT ((gsize)-1)

/* Whether a contour's points, leaving out the one at index without (or
 * none, for NO_POINT), all lie on one line and so enclose nothing. */
static gboolean contour_is_flat_without(const Glyph *glyph, gsize contour, gsize without)
{
    gsize start = glyph->contour_starts[contour], end = glyph_contour_end(glyph, contour);
    GlyphPoint a = glyph->points[start == without ? start + 1 : start];

    /* The line runs from one point to the point furthest from it. */
    GlyphPoint b = a;
    double length = 0;
    for (gsize i = start; i < end; i++) {
        double distance = hypot(glyph->points[i].x - a.x, glyph->points[i].y - a.y);
        if (i != without && distance > length) {
            length = distance;
            b = glyph->points[i];
        }
    }
    if (length <= 0)
        return TRUE;

    for (gsize i = start; i < end; i++) {
        GlyphPoint p = glyph->points[i];
        double off = fabs((p.x - a.x) * (b.y - a.y) - (p.y - a.y) * (b.x - a.x)) / length;
        if (i != without && off > FLAT_TOLERANCE * length)
            return FALSE;
    }
    return TRUE;
}

GlyphNeed glyph_need_for_point(const Glyph *glyph, gsize index)
{
    gsize contour = glyph_contour_of(glyph, index);
    gsize size = glyph_contour_end(glyph, contour) - glyph->contour_starts[contour];
    if (size <= GLYPH_MIN_CONTOUR_POINTS)
        return GLYPH_NEED_CORNERS;
    if (contour_is_flat_without(glyph, contour, index) &&
        !contour_is_flat_without(glyph, contour, NO_POINT))
        return GLYPH_NEED_AREA;
    return GLYPH_NEED_NONE;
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

void glyph_remove_point(Glyph *glyph, gsize index)
{
    memmove(&glyph->points[index], &glyph->points[index + 1],
            (glyph->n_points - index - 1) * sizeof(GlyphPoint));
    glyph->n_points--;
    for (gsize c = 0; c < glyph->n_contours; c++) {
        if (glyph->contour_starts[c] > index)
            glyph->contour_starts[c]--;
    }
}
