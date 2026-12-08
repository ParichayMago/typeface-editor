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

    blend_restore_point(blend, 5, light, heavy);
    assert_at(blend->light, 5, light.x, light.y);
    assert_at(blend->heavy, 5, heavy.x, heavy.y);
    assert_at(blend->instance, 5, was.x, was.y);

    blend_free(blend);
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
     * not there to delete; undoing the insertion takes it out all the same. */
    gsize added = blend_insert_point(blend, 8, 0.5);
    blend_move_point(blend, added, (GlyphPoint){70, 80});
    g_assert_false(blend_delete_point(blend, added));
    blend_remove_point(blend, added);
    assert_same_outline(blend->light, light);
    assert_same_outline(blend->heavy, heavy);
    assert_consistent(blend);

    glyph_free(light);
    glyph_free(heavy);
    blend_free(blend);
}

static void test_saved_document_reads_back_exactly(void)
{
    Blend *blend = blend_of(NULL, NULL);

    /* Edits that leave awkward numbers and a changed set of points. */
    blend_set_weight(blend, 0.37);
    blend_move_point(blend, 1, (GlyphPoint){50.0 / 3, 1e-7});
    blend_insert_point(blend, 7, 1.0 / 3);
    blend_delete_point(blend, 4);
    blend_set_weight(blend, 1);
    /* A contour's last point dropped exactly onto its first is still a point. */
    blend_move_point(blend, 10, blend->instance->points[8]);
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
        HEAD "weight=0.5\nlight=" TRIANGLE "\nheavy=M0 0 C1 1 2 2 3 3 Z\n", /* curves */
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
    g_test_add_func("/blend/insert-and-delete", test_insert_and_delete_keep_masters_matched);
    g_test_add_func("/blend/insert-then-delete-on-the-counter",
                    test_inserting_then_deleting_a_counter_point_restores_the_counter);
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
