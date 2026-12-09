#include <glib.h>
#include <math.h>
#include <string.h>

#include "line.h"

static Blend *blend_of(const char *svg)
{
    GError *error = NULL;
    Glyph *glyph = svg ? glyph_parse_svg(svg, -1, &error)
                       : glyph_load_svg("fixtures/glyph-A.svg", &error);
    g_assert_no_error(error);
    Blend *blend = blend_new(glyph);
    glyph_free(glyph);
    return blend;
}

static gsize count(const char *text, const char *word)
{
    gsize found = 0;
    for (const char *p = strstr(text, word); p != NULL; p = strstr(p + 1, word))
        found++;
    return found;
}

/* The value of an attribute of the nth element of an SVG that has it,
 * counting from 0. */
static char *attribute(const char *svg, const char *name, gsize nth)
{
    char *opening = g_strdup_printf(" %s=\"", name);
    const char *p = strstr(svg, opening);
    for (gsize k = 0; k < nth && p != NULL; k++)
        p = strstr(p + 1, opening);
    g_assert_nonnull(p);
    p += strlen(opening);
    g_free(opening);
    const char *end = strchr(p, '"');
    g_assert_nonnull(end);
    return g_strndup(p, end - p);
}

static void assert_attribute(const char *svg, const char *name, const char *expected)
{
    char *value = attribute(svg, name, 0);
    g_assert_cmpstr(value, ==, expected);
    g_free(value);
}

/* The nth letter of an exported line has to be the outline moved along by
 * dx, point for point. */
static void assert_letter(const char *svg, gsize nth, const Glyph *outline, double dx)
{
    char *data = attribute(svg, "d", nth);
    Glyph *letter = glyph_copy(outline);
    GError *error = NULL;
    g_assert_true(glyph_set_path_data(letter, data, &error));
    g_assert_no_error(error);

    g_assert_cmpuint(letter->n_points, ==, outline->n_points);
    g_assert_cmpuint(letter->n_contours, ==, outline->n_contours);
    for (gsize c = 0; c < outline->n_contours; c++)
        g_assert_cmpuint(letter->contour_starts[c], ==, outline->contour_starts[c]);
    for (gsize i = 0; i < outline->n_points; i++) {
        g_assert_cmpfloat(letter->points[i].x, ==, outline->points[i].x + dx);
        g_assert_cmpfloat(letter->points[i].y, ==, outline->points[i].y);
        g_assert_true(letter->control[i] == outline->control[i]);
    }
    glyph_free(letter);
    g_free(data);
}

static void test_text_is_measured_in_glyphs(void)
{
    g_assert_true(line_sets_glyph('A'));
    g_assert_true(line_sets_glyph('!'));
    g_assert_true(line_sets_glyph(0x00E9)); /* é as one character */
    g_assert_false(line_sets_glyph(' '));
    g_assert_false(line_sets_glyph(0x0301)); /* a combining acute accent */

    g_assert_cmpfloat(line_advance('A'), ==, 1.0);
    g_assert_cmpfloat(line_advance(' '), ==, LINE_SPACE);
    g_assert_cmpfloat(line_advance(0x0301), ==, 0.0);

    g_assert_true(line_sets_any(" a "));
    g_assert_false(line_sets_any(""));
    g_assert_false(line_sets_any("  "));

    Blend *blend = blend_of(NULL);
    g_assert_cmpstr(line_text(blend), ==, LINE_UNTYPED);
    blend_set_preview(blend, "HELLO");
    g_assert_cmpstr(line_text(blend), ==, "HELLO");
    blend_free(blend);
}

static void test_untyped_line_is_the_glyph_four_times(void)
{
    Blend *blend = blend_of(NULL);
    char *svg = line_svg(blend);
    g_assert_nonnull(svg);

    g_assert_true(g_str_has_prefix(svg, "<svg xmlns=\"http://www.w3.org/2000/svg\""));
    assert_attribute(svg, "viewBox", "0 0 640 180");
    assert_attribute(svg, "width", "640");
    assert_attribute(svg, "height", "180");
    g_assert_cmpuint(count(svg, "<path "), ==, 4);
    g_assert_cmpuint(count(svg, "fill-rule=\"evenodd\""), ==, 4);
    for (gsize k = 0; k < 4; k++)
        assert_letter(svg, k, blend->instance, 160.0 * k);

    /* At the light end, the first letter is the fixture's own path. */
    char *first = attribute(svg, "d", 0);
    g_assert_cmpstr(first, ==,
                    "M14 160 L67 18 L92 18 L146 160 L121 160 L108 122 L52 122 L39 160 Z"
                    " M61 99 L99 99 L80 45 Z");
    g_free(first);

    g_free(svg);
    blend_free(blend);
}

static void test_line_is_set_at_the_current_weight(void)
{
    Blend *blend = blend_of(NULL);
    blend_set_preview(blend, "A");

    const double weights[] = {0.0, 0.35, 1.0};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        blend_set_weight(blend, weights[k]);
        char *svg = line_svg(blend);
        g_assert_cmpuint(count(svg, "<path "), ==, 1);
        assert_letter(svg, 0, blend->instance, 0);

        char *data = attribute(svg, "d", 0);
        char *light = glyph_path_data(blend->light);
        char *heavy = glyph_path_data(blend->heavy);
        g_assert_true((strcmp(data, light) == 0) == (weights[k] == 0.0));
        g_assert_true((strcmp(data, heavy) == 0) == (weights[k] == 1.0));
        g_free(heavy);
        g_free(light);
        g_free(data);
        g_free(svg);
    }

    /* An edit made in between the masters is in the next export. */
    blend_set_weight(blend, 0.35);
    blend_move_point(blend, 1, (GlyphPoint){40, 30});
    char *svg = line_svg(blend);
    assert_letter(svg, 0, blend->instance, 0);
    g_assert_nonnull(strstr(svg, " L40 30 "));
    g_free(svg);
    blend_free(blend);
}

static void test_letters_and_spaces_keep_their_places(void)
{
    Blend *blend = blend_of(NULL);
    blend_set_weight(blend, 0.6);
    /* The accent joins the O and sets nothing of its own. */
    blend_set_preview(blend, "TO\xCC\x81 A");
    char *svg = line_svg(blend);

    double space = LINE_SPACE * 160;
    g_assert_cmpuint(count(svg, "<path "), ==, 3);
    assert_letter(svg, 0, blend->instance, 0);
    assert_letter(svg, 1, blend->instance, 160);
    assert_letter(svg, 2, blend->instance, 320 + space);

    char *view_box = attribute(svg, "viewBox", 0);
    char *width = attribute(svg, "width", 0);
    char **box = g_strsplit(view_box, " ", -1);
    g_assert_cmpuint(g_strv_length(box), ==, 4);
    g_assert_cmpfloat(g_ascii_strtod(box[0], NULL), ==, 0);
    g_assert_cmpfloat(g_ascii_strtod(box[1], NULL), ==, 0);
    g_assert_cmpfloat_with_epsilon(g_ascii_strtod(box[2], NULL), 480 + space, 1e-9);
    g_assert_cmpfloat(g_ascii_strtod(box[3], NULL), ==, 180);
    g_assert_cmpfloat_with_epsilon(g_ascii_strtod(width, NULL), 480 + space, 1e-9);
    g_strfreev(box);
    g_free(width);
    g_free(view_box);
    g_free(svg);

    /* Spaces at either end are part of the line, as they are in the strip. */
    blend_set_preview(blend, " A ");
    svg = line_svg(blend);
    g_assert_cmpuint(count(svg, "<path "), ==, 1);
    assert_letter(svg, 0, blend->instance, space);
    width = attribute(svg, "width", 0);
    g_assert_cmpfloat_with_epsilon(g_ascii_strtod(width, NULL), 160 + 2 * space, 1e-9);
    g_free(width);
    g_free(svg);
    blend_free(blend);
}

static void test_curves_are_exported_as_curves(void)
{
    Blend *blend = blend_of(NULL);
    blend_set_preview(blend, "AA");
    blend_set_weight(blend, 0.5);
    /* The apex, bent upwards by its first handle. */
    blend_make_curve(blend, 1);
    blend_move_point(blend, 2, (GlyphPoint){74, 6});

    char *svg = line_svg(blend);
    g_assert_cmpuint(count(svg, " C"), ==, 2);
    assert_letter(svg, 0, blend->instance, 0);
    assert_letter(svg, 1, blend->instance, 160);

    /* What another program makes of the file: this editor reads its first
     * path, and gets the blend on screen back. */
    GError *error = NULL;
    Glyph *read = glyph_parse_svg(svg, -1, &error);
    g_assert_no_error(error);
    g_assert_true(read->even_odd);
    g_assert_cmpuint(read->n_points, ==, blend->instance->n_points);
    for (gsize i = 0; i < read->n_points; i++) {
        g_assert_cmpfloat(read->points[i].x, ==, blend->instance->points[i].x);
        g_assert_cmpfloat(read->points[i].y, ==, blend->instance->points[i].y);
        g_assert_true(read->control[i] == blend->instance->control[i]);
    }
    g_assert_cmpfloat(read->view_w, ==, 320);
    g_assert_cmpfloat(read->view_h, ==, 180);
    glyph_free(read);
    g_free(svg);
    blend_free(blend);
}

static void test_fill_rule_is_the_glyphs(void)
{
    Blend *blend = blend_of("<svg viewBox=\"0 0 100 100\">"
                            "<path d=\"M10 10 L90 10 L90 90 L10 90 Z\"/></svg>");
    char *svg = line_svg(blend);
    g_assert_cmpuint(count(svg, "fill-rule=\"nonzero\""), ==, 4);
    g_assert_cmpuint(count(svg, "evenodd"), ==, 0);
    g_free(svg);
    blend_free(blend);
}

static void test_view_box_grows_to_hold_letters_that_reach_past_it(void)
{
    Blend *blend = blend_of(NULL);
    blend_set_preview(blend, "AAA");

    /* The left foot pulled out past the left and the bottom of the view
     * box, and the right foot past its right: the first letter decides how
     * far the line reaches left, and the last how far right. */
    blend_move_point(blend, 0, (GlyphPoint){-20, 200});
    blend_move_point(blend, 3, (GlyphPoint){175, 160});
    char *svg = line_svg(blend);
    assert_attribute(svg, "viewBox", "-20 0 515 200");
    assert_attribute(svg, "width", "515");
    assert_attribute(svg, "height", "200");
    assert_letter(svg, 2, blend->instance, 320);
    g_free(svg);
    blend_free(blend);

    /* A curve is measured by where it goes, not by its handles, which it
     * stops short of. This one bulges 20 below a view box that its handles
     * are 30 below. */
    blend = blend_of("<svg viewBox=\"0 0 100 100\">"
                     "<path d=\"M10 10 L90 10 L90 90 C60 130 40 130 10 90 Z\"/></svg>");
    blend_set_preview(blend, "A");
    svg = line_svg(blend);
    assert_attribute(svg, "viewBox", "0 0 100 120");
    g_free(svg);
    blend_free(blend);

    /* And one whose handles alone are outside leaves the view box as it is. */
    blend = blend_of("<svg viewBox=\"0 0 100 100\">"
                     "<path d=\"M10 10 L90 10 L90 90 C60 102 40 102 10 90 Z\"/></svg>");
    blend_set_preview(blend, "A");
    svg = line_svg(blend);
    assert_attribute(svg, "viewBox", "0 0 100 100");
    g_free(svg);
    blend_free(blend);

    /* A curve that turns back twice across the box, past both its sides. */
    blend = blend_of("<svg viewBox=\"0 0 100 100\">"
                     "<path d=\"M50 10 L60 10 L60 90 L50 90 C-310 60 410 40 50 10 Z\"/></svg>");
    blend_set_preview(blend, "A");
    svg = line_svg(blend);
    char *view_box = attribute(svg, "viewBox", 0);
    char **box = g_strsplit(view_box, " ", -1);
    double left = g_ascii_strtod(box[0], NULL), width = g_ascii_strtod(box[2], NULL);
    /* The furthest left and right of the curve, found by walking it. */
    double low = 50, high = 50;
    for (int k = 0; k <= 100000; k++) {
        double x = glyph_edge_point(blend->instance, 3, k / 100000.0).x;
        low = MIN(low, x);
        high = MAX(high, x);
    }
    g_assert_cmpfloat(low, <, -1);
    g_assert_cmpfloat(high, >, 101);
    g_assert_cmpfloat_with_epsilon(left, low, 1e-6);
    g_assert_cmpfloat_with_epsilon(left + width, high, 1e-6);
    g_strfreev(box);
    g_free(view_box);
    g_free(svg);
    blend_free(blend);
}

static void test_text_without_letters_has_nothing_to_export(void)
{
    Blend *blend = blend_of(NULL);
    blend_set_preview(blend, "   ");
    g_assert_null(line_svg(blend));
    blend_free(blend);
}

/* What an export is made of: its elements by name, and whatever is in it
 * that is not an element. */
typedef struct {
    GString *elements;   /* each element's name and its attributes' names, in order */
    GString *text;       /* text between the elements, less white space */
    gboolean other;      /* a comment, a processing instruction or the like */
} Contents;

static void contents_start(GMarkupParseContext *context, const char *element_name,
                           const char **attribute_names, const char **attribute_values,
                           gpointer user_data, GError **error)
{
    Contents *contents = user_data;
    g_string_append_printf(contents->elements, "<%s", element_name);
    for (int i = 0; attribute_names[i]; i++)
        g_string_append_printf(contents->elements, " %s", attribute_names[i]);
    g_string_append_c(contents->elements, '>');
}

static void contents_text(GMarkupParseContext *context, const char *text, gsize length,
                          gpointer user_data, GError **error)
{
    Contents *contents = user_data;
    for (gsize i = 0; i < length; i++) {
        if (!g_ascii_isspace(text[i]))
            g_string_append_c(contents->text, text[i]);
    }
}

static void contents_passthrough(GMarkupParseContext *context, const char *text, gsize length,
                                 gpointer user_data, GError **error)
{
    Contents *contents = user_data;
    contents->other = TRUE;
}

/* An export is for handing on: it holds the letters' outlines and nothing
 * of the glyph they were made from. */
static void test_an_export_is_outlines_and_nothing_else(void)
{
    Blend *blend = blend_of(NULL);
    blend_set_weight(blend, 0.35);
    blend_make_curve(blend, 1);
    blend_move_point(blend, 2, (GlyphPoint){74, 6});
    blend_set_preview(blend, "MY word");
    char *svg = line_svg(blend);

    static const GMarkupParser parser = {
        .start_element = contents_start,
        .text = contents_text,
        .passthrough = contents_passthrough,
    };
    Contents contents = {g_string_new(NULL), g_string_new(NULL), FALSE};
    GMarkupParseContext *context = g_markup_parse_context_new(&parser, 0, &contents, NULL);
    GError *error = NULL;
    g_markup_parse_context_parse(context, svg, -1, &error);
    g_assert_no_error(error);
    g_markup_parse_context_end_parse(context, &error);
    g_assert_no_error(error);
    g_markup_parse_context_free(context);

    /* The six letters, each a path with its outline and how to fill it. */
    GString *expected = g_string_new("<svg xmlns viewBox width height>");
    for (int k = 0; k < 6; k++)
        g_string_append(expected, "<path fill-rule d>");
    g_assert_cmpstr(contents.elements->str, ==, expected->str);
    g_assert_cmpstr(contents.text->str, ==, "");
    g_assert_false(contents.other);
    g_string_free(expected, TRUE);
    g_string_free(contents.elements, TRUE);
    g_string_free(contents.text, TRUE);

    /* Neither the word, the weight nor a master is in it anywhere. */
    char weight[G_ASCII_DTOSTR_BUF_SIZE];
    glyph_format_number(weight, sizeof weight, blend->weight);
    char *light = glyph_path_data(blend->light);
    char *heavy = glyph_path_data(blend->heavy);
    g_assert_null(strstr(svg, "MY"));
    g_assert_null(strstr(svg, "word"));
    g_assert_null(strstr(svg, weight));
    g_assert_null(strstr(svg, light));
    g_assert_null(strstr(svg, heavy));
    g_free(heavy);
    g_free(light);
    g_free(svg);
    blend_free(blend);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/line/text-measured-in-glyphs", test_text_is_measured_in_glyphs);
    g_test_add_func("/line/untyped", test_untyped_line_is_the_glyph_four_times);
    g_test_add_func("/line/current-weight", test_line_is_set_at_the_current_weight);
    g_test_add_func("/line/letters-and-spaces", test_letters_and_spaces_keep_their_places);
    g_test_add_func("/line/curves", test_curves_are_exported_as_curves);
    g_test_add_func("/line/fill-rule", test_fill_rule_is_the_glyphs);
    g_test_add_func("/line/view-box-grows", test_view_box_grows_to_hold_letters_that_reach_past_it);
    g_test_add_func("/line/nothing-to-export", test_text_without_letters_has_nothing_to_export);
    g_test_add_func("/line/outlines-and-nothing-else", test_an_export_is_outlines_and_nothing_else);
    return g_test_run();
}
