#include <glib.h>
#include <string.h>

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
    /* Every edge is straight. */
    for (gsize i = 0; i < glyph->n_points; i++)
        g_assert_false(glyph->control[i]);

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
    assert_rejected(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 Q1 1 2 2 L0 2 Z\""));
    assert_rejected(SVG("viewBox=\"0 0 10 10\"", "d=\"M0 0 C1 1 2 2 3 Z\""));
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
    g_assert_cmpuint(glyph_insert_point(glyph, 1, 0.5), ==, 2);
    g_assert_cmpuint(glyph->n_points, ==, 8);
    assert_point(glyph, 1, 10, 0);
    assert_point(glyph, 2, 10, 5);
    assert_point(glyph, 3, 10, 10);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 5);

    /* On the outer contour's closing edge: the point joins that contour
     * rather than becoming the first point of the hole. */
    g_assert_cmpuint(glyph_insert_point(glyph, 4, 0.25), ==, 5);
    g_assert_cmpuint(glyph->n_points, ==, 9);
    g_assert_cmpuint(glyph_contour_end(glyph, 0), ==, 6);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 6);
    g_assert_cmpuint(glyph_contour_of(glyph, 5), ==, 0);
    assert_point(glyph, 5, 0, 7.5);
    assert_point(glyph, 6, 3, 3);

    /* On the last contour's closing edge. */
    g_assert_cmpuint(glyph_insert_point(glyph, 8, 0.5), ==, 9);
    g_assert_cmpuint(glyph->n_points, ==, 10);
    g_assert_cmpuint(glyph_contour_end(glyph, 1), ==, 10);
    g_assert_cmpuint(glyph_contour_of(glyph, 9), ==, 1);
    assert_point(glyph, 9, 4, 5);
    for (gsize i = 0; i < glyph->n_points; i++)
        g_assert_false(glyph->control[i]);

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
    g_assert_cmpuint(glyph_insert_point(glyph, 5, 0.5), ==, 6);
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
            gsize added = glyph_insert_point(glyph, side, along[k]);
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

static void assert_kinds(const Glyph *glyph, const char *kinds)
{
    /* One letter for each point: c for a corner, h for a control point. */
    g_assert_cmpuint(glyph->n_points, ==, strlen(kinds));
    for (gsize i = 0; i < glyph->n_points; i++)
        g_assert_true(glyph->control[i] == (kinds[i] == 'h'));
}

static void assert_near(const Glyph *glyph, gsize index, double x, double y)
{
    g_assert_cmpuint(index, <, glyph->n_points);
    g_assert_cmpfloat_with_epsilon(glyph->points[index].x, x, 1e-9);
    g_assert_cmpfloat_with_epsilon(glyph->points[index].y, y, 1e-9);
}

static void test_curves(void)
{
    /* Absolute, then relative to where each curve starts, then with more
     * than one curve to a command. */
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"",
                                "d=\"M0 10 C0 4 4 0 10 0 c6 0 10 4 10 10 L10 20 Z "
                                "M5 5 c1 0 2 1 2 2 -1 0 -2 -1 -2 -2 z\""));
    g_assert_cmpuint(glyph->n_contours, ==, 2);
    assert_kinds(glyph, "chhchhcc" "chhchh");
    assert_point(glyph, 1, 0, 4);
    assert_point(glyph, 2, 4, 0);
    assert_point(glyph, 3, 10, 0);
    assert_point(glyph, 4, 16, 0);
    assert_point(glyph, 5, 20, 4);
    assert_point(glyph, 6, 20, 10);
    assert_point(glyph, 7, 10, 20);

    /* A curve that returns to the contour's first corner is its closing
     * edge: the corner is not there twice, and the control points stay. */
    g_assert_cmpuint(glyph->contour_starts[1], ==, 8);
    assert_point(glyph, 8, 5, 5);
    assert_point(glyph, 9, 6, 5);
    assert_point(glyph, 10, 7, 6);
    assert_point(glyph, 11, 7, 7);
    assert_point(glyph, 12, 6, 7);
    assert_point(glyph, 13, 5, 6);

    /* Each control point goes with the corner at its end of the curve. */
    gsize controls[2] = {99, 99};
    g_assert_cmpuint(glyph_corner_controls(glyph, 0, controls), ==, 1);
    g_assert_cmpuint(controls[0], ==, 1);
    g_assert_cmpuint(glyph_corner_controls(glyph, 3, controls), ==, 2);
    g_assert_cmpuint(controls[0], ==, 4);
    g_assert_cmpuint(controls[1], ==, 2);
    g_assert_cmpuint(glyph_corner_controls(glyph, 7, controls), ==, 0);
    g_assert_cmpuint(glyph_corner_controls(glyph, 8, controls), ==, 2);
    g_assert_cmpuint(controls[0], ==, 9);
    g_assert_cmpuint(controls[1], ==, 13);
    g_assert_cmpuint(glyph_control_corner(glyph, 1), ==, 0);
    g_assert_cmpuint(glyph_control_corner(glyph, 2), ==, 3);
    g_assert_cmpuint(glyph_control_corner(glyph, 12), ==, 11);
    g_assert_cmpuint(glyph_control_corner(glyph, 13), ==, 8);

    glyph_free(glyph);
}

/* A curve from (0,0) round to (10,10), then straight down, back along the
 * bottom and up to the start: corners 0, 3, 4 and 5, with the curve's
 * control points 1 and 2. A triangular hole [6,9) is inside it. */
#define CURVED_CORNER \
    SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 C6 0 10 4 10 10 L10 20 L0 20 Z M2 12 L6 12 L4 16 Z\"")

static void test_nearest_edge_on_a_curve(void)
{
    Glyph *glyph = parse_ok(CURVED_CORNER);
    gsize edge = 99;
    double t = -1;

    /* Halfway along its parameter the curve is at (7.25, 2.75). */
    assert_on_edge(glyph, 0, 0, 0, 0);
    assert_on_edge(glyph, 0, 0.5, 7.25, 2.75);
    assert_on_edge(glyph, 0, 1, 10, 10);
    /* The edge after it is named by the corner the curve ends at. */
    assert_on_edge(glyph, 3, 0.5, 10, 15);

    /* From just off the curve, at right angles to it there. */
    g_assert_true(glyph_nearest_edge(glyph, 7.25 + 0.3, 2.75 - 0.3, 1, &edge, &t));
    g_assert_cmpuint(edge, ==, 0);
    g_assert_cmpfloat_with_epsilon(t, 0.5, 1e-6);

    /* The straight line between the curve's ends is not the edge, and nor
     * are the lines to its control points. */
    edge = 99;
    g_assert_false(glyph_nearest_edge(glyph, 5, 5, 1, &edge, &t));
    g_assert_false(glyph_nearest_edge(glyph, 3, -1, 0.5, &edge, &t));
    g_assert_cmpuint(edge, ==, 99);

    /* Edges start at corners only. */
    g_assert_true(glyph_nearest_edge(glyph, 10.2, 12, 1, &edge, &t));
    g_assert_cmpuint(edge, ==, 3);
    g_assert_true(glyph_nearest_edge(glyph, -0.2, 5, 1, &edge, &t));
    g_assert_cmpuint(edge, ==, 5);
    assert_on_edge(glyph, edge, t, 0, 5);

    glyph_free(glyph);
}

static void test_insert_point_on_a_curve(void)
{
    const double splits[] = {0.25, 0.5, 1.0 / 3, 0.9};
    for (gsize k = 0; k < G_N_ELEMENTS(splits); k++) {
        Glyph *glyph = parse_ok(CURVED_CORNER);
        Glyph *whole = glyph_copy(glyph);
        double at = splits[k];
        GlyphPoint on_curve = glyph_edge_point(glyph, 0, at);

        /* The curve becomes two, which meet at the new corner. */
        g_assert_cmpuint(glyph_insert_point(glyph, 0, at), ==, 3);
        assert_kinds(glyph, "chhchhcccccc");
        g_assert_cmpuint(glyph->contour_starts[1], ==, 9);
        assert_point(glyph, 0, 0, 0);
        assert_point(glyph, 3, on_curve.x, on_curve.y);
        assert_point(glyph, 6, 10, 10);
        assert_point(glyph, 7, 10, 20);
        assert_point(glyph, 9, 2, 12);

        /* Between them they trace the curve that was there. */
        for (int step = 0; step <= 20; step++) {
            double t = step / 20.0;
            GlyphPoint was = glyph_edge_point(whole, 0, t);
            GlyphPoint now = t <= at ? glyph_edge_point(glyph, 0, t / at)
                                     : glyph_edge_point(glyph, 3, (t - at) / (1 - at));
            g_assert_cmpfloat_with_epsilon(now.x, was.x, 1e-9);
            g_assert_cmpfloat_with_epsilon(now.y, was.y, 1e-9);
        }

        /* They meet smoothly, so taking the corner out again leaves the one
         * curve as it was. */
        g_assert_cmpint(glyph_need_for_point(glyph, 3), ==, GLYPH_NEED_NONE);
        g_assert_true(glyph_delete_point(glyph, 3));
        assert_kinds(glyph, "chhcccccc");
        g_assert_cmpuint(glyph->contour_starts[1], ==, 6);
        for (gsize i = 0; i < whole->n_points; i++)
            assert_near(glyph, i, whole->points[i].x, whole->points[i].y);

        glyph_free(whole);
        glyph_free(glyph);
    }

    /* The same on a closing curve, the last edge of the last contour. */
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 L10 0 L10 10 C10 16 6 20 0 20 C0 14 0 6 0 0 Z\""));
    assert_kinds(glyph, "ccchhchh");
    g_assert_cmpuint(glyph_insert_point(glyph, 5, 0.5), ==, 8);
    assert_kinds(glyph, "ccchhchhchh");
    assert_point(glyph, 6, 0, 17);
    assert_point(glyph, 8, 0, 10);
    assert_point(glyph, 10, 0, 3);
    glyph_free(glyph);
}

static void test_delete_point_beside_a_curve(void)
{
    /* A control point is not there to delete: its curve needs both. */
    Glyph *glyph = parse_ok(CURVED_CORNER);
    g_assert_cmpint(glyph_need_for_point(glyph, 1), ==, GLYPH_NEED_CURVE);
    g_assert_cmpint(glyph_need_for_point(glyph, 2), ==, GLYPH_NEED_CURVE);
    g_assert_false(glyph_delete_point(glyph, 1));
    g_assert_cmpuint(glyph->n_points, ==, 9);

    /* The corner a curve ends at: the curve keeps its control points and
     * runs on to the next corner. */
    g_assert_true(glyph_delete_point(glyph, 3));
    assert_kinds(glyph, "chhccccc");
    assert_point(glyph, 1, 6, 0);
    assert_point(glyph, 2, 10, 4);
    assert_point(glyph, 3, 10, 20);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 5);

    /* The corner a curve starts at, the contour's first: the curve runs
     * from the corner before, which is the contour's last, and the contour
     * starts at the next corner still there. */
    g_assert_true(glyph_delete_point(glyph, 0));
    assert_kinds(glyph, "cchhccc");
    assert_point(glyph, 0, 10, 20);
    assert_point(glyph, 1, 0, 20);
    assert_point(glyph, 2, 6, 0);
    assert_point(glyph, 3, 10, 4);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 4);
    assert_point(glyph, 4, 2, 12);

    /* Two corners and a curve still enclose something, and so does one
     * corner with a curve that leaves it and comes back. That last corner
     * stays. */
    g_assert_true(glyph_delete_point(glyph, 0));
    assert_kinds(glyph, "chhccc");
    assert_point(glyph, 0, 0, 20);
    g_assert_cmpint(glyph_need_for_point(glyph, 0), ==, GLYPH_NEED_CORNERS);
    g_assert_false(glyph_delete_point(glyph, 0));
    g_assert_cmpuint(glyph->n_points, ==, 6);
    glyph_free(glyph);

    /* Two curves that meet at an angle: the one left has the control point
     * at each of its ends, where they were. */
    glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 C0 4 4 8 8 8 C8 4 12 0 16 0 Z\""));
    assert_kinds(glyph, "chhchhc");
    g_assert_true(glyph_delete_point(glyph, 3));
    assert_kinds(glyph, "chhc");
    assert_point(glyph, 1, 0, 4);
    assert_point(glyph, 2, 12, 0);
    assert_point(glyph, 3, 16, 0);

    /* Control points count towards being flat. With both of them on the
     * line between the two corners the contour has no area to lose. */
    glyph->points[1] = (GlyphPoint){4, 0};
    for (gsize i = 0; i < 4; i++)
        g_assert_cmpint(glyph_need_for_point(glyph, i), ==, glyph->control[i] ? GLYPH_NEED_CURVE : GLYPH_NEED_NONE);

    /* A third corner off that line is then all that gives it any, and with
     * one control point off the line as well it is not. */
    g_assert_cmpuint(glyph_insert_point(glyph, 3, 0.5), ==, 4);
    glyph->points[4].y = 5;
    g_assert_cmpint(glyph_need_for_point(glyph, 4), ==, GLYPH_NEED_AREA);
    g_assert_cmpint(glyph_need_for_point(glyph, 3), ==, GLYPH_NEED_NONE);
    glyph->points[2].y = 3;
    g_assert_cmpint(glyph_need_for_point(glyph, 4), ==, GLYPH_NEED_NONE);
    glyph_free(glyph);
}

static void test_make_curve(void)
{
    Glyph *glyph = parse_ok(SQUARE_WITH_HOLE);
    for (gsize i = 0; i < 4; i++)
        g_assert_false(glyph_edge_is_curve(glyph, i));

    /* Mid-contour: the control points are on the edge, a third of the way
     * in from each end, and the points after them move up. */
    glyph_make_curve(glyph, 1);
    assert_kinds(glyph, "cchhcc" "ccc");
    g_assert_true(glyph_edge_is_curve(glyph, 1));
    g_assert_false(glyph_edge_is_curve(glyph, 0));
    g_assert_false(glyph_edge_is_curve(glyph, 4));
    assert_point(glyph, 1, 10, 0);
    assert_near(glyph, 2, 10, 10.0 / 3);
    assert_near(glyph, 3, 10, 20.0 / 3);
    assert_point(glyph, 4, 10, 10);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 6);
    assert_point(glyph, 6, 3, 3);
    /* The curve is the line that was there, at the same pace along it. */
    for (int step = 0; step <= 10; step++)
        assert_on_edge(glyph, 1, step / 10.0, 10, step);

    /* A contour's closing edge: its control points are the contour's last
     * points, and the next contour starts after them. */
    glyph_make_curve(glyph, 5);
    assert_kinds(glyph, "cchhcchh" "ccc");
    assert_near(glyph, 6, 0, 20.0 / 3);
    assert_near(glyph, 7, 0, 10.0 / 3);
    g_assert_cmpuint(glyph->contour_starts[1], ==, 8);
    glyph_make_curve(glyph, 10);
    assert_kinds(glyph, "cchhcchh" "ccchh");
    assert_near(glyph, 11, 5 - 2.0 / 3, 7 - 4.0 / 3);
    assert_near(glyph, 12, 3 + 2.0 / 3, 3 + 4.0 / 3);

    /* Straight again, each is the edge it was, wherever its control points
     * had got to. */
    glyph->points[2] = (GlyphPoint){15, 2};
    g_assert_cmpint(glyph_need_for_curve(glyph, 1), ==, GLYPH_NEED_NONE);
    glyph_make_straight(glyph, 1);
    assert_kinds(glyph, "cccchh" "ccchh");
    g_assert_cmpuint(glyph->contour_starts[1], ==, 6);
    glyph_make_straight(glyph, 8);
    glyph_make_straight(glyph, 3);
    Glyph *square = parse_ok(SQUARE_WITH_HOLE);
    g_assert_cmpuint(glyph->n_points, ==, square->n_points);
    g_assert_cmpuint(glyph->contour_starts[1], ==, square->contour_starts[1]);
    for (gsize i = 0; i < square->n_points; i++) {
        assert_point(glyph, i, square->points[i].x, square->points[i].y);
        g_assert_false(glyph->control[i]);
    }
    glyph_free(square);
    glyph_free(glyph);

    /* A curve stays a curve when it is all that gives its contour an
     * area: here, when the corner off the line between its ends has gone. */
    glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 C4 6 12 6 16 0 L8 -4 Z\""));
    g_assert_cmpint(glyph_need_for_curve(glyph, 0), ==, GLYPH_NEED_NONE);
    g_assert_true(glyph_delete_point(glyph, 4));
    assert_kinds(glyph, "chhc");
    g_assert_cmpint(glyph_need_for_curve(glyph, 0), ==, GLYPH_NEED_CORNERS);
    g_assert_cmpuint(glyph_insert_point(glyph, 3, 0.5), ==, 4);
    g_assert_cmpint(glyph_need_for_curve(glyph, 0), ==, GLYPH_NEED_AREA);
    glyph_free(glyph);
}

static void test_make_plain(void)
{
    Glyph *glyph = parse_ok(CURVED_CORNER);
    gsize index = 99;

    /* The curve's first corner has the one control point, its second the
     * other, and the corners between straight edges none. */
    g_assert_false(glyph_corner_is_plain(glyph, 0));
    g_assert_false(glyph_corner_is_plain(glyph, 3));
    g_assert_true(glyph_corner_is_plain(glyph, 4));
    g_assert_false(glyph_control_is_dropped(glyph, 1));
    g_assert_cmpint(glyph_need_for_controls(glyph, 0), ==, GLYPH_NEED_NONE);

    /* Made plain, the corner has its control point on it. The curve is
     * still a curve, bent by the control point at its other end, which
     * stays where it was. */
    glyph_make_plain(glyph, 0);
    assert_kinds(glyph, "chhccc" "ccc");
    assert_point(glyph, 1, 0, 0);
    assert_point(glyph, 2, 10, 4);
    g_assert_true(glyph_corner_is_plain(glyph, 0));
    g_assert_true(glyph_control_is_dropped(glyph, 1));
    g_assert_false(glyph_control_is_dropped(glyph, 2));
    g_assert_false(glyph_corner_is_plain(glyph, 3));
    g_assert_true(glyph_edge_is_curve(glyph, 0));
    assert_on_edge(glyph, 0, 0.5, 5, 2.75);

    /* The dropped control point is not there to pick up: the corner is. */
    g_assert_true(glyph_nearest_point(glyph, 0.2, 0.1, 1, &index));
    g_assert_cmpuint(index, ==, 0);
    g_assert_true(glyph_nearest_point(glyph, 9.8, 4.1, 1, &index));
    g_assert_cmpuint(index, ==, 2);

    /* The edge that reaches each corner, round to the closing edge. */
    g_assert_cmpuint(glyph_edge_before(glyph, 3), ==, 0);
    g_assert_cmpuint(glyph_edge_before(glyph, 4), ==, 3);
    g_assert_cmpuint(glyph_edge_before(glyph, 0), ==, 5);
    g_assert_cmpuint(glyph_edge_before(glyph, 6), ==, 8);
    glyph_free(glyph);

    /* A corner between two curves, the second of which closes the contour,
     * has a control point of each. */
    glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 L10 0 L10 10 C10 16 6 20 0 20 C0 14 0 6 0 0 Z\""));
    g_assert_cmpuint(glyph_edge_before(glyph, 0), ==, 5);
    g_assert_cmpuint(glyph_edge_before(glyph, 5), ==, 2);
    glyph_make_plain(glyph, 5);
    assert_point(glyph, 3, 10, 16);
    assert_point(glyph, 4, 0, 20);
    assert_point(glyph, 5, 0, 20);
    assert_point(glyph, 6, 0, 20);
    assert_point(glyph, 7, 0, 6);
    g_assert_true(glyph_corner_is_plain(glyph, 5));
    g_assert_false(glyph_corner_is_plain(glyph, 0));
    glyph_make_plain(glyph, 0);
    assert_point(glyph, 7, 0, 0);
    glyph_free(glyph);

    /* Its control points stay out when they are all that keeps the corner's
     * contour off one line. */
    glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 C4 6 12 0 16 0 Z\""));
    g_assert_cmpint(glyph_need_for_controls(glyph, 0), ==, GLYPH_NEED_AREA);
    g_assert_cmpint(glyph_need_for_controls(glyph, 3), ==, GLYPH_NEED_NONE);
    glyph_free(glyph);
}

static char *round_trip(const char *written, const char *kinds)
{
    /* Reads path data as a saved glyph's is read, and writes it again. */
    GError *error = NULL;
    Glyph *glyph = parse_ok(SVG("viewBox=\"0 0 20 20\"", "d=\"M0 0 L1 0 L1 1 Z\""));
    g_assert_true(glyph_set_path_data(glyph, written, &error));
    g_assert_no_error(error);
    assert_kinds(glyph, kinds);
    char *again = glyph_path_data(glyph);
    glyph_free(glyph);
    return again;
}

static void test_path_data_keeps_every_point(void)
{
    static const struct {
        const char *written, *kinds;
    } outlines[] = {
        /* A curve in the middle of a contour, and one that closes it. */
        {"M0 0 C6 0 10 4 10 10 L10 20 L0 20 Z", "chhccc"},
        {"M0 0 L10 0 C10 6 6 10 0 10 C0 6 0.1 3 0 0 Z", "cchhchh"},
        /* A last corner lying on the first is a point of its own, whether
         * the contour has only straight edges or a curve as well, */
        {"M0 0 L10 0 L10 10 L0 0 Z", "cccc"},
        {"M0 0 C6 0 10 4 10 10 L0 0 L0 0 Z", "chhcc"},
        /* even when it is a curve that ends on it, */
        {"M0 0 L10 0 C10 6 6 10 0 0 L0 0 Z", "cchhc"},
        /* and even when the corner before it lies there too. */
        {"M0 0 C10 6 6 10 0 0 L0 0 L0 0 Z", "chhcc"},
        /* A control point dropped on its corner is still a point. */
        {"M0 0 C0 0 10 4 10 10 L0 10 Z", "chhcc"},
        {"M0 0 L10 0 C10 6 0 0 0 0 Z", "cchh"},
        /* One corner, and a curve that leaves it and comes back. */
        {"M0 0 C10 0 0 10 0 0 Z", "chh"},
        {"M0 0 L1 0 L1 1 Z M5 5 C6 5 7 6 7 7 C6 7 5 6 5 5 Z M9 9 L9 8 L8 9 L9 9 Z", "ccc" "chhchh" "cccc"},
    };
    for (gsize k = 0; k < G_N_ELEMENTS(outlines); k++) {
        char *again = round_trip(outlines[k].written, outlines[k].kinds);
        g_assert_cmpstr(again, ==, outlines[k].written);
        g_free(again);
    }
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
    g_test_add_func("/glyph/curves", test_curves);
    g_test_add_func("/glyph/nearest-edge-on-a-curve", test_nearest_edge_on_a_curve);
    g_test_add_func("/glyph/insert-point-on-a-curve", test_insert_point_on_a_curve);
    g_test_add_func("/glyph/delete-point-beside-a-curve", test_delete_point_beside_a_curve);
    g_test_add_func("/glyph/make-curve", test_make_curve);
    g_test_add_func("/glyph/make-plain", test_make_plain);
    g_test_add_func("/glyph/path-data-keeps-every-point", test_path_data_keeps_every_point);
    return g_test_run();
}
