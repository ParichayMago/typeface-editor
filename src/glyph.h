#ifndef GLYPH_H
#define GLYPH_H

#include <glib.h>

typedef struct {
    double x, y;
} GlyphPoint;

/* A polygonal outline in the coordinate space of its SVG viewBox. Every
 * contour is closed; the closing edge runs from its last point to its first. */
typedef struct {
    double view_x, view_y, view_w, view_h;
    gboolean even_odd;
    GlyphPoint *points; /* all contours, back to back */
    gsize n_points;
    gsize *contour_starts; /* index into points of each contour's first point */
    gsize n_contours;
} Glyph;

#define GLYPH_ERROR (glyph_error_quark())
GQuark glyph_error_quark(void);

/* Reads the first <path> of an SVG document. Only straight segments
 * (M, L, H, V, Z and their relative forms) are understood. */
Glyph *glyph_parse_svg(const char *text, gssize length, GError **error);
Glyph *glyph_load_svg(const char *filename, GError **error);
Glyph *glyph_copy(const Glyph *glyph);

/* The outline as SVG path data, and back again. The round trip is exact:
 * every point returns to the same index with the same coordinates. */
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

/* Finds the point closest to (x, y) that is no further than max_distance. */
gboolean glyph_nearest_point(const Glyph *glyph, double x, double y,
                             double max_distance, gsize *index);

/* Finds the edge closest to (x, y) that is no further than max_distance.
 * An edge is named by the index of the point it starts at; it runs to the
 * next point of the same contour, or back to the contour's first point.
 * t receives how far along the edge, from 0 to 1, its closest position is. */
gboolean glyph_nearest_edge(const Glyph *glyph, double x, double y,
                            double max_distance, gsize *edge, double *t);

/* The position a fraction t of the way along an edge. */
GlyphPoint glyph_edge_point(const Glyph *glyph, gsize edge, double t);

/* Splits an edge with a new point and returns that point's index. Points
 * after it move up by one. */
gsize glyph_insert_point(Glyph *glyph, gsize edge, GlyphPoint point);

/* What a contour needs one of its points for: why losing the point would
 * stop it enclosing anything. A contour that is already flat has no area to
 * lose, and needs its points only to stay at the minimum. */
#define GLYPH_MIN_CONTOUR_POINTS 3
typedef enum {
    GLYPH_NEED_NONE,    /* the contour can spare the point */
    GLYPH_NEED_CORNERS, /* it is down to GLYPH_MIN_CONTOUR_POINTS */
    GLYPH_NEED_AREA,    /* the point is the only one off a line that all the others lie on */
} GlyphNeed;
GlyphNeed glyph_need_for_point(const Glyph *glyph, gsize index);

/* Whether a point's contour can spare it: it has no need for it. */
gboolean glyph_can_delete_point(const Glyph *glyph, gsize index);

/* Removes a point, joining its two neighbours. Points after it move down by
 * one. When its contour cannot spare the point nothing changes and the
 * result is FALSE. */
gboolean glyph_delete_point(Glyph *glyph, gsize index);

/* Removes a point without asking whether its contour can spare it: for
 * taking back an inserted point, and for an outline that has to follow
 * another that has given the point up. */
void glyph_remove_point(Glyph *glyph, gsize index);

#endif
