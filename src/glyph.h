#ifndef GLYPH_H
#define GLYPH_H

#include <glib.h>

typedef struct {
    double x, y;
} GlyphPoint;

/* An outline of straight edges and cubic curves, in the coordinate space of
 * its SVG viewBox. A contour is its corners in order. Where the edge that
 * leaves a corner is a curve, the curve's two control points follow the
 * corner. Every contour starts with a corner and is closed; the closing edge
 * runs from its last corner to its first. */
typedef struct {
    double view_x, view_y, view_w, view_h;
    gboolean even_odd;
    GlyphPoint *points; /* all contours, back to back */
    gboolean *control;  /* for each point, whether it is a control point and not a corner */
    gsize n_points;
    gsize *contour_starts; /* index into points of each contour's first point */
    gsize n_contours;
} Glyph;

#define GLYPH_ERROR (glyph_error_quark())
GQuark glyph_error_quark(void);

/* Reads the first <path> of an SVG document. Only straight segments and
 * cubic curves (M, L, H, V, C, Z and their relative forms) are understood. */
Glyph *glyph_parse_svg(const char *text, gssize length, GError **error);
Glyph *glyph_load_svg(const char *filename, GError **error);
Glyph *glyph_copy(const Glyph *glyph);

/* The outline as SVG path data, and back again. The round trip is exact:
 * every point returns to the same index with the same coordinates.
 *
 * A closing curve is written out to the contour's first corner, which Z
 * then has nothing to add to. So that this cannot be taken for a last corner
 * lying on the first, a contour with a curve in it that does end on such a
 * corner has its closing edge written out too, as a line of no length.
 * Reading back, a contour with a curve in it that returns to its first
 * corner just before Z gains no point by that. A contour of straight edges
 * is written and read as it always was, a corner for every point given. */
char *glyph_path_data(const Glyph *glyph);
gboolean glyph_set_path_data(Glyph *glyph, const char *path_data, GError **error);

void glyph_free(Glyph *glyph);

/* One past the index of the contour's last point. */
gsize glyph_contour_end(const Glyph *glyph, gsize contour);

/* The contour that the point at index belongs to. */
gsize glyph_contour_of(const Glyph *glyph, gsize index);

/* Writes the shortest decimal that reads back as exactly the same number.
 * The buffer needs G_ASCII_DTOSTR_BUF_SIZE bytes. */
void glyph_format_number(char *buffer, gsize size, double value);

/* Finds the point, corner or control point, closest to (x, y) that is no
 * further than max_distance. A dropped control point is not there to find. */
gboolean glyph_nearest_point(const Glyph *glyph, double x, double y,
                             double max_distance, gsize *index);

/* The control points that go where a corner goes: the nearer one of each
 * curve that ends at it. Returns how many there are, none to two, and puts
 * their indices in controls. */
gsize glyph_corner_controls(const Glyph *glyph, gsize corner, gsize controls[2]);

/* The corner a control point goes with: the end of its curve that it is
 * next to. */
gsize glyph_control_corner(const Glyph *glyph, gsize control);

/* Whether a control point is dropped: it lies on the corner it goes with,
 * where it gives its curve no heading to leave that corner by. It is still
 * a point of the outline, and goes where its corner goes. */
gboolean glyph_control_is_dropped(const Glyph *glyph, gsize control);

/* Whether a corner is plain: it has no control point that is not dropped. */
gboolean glyph_corner_is_plain(const Glyph *glyph, gsize corner);

/* The edge that ends at a corner, named by the corner it starts at. */
gsize glyph_edge_before(const Glyph *glyph, gsize corner);

/* Finds the edge closest to (x, y) that is no further than max_distance.
 * An edge is named by the index of the corner it starts at; it runs, as a
 * line or a curve, to the next corner of the same contour, or back to the
 * contour's first. t receives where along the edge, from 0 to 1, its
 * closest position is. */
gboolean glyph_nearest_edge(const Glyph *glyph, double x, double y,
                            double max_distance, gsize *edge, double *t);

/* The position at t along an edge: that fraction of the way along a line,
 * and that value of a curve's parameter. */
GlyphPoint glyph_edge_point(const Glyph *glyph, gsize edge, double t);

/* Splits an edge at t with a new corner and returns the corner's index. The
 * outline keeps its shape: a curve becomes two, each with control points of
 * its own. Points after the edge's start move up, by one for a line and by
 * three for a curve. */
gsize glyph_insert_point(Glyph *glyph, gsize edge, double t);

/* Whether the edge that starts at a corner is a curve. */
gboolean glyph_edge_is_curve(const Glyph *glyph, gsize edge);

/* Makes a straight edge a curve. Its two control points start out on the
 * line it was, a third of the way in from each end, so the outline keeps its
 * shape until one of them is moved. Points after the edge's start move up
 * by two. */
void glyph_make_curve(Glyph *glyph, gsize edge);

/* What a contour needs one of its points for: why it cannot lose the point.
 * A contour that is already flat has no area to lose, and needs its points
 * only to stay at the minimum. */
#define GLYPH_MIN_CONTOUR_POINTS 3
typedef enum {
    GLYPH_NEED_NONE,    /* the contour can spare the point */
    GLYPH_NEED_CORNERS, /* fewer than GLYPH_MIN_CONTOUR_POINTS would be left */
    GLYPH_NEED_AREA,    /* the points left would all lie on one line */
    GLYPH_NEED_CURVE,   /* the point is a control point, and a curve has two */
} GlyphNeed;
GlyphNeed glyph_need_for_point(const Glyph *glyph, gsize index);

/* What a contour needs a corner's control points for: GLYPH_NEED_AREA when
 * with them dropped all its points would lie on one line, and otherwise
 * GLYPH_NEED_NONE. */
GlyphNeed glyph_need_for_controls(const Glyph *glyph, gsize corner);

/* Makes a corner plain by dropping its control points onto it, without
 * asking whether its contour can spare them. A curve that ends at it stays
 * a curve, bent by the control point at its other end alone. */
void glyph_make_plain(Glyph *glyph, gsize corner);

/* What a contour needs a curve to be a curve for: why it cannot lose the
 * curve's control points. Never GLYPH_NEED_CURVE. */
GlyphNeed glyph_need_for_curve(const Glyph *glyph, gsize edge);

/* Makes a curve a straight edge between the same two corners, without
 * asking whether its contour can spare its control points. Points after
 * them move down by two. */
void glyph_make_straight(Glyph *glyph, gsize edge);

/* Whether a point's contour can spare it: it has no need for it. */
gboolean glyph_can_delete_point(const Glyph *glyph, gsize index);

/* Removes a corner, joining its two neighbours, as glyph_remove_point does.
 * When its contour cannot spare the point nothing changes and the result is
 * FALSE. */
gboolean glyph_delete_point(Glyph *glyph, gsize index);

/* Removes a corner without asking whether its contour can spare it: for an
 * outline that has to follow another that has given the corner up.
 *
 * A curve that ended at the corner keeps its control points and runs to the
 * neighbour instead. Two curves that met there become one, with the further
 * control point of each. Where they met smoothly, as the two halves of a
 * split curve do, those control points move out along their own lines to
 * keep the shape, so that removing the corner undoes the split.
 *
 * Points after the corner move down, and when the contour's first corner
 * goes the contour starts at the next one. */
void glyph_remove_point(Glyph *glyph, gsize index);

#endif
