#include <glib.h>
#include <math.h>

#include "blend.h"

#define EPSILON 1e-9

static Blend *blend_of(const char *svg, Glyph **regular)
{
    GError *error = NULL;
    Glyph *glyph = svg ? glyph_parse_svg(svg, -1, &error)
                       : glyph_load_svg("fixtures/glyph-A.svg", &error);
    g_assert_no_error(error);
    Blend *blend = blend_new(glyph);
    if (regular)
        *regular = glyph;
    else
        glyph_free(glyph);
    return blend;
}

static void assert_at(const Glyph *glyph, gsize index, double x, double y)
{
    g_assert_cmpfloat_with_epsilon(glyph->points[index].x, x, EPSILON);
    g_assert_cmpfloat_with_epsilon(glyph->points[index].y, y, EPSILON);
}

static void assert_same_outline(const Glyph *a, const Glyph *b)
{
    g_assert_cmpuint(a->n_points, ==, b->n_points);
    g_assert_cmpuint(a->n_contours, ==, b->n_contours);
    for (gsize c = 0; c < a->n_contours; c++)
        g_assert_cmpuint(a->contour_starts[c], ==, b->contour_starts[c]);
    for (gsize i = 0; i < a->n_points; i++) {
        g_assert_cmpfloat(a->points[i].x, ==, b->points[i].x);
        g_assert_cmpfloat(a->points[i].y, ==, b->points[i].y);
        g_assert_true(a->control[i] == b->control[i]);
    }
}

/* The instance must always be the masters blended at the current weight. */
static void assert_consistent(const Blend *blend)
{
    const Glyph *all[] = {blend->light, blend->heavy, blend->instance};
    for (int k = 1; k < 3; k++) {
        g_assert_cmpuint(all[k]->n_points, ==, all[0]->n_points);
        g_assert_cmpuint(all[k]->n_contours, ==, all[0]->n_contours);
        for (gsize c = 0; c < all[0]->n_contours; c++)
            g_assert_cmpuint(all[k]->contour_starts[c], ==, all[0]->contour_starts[c]);
        for (gsize i = 0; i < all[0]->n_points; i++)
            g_assert_true(all[k]->control[i] == all[0]->control[i]);
    }
    double t = blend->weight;
    for (gsize i = 0; i < blend->instance->n_points; i++) {
        assert_at(blend->instance, i,
                  (1 - t) * blend->light->points[i].x + t * blend->heavy->points[i].x,
                  (1 - t) * blend->light->points[i].y + t * blend->heavy->points[i].y);
    }
}

/* Filled area, taking contour 0 as the outline and any others as holes. */
static double filled_area(const Glyph *glyph)
{
    double total = 0;
    for (gsize c = 0; c < glyph->n_contours; c++) {
        gsize start = glyph->contour_starts[c], end = glyph_contour_end(glyph, c);
        double twice = 0;
        for (gsize i = start; i < end; i++) {
            GlyphPoint a = glyph->points[i];
            GlyphPoint b = glyph->points[i + 1 < end ? i + 1 : start];
            twice += a.x * b.y - b.x * a.y;
        }
        total += c == 0 ? fabs(twice) / 2 : -fabs(twice) / 2;
    }
    return total;
}

static void y_extent(const Glyph *glyph, double *top, double *bottom)
{
    *top = *bottom = glyph->points[0].y;
    for (gsize i = 1; i < glyph->n_points; i++) {
        *top = MIN(*top, glyph->points[i].y);
        *bottom = MAX(*bottom, glyph->points[i].y);
    }
}

static void test_masters_start_from_the_fixture(void)
{
    Glyph *fixture;
    Blend *blend = blend_of(NULL, &fixture);

    /* The fixture is the light master, and the slider starts on it. */
    g_assert_cmpfloat(blend->weight, ==, 0);
    assert_consistent(blend);
    for (gsize i = 0; i < fixture->n_points; i++) {
        g_assert_cmpfloat(blend->light->points[i].x, ==, fixture->points[i].x);
        g_assert_cmpfloat(blend->light->points[i].y, ==, fixture->points[i].y);
        g_assert_cmpfloat(blend->instance->points[i].x, ==, fixture->points[i].x);
        g_assert_cmpfloat(blend->instance->points[i].y, ==, fixture->points[i].y);
    }

    g_assert_cmpfloat(filled_area(blend->heavy), >, 1.3 * filled_area(fixture));

    /* The heavy master stands on the same baseline and reaches the same height. */
    double top, bottom, heavy_top, heavy_bottom;
    y_extent(fixture, &top, &bottom);
    y_extent(blend->heavy, &heavy_top, &heavy_bottom);
    g_assert_cmpfloat_with_epsilon(heavy_top, top, EPSILON);
    g_assert_cmpfloat_with_epsilon(heavy_bottom, bottom, EPSILON);

    /* Strokes thicken: the left foot (points 0 and 7) is 25 wide in the
     * fixture, and the crossbar (counter corner 8 above outline corner 6)
     * is 23 tall. */
    const Glyph *h = blend->heavy;
    g_assert_cmpfloat(h->points[7].x - h->points[0].x, >, 35);
    g_assert_cmpfloat(h->points[6].y - h->points[8].y, >, 30);
    /* The heavy counter is smaller but has not closed up. */
    g_assert_cmpfloat(h->points[9].x - h->points[8].x, >, 10);
    g_assert_cmpfloat(h->points[9].x - h->points[8].x, <, 30);
    g_assert_cmpfloat(h->points[8].y - h->points[10].y, >, 10);

    glyph_free(fixture);
    blend_free(blend);
}

/* The same square drawn in either direction, and with a hole wound either
 * way under either fill rule, must thicken the same way. */
static void test_fill_side_does_not_depend_on_winding(void)
{
    static const char *const squares[] = {
        "<svg viewBox='0 0 40 40'><path d='M10 10 L30 10 L30 30 L10 30 Z'/></svg>",
        "<svg viewBox='0 0 40 40'><path d='M10 10 L10 30 L30 30 L30 10 Z'/></svg>",
    };
    for (gsize k = 0; k < G_N_ELEMENTS(squares); k++) {
        Blend *blend = blend_of(squares[k], NULL);
        /* Width grows; height is held. */
        double left = G_MAXDOUBLE, right = -G_MAXDOUBLE, top, bottom;
        for (gsize i = 0; i < 4; i++) {
            left = MIN(left, blend->heavy->points[i].x);
            right = MAX(right, blend->heavy->points[i].x);
        }
        g_assert_cmpfloat(left, <, 9);
        g_assert_cmpfloat(right, >, 31);
        y_extent(blend->heavy, &top, &bottom);
        g_assert_cmpfloat_with_epsilon(top, 10, EPSILON);
        g_assert_cmpfloat_with_epsilon(bottom, 30, EPSILON);
        g_assert_cmpfloat(filled_area(blend->light), <, filled_area(blend->heavy));
        blend_free(blend);
    }

    static const char *const rings[] = {
        "<svg viewBox='0 0 40 40'><path fill-rule='evenodd' "
        "d='M0 0 L40 0 L40 40 L0 40 Z M10 10 L30 10 L30 30 L10 30 Z'/></svg>",
        "<svg viewBox='0 0 40 40'><path fill-rule='evenodd' "
        "d='M0 0 L40 0 L40 40 L0 40 Z M10 10 L10 30 L30 30 L30 10 Z'/></svg>",
        "<svg viewBox='0 0 40 40'><path "
        "d='M0 0 L40 0 L40 40 L0 40 Z M10 10 L10 30 L30 30 L30 10 Z'/></svg>",
    };
    for (gsize k = 0; k < G_N_ELEMENTS(rings); k++) {
        Blend *blend = blend_of(rings[k], NULL);
        /* The hole (points 4..7), 20 across, closes in as the ring gets heavier. */
        double heavy_hole = fabs(blend->heavy->points[6].x - blend->heavy->points[4].x);
        g_assert_cmpfloat(heavy_hole, <, 17);
        g_assert_cmpfloat(heavy_hole, >, 5);
        /* The outside (points 0..3) grows sideways. */
        g_assert_cmpfloat(fabs(blend->heavy->points[2].x - blend->heavy->points[0].x), >, 43);
        blend_free(blend);
    }
}

static void test_set_weight(void)
{
    Blend *blend = blend_of(NULL, NULL);

    blend_set_weight(blend, 0);
    for (gsize i = 0; i < blend->instance->n_points; i++) {
        g_assert_cmpfloat(blend->instance->points[i].x, ==, blend->light->points[i].x);
        g_assert_cmpfloat(blend->instance->points[i].y, ==, blend->light->points[i].y);
    }
    blend_set_weight(blend, 1);
    for (gsize i = 0; i < blend->instance->n_points; i++) {
        g_assert_cmpfloat(blend->instance->points[i].x, ==, blend->heavy->points[i].x);
        g_assert_cmpfloat(blend->instance->points[i].y, ==, blend->heavy->points[i].y);
    }
    blend_set_weight(blend, 0.25);
    assert_consistent(blend);

    blend_set_weight(blend, 7);
    g_assert_cmpfloat(blend->weight, ==, 1);
    blend_set_weight(blend, -7);
    g_assert_cmpfloat(blend->weight, ==, 0);

    blend_free(blend);
}

static void test_move_point(void)
{
    Blend *blend = blend_of(NULL, NULL);
    GlyphPoint light, heavy;

    /* At an end of the range only that master is edited. */
    blend_set_weight(blend, 0);
    heavy = blend->heavy->points[1];
    blend_move_point(blend, 1, (GlyphPoint){50, 30});
    assert_at(blend->instance, 1, 50, 30);
    assert_at(blend->light, 1, 50, 30);
    assert_at(blend->heavy, 1, heavy.x, heavy.y);
    assert_consistent(blend);

    blend_set_weight(blend, 1);
    light = blend->light->points[2];
    blend_move_point(blend, 2, (GlyphPoint){110, 30});
    assert_at(blend->instance, 2, 110, 30);
    assert_at(blend->heavy, 2, 110, 30);
    assert_at(blend->light, 2, light.x, light.y);
    assert_consistent(blend);

    /* The other master does not move at all, not even by rounding, however
     * many steps a drag at an end takes. */
    for (int end = 0; end <= 1; end++) {
        blend_set_weight(blend, end);
        Glyph *other = glyph_copy(end ? blend->light : blend->heavy);
        for (int step = 1; step <= 50; step++)
            blend_move_point(blend, 6, (GlyphPoint){52 + step / 7.0, 122 - step / 3.0});
        assert_same_outline(end ? blend->light : blend->heavy, other);
        glyph_free(other);
    }

    /* Halfway, both masters move by as much as the instance does. */
    blend_set_weight(blend, 0.5);
    light = blend->light->points[10];
    heavy = blend->heavy->points[10];
    GlyphPoint was = blend->instance->points[10];
    blend_move_point(blend, 10, (GlyphPoint){was.x + 6, was.y - 4});
    assert_at(blend->instance, 10, was.x + 6, was.y - 4);
    assert_at(blend->light, 10, light.x + 6, light.y - 4);
    assert_at(blend->heavy, 10, heavy.x + 6, heavy.y - 4);
    assert_consistent(blend);

    /* Elsewhere the nearer master takes the larger share, and the point
     * still lands where it was put, however many steps the drag takes. */
    blend_set_weight(blend, 0.2);
    light = blend->light->points[5];
    heavy = blend->heavy->points[5];
    was = blend->instance->points[5];
    blend_move_point(blend, 5, (GlyphPoint){was.x + 3, was.y + 1});
    blend_move_point(blend, 5, (GlyphPoint){was.x + 10, was.y + 20});
    assert_at(blend->instance, 5, was.x + 10, was.y + 20);
    assert_consistent(blend);
    double light_move = blend->light->points[5].x - light.x;
    double heavy_move = blend->heavy->points[5].x - heavy.x;
    g_assert_cmpfloat(heavy_move, >, 0);
    g_assert_cmpfloat_with_epsilon(light_move, 4 * heavy_move, EPSILON);

    blend_free(blend);
}

/* The fixture with its apex, the edge from corner 1, made a curve: the curve
 * runs to what is then corner 4, and its control points are 2 and 3. */
static Blend *blend_with_curved_apex(void)
{
    Blend *blend = blend_of(NULL, NULL);
    blend_make_curve(blend, 1);
    return blend;
}

static void test_an_edge_made_a_curve_keeps_its_shape(void)
{
    const double weights[] = {0, 0.3, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_of(NULL, NULL);
        blend_set_weight(blend, weights[k]);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);
        Glyph *instance = glyph_copy(blend->instance);

        /* Both masters and the blend gain the curve's two control points,
         * a third of the way in from each end of the edge that was there. */
        blend_make_curve(blend, 1);
        assert_consistent(blend);
        const Glyph *now[] = {blend->light, blend->heavy, blend->instance};
        const Glyph *before[] = {light, heavy, instance};
        for (gsize m = 0; m < G_N_ELEMENTS(now); m++) {
            GlyphPoint from = before[m]->points[1], to = before[m]->points[2];
            g_assert_cmpuint(now[m]->n_points, ==, 13);
            g_assert_cmpuint(now[m]->contour_starts[1], ==, 10);
            for (gsize i = 0; i < 13; i++)
                g_assert_true(now[m]->control[i] == (i == 2 || i == 3));
            assert_at(now[m], 1, from.x, from.y);
            assert_at(now[m], 2, from.x + (to.x - from.x) / 3, from.y + (to.y - from.y) / 3);
            assert_at(now[m], 3, from.x + 2 * (to.x - from.x) / 3, from.y + 2 * (to.y - from.y) / 3);
            assert_at(now[m], 4, to.x, to.y);
            assert_at(now[m], 12, before[m]->points[10].x, before[m]->points[10].y);
        }
        g_assert_cmpint(blend_need_for_curve(blend, 1), ==, GLYPH_NEED_NONE);

        /* Made straight again, they are as they were. */
        blend_move_point(blend, 2, (GlyphPoint){70, 4});
        g_assert_true(blend_make_straight(blend, 1));
        assert_same_outline(blend->light, light);
        assert_same_outline(blend->heavy, heavy);
        assert_same_outline(blend->instance, instance);

        glyph_free(light);
        glyph_free(heavy);
        glyph_free(instance);
        blend_free(blend);
    }
}

static void test_a_curve_that_keeps_a_contour_open_stays_a_curve(void)
{
    /* The counter (points 8 to 10), with its lower edge made a curve and
     * bent, in the light master only, and its apex then deleted: that
     * curve and the line back along it are all there is to it. */
    const double weights[] = {0, 0.5, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_of(NULL, NULL);
        blend_make_curve(blend, 8);
        blend_move_point(blend, 9, (GlyphPoint){74, 85});
        g_assert_true(blend_delete_point(blend, 12));
        g_assert_cmpuint(blend->instance->n_points, ==, 12);
        blend_set_weight(blend, weights[k]);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);

        /* Straight, it would leave two corners, wherever it is seen from. */
        g_assert_cmpint(blend_need_for_curve(blend, 8), ==, GLYPH_NEED_CORNERS);
        g_assert_false(blend_make_straight(blend, 8));
        assert_same_outline(blend->light, light);
        assert_same_outline(blend->heavy, heavy);
        assert_consistent(blend);

        /* With a corner on the line back, there are three, in a row. That
         * is no loss to the heavy master, whose curve was never bent. */
        g_assert_cmpuint(blend_insert_point(blend, 11, 0.5), ==, 12);
        g_assert_cmpint(blend_need_for_curve(blend, 8), ==,
                        weights[k] == 1 ? GLYPH_NEED_NONE : GLYPH_NEED_AREA);
        g_assert_true(blend_make_straight(blend, 8) == (weights[k] == 1));
        g_assert_cmpuint(blend->light->n_points, ==, weights[k] == 1 ? 11 : 13);
        assert_consistent(blend);

        glyph_free(light);
        glyph_free(heavy);
        blend_free(blend);
    }
}

static void test_a_control_point_moves_alone(void)
{
    /* The apex's curve with a corner added on it: corners 1, 4 and 7, and
     * between them control points 2 and 3, and 5 and 6. The added corner's
     * two, 3 and 5, are in line through it. */
    const double weights[] = {0, 0.3, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        for (gsize moved = 2; moved <= 6; moved += moved == 3 ? 2 : 1) {
            Blend *blend = blend_with_curved_apex();
            blend_move_point(blend, 2, (GlyphPoint){70, 4});
            blend_set_weight(blend, weights[k]);
            g_assert_cmpuint(blend_insert_point(blend, 1, 0.4), ==, 4);
            Glyph *before[] = {glyph_copy(blend->light), glyph_copy(blend->heavy), glyph_copy(blend->instance)};
            const Glyph *now[] = {blend->light, blend->heavy, blend->instance};

            /* Nothing else moves, in either master or the blend: not the
             * other control point of its corner, nor that of its curve. */
            GlyphPoint was = blend->instance->points[moved];
            blend_move_point(blend, moved, (GlyphPoint){was.x - 7, was.y + 11});
            blend_move_point(blend, moved, (GlyphPoint){was.x + 5, was.y - 9});
            assert_at(blend->instance, moved, was.x + 5, was.y - 9);
            for (gsize m = 0; m < G_N_ELEMENTS(now); m++) {
                for (gsize i = 0; i < now[m]->n_points; i++) {
                    if (i == moved)
                        continue;
                    g_assert_cmpfloat(now[m]->points[i].x, ==, before[m]->points[i].x);
                    g_assert_cmpfloat(now[m]->points[i].y, ==, before[m]->points[i].y);
                }
                glyph_free(before[m]);
            }
            assert_consistent(blend);
            blend_free(blend);
        }
    }
}

/* How far, in degrees, the outline turns at a corner between two curves:
 * from the heading it arrives on, along the edge that starts at before, to
 * the heading it leaves on. */
static double turn_at(const Glyph *glyph, gsize before, gsize corner)
{
    const double step = 1e-6;
    GlyphPoint at = glyph->points[corner];
    GlyphPoint from = glyph_edge_point(glyph, before, 1 - step);
    GlyphPoint to = glyph_edge_point(glyph, corner, step);
    double arriving = atan2(at.y - from.y, at.x - from.x);
    double leaving = atan2(to.y - at.y, to.x - at.x);
    return remainder(leaving - arriving, 2 * G_PI) * 180 / G_PI;
}

static void test_a_control_point_dragged_away_kinks_its_corner(void)
{
    /* Where one of the added corner's control points is dragged to: well
     * outside the glyph, and across it past the outline's far side. */
    const GlyphPoint far[] = {{55, -10}, {100, 45}};
    const double weights[] = {0, 0.3, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        for (gsize f = 0; f < G_N_ELEMENTS(far); f++) {
            /* The apex bent into an arch, with a corner added at its top:
             * corner 4, between control points 3 and 5. */
            Blend *blend = blend_with_curved_apex();
            blend_set_weight(blend, weights[k]);
            blend_move_point(blend, 2, (GlyphPoint){70, 2});
            blend_move_point(blend, 3, (GlyphPoint){89, 2});
            g_assert_cmpuint(blend_insert_point(blend, 1, 0.5), ==, 4);
            Glyph *before = glyph_copy(blend->instance);

            /* The outline runs straight through the corner. */
            g_assert_cmpfloat(fabs(turn_at(blend->instance, 1, 4)), <, 0.01);

            /* With one control point dragged away it turns sharply there:
             * the other has not followed to keep the two in line. */
            blend_move_point(blend, 3, far[f]);
            g_assert_cmpfloat(fabs(turn_at(blend->instance, 1, 4)), >, 30);
            g_assert_cmpfloat(blend->instance->points[4].x, ==, before->points[4].x);
            g_assert_cmpfloat(blend->instance->points[4].y, ==, before->points[4].y);
            g_assert_cmpfloat(blend->instance->points[5].x, ==, before->points[5].x);
            g_assert_cmpfloat(blend->instance->points[5].y, ==, before->points[5].y);

            /* The curve that leaves the corner is as it was, all the way. */
            for (int step = 0; step <= 10; step++) {
                GlyphPoint was = glyph_edge_point(before, 4, step / 10.0);
                GlyphPoint now = glyph_edge_point(blend->instance, 4, step / 10.0);
                g_assert_cmpfloat(now.x, ==, was.x);
                g_assert_cmpfloat(now.y, ==, was.y);
            }
            assert_consistent(blend);

            glyph_free(before);
            blend_free(blend);
        }
    }
}

static void test_an_edge_made_a_curve_reads_back_with_both_control_points(void)
{
    /* The same edge, the apex, made a curve at each weight and saved as it
     * then stands, with nothing moved. */
    const double weights[] = {0, 0.3, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_of(NULL, NULL);
        blend_set_weight(blend, weights[k]);
        blend_make_curve(blend, 1);

        char *text = blend_serialize(blend);
        GError *error = NULL;
        Blend *restored = blend_parse(text, &error);
        g_assert_no_error(error);
        g_assert_nonnull(restored);

        /* The edge is a curve again, and its two control points, 2 and 3,
         * are each where they were, in both masters and the blend: in the
         * light master, a third of the way in from each of the corners at
         * (67, 18) and (92, 18). */
        const Glyph *now[] = {restored->light, restored->heavy, restored->instance};
        const Glyph *before[] = {blend->light, blend->heavy, blend->instance};
        for (gsize m = 0; m < G_N_ELEMENTS(now); m++) {
            g_assert_true(glyph_edge_is_curve(now[m], 1));
            g_assert_cmpuint(now[m]->n_points, ==, 13);
            for (gsize i = 2; i <= 3; i++) {
                g_assert_true(now[m]->control[i]);
                g_assert_false(glyph_control_is_dropped(now[m], i));
                g_assert_cmpfloat(now[m]->points[i].x, ==, before[m]->points[i].x);
                g_assert_cmpfloat(now[m]->points[i].y, ==, before[m]->points[i].y);
            }
            g_assert_cmpfloat(now[m]->points[2].x, <, now[m]->points[3].x);
            assert_same_outline(now[m], before[m]);
        }
        assert_at(restored->light, 2, 67 + 25.0 / 3, 18);
        assert_at(restored->light, 3, 92 - 25.0 / 3, 18);
        g_assert_cmpfloat(restored->weight, ==, blend->weight);

        g_free(text);
        blend_free(restored);
        blend_free(blend);
    }
}

static void assert_on(const Glyph *glyph, gsize control, gsize corner)
{
    g_assert_cmpfloat(glyph->points[control].x, ==, glyph->points[corner].x);
    g_assert_cmpfloat(glyph->points[control].y, ==, glyph->points[corner].y);
}

static void test_a_corner_made_plain_drops_its_control_points(void)
{
    const double weights[] = {0, 0.3, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        /* The apex bent differently in each master, with a corner added on
         * it: corners 1, 4 and 7, and between them control points 2 and 3,
         * and 5 and 6. */
        Blend *blend = blend_with_curved_apex();
        blend_move_point(blend, 2, (GlyphPoint){70, 4});
        blend_set_weight(blend, 1);
        blend_move_point(blend, 3, (GlyphPoint){100, 9});
        blend_set_weight(blend, weights[k]);
        g_assert_cmpuint(blend_insert_point(blend, 1, 0.4), ==, 4);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);
        const Glyph *all[] = {blend->light, blend->heavy, blend->instance};
        const Glyph *before[] = {light, heavy};

        /* The added corner's two control points are dropped onto it, in
         * both masters. Every other point stays, and both curves. */
        g_assert_cmpint(blend_need_for_controls(blend, 4), ==, GLYPH_NEED_NONE);
        g_assert_true(blend_make_plain(blend, 4));
        g_assert_true(glyph_corner_is_plain(blend->instance, 4));
        g_assert_false(glyph_corner_is_plain(blend->instance, 1));
        g_assert_false(glyph_corner_is_plain(blend->instance, 7));
        for (gsize m = 0; m < G_N_ELEMENTS(before); m++) {
            g_assert_cmpuint(all[m]->n_points, ==, 16);
            for (gsize i = 0; i < 16; i++) {
                g_assert_true(all[m]->control[i] == before[m]->control[i]);
                gsize at = i == 3 || i == 5 ? 4 : i;
                g_assert_cmpfloat(all[m]->points[i].x, ==, before[m]->points[at].x);
                g_assert_cmpfloat(all[m]->points[i].y, ==, before[m]->points[at].y);
            }
        }
        assert_consistent(blend);

        /* They stay on it, exactly, wherever it is dragged and whatever the
         * weight. */
        blend_move_point(blend, 4, (GlyphPoint){80.0 / 3, 10.0 / 7});
        blend_set_weight(blend, 0.77);
        blend_move_point(blend, 4, (GlyphPoint){75.3, 5.1});
        for (gsize m = 0; m < G_N_ELEMENTS(all); m++) {
            assert_on(all[m], 3, 4);
            assert_on(all[m], 5, 4);
        }
        g_assert_true(glyph_corner_is_plain(blend->instance, 4));
        assert_consistent(blend);

        /* A curve left with no control point at either end is a straight
         * edge again: here the second curve, then the first. */
        g_assert_true(blend_make_plain(blend, 7));
        for (gsize m = 0; m < G_N_ELEMENTS(all); m++) {
            g_assert_cmpuint(all[m]->n_points, ==, 14);
            g_assert_cmpuint(all[m]->contour_starts[1], ==, 11);
            for (gsize i = 0; i < 14; i++)
                g_assert_true(all[m]->control[i] == (i == 2 || i == 3));
        }
        g_assert_false(glyph_edge_is_curve(blend->instance, 4));
        assert_consistent(blend);
        g_assert_true(blend_make_plain(blend, 1));
        for (gsize m = 0; m < G_N_ELEMENTS(all); m++) {
            g_assert_cmpuint(all[m]->n_points, ==, 12);
            g_assert_cmpuint(all[m]->contour_starts[1], ==, 9);
            for (gsize i = 0; i < 12; i++)
                g_assert_false(all[m]->control[i]);
        }
        assert_consistent(blend);

        /* The corners are where they were left. */
        assert_at(blend->light, 1, light->points[1].x, light->points[1].y);
        assert_at(blend->instance, 2, 75.3, 5.1);
        assert_at(blend->heavy, 3, heavy->points[7].x, heavy->points[7].y);
        assert_at(blend->heavy, 4, heavy->points[8].x, heavy->points[8].y);

        glyph_free(light);
        glyph_free(heavy);
        blend_free(blend);
    }

    /* A contour's first corner, between its first edge and its closing
     * edge, both curves with the control point at their other ends dropped
     * already: both become straight edges. */
    Blend *blend = blend_of("<svg viewBox='0 0 20 20'><path d='M0 0 C0 4 4 8 8 8 L8 0 C6 -2 2 -2 0 0 Z "
                            "M12 12 L16 12 L16 16 Z'/></svg>", NULL);
    g_assert_true(blend_make_plain(blend, 3));
    g_assert_true(blend_make_plain(blend, 4));
    g_assert_cmpuint(blend->instance->n_points, ==, 10);
    g_assert_true(blend_make_plain(blend, 0));
    g_assert_cmpuint(blend->instance->n_points, ==, 6);
    g_assert_cmpuint(blend->instance->contour_starts[1], ==, 3);
    for (gsize i = 0; i < 6; i++)
        g_assert_false(blend->instance->control[i]);
    assert_at(blend->light, 0, 0, 0);
    assert_at(blend->light, 1, 8, 8);
    assert_at(blend->light, 2, 8, 0);
    assert_at(blend->light, 3, 12, 12);
    assert_consistent(blend);
    blend_free(blend);

    /* A corner keeps its control point when the contour on screen would be
     * flat without it. */
    blend = blend_of("<svg viewBox='0 0 40 40'><path d='M10 20 C14 10 26 20 30 20 Z'/></svg>", NULL);
    Glyph *was = glyph_copy(blend->light);
    g_assert_cmpint(blend_need_for_controls(blend, 0), ==, GLYPH_NEED_AREA);
    g_assert_false(blend_make_plain(blend, 0));
    assert_same_outline(blend->light, was);
    assert_consistent(blend);
    glyph_free(was);
    blend_free(blend);
}

static void test_a_corner_takes_its_control_point_along(void)
{
    const double weights[] = {0, 0.2, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_with_curved_apex();
        blend_set_weight(blend, weights[k]);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);
        Glyph *instance = glyph_copy(blend->instance);

        /* The corner's own control point moves by as much as it does, in the
         * blend and in each master. Nothing else moves. */
        blend_move_point(blend, 1, (GlyphPoint){instance->points[1].x - 20, instance->points[1].y + 6});
        assert_at(blend->instance, 1, instance->points[1].x - 20, instance->points[1].y + 6);
        assert_at(blend->instance, 2, instance->points[2].x - 20, instance->points[2].y + 6);
        const Glyph *now[] = {blend->light, blend->heavy, blend->instance};
        const Glyph *before[] = {light, heavy, instance};
        for (gsize m = 0; m < G_N_ELEMENTS(now); m++) {
            assert_at(now[m], 2, before[m]->points[2].x + now[m]->points[1].x - before[m]->points[1].x,
                      before[m]->points[2].y + now[m]->points[1].y - before[m]->points[1].y);
            for (gsize i = 0; i < now[m]->n_points; i++) {
                if (i != 1 && i != 2)
                    assert_at(now[m], i, before[m]->points[i].x, before[m]->points[i].y);
            }
        }
        assert_consistent(blend);

        /* A control point moves alone. */
        GlyphPoint corner = blend->instance->points[4];
        blend_move_point(blend, 3, (GlyphPoint){90, 2});
        assert_at(blend->instance, 3, 90, 2);
        assert_at(blend->instance, 4, corner.x, corner.y);
        assert_at(blend->instance, 2, instance->points[2].x - 20, instance->points[2].y + 6);
        assert_consistent(blend);

        /* Going back to the masters as they were undoes all of it. */
        blend_restore_masters(blend, glyph_copy(light), glyph_copy(heavy));
        assert_same_outline(blend->light, light);
        assert_same_outline(blend->heavy, heavy);
        assert_same_outline(blend->instance, instance);

        glyph_free(light);
        glyph_free(heavy);
        glyph_free(instance);
        blend_free(blend);
    }
}

static void test_insert_and_delete_keep_masters_matched(void)
{
    Blend *blend = blend_of(NULL, NULL);
    blend_set_weight(blend, 0.3);

    /* A quarter of the way along the outline's closing edge, in each master. */
    GlyphPoint from = blend->heavy->points[7], to = blend->heavy->points[0];
    g_assert_cmpuint(blend_insert_point(blend, 7, 0.25), ==, 8);
    g_assert_cmpuint(blend->instance->n_points, ==, 12);
    g_assert_cmpuint(glyph_contour_of(blend->instance, 8), ==, 0);
    assert_at(blend->heavy, 8, from.x + 0.25 * (to.x - from.x), from.y + 0.25 * (to.y - from.y));
    assert_consistent(blend);

    g_assert_true(blend_delete_point(blend, 1));
    g_assert_cmpuint(blend->instance->n_points, ==, 11);
    assert_consistent(blend);

    /* The counter is a triangle in every master, so it stays whole in all. */
    for (gsize i = 8; i < 11; i++) {
        g_assert_cmpint(blend_need_for_point(blend, i), ==, GLYPH_NEED_CORNERS);
        g_assert_false(blend_delete_point(blend, i));
    }
    g_assert_cmpuint(blend->light->n_points, ==, 11);
    g_assert_cmpuint(blend->heavy->n_points, ==, 11);
    assert_consistent(blend);

    blend_free(blend);
}

static void test_inserting_then_deleting_a_counter_point_restores_the_counter(void)
{
    /* Each edge of the counter, the last being its closing edge. */
    for (gsize edge = 8; edge < 11; edge++) {
        Blend *blend = blend_of(NULL, NULL);
        blend_set_weight(blend, 0.3);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);
        Glyph *instance = glyph_copy(blend->instance);

        gsize added = blend_insert_point(blend, edge, 0.3);
        g_assert_cmpuint(added, ==, edge + 1);
        g_assert_cmpuint(glyph_contour_of(blend->instance, added), ==, 1);
        g_assert_cmpuint(glyph_contour_end(blend->instance, 0), ==, 8);
        g_assert_cmpuint(glyph_contour_end(blend->instance, 1), ==, 12);
        assert_consistent(blend);

        g_assert_true(blend_delete_point(blend, added));
        assert_same_outline(blend->light, light);
        assert_same_outline(blend->heavy, heavy);
        assert_same_outline(blend->instance, instance);

        glyph_free(light);
        glyph_free(heavy);
        glyph_free(instance);
        blend_free(blend);
    }
}

static void test_inserting_then_deleting_a_point_on_the_apex_restores_its_curve(void)
{
    const double weights[] = {0, 0.3, 1};
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_with_curved_apex();
        /* Pulled into a different shape in each master. */
        blend_move_point(blend, 2, (GlyphPoint){70, 4});
        blend_set_weight(blend, 1);
        blend_move_point(blend, 3, (GlyphPoint){100, 9});
        blend_set_weight(blend, weights[k]);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);
        Glyph *instance = glyph_copy(blend->instance);

        /* The curve becomes two, in each master, where it was: the new
         * corner is on the curve that was there. */
        GlyphPoint on_curve = glyph_edge_point(blend->instance, 1, 0.4);
        g_assert_cmpuint(blend_insert_point(blend, 1, 0.4), ==, 4);
        g_assert_cmpuint(blend->instance->n_points, ==, 16);
        g_assert_cmpuint(blend->instance->contour_starts[1], ==, 13);
        for (gsize i = 1; i <= 7; i++)
            g_assert_true(blend->instance->control[i] == (i != 1 && i != 4 && i != 7));
        assert_at(blend->instance, 4, on_curve.x, on_curve.y);
        assert_consistent(blend);

        /* Deleting that corner puts the one curve back. */
        g_assert_true(blend_delete_point(blend, 4));
        assert_consistent(blend);
        const Glyph *now[] = {blend->light, blend->heavy, blend->instance};
        const Glyph *before[] = {light, heavy, instance};
        for (gsize m = 0; m < G_N_ELEMENTS(now); m++) {
            g_assert_cmpuint(now[m]->n_points, ==, before[m]->n_points);
            g_assert_cmpuint(now[m]->contour_starts[1], ==, before[m]->contour_starts[1]);
            for (gsize i = 0; i < now[m]->n_points; i++) {
                assert_at(now[m], i, before[m]->points[i].x, before[m]->points[i].y);
                g_assert_true(now[m]->control[i] == before[m]->control[i]);
            }
        }

        /* Its control points are not there to delete. */
        g_assert_cmpint(blend_need_for_point(blend, 2), ==, GLYPH_NEED_CURVE);
        g_assert_false(blend_delete_point(blend, 2));
        g_assert_cmpuint(blend->instance->n_points, ==, 13);

        glyph_free(light);
        glyph_free(heavy);
        glyph_free(instance);
        blend_free(blend);
    }
}

static void test_a_curved_outline_thickens(void)
{
    /* A stem with a round top, and the same with the curve as the closing
     * edge of its contour. */
    static const char *const stems[] = {
        "<svg viewBox='0 0 40 60'><path d='M10 50 L10 20 C10 6 30 6 30 20 L30 50 Z'/></svg>",
        "<svg viewBox='0 0 40 60'><path d='M30 20 L30 50 L10 50 L10 20 C10 6 30 6 30 20 Z'/></svg>",
    };
    for (gsize k = 0; k < G_N_ELEMENTS(stems); k++) {
        Blend *blend = blend_of(stems[k], NULL);
        assert_consistent(blend);
        const Glyph *l = blend->light, *h = blend->heavy;

        /* Every point moves away from the middle of the stem, the control
         * points with the corners, and none of them up or down past the
         * outline's height. */
        double top, bottom, heavy_top, heavy_bottom;
        y_extent(l, &top, &bottom);
        y_extent(h, &heavy_top, &heavy_bottom);
        g_assert_cmpfloat_with_epsilon(heavy_top, top, EPSILON);
        g_assert_cmpfloat_with_epsilon(heavy_bottom, bottom, EPSILON);
        for (gsize i = 0; i < l->n_points; i++) {
            if (l->points[i].x < 20)
                g_assert_cmpfloat(h->points[i].x, <, l->points[i].x - 1);
            else
                g_assert_cmpfloat(h->points[i].x, >, l->points[i].x + 1);
        }

        /* The curve comes back with the rest when the blend is saved. */
        char *text = blend_serialize(blend);
        GError *error = NULL;
        Blend *restored = blend_parse(text, &error);
        g_assert_no_error(error);
        assert_same_outline(restored->light, blend->light);
        assert_same_outline(restored->heavy, blend->heavy);
        g_free(text);
        blend_free(restored);
        blend_free(blend);
    }
}

static void test_delete_refuses_to_flatten_the_contour_on_screen(void)
{
    /* With a point on its lower edge the counter has four corners, three of
     * them in a row; its apex is the one that keeps it open. */
    const gsize added = 9, apex = 11;
    const double weights[] = {0, 0.5, 1};

    /* In both masters, so wherever it is seen from. */
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_of(NULL, NULL);
        g_assert_cmpuint(blend_insert_point(blend, 8, 0.5), ==, added);
        blend_set_weight(blend, weights[k]);
        Glyph *light = glyph_copy(blend->light);
        Glyph *heavy = glyph_copy(blend->heavy);
        Glyph *instance = glyph_copy(blend->instance);

        g_assert_cmpint(blend_need_for_point(blend, apex), ==, GLYPH_NEED_AREA);
        g_assert_cmpint(blend_need_for_point(blend, added), ==, GLYPH_NEED_NONE);
        g_assert_false(blend_delete_point(blend, apex));
        assert_same_outline(blend->light, light);
        assert_same_outline(blend->heavy, heavy);
        assert_same_outline(blend->instance, instance);

        glyph_free(light);
        glyph_free(heavy);
        glyph_free(instance);
        blend_free(blend);
    }

    /* Lowered at the light end, the added point is off the line in the light
     * master only, so the apex is spare there and not in the heavy master.
     * What counts is the outline on screen. */
    for (gsize k = 0; k < G_N_ELEMENTS(weights); k++) {
        Blend *blend = blend_of(NULL, NULL);
        blend_insert_point(blend, 8, 0.5);
        blend_move_point(blend, added, (GlyphPoint){80, 110});
        g_assert_true(glyph_can_delete_point(blend->light, apex));
        g_assert_false(glyph_can_delete_point(blend->heavy, apex));
        blend_set_weight(blend, weights[k]);

        if (weights[k] == 1) {
            /* The heavy master is on screen and would go flat. */
            g_assert_false(blend_delete_point(blend, apex));
            g_assert_cmpuint(blend->light->n_points, ==, 12);
        } else {
            /* The light master, or a blend that keeps some of its area, is
             * on screen. The apex goes from both masters, which leaves the
             * heavy master's counter flat along its lower edge. */
            g_assert_true(blend_delete_point(blend, apex));
            g_assert_cmpuint(blend->light->n_points, ==, 11);
            g_assert_cmpuint(glyph_contour_end(blend->light, 1), ==, 11);
            assert_at(blend->light, 9, 80, 110);
            g_assert_cmpfloat(blend->heavy->points[9].y, ==, blend->heavy->points[8].y);
            g_assert_cmpfloat(blend->heavy->points[10].y, ==, blend->heavy->points[8].y);
        }
        assert_consistent(blend);
        blend_free(blend);
    }
}

static void test_an_inserted_point_can_always_be_taken_back(void)
{
    Blend *blend = blend_of(NULL, NULL);

    /* The counter, dragged flat along its lower edge in the light master. */
    blend_move_point(blend, 10, (GlyphPoint){80, 99});
    Glyph *light = glyph_copy(blend->light);
    Glyph *heavy = glyph_copy(blend->heavy);

    /* A point pulled out of the flat counter is all that opens it, so it is
     * not there to delete; going back to the masters as they were before the
     * insertion takes it out all the same. */
    gsize added = blend_insert_point(blend, 8, 0.5);
    blend_move_point(blend, added, (GlyphPoint){70, 80});
    g_assert_false(blend_delete_point(blend, added));
    blend_restore_masters(blend, glyph_copy(light), glyph_copy(heavy));
    assert_same_outline(blend->light, light);
    assert_same_outline(blend->heavy, heavy);
    assert_consistent(blend);

    glyph_free(light);
    glyph_free(heavy);
    blend_free(blend);
}

static void test_saved_document_reads_back_exactly(void)
{
    Blend *blend = blend_with_curved_apex();

    /* Edits that leave awkward numbers and a changed set of points. */
    blend_set_weight(blend, 0.37);
    blend_move_point(blend, 1, (GlyphPoint){50.0 / 3, 1e-7});
    blend_move_point(blend, 3, (GlyphPoint){88.0 / 7, -1.0 / 3});
    blend_insert_point(blend, 9, 1.0 / 3);
    blend_delete_point(blend, 6);
    blend_set_weight(blend, 1);
    /* A contour's last point dropped exactly onto its first is still a
     * point: in the counter, which has only straight edges, and in the
     * outline, which has a curve. Both are so in the heavy master alone. */
    blend_move_point(blend, 12, blend->instance->points[10]);
    blend_move_point(blend, 9, blend->instance->points[0]);
    blend_set_weight(blend, 0.123456789);

    /* The text stands on its own: nothing else is needed to read it back. */
    char *text = blend_serialize(blend);
    GError *error = NULL;
    Blend *restored = blend_parse(text, &error);
    g_assert_no_error(error);
    g_assert_nonnull(restored);

    g_assert_cmpfloat(restored->weight, ==, blend->weight);
    assert_same_outline(restored->light, blend->light);
    assert_same_outline(restored->heavy, blend->heavy);
    assert_same_outline(restored->instance, blend->instance);
    const Glyph *all[] = {restored->light, restored->heavy, restored->instance};
    for (gsize k = 0; k < G_N_ELEMENTS(all); k++) {
        g_assert_cmpfloat(all[k]->view_x, ==, 0);
        g_assert_cmpfloat(all[k]->view_y, ==, 0);
        g_assert_cmpfloat(all[k]->view_w, ==, 160);
        g_assert_cmpfloat(all[k]->view_h, ==, 180);
        g_assert_true(all[k]->even_odd);
    }

    /* Saving what was restored gives the same text. */
    char *again = blend_serialize(restored);
    g_assert_cmpstr(again, ==, text);

    g_free(again);
    g_free(text);
    blend_free(restored);
    blend_free(blend);
}

static void test_an_edit_at_the_heavy_end_is_saved_in_the_heavy_master_alone(void)
{
    Glyph *outline;
    Blend *blend = blend_of(NULL, &outline);
    Glyph *derived = glyph_copy(blend->heavy);

    blend_set_weight(blend, 1);
    blend_move_point(blend, 1, (GlyphPoint){32.25, 18.5});

    char *text = blend_serialize(blend);
    GError *error = NULL;
    Blend *restored = blend_parse(text, &error);
    g_assert_no_error(error);
    g_assert_nonnull(restored);

    /* The light master is still the outline the blend was started from. */
    assert_same_outline(restored->light, outline);

    /* The heavy master has the moved point, and its others as derived. */
    derived->points[1] = (GlyphPoint){32.25, 18.5};
    assert_same_outline(restored->heavy, derived);

    /* It comes back at the heavy end, showing the heavy master. */
    g_assert_cmpfloat(restored->weight, ==, 1);
    assert_same_outline(restored->instance, restored->heavy);

    g_free(text);
    blend_free(restored);
    glyph_free(derived);
    blend_free(blend);
    glyph_free(outline);
}

static void test_document_keeps_view_box_and_fill_rule(void)
{
    Blend *blend = blend_of("<svg viewBox='-2.5 10 40 0.125'><path d='M0 10 L30 10 L30 10.1 Z'/></svg>", NULL);
    char *text = blend_serialize(blend);
    GError *error = NULL;
    Blend *restored = blend_parse(text, &error);
    g_assert_no_error(error);

    g_assert_cmpfloat(restored->instance->view_x, ==, -2.5);
    g_assert_cmpfloat(restored->instance->view_y, ==, 10);
    g_assert_cmpfloat(restored->instance->view_w, ==, 40);
    g_assert_cmpfloat(restored->instance->view_h, ==, 0.125);
    g_assert_false(restored->instance->even_odd);

    g_free(text);
    blend_free(restored);
    blend_free(blend);
}

static void test_document_keeps_the_preview_word(void)
{
    Blend *blend = blend_of(NULL, NULL);
    GError *error = NULL;

    /* A blend starts with no word, and its document does not mention one. */
    g_assert_null(blend->preview);
    char *text = blend_serialize(blend);
    g_assert_null(strstr(text, "preview="));
    Blend *restored = blend_parse(text, &error);
    g_assert_no_error(error);
    g_assert_null(restored->preview);
    blend_free(restored);
    g_free(text);

    /* Whatever can be typed comes back as it was: spaces at either end,
     * letters beyond ASCII and the marks the document's own syntax uses. */
    const char *words[] = {"HELLO", "  two  words ", "\303\205ngstr\303\266m", "a=b;[c]#d\\n"};
    for (gsize k = 0; k < G_N_ELEMENTS(words); k++) {
        blend_set_preview(blend, words[k]);
        text = blend_serialize(blend);
        restored = blend_parse(text, &error);
        g_assert_no_error(error);
        g_assert_cmpstr(restored->preview, ==, words[k]);
        assert_same_outline(restored->light, blend->light);
        assert_same_outline(restored->heavy, blend->heavy);
        blend_free(restored);
        g_free(text);
    }

    /* An empty word is no word. */
    blend_set_preview(blend, "");
    g_assert_null(blend->preview);
    blend_free(blend);
}

static void test_unusable_document_is_rejected(void)
{
#define TRIANGLE "M0 0 L4 0 L4 4 Z"
#define SQUARE "M0 0 L4 0 L4 4 L0 4 Z"
#define HEAD "[glyph]\nviewbox=0 0 10 10\nfill-rule=nonzero\n"
    static const char *const unusable[] = {
        "",
        "not a key file",
        HEAD "weight=0.5\nlight=" TRIANGLE "\n",                           /* no heavy master */
        HEAD "weight=0.5\nheavy=" TRIANGLE "\n",                           /* no light master */
        HEAD "light=" TRIANGLE "\nheavy=" TRIANGLE "\n",                    /* no weight */
        HEAD "weight=half\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        HEAD "weight=1.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        HEAD "weight=nan\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        HEAD "weight=0.5\nlight=" TRIANGLE "\nheavy=" SQUARE "\n",         /* unmatched points */
        HEAD "weight=0.5\nlight=" SQUARE " " TRIANGLE "\nheavy=" TRIANGLE " " SQUARE "\n",
        HEAD "weight=0.5\nlight=" TRIANGLE "\nheavy=M0 0 L4 0 Z\n",         /* encloses nothing */
        HEAD "weight=0.5\nlight=" TRIANGLE "\nheavy=M0 0 C4 0 4 4 0 0 Z\n", /* a curve for two corners */
        HEAD "weight=0.5\nlight=" TRIANGLE "\nheavy=M0 0 Q4 0 4 4 L0 4 Z\n", /* a kind of curve not read */
        HEAD "weight=0.5\nlight=" TRIANGLE "\nheavy=\n",
        "[glyph]\nfill-rule=nonzero\nweight=0.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        "[glyph]\nviewbox=0 0 10 10\nweight=0.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        "[glyph]\nviewbox=0 0 10\nfill-rule=nonzero\nweight=0.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        "[glyph]\nviewbox=0 0 10 0\nfill-rule=nonzero\nweight=0.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        "[glyph]\nviewbox=0 0 10 10 10\nfill-rule=nonzero\nweight=0.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
        "[glyph]\nviewbox=0 0 10 10\nfill-rule=odd\nweight=0.5\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n",
    };
    for (gsize k = 0; k < G_N_ELEMENTS(unusable); k++) {
        GError *error = NULL;
        Blend *parsed = blend_parse(unusable[k], &error);
        g_assert_null(parsed);
        g_assert_nonnull(error);
        g_error_free(error);
    }

    /* The smallest usable document, for contrast. */
    GError *error = NULL;
    Blend *parsed = blend_parse(HEAD "weight=1\nlight=" TRIANGLE "\nheavy=" TRIANGLE "\n", &error);
    g_assert_no_error(error);
    g_assert_cmpuint(parsed->instance->n_points, ==, 3);
    g_assert_cmpfloat(parsed->instance->view_w, ==, 10);
    blend_free(parsed);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/blend/masters-start-from-the-fixture", test_masters_start_from_the_fixture);
    g_test_add_func("/blend/fill-side", test_fill_side_does_not_depend_on_winding);
    g_test_add_func("/blend/set-weight", test_set_weight);
    g_test_add_func("/blend/move-point", test_move_point);
    g_test_add_func("/blend/edge-made-a-curve", test_an_edge_made_a_curve_keeps_its_shape);
    g_test_add_func("/blend/curve-stays-a-curve", test_a_curve_that_keeps_a_contour_open_stays_a_curve);
    g_test_add_func("/blend/control-point-moves-alone", test_a_control_point_moves_alone);
    g_test_add_func("/blend/control-point-dragged-away-kinks-its-corner",
                    test_a_control_point_dragged_away_kinks_its_corner);
    g_test_add_func("/blend/edge-made-a-curve-reads-back",
                    test_an_edge_made_a_curve_reads_back_with_both_control_points);
    g_test_add_func("/blend/corner-made-plain", test_a_corner_made_plain_drops_its_control_points);
    g_test_add_func("/blend/corner-takes-control-point", test_a_corner_takes_its_control_point_along);
    g_test_add_func("/blend/insert-and-delete", test_insert_and_delete_keep_masters_matched);
    g_test_add_func("/blend/insert-then-delete-on-the-counter",
                    test_inserting_then_deleting_a_counter_point_restores_the_counter);
    g_test_add_func("/blend/insert-then-delete-on-the-apex",
                    test_inserting_then_deleting_a_point_on_the_apex_restores_its_curve);
    g_test_add_func("/blend/curved-outline-thickens", test_a_curved_outline_thickens);
    g_test_add_func("/blend/delete-refuses-to-flatten", test_delete_refuses_to_flatten_the_contour_on_screen);
    g_test_add_func("/blend/inserted-point-taken-back", test_an_inserted_point_can_always_be_taken_back);
    g_test_add_func("/blend/document-round-trip", test_saved_document_reads_back_exactly);
    g_test_add_func("/blend/document-heavy-end-edit",
                    test_an_edit_at_the_heavy_end_is_saved_in_the_heavy_master_alone);
    g_test_add_func("/blend/document-view-box-and-fill-rule", test_document_keeps_view_box_and_fill_rule);
    g_test_add_func("/blend/document-preview-word", test_document_keeps_the_preview_word);
    g_test_add_func("/blend/unusable-document", test_unusable_document_is_rejected);
    return g_test_run();
}
