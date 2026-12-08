#include <glib.h>

#include "glyph.h"

#define SVG(attrs, d) \
    "<svg xmlns=\"http://www.w3.org/2000/svg\" " attrs "><path " d "/></svg>"

static Glyph *parse_ok(const char *text)
{
    GError *error = NULL;
    Glyph *glyph = glyph_parse_svg(text, -1, &error);
    g_assert_no_error(error);
    g_assert_nonnull(glyph);
    return glyph;
}

static void assert_point(const Glyph *glyph, gsize index, double x, double y)
{
    g_assert_cmpuint(index, <, glyph->n_points);
    g_assert_cmpfloat(glyph->points[index].x, ==, x);
    g_assert_cmpfloat(glyph->points[index].y, ==, y);
}

static void test_fixture(void)
{
    GError *error = NULL;
    Glyph *glyph = glyph_load_svg("fixtures/glyph-A.svg", &error);
    g_assert_no_error(error);

    g_assert_cmpfloat(glyph->view_x, ==, 0);
    g_assert_cmpfloat(glyph->view_y, ==, 0);
    g_assert_cmpfloat(glyph->view_w, ==, 160);
    g_assert_cmpfloat(glyph->view_h, ==, 180);
    g_assert_true(glyph->even_odd);

    g_assert_cmpuint(glyph->n_contours, ==, 2);
    g_assert_cmpuint(glyph->n_points, ==, 11);
    g_assert_cmpuint(glyph->contour_starts[0], ==, 0);
    g_assert_cmpuint(glyph_contour_end(glyph, 0), ==, 8);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 8);
    g_assert_cmpuint(glyph_contour_end(glyph, 1), ==, 11);
    assert_point(glyph, 0, 14, 160);
    assert_point(glyph, 7, 39, 160);
    assert_point(glyph, 8, 61, 99);
    assert_point(glyph, 10, 80, 45);

    glyph_free(glyph);
}

static void test_relative_and_axis_commands(void)
{
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 10 10\"", "d=\"m1,1 h4 v4 l-4 0 z m5 5 2 0 0 2z\""));

    g_assert_false(glyph->even_odd);
    g_assert_cmpuint(glyph->n_contours, ==, 2);
    g_assert_cmpuint(glyph->n_points, ==, 7);
    assert_point(glyph, 1, 5, 1);
    assert_point(glyph, 2, 5, 5);
    assert_point(glyph, 3, 1, 5);
    /* A relative moveto after closing starts from the contour's first point. */
    assert_point(glyph, 4, 6, 6);
    assert_point(glyph, 5, 8, 6);
    assert_point(glyph, 6, 8, 8);

    glyph_free(glyph);
}

static void test_duplicate_closing_point_is_dropped(void)
{
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 L4 0 L4 4 L0 0 Z\""));
    g_assert_cmpuint(glyph->n_points, ==, 3);
    glyph_free(glyph);
}

static void test_view_box_falls_back_to_bounds(void)
{
    Glyph *glyph = parse_ok(SVG("", "d=\"M2 3 L12 3 L12 23 Z\""));
    g_assert_cmpfloat(glyph->view_x, ==, 2);
    g_assert_cmpfloat(glyph->view_y, ==, 3);
    g_assert_cmpfloat(glyph->view_w, ==, 10);
    g_assert_cmpfloat(glyph->view_h, ==, 20);
    glyph_free(glyph);
}

static void assert_rejected(const char *text)
{
    GError *error = NULL;
    Glyph *glyph = glyph_parse_svg(text, -1, &error);
    g_assert_null(glyph);
    g_assert_nonnull(error);
    g_error_free(error);
}

static void test_rejects_what_it_cannot_draw(void)
{
    assert_rejected(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 C1 1 2 2 3 3 Z\""));
    assert_rejected(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 L4 Z\""));
    assert_rejected(SVG("viewBox=\"0 0 10 10\"", "d=\"0 0 L4 4 L4 0 Z\""));
    assert_rejected(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 L4 4\""));
    assert_rejected(SVG("viewBox=\"0 0 0 10\"", "d=\"M0 0 L4 4 L4 0 Z\""));
    assert_rejected("<svg xmlns=\"http://www.w3.org/2000/svg\"/>");
    assert_rejected("not svg");
}

static void test_nearest_point(void)
{
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 L10 0 L10 10 L0 10 Z\""));
    gsize index = 99;

    g_assert_true(glyph_nearest_point(glyph, 9, 1, 2, &index));
    g_assert_cmpuint(index, ==, 1);
    /* Within reach of two corners: the closer one wins. */
    g_assert_true(glyph_nearest_point(glyph, 10, 6, 8, &index));
    g_assert_cmpuint(index, ==, 2);

    index = 99;
    g_assert_false(glyph_nearest_point(glyph, 5, 5, 2, &index));
    g_assert_cmpuint(index, ==, 99);

    glyph_free(glyph);
}

/* A square [0,8) with a triangular hole [8,11) inside it. */
#define SQUARE_WITH_HOLE \
    SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 L10 0 L10 10 L0 10 Z M3 3 L7 3 L5 7 Z\"")

static void assert_on_edge(const Glyph *glyph, gsize edge, double t, double x, double y)
{
    GlyphPoint point = glyph_edge_point(glyph, edge, t);
    g_assert_cmpfloat_with_epsilon(point.x, x, 1e-9);
    g_assert_cmpfloat_with_epsilon(point.y, y, 1e-9);
}

static void test_nearest_edge(void)
{
    Glyph *glyph = parse_ok(SQUARE_WITH_HOLE);
    gsize edge = 99;
    double t = -1;

    g_assert_true(glyph_nearest_edge(glyph, 10.5, 4, 1, &edge, &t));
    g_assert_cmpuint(edge, ==, 1);
    g_assert_cmpfloat_with_epsilon(t, 0.4, 1e-9);
    assert_on_edge(glyph, edge, t, 10, 4);

    /* The closing edge runs from a contour's last point back to its first. */
    g_assert_true(glyph_nearest_edge(glyph, -0.5, 6, 1, &edge, &t));
    g_assert_cmpuint(edge, ==, 3);
    assert_on_edge(glyph, edge, t, 0, 6);
    g_assert_true(glyph_nearest_edge(glyph, 3.9, 5.2, 0.5, &edge, &t));
    g_assert_cmpuint(edge, ==, 6);
    assert_on_edge(glyph, 6, 0.5, 4, 5);

    /* Past the end of an edge, the closest position is its end point. */
    g_assert_true(glyph_nearest_edge(glyph, 11, -0.5, 2, &edge, &t));
    assert_on_edge(glyph, edge, t, 10, 0);

    edge = 99;
    g_assert_false(glyph_nearest_edge(glyph, 15, 15, 2, &edge, &t));
    g_assert_cmpuint(edge, ==, 99);

    glyph_free(glyph);
}

static void test_insert_point(void)
{
    Glyph *glyph = parse_ok(SQUARE_WITH_HOLE);

    /* Mid-contour. */
    g_assert_cmpuint(glyph_insert_point(glyph, 1, (GlyphPoint){12, 5}), ==, 2);
    g_assert_cmpuint(glyph->n_points, ==, 8);
    assert_point(glyph, 1, 10, 0);
    assert_point(glyph, 2, 12, 5);
    assert_point(glyph, 3, 10, 10);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 5);

    /* On the outer contour's closing edge: the point joins that contour
     * rather than becoming the first point of the hole. */
    g_assert_cmpuint(glyph_insert_point(glyph, 4, (GlyphPoint){-2, 5}), ==, 5);
    g_assert_cmpuint(glyph->n_points, ==, 9);
    g_assert_cmpuint(glyph_contour_end(glyph, 0), ==, 6);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 6);
    g_assert_cmpuint(glyph_contour_of(glyph, 5), ==, 0);
    assert_point(glyph, 5, -2, 5);
    assert_point(glyph, 6, 3, 3);

    /* On the last contour's closing edge. */
    g_assert_cmpuint(glyph_insert_point(glyph, 8, (GlyphPoint){4, 5}), ==, 9);
    g_assert_cmpuint(glyph->n_points, ==, 10);
    g_assert_cmpuint(glyph_contour_end(glyph, 1), ==, 10);
    g_assert_cmpuint(glyph_contour_of(glyph, 9), ==, 1);
    assert_point(glyph, 9, 4, 5);

    glyph_free(glyph);
}

static void test_delete_point(void)
{
    Glyph *glyph = parse_ok(SQUARE_WITH_HOLE);

    g_assert_true(glyph_delete_point(glyph, 1));
    g_assert_cmpuint(glyph->n_points, ==, 6);
    g_assert_cmpuint(glyph->n_contours, ==, 2);
    assert_point(glyph, 0, 0, 0);
    assert_point(glyph, 1, 10, 10);
    assert_point(glyph, 2, 0, 10);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 3);
    assert_point(glyph, 3, 3, 3);

    /* Both contours are triangles now; neither gives up another point. */
    for (gsize i = 0; i < 6; i++)
        g_assert_false(glyph_delete_point(glyph, i));
    g_assert_cmpuint(glyph->n_points, ==, 6);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 3);

    /* Deleting a contour's first point leaves the contour starting at the next. */
    g_assert_cmpuint(glyph_insert_point(glyph, 5, (GlyphPoint){4, 5}), ==, 6);
    g_assert_true(glyph_delete_point(glyph, 3));
    g_assert_cmpuint(glyph->n_points, ==, 6);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 3);
    assert_point(glyph, 3, 7, 3);
    assert_point(glyph, 5, 4, 5);

    glyph_free(glyph);
}

/* A triangle [0,3) around a triangular hole [3,6) with the proportions of
 * the fixture's counter, whose sides do not divide evenly. */
#define TRIANGLE_WITH_HOLE \
    SVG("viewBox=\"0 0 200 200\"", "d=\"M0 190 L200 190 L100 0 Z M61 99 L99 99 L80 45 Z\"")

static void test_delete_keeps_a_contour_off_one_line(void)
{
    const double along[] = {0.1, 0.3, 1.0 / 3, 0.5, 0.7};

    /* A point added to one side of the hole lies on that side, give or take
     * rounding. The corner opposite is then the only one off that line. */
    for (gsize side = 3; side < 6; side++) {
        for (gsize k = 0; k < G_N_ELEMENTS(along); k++) {
            Glyph *glyph = parse_ok(TRIANGLE_WITH_HOLE);
            gsize added = glyph_insert_point(glyph, side, glyph_edge_point(glyph, side, along[k]));
            /* The hole is [3,7) now; the corner two on from the added point. */
            gsize opposite = 3 + (added - 3 + 2) % 4;
            GlyphPoint was = glyph->points[opposite];

            g_assert_cmpint(glyph_need_for_point(glyph, opposite), ==, GLYPH_NEED_AREA);
            g_assert_cmpint(glyph_need_for_point(glyph, added), ==, GLYPH_NEED_NONE);
            g_assert_false(glyph_can_delete_point(glyph, opposite));
            g_assert_false(glyph_delete_point(glyph, opposite));
            g_assert_cmpuint(glyph->n_points, ==, 7);
            assert_point(glyph, opposite, was.x, was.y);

            /* The other corners leave a triangle, and the added point the hole as it was. */
            for (gsize i = 3; i < 7; i++)
                g_assert_true(glyph_can_delete_point(glyph, i) == (i != opposite));
            g_assert_true(glyph_delete_point(glyph, added));
            g_assert_cmpuint(glyph->n_points, ==, 6);
            assert_point(glyph, 3, 61, 99);
            assert_point(glyph, 4, 99, 99);
            assert_point(glyph, 5, 80, 45);

            glyph_free(glyph);
        }
    }
}

static void test_flat_contour_gives_up_its_spare_points(void)
{
    /* Four points in a row enclose nothing with or without any one of them. */
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 L4 2 L8 4 L2 1 Z\""));

    for (gsize i = 0; i < 4; i++)
        g_assert_true(glyph_can_delete_point(glyph, i));
    g_assert_true(glyph_delete_point(glyph, 0));
    g_assert_cmpuint(glyph->n_points, ==, 3);
    for (gsize i = 0; i < 3; i++) {
        g_assert_cmpint(glyph_need_for_point(glyph, i), ==, GLYPH_NEED_CORNERS);
        g_assert_false(glyph_delete_point(glyph, i));
    }

    /* Taking a point back does not ask. */
    glyph_remove_point(glyph, 1);
    g_assert_cmpuint(glyph->n_points, ==, 2);
    assert_point(glyph, 0, 4, 2);
    assert_point(glyph, 1, 2, 1);

    glyph_free(glyph);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/glyph/fixture", test_fixture);
    g_test_add_func("/glyph/relative-and-axis-commands", test_relative_and_axis_commands);
    g_test_add_func("/glyph/duplicate-closing-point", test_duplicate_closing_point_is_dropped);
    g_test_add_func("/glyph/view-box-fallback", test_view_box_falls_back_to_bounds);
    g_test_add_func("/glyph/rejects", test_rejects_what_it_cannot_draw);
    g_test_add_func("/glyph/nearest-point", test_nearest_point);
    g_test_add_func("/glyph/nearest-edge", test_nearest_edge);
    g_test_add_func("/glyph/insert-point", test_insert_point);
    g_test_add_func("/glyph/delete-point", test_delete_point);
    g_test_add_func("/glyph/delete-keeps-a-contour-off-one-line", test_delete_keeps_a_contour_off_one_line);
    g_test_add_func("/glyph/flat-contour-gives-up-spare-points", test_flat_contour_gives_up_its_spare_points);
    return g_test_run();
}
