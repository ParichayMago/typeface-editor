#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <string.h>

#include "blend.h"
#include "glyph.h"
#include "line.h"

#define DEFAULT_GLYPH "fixtures/glyph-A.svg"
#define CANVAS_WIDTH 720   /* initial size; the canvas follows the window */
#define CANVAS_HEIGHT 720
#define PREVIEW_HEIGHT 160 /* height of the preview strip, in pixels */
#define PREVIEW_MARGIN 10.0 /* space kept around the preview string, in pixels */
#define MARGIN 48.0        /* space kept around the glyph's viewBox, in pixels */
#define HANDLE_HALF 4.5    /* half the side of a corner handle, and the radius of a curve's */
#define HIT_RADIUS 11.0    /* how close the pointer must be to pick a handle */
#define EDGE_RADIUS 6.0    /* how close the pointer must be to pick an edge */
#define DRAG_THRESHOLD 3.0 /* pointer travel before a press becomes a drag */
#define NOTICE_TOP 10.0    /* from the top of the canvas to the notice, in pixels */
#define NOTICE_PAD_X 12.0  /* space around the notice's text, in pixels */
#define NOTICE_PAD_Y 6.0
#define NOTICE_RADIUS 6.0  /* of the notice's corners */
#define DOCUMENT_SUFFIX ".glyph"
#define EXPORT_SUFFIX ".svg"
#define NO_POINT ((gsize)-1)

typedef struct {
    Blend *blend;
    GtkWidget *window;
    GtkWidget *area;
    GtkWidget *preview;
    GtkWidget *preview_text;  /* what is typed here is set in the preview strip */
    char *preview_word;       /* that text as it stood when it was last added to, or NULL */
    glong preview_length;     /* how many characters the text had before its latest change */
    GtkWidget *slider;        /* sets the weight */
    GtkWidget *weight_value;  /* the weight as a number that can be typed over */

    char *document_path;      /* the file Ctrl+S writes, or NULL until one is chosen */
    char *source_path;        /* the SVG an unsaved document was started from */
    char *export_path;        /* the last export, or NULL before the first: the next starts in its folder */
    gboolean modified;        /* there are changes Ctrl+S has not written */
    gboolean asking_to_close;

    gboolean pointer_inside;
    double pointer_x, pointer_y;
    gboolean show_masters;    /* the Masters button is down: draw the masters' ghosts */

    gsize selected;           /* the point Delete removes */
    const char *notice;       /* why Delete was refused, shown until the next click */
    gsize hover;              /* handle under the pointer */
    gboolean hover_edge;      /* the pointer is over an edge, clear of any handle */
    gsize edge;               /* that edge */
    double edge_t;            /* how far along it a press would insert a point */

    gsize drag;               /* handle held by the pointer */
    gboolean drag_moved;      /* the pointer has travelled past DRAG_THRESHOLD */
    gboolean drag_inserted;   /* the held point was created by this press */
    gboolean drag_from_modified; /* the document already had unsaved changes */
    Glyph *press_light;       /* each master as the latest press on a point or */
    Glyph *press_heavy;       /* an edge found it, or NULL once Escape has put them back */
    double press_x, press_y;
    double grab_dx, grab_dy;  /* pointer minus handle centre at pick-up, in pixels */
} Editor;

/* Maps glyph units to widget pixels: pixel = unit * scale + offset. */
typedef struct {
    double scale, off_x, off_y;
} View;

/* What to call the document: its file, or the SVG it was started from. */
static char *document_name(const Editor *ed)
{
    if (ed->document_path != NULL)
        return g_path_get_basename(ed->document_path);
    char *source = g_path_get_basename(ed->source_path);
    char *name = g_strdup_printf("Untitled, from %s", source);
    g_free(source);
    return name;
}

static void update_title(Editor *ed)
{
    char *name = document_name(ed);
    /* The dot marks changes that Ctrl+S has not written yet. */
    char *title = g_strdup_printf("%s%s — glyph editor", ed->modified ? "• " : "", name);
    gtk_window_set_title(GTK_WINDOW(ed->window), title);
    g_free(title);
    g_free(name);
}

/* Call with TRUE after any change to the masters, the weight or the
 * preview's word. */
static void set_modified(Editor *ed, gboolean modified)
{
    if (ed->modified != modified) {
        ed->modified = modified;
        update_title(ed);
    }
}

/* Asks where a document that has no file yet should be saved, offering a
 * name beside the SVG it was started from. NULL means the user backed out. */
static char *choose_document_path(Editor *ed)
{
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Save Glyph", GTK_WINDOW(ed->window), GTK_FILE_CHOOSER_ACTION_SAVE,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);

    char *folder = g_path_get_dirname(ed->source_path);
    char *source = g_path_get_basename(ed->source_path);
    gsize stem = strlen(source);
    if (stem > 4 && g_ascii_strcasecmp(source + stem - 4, ".svg") == 0)
        stem -= 4;
    char *name = g_strdup_printf("%.*s" DOCUMENT_SUFFIX, (int)stem, source);
    gtk_file_chooser_set_current_folder(chooser, folder);
    gtk_file_chooser_set_current_name(chooser, name);
    g_free(name);
    g_free(source);
    g_free(folder);

    char *path = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
        path = gtk_file_chooser_get_filename(chooser);
    gtk_widget_destroy(dialog);
    return path;
}

/* Writes both masters and the weight to the document's file, asking for one
 * the first time. Returns whether the document is now saved. */
static gboolean save_document(Editor *ed)
{
    char *path = ed->document_path != NULL ? g_strdup(ed->document_path) : choose_document_path(ed);
    if (path == NULL)
        return FALSE;

    char *text = blend_serialize(ed->blend);
    GError *error = NULL;
    gboolean saved = g_file_set_contents(path, text, -1, &error);
    g_free(text);

    if (saved) {
        g_free(ed->document_path);
        ed->document_path = path;
        ed->modified = FALSE;
        update_title(ed);
    } else {
        GtkWidget *dialog = gtk_message_dialog_new(
            GTK_WINDOW(ed->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
            "The glyph could not be saved");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        g_error_free(error);
        g_free(path);
    }
    return saved;
}

/* Call after anything that changes the blend or how it is shown. */
static void queue_redraw(Editor *ed)
{
    gtk_widget_queue_draw(ed->area);
    gtk_widget_queue_draw(ed->preview);
}

/* Shows a line of text at the top of the canvas, or with NULL takes it away. */
static void set_notice(Editor *ed, const char *text)
{
    if (ed->notice != text) {
        ed->notice = text;
        gtk_widget_queue_draw(ed->area);
    }
}

/* Whether two paths lead to one file that is there. */
static gboolean same_file(const char *a, const char *b)
{
    GStatBuf stat_a, stat_b;
    return a != NULL && b != NULL && g_stat(a, &stat_a) == 0 && g_stat(b, &stat_b) == 0 &&
           stat_a.st_dev == stat_b.st_dev && stat_a.st_ino == stat_b.st_ino;
}

/* Whether a file is named as an export is: with .svg on the end. */
static gboolean has_export_suffix(const char *path)
{
    gsize length = strlen(path), suffix = strlen(EXPORT_SUFFIX);
    return length > suffix && g_ascii_strcasecmp(path + length - suffix, EXPORT_SUFFIX) == 0;
}

/* An export goes anywhere but onto the glyph's own files. Written over the
 * saved glyph it would take the masters with it, while the title went on
 * naming that file as saved; and the SVG a glyph was started from is never
 * written to. The chooser stays up for another name. */
static GtkFileChooserConfirmation on_export_confirm_overwrite(GtkFileChooser *chooser, gpointer data)
{
    Editor *ed = data;
    char *path = gtk_file_chooser_get_filename(chooser);
    /* A name still without its ending is not the file the export would
     * write: that one is asked about once the ending is on. */
    if (path != NULL && !has_export_suffix(path)) {
        g_free(path);
        return GTK_FILE_CHOOSER_CONFIRMATION_ACCEPT_FILENAME;
    }
    gboolean is_document = same_file(path, ed->document_path);
    gboolean is_source = !is_document && same_file(path, ed->source_path);
    if (!is_document && !is_source) {
        g_free(path);
        return GTK_FILE_CHOOSER_CONFIRMATION_CONFIRM;
    }

    char *name = g_path_get_basename(path);
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(chooser), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
        is_document ? "“%s” is the saved glyph" : "“%s” is the SVG this glyph was started from", name);
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dialog), "%s",
        is_document ? "An export there would replace both masters. Choose another name for the export."
                    : "The editor does not write to it. Choose another name for the export.");
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    g_free(name);
    g_free(path);
    return GTK_FILE_CHOOSER_CONFIRMATION_SELECT_AGAIN;
}

/* A name given back to the export's chooser with its ending on, waiting to
 * be accepted there. */
typedef struct {
    GtkDialog *dialog;
    guint source; /* 0 once it has been */
} CompletedName;

static gboolean on_export_name_completed(gpointer data)
{
    CompletedName *completed = data;
    completed->source = 0;
    gtk_dialog_response(completed->dialog, GTK_RESPONSE_ACCEPT);
    return G_SOURCE_REMOVE;
}

/* The chooser keeps its Export button off while it has no name, and takes a
 * moment after one has been typed into a box that was emptied to turn it
 * on. Enter pressed within that moment would do nothing. This turns the
 * button on as Enter goes down; the chooser still declines a name that is
 * empty. */
static gboolean on_export_chooser_key(GtkWidget *dialog, GdkEventKey *event, gpointer data)
{
    if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter ||
        event->keyval == GDK_KEY_ISO_Enter)
        gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, TRUE);
    return FALSE;
}

/* Asks where an export should go, offering a name made of the glyph's and
 * the weight on screen, in the folder the last export went to or, before
 * there has been one, beside the glyph. Another name can be typed over it,
 * and one typed without .svg on the end has it added. NULL means the user
 * backed out. */
static char *choose_export_path(Editor *ed)
{
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Export SVG", GTK_WINDOW(ed->window), GTK_FILE_CHOOSER_ACTION_SAVE,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Export", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);
    g_signal_connect(chooser, "confirm-overwrite", G_CALLBACK(on_export_confirm_overwrite), ed);
    g_signal_connect(dialog, "key-press-event", G_CALLBACK(on_export_chooser_key), NULL);

    const char *glyph_path = ed->document_path != NULL ? ed->document_path : ed->source_path;
    char *folder = g_path_get_dirname(ed->export_path != NULL ? ed->export_path : glyph_path);
    char *glyph_name = g_path_get_basename(glyph_path);
    gsize stem = strlen(glyph_name);
    const char *suffixes[] = {DOCUMENT_SUFFIX, EXPORT_SUFFIX};
    for (gsize k = 0; k < G_N_ELEMENTS(suffixes); k++) {
        gsize length = strlen(suffixes[k]);
        if (stem > length && g_ascii_strcasecmp(glyph_name + stem - length, suffixes[k]) == 0) {
            stem -= length;
            break;
        }
    }
    /* A glyph started from an export has that export's weight on the end
     * of its name, which makes way for the weight on screen. */
    const char *end = glyph_name + stem;
    if (stem > 5 && end[-5] == '-' && end[-3] == '.' &&
        ((end[-4] == '0' && g_ascii_isdigit(end[-2]) && g_ascii_isdigit(end[-1])) ||
         strncmp(end - 4, "1.00", 4) == 0))
        stem -= 5;
    /* The weight as the number beside the slider shows it, whatever the
     * locale would make of the decimal point. */
    char weight[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(weight, sizeof weight, "%.2f", ed->blend->weight);
    char *name = g_strdup_printf("%.*s-%s" EXPORT_SUFFIX, (int)stem, glyph_name, weight);
    gtk_file_chooser_set_current_folder(chooser, folder);
    gtk_file_chooser_set_current_name(chooser, name);
    g_free(name);
    g_free(glyph_name);
    g_free(folder);

    char *path = NULL;
    CompletedName completed = {GTK_DIALOG(dialog), 0};
    while (path == NULL && gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *typed = gtk_file_chooser_get_filename(chooser);
        if (typed != NULL && has_export_suffix(typed)) {
            path = typed;
        } else if (typed != NULL) {
            char *whole = g_strconcat(typed, EXPORT_SUFFIX, NULL);
            if (!g_file_test(whole, G_FILE_TEST_EXISTS)) {
                path = whole;
            } else {
                /* There is a file of that name already. The name goes back
                 * to the chooser with its ending on, to be accepted as if
                 * it had been typed whole and asked about like any other.
                 * A name typed with a folder takes the chooser there, where
                 * it waits to be accepted by hand. */
                char *folder = g_path_get_dirname(whole);
                char *name = g_path_get_basename(whole);
                char *shown = gtk_file_chooser_get_current_folder(chooser);
                gboolean here = g_strcmp0(folder, shown) == 0;
                if (!here)
                    gtk_file_chooser_set_current_folder(chooser, folder);
                gtk_file_chooser_set_current_name(chooser, name);
                if (here)
                    completed.source = g_idle_add(on_export_name_completed, &completed);
                g_free(shown);
                g_free(name);
                g_free(folder);
                g_free(whole);
            }
            g_free(typed);
        }
    }
    if (completed.source != 0)
        g_source_remove(completed.source);
    gtk_widget_destroy(dialog);
    return path;
}

/* Writes the letters in the preview strip, at the weight on screen, to an
 * SVG that it asks for each time. The glyph is neither changed nor saved by
 * it. */
static void export_line(Editor *ed)
{
    char *svg = line_svg(ed->blend);
    if (svg == NULL) {
        gtk_widget_error_bell(ed->area);
        set_notice(ed, "Not exported: the preview strip has no letters in it.");
        return;
    }
    char *path = choose_export_path(ed);
    if (path == NULL) {
        g_free(svg);
        return;
    }

    GError *error = NULL;
    if (g_file_set_contents(path, svg, -1, &error)) {
        g_free(ed->export_path);
        ed->export_path = g_strdup(path);
    } else {
        GtkWidget *dialog = gtk_message_dialog_new(
            GTK_WINDOW(ed->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
            "The SVG could not be exported");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        g_error_free(error);
    }
    g_free(path);
    g_free(svg);
}

/* Why Delete left a point in place, in a few words. */
static const char *refusal_reason(GlyphNeed need)
{
    switch (need) {
    case GLYPH_NEED_CORNERS:
        return "Not deleted: the contour would be left with fewer than three points.";
    case GLYPH_NEED_AREA:
        return "Not deleted: without this corner the contour would be flat.";
    case GLYPH_NEED_CURVE:
        return "Not deleted: a curve needs both of its handles. Ctrl+click the curve to make it straight.";
    default:
        return NULL;
    }
}

/* Why a curve was left a curve. */
static const char *straightening_refusal_reason(GlyphNeed need)
{
    switch (need) {
    case GLYPH_NEED_CORNERS:
        return "Not made straight: the contour would be left with fewer than three points.";
    case GLYPH_NEED_AREA:
        return "Not made straight: without this curve the contour would be flat.";
    default:
        return NULL;
    }
}

static View editor_view(const Editor *ed)
{
    const Glyph *g = ed->blend->instance;
    double width = gtk_widget_get_allocated_width(ed->area);
    double height = gtk_widget_get_allocated_height(ed->area);
    double avail_w = MAX(width - 2 * MARGIN, 1.0);
    double avail_h = MAX(height - 2 * MARGIN, 1.0);

    View v;
    v.scale = MIN(avail_w / g->view_w, avail_h / g->view_h);
    v.off_x = (width - g->view_w * v.scale) / 2 - g->view_x * v.scale;
    v.off_y = (height - g->view_h * v.scale) / 2 - g->view_y * v.scale;
    return v;
}

static gsize handle_at(const Editor *ed, double px, double py)
{
    View v = editor_view(ed);
    gsize index;
    if (glyph_nearest_point(ed->blend->instance, (px - v.off_x) / v.scale, (py - v.off_y) / v.scale,
                            HIT_RADIUS / v.scale, &index))
        return index;
    return NO_POINT;
}

static gboolean edge_at(const Editor *ed, double px, double py, gsize *edge, double *t)
{
    View v = editor_view(ed);
    return glyph_nearest_edge(ed->blend->instance, (px - v.off_x) / v.scale,
                              (py - v.off_y) / v.scale, EDGE_RADIUS / v.scale, edge, t);
}

/* With Ctrl held, a press on an edge is about the edge and not a new corner
 * on it, and one on a corner about its handles: see toggle_curve and
 * make_plain. */
static gboolean control_is_down(GtkWidget *widget)
{
    GdkKeymap *keymap = gdk_keymap_get_for_display(gtk_widget_get_display(widget));
    return (gdk_keymap_get_modifier_state(keymap) & GDK_CONTROL_MASK) != 0;
}

/* Makes a straight edge a curve, to be bent by its handles, and a curve a
 * straight edge again. A curve stays when its contour would enclose nothing
 * on screen without it, as a corner does. */
static void toggle_curve(Editor *ed, gsize edge)
{
    if (!glyph_edge_is_curve(ed->blend->instance, edge)) {
        blend_make_curve(ed->blend, edge);
    } else if (!blend_make_straight(ed->blend, edge)) {
        gtk_widget_error_bell(ed->area);
        set_notice(ed, straightening_refusal_reason(blend_need_for_curve(ed->blend, edge)));
        return;
    }
    set_modified(ed, TRUE);
}

/* Drops the handles of a corner that curves end at, which leaves a plain
 * corner. They stay when the corner's contour would enclose nothing on
 * screen without them. */
static void make_plain(Editor *ed, gsize corner)
{
    if (!blend_make_plain(ed->blend, corner)) {
        gtk_widget_error_bell(ed->area);
        set_notice(ed, "Not made a plain corner: without its handles the contour would be flat.");
        return;
    }
    set_modified(ed, TRUE);
}

static void update_cursor(Editor *ed)
{
    GdkWindow *window = gtk_widget_get_window(ed->area);
    if (window == NULL)
        return;

    const char *name = ed->drag != NO_POINT    ? "grabbing"
                       : ed->hover != NO_POINT ? "grab"
                       : ed->hover_edge        ? "crosshair"
                                               : NULL;
    GdkCursor *cursor = name ? gdk_cursor_new_from_name(gdk_window_get_display(window), name) : NULL;
    gdk_window_set_cursor(window, cursor);
    g_clear_object(&cursor);
}

static void set_pointer(Editor *ed, double px, double py)
{
    ed->pointer_x = px;
    ed->pointer_y = py;
    ed->pointer_inside = px >= 0 && py >= 0 && px < gtk_widget_get_allocated_width(ed->area) &&
                         py < gtk_widget_get_allocated_height(ed->area);
}

/* Works out what the pointer is over. Call after the pointer moves and after
 * anything that moves, adds or removes points under it. */
static void refresh_hover(Editor *ed)
{
    ed->hover = NO_POINT;
    ed->hover_edge = FALSE;
    if (ed->drag == NO_POINT && ed->pointer_inside) {
        ed->hover = handle_at(ed, ed->pointer_x, ed->pointer_y);
        if (ed->hover == NO_POINT)
            ed->hover_edge = edge_at(ed, ed->pointer_x, ed->pointer_y, &ed->edge, &ed->edge_t);
    }
    update_cursor(ed);
    queue_redraw(ed);
}

/* Corners have square handles, and a curve's control points round ones. */
static void draw_handle(cairo_t *cr, View v, GlyphPoint point, gboolean round, double half,
                        gboolean filled, double alpha)
{
    double x = floor(point.x * v.scale + v.off_x) + 0.5;
    double y = floor(point.y * v.scale + v.off_y) + 0.5;

    if (round) {
        cairo_new_sub_path(cr);
        cairo_arc(cr, x, y, half, 0, 2 * G_PI);
    } else {
        cairo_rectangle(cr, x - half, y - half, 2 * half, 2 * half);
    }
    if (filled)
        cairo_set_source_rgba(cr, 0.145, 0.388, 0.922, alpha);
    else
        cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    cairo_fill_preserve(cr);
    if (filled)
        cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    else
        cairo_set_source_rgba(cr, 0.145, 0.388, 0.922, alpha);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
}

/* Sets the notice centred along the top of the canvas, in the margin above
 * the glyph's view box. */
static void draw_notice(GtkWidget *widget, cairo_t *cr, const char *text)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
    int text_w, text_h;
    pango_layout_get_pixel_size(layout, &text_w, &text_h);

    double w = text_w + 2 * NOTICE_PAD_X, h = text_h + 2 * NOTICE_PAD_Y;
    double x = floor(MAX((gtk_widget_get_allocated_width(widget) - w) / 2, 0.0));
    double y = NOTICE_TOP, r = NOTICE_RADIUS;

    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.118, 0.129, 0.149);
    cairo_fill(cr);

    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, x + NOTICE_PAD_X, y + NOTICE_PAD_Y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

/* Adds the glyph's contours to the current path, ready to fill. */
static void trace_outline(cairo_t *cr, const Glyph *g, View v)
{
    for (gsize c = 0; c < g->n_contours; c++) {
        gsize end = glyph_contour_end(g, c);
        for (gsize i = g->contour_starts[c]; i < end; i++) {
            double x = g->points[i].x * v.scale + v.off_x;
            double y = g->points[i].y * v.scale + v.off_y;
            if (i == g->contour_starts[c]) {
                cairo_move_to(cr, x, y);
            } else if (!g->control[i]) {
                cairo_line_to(cr, x, y);
            } else {
                /* A curve: this control point, the next, and the corner
                 * after them, which for the closing edge is the first. */
                GlyphPoint second = g->points[i + 1];
                GlyphPoint to = g->points[i + 2 < end ? i + 2 : g->contour_starts[c]];
                cairo_curve_to(cr, x, y, second.x * v.scale + v.off_x, second.y * v.scale + v.off_y,
                               to.x * v.scale + v.off_x, to.y * v.scale + v.off_y);
                i += 2;
            }
        }
        cairo_close_path(cr);
    }
    cairo_set_fill_rule(cr, g->even_odd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    Editor *ed = data;
    const Glyph *g = ed->blend->instance;
    View v = editor_view(ed);

    cairo_set_source_rgb(cr, 0.957, 0.949, 0.933);
    cairo_paint(cr);

    trace_outline(cr, g, v);
    cairo_set_source_rgb(cr, 0.118, 0.129, 0.149);
    cairo_fill(cr);

    /* When asked for, ghosts of the two masters, in a grey that shows on the
     * fill as well as off it: under the fill the lighter master would be
     * hidden. At an end of the slider the blend is that master, which needs
     * no ghost. */
    cairo_set_line_width(cr, 1.0);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgb(cr, 0.58, 0.60, 0.64);
    if (ed->show_masters && ed->blend->weight > 0) {
        trace_outline(cr, ed->blend->light, v);
        cairo_stroke(cr);
    }
    if (ed->show_masters && ed->blend->weight < 1) {
        trace_outline(cr, ed->blend->heavy, v);
        cairo_stroke(cr);
    }

    /* The outline keeps edges visible where the fill collapses or cancels out. */
    trace_outline(cr, g, v);
    cairo_set_source_rgb(cr, 0.145, 0.388, 0.922);
    cairo_stroke(cr);

    /* A line ties each control point to the corner it goes with. One that
     * has been dropped on its corner is not shown. */
    for (gsize i = 0; i < g->n_points; i++) {
        if (!g->control[i] || glyph_control_is_dropped(g, i))
            continue;
        GlyphPoint corner = g->points[glyph_control_corner(g, i)];
        cairo_move_to(cr, corner.x * v.scale + v.off_x, corner.y * v.scale + v.off_y);
        cairo_line_to(cr, g->points[i].x * v.scale + v.off_x, g->points[i].y * v.scale + v.off_y);
    }
    cairo_stroke(cr);

    /* A faint handle previews the point a press on this edge would insert,
     * or with Ctrl held the two handles it would give a straight edge. */
    if (ed->hover_edge && !control_is_down(widget)) {
        draw_handle(cr, v, glyph_edge_point(g, ed->edge, ed->edge_t), FALSE, HANDLE_HALF, FALSE, 0.75);
    } else if (ed->hover_edge && !glyph_edge_is_curve(g, ed->edge)) {
        draw_handle(cr, v, glyph_edge_point(g, ed->edge, 1.0 / 3), TRUE, HANDLE_HALF, FALSE, 0.75);
        draw_handle(cr, v, glyph_edge_point(g, ed->edge, 2.0 / 3), TRUE, HANDLE_HALF, FALSE, 0.75);
    }

    for (gsize i = 0; i < g->n_points; i++) {
        if (g->control[i] && glyph_control_is_dropped(g, i))
            continue;
        gboolean prominent = i == ed->drag || i == ed->hover;
        draw_handle(cr, v, g->points[i], g->control[i], prominent ? HANDLE_HALF + 1.5 : HANDLE_HALF,
                    i == ed->selected, 1.0);
    }

    if (ed->notice != NULL)
        draw_notice(widget, cr, ed->notice);

    return FALSE;
}

/* Sets a short string in the blend as it stands, large enough to judge the
 * letterform by: the glyph once for every letter of what has been typed for
 * it. Each glyph takes the width of its view box, so the string shows how
 * the glyph sits beside itself. */
static gboolean on_draw_preview(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    Editor *ed = data;
    const Glyph *g = ed->blend->instance;
    double width = gtk_widget_get_allocated_width(widget);
    double height = gtk_widget_get_allocated_height(widget);

    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);

    const char *text = line_text(ed->blend);
    double line = 0; /* in widths of the glyph */
    for (const char *p = text; *p != '\0'; p = g_utf8_next_char(p))
        line += line_advance(g_utf8_get_char(p));

    /* As tall as the strip allows, or smaller for a line too long to fit
     * across it at that size, and centred both ways. */
    View v;
    v.scale = MAX(height - 2 * PREVIEW_MARGIN, 1.0) / g->view_h;
    double room = MAX(width - 2 * PREVIEW_MARGIN, 1.0);
    if (line * g->view_w * v.scale > room)
        v.scale = room / (line * g->view_w);
    v.off_y = (height - g->view_h * v.scale) / 2 - g->view_y * v.scale;
    double advance = g->view_w * v.scale;
    double x = (width - line * advance) / 2;

    cairo_set_source_rgb(cr, 0.118, 0.129, 0.149);
    for (const char *p = text; *p != '\0'; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (line_sets_glyph(c)) {
            v.off_x = x - g->view_x * v.scale;
            /* Filled one at a time, so that glyphs reaching past their view
             * box overlap their neighbours instead of cancelling them out. */
            trace_outline(cr, g, v);
            cairo_fill(cr);
        }
        x += line_advance(c) * advance;
    }
    return FALSE;
}

static gboolean on_button_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    Editor *ed = data;
    set_notice(ed, NULL);
    /* The canvas takes no keyboard focus, so a press on it has to end any
     * typing in the weight's number or the preview's text itself, for Delete
     * to be about corners. */
    if (gtk_widget_is_focus(ed->weight_value) || gtk_widget_is_focus(ed->preview_text))
        gtk_widget_grab_focus(ed->slider);
    if (event->type != GDK_BUTTON_PRESS || event->button != GDK_BUTTON_PRIMARY)
        return FALSE;
    set_pointer(ed, event->x, event->y);

    gsize edge;
    double t;
    gsize index = handle_at(ed, event->x, event->y);
    const Glyph *g = ed->blend->instance;
    gboolean has_handles = index != NO_POINT && !g->control[index] && !glyph_corner_is_plain(g, index);
    if ((event->state & GDK_CONTROL_MASK) && (index == NO_POINT || has_handles)) {
        /* These change which points there are, so none stays selected. */
        ed->selected = NO_POINT;
        if (has_handles)
            make_plain(ed, index);
        else if (edge_at(ed, event->x, event->y, &edge, &t))
            toggle_curve(ed, edge);
        refresh_hover(ed);
        return TRUE;
    }
    gboolean inserted = index == NO_POINT && edge_at(ed, event->x, event->y, &edge, &t);
    if (index != NO_POINT || inserted) {
        /* What Escape goes back to: the masters before this press changes
         * anything in them. */
        glyph_free(ed->press_light);
        glyph_free(ed->press_heavy);
        ed->press_light = glyph_copy(ed->blend->light);
        ed->press_heavy = glyph_copy(ed->blend->heavy);
    }
    if (inserted)
        index = blend_insert_point(ed->blend, edge, t);

    ed->selected = index;
    if (index != NO_POINT) {
        ed->drag_from_modified = ed->modified;
        if (inserted)
            set_modified(ed, TRUE);
        View v = editor_view(ed);
        GlyphPoint point = ed->blend->instance->points[index];
        ed->drag = index;
        ed->drag_moved = FALSE;
        ed->drag_inserted = inserted;
        ed->press_x = event->x;
        ed->press_y = event->y;
        /* Keeping the pick-up offset stops the point jumping to the pointer. */
        ed->grab_dx = event->x - (point.x * v.scale + v.off_x);
        ed->grab_dy = event->y - (point.y * v.scale + v.off_y);
    }
    refresh_hover(ed);
    return TRUE;
}

static gboolean on_motion(GtkWidget *widget, GdkEventMotion *event, gpointer data)
{
    Editor *ed = data;
    set_pointer(ed, event->x, event->y);
    if (ed->drag == NO_POINT) {
        refresh_hover(ed);
        return FALSE;
    }

    /* A click that selects a point, or inserts one, must not nudge it. */
    if (!ed->drag_moved) {
        if (hypot(event->x - ed->press_x, event->y - ed->press_y) < DRAG_THRESHOLD)
            return TRUE;
        ed->drag_moved = TRUE;
    }

    /* The view does not follow the points, so a point dropped outside the
     * window could never be picked up again. */
    View v = editor_view(ed);
    double px = CLAMP(event->x - ed->grab_dx, 0.0, (double)gtk_widget_get_allocated_width(widget));
    double py = CLAMP(event->y - ed->grab_dy, 0.0, (double)gtk_widget_get_allocated_height(widget));
    GlyphPoint target = {(px - v.off_x) / v.scale, (py - v.off_y) / v.scale};
    blend_move_point(ed->blend, ed->drag, target);
    set_modified(ed, TRUE);
    queue_redraw(ed);
    return TRUE;
}

static gboolean on_button_release(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    Editor *ed = data;
    if (event->button != GDK_BUTTON_PRIMARY || ed->drag == NO_POINT)
        return FALSE;
    set_pointer(ed, event->x, event->y);
    ed->drag = NO_POINT;
    refresh_hover(ed);
    return TRUE;
}

static gboolean on_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data)
{
    Editor *ed = data;
    if (ed->drag == NO_POINT) {
        ed->pointer_inside = FALSE;
        refresh_hover(ed);
    }
    return FALSE;
}

/* Ctrl going down or up changes what a press on the edge under the pointer
 * would do, and so what the canvas shows there. */
static gboolean on_control_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    Editor *ed = data;
    if (event->keyval == GDK_KEY_Control_L || event->keyval == GDK_KEY_Control_R)
        gtk_widget_queue_draw(ed->area);
    return FALSE;
}

static gboolean on_key_press(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    Editor *ed = data;
    /* Keys typed into the weight's number or the preview's text are their own. */
    if (gtk_widget_is_focus(ed->weight_value) || gtk_widget_is_focus(ed->preview_text))
        return FALSE;

    switch (event->keyval) {
    case GDK_KEY_Escape:
        /* Abandons the press in progress: a held point goes back where it
         * was picked up, with whatever it took along, and one the press
         * inserted is taken out again. */
        if (ed->drag == NO_POINT)
            return FALSE;
        blend_restore_masters(ed->blend, ed->press_light, ed->press_heavy);
        ed->press_light = ed->press_heavy = NULL;
        if (ed->drag_inserted)
            ed->selected = NO_POINT;
        ed->drag = NO_POINT;
        /* Everything the press changed has been undone. */
        set_modified(ed, ed->drag_from_modified);
        refresh_hover(ed);
        return TRUE;

    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
    case GDK_KEY_BackSpace:
        if (ed->selected == NO_POINT)
            return FALSE;
        if (!blend_delete_point(ed->blend, ed->selected)) {
            /* Without this point the contour would enclose nothing. The
             * bell rings as the notice goes up, and not again for a held
             * key's repeats or further presses while it is still showing. */
            const char *reason = refusal_reason(blend_need_for_point(ed->blend, ed->selected));
            if (ed->notice != reason) {
                gtk_widget_error_bell(ed->area);
                set_notice(ed, reason);
            }
            return TRUE;
        }
        set_notice(ed, NULL);
        ed->selected = NO_POINT;
        ed->drag = NO_POINT;
        set_modified(ed, TRUE);
        refresh_hover(ed);
        return TRUE;

    default:
        return FALSE;
    }
}

/* Where the knob goes when it is sent to a weight: to an end of the range
 * from where the number beside the slider would show 0.00 or 1.00, and
 * otherwise to that weight. A knob that reads as an end is then on that
 * master alone, where a dragged corner leaves the other master untouched. */
static double settled_weight(double weight)
{
    double hundredths = round(weight * 100);
    return hundredths <= 0 ? 0.0 : hundredths >= 100 ? 1.0 : weight;
}

static void update_weight_value(Editor *ed)
{
    char text[16];
    g_snprintf(text, sizeof text, "%.2f", ed->blend->weight);
    gtk_entry_set_text(GTK_ENTRY(ed->weight_value), text);
}

static void on_weight_changed(GtkRange *range, gpointer data)
{
    Editor *ed = data;
    /* A held point is let go: it would no longer be under the pointer. */
    ed->drag = NO_POINT;
    /* The notice is about the blend that was on screen. */
    set_notice(ed, NULL);
    blend_set_weight(ed->blend, gtk_range_get_value(range));
    update_weight_value(ed);
    set_modified(ed, TRUE);
    refresh_hover(ed);
}

/* Takes the slider to an end from where the number would already read as
 * that end, and otherwise leaves it to go where it was sent. */
static gboolean on_weight_change_value(GtkRange *range, GtkScrollType scroll, gdouble value,
                                       gpointer data)
{
    double settled = settled_weight(value);
    if (settled == value)
        return FALSE;

    /* The wheel steps from where the slider is, and a step too short to
     * clear an end would never get off it: it takes the slider just clear. */
    GdkEvent *event = gtk_get_current_event();
    gboolean wheel = event != NULL && event->type == GDK_SCROLL;
    g_clear_pointer(&event, gdk_event_free);
    if (wheel && value > 0 && value < 1 && gtk_range_get_value(range) == settled)
        settled = fabs(settled - 0.01);

    gtk_range_set_value(range, settled);
    return TRUE;
}

/* A click on the slider or the preview's text takes the notice away, as one
 * on the canvas does. */
static gboolean on_control_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    set_notice(data, NULL);
    return FALSE;
}

/* The strip follows the text as it is typed. The word it shows is saved
 * with the glyph, so a different word is a change to save. */
static void on_preview_text_changed(GtkEditable *editable, gpointer data)
{
    Editor *ed = data;
    const char *text = gtk_entry_get_text(GTK_ENTRY(editable));
    glong length = g_utf8_strlen(text, -1);
    /* Text that has just grown is a word being typed, and the one to go
     * back to when the box is emptied. Text that has shrunk is on its way
     * to being cleared: it is shown, but it is not a word to keep. */
    if (length > ed->preview_length && line_sets_any(text)) {
        g_free(ed->preview_word);
        ed->preview_word = g_strdup(text);
    }
    ed->preview_length = length;

    /* A box that has been emptied, or holds only spaces, has nothing to
     * set: the last word typed stays up until there is another. */
    const char *shown = line_sets_any(text) ? text : ed->preview_word;
    if (g_strcmp0(shown, ed->blend->preview) != 0) {
        blend_set_preview(ed->blend, shown);
        set_modified(ed, TRUE);
        gtk_widget_queue_draw(ed->preview);
    }
}

/* Enter hands the keyboard back to the slider; the text stays. */
static void on_preview_text_activate(GtkEntry *entry, gpointer data)
{
    Editor *ed = data;
    gtk_widget_grab_focus(ed->slider);
}

/* And so does Escape. */
static gboolean on_preview_text_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    Editor *ed = data;
    if (event->keyval != GDK_KEY_Escape)
        return FALSE;
    gtk_widget_grab_focus(ed->slider);
    return TRUE;
}

/* The first click on the weight's number selects it all, so that typing
 * replaces it. */
static gboolean on_weight_value_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    set_notice(data, NULL);
    if (gtk_widget_is_focus(widget) || event->type != GDK_BUTTON_PRESS ||
        event->button != GDK_BUTTON_PRIMARY)
        return FALSE;
    gtk_widget_grab_focus(widget);
    gtk_editable_select_region(GTK_EDITABLE(widget), 0, -1);
    return TRUE;
}

/* Enter sends the slider, and with it the blend, to the weight typed, and
 * hands the keyboard back to the slider. A weight beyond either end goes to
 * that end. Text that is not a number is refused and left to be corrected. */
static void on_weight_value_activate(GtkEntry *entry, gpointer data)
{
    Editor *ed = data;
    const char *text = gtk_entry_get_text(entry);
    char *end;
    double weight = g_strtod(text, &end);
    gboolean is_number = end != text && isfinite(weight);
    while (g_ascii_isspace(*end))
        end++;
    if (!is_number || *end != '\0') {
        gtk_widget_error_bell(GTK_WIDGET(entry));
        gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
        return;
    }
    gtk_range_set_value(GTK_RANGE(ed->slider), weight);
    update_weight_value(ed);
    gtk_widget_grab_focus(ed->slider);
}

/* Escape gives up what was typed. */
static gboolean on_weight_value_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    Editor *ed = data;
    if (event->keyval != GDK_KEY_Escape)
        return FALSE;
    update_weight_value(ed);
    gtk_widget_grab_focus(ed->slider);
    return TRUE;
}

/* When the keyboard goes elsewhere in the window the number is the weight
 * again, whatever was typed. It keeps the typing while it is only the window
 * that has lost the keyboard. */
static gboolean on_weight_value_focus_out(GtkWidget *widget, GdkEventFocus *event, gpointer data)
{
    if (!gtk_widget_is_focus(widget))
        update_weight_value(data);
    return FALSE;
}

static void on_masters_toggled(GtkToggleButton *button, gpointer data)
{
    Editor *ed = data;
    ed->show_masters = gtk_toggle_button_get_active(button);
    gtk_widget_queue_draw(ed->area);
}

static gboolean on_save_shortcut(GtkAccelGroup *group, GObject *window, guint keyval,
                                 GdkModifierType modifiers, gpointer data)
{
    Editor *ed = data;
    ed->drag = NO_POINT;
    refresh_hover(ed);
    save_document(ed);
    return TRUE;
}

/* Ctrl+E and the Export button. */
static void start_export(Editor *ed)
{
    ed->drag = NO_POINT;
    set_notice(ed, NULL);
    refresh_hover(ed);
    export_line(ed);
}

static gboolean on_export_shortcut(GtkAccelGroup *group, GObject *window, guint keyval,
                                   GdkModifierType modifiers, gpointer data)
{
    start_export(data);
    return TRUE;
}

static void on_export_clicked(GtkButton *button, gpointer data)
{
    start_export(data);
}

/* Closing with unsaved changes asks first. Returning TRUE keeps the window. */
static gboolean on_delete_event(GtkWidget *window, GdkEvent *event, gpointer data)
{
    Editor *ed = data;
    if (!ed->modified)
        return FALSE;
    if (ed->asking_to_close)
        return TRUE;

    char *name = document_name(ed);
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        "Save changes to “%s” before closing?", name);
    g_free(name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
                                             "Changes that are not saved will be lost.");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Close _without Saving", GTK_RESPONSE_REJECT,
                           "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);

    ed->asking_to_close = TRUE;
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    ed->asking_to_close = FALSE;

    if (response == GTK_RESPONSE_REJECT)
        return FALSE;
    if (response == GTK_RESPONSE_ACCEPT)
        return !save_document(ed);
    return TRUE;
}

/* Reads either kind of file the editor opens: a document saved with Ctrl+S,
 * which brings back both masters and the weight, or an SVG outline to start
 * a new document from. */
static Blend *open_file(const char *path, gboolean *is_document)
{
    GError *error = NULL;
    char *text;
    if (!g_file_get_contents(path, &text, NULL, &error)) {
        g_printerr("%s\n", error->message);
        g_error_free(error);
        return NULL;
    }

    const char *start = text;
    if (g_str_has_prefix(start, "\xEF\xBB\xBF"))
        start += 3;
    while (g_ascii_isspace(*start))
        start++;
    *is_document = *start != '<';

    Blend *blend = NULL;
    if (*is_document) {
        blend = blend_parse(text, &error);
        if (blend == NULL)
            g_prefix_error(&error, "not an SVG or a saved glyph: ");
    } else {
        Glyph *outline = glyph_parse_svg(text, -1, &error);
        if (outline != NULL) {
            blend = blend_new(outline);
            glyph_free(outline);
        }
    }
    g_free(text);

    if (blend == NULL) {
        g_printerr("%s: %s\n", path, error->message);
        g_error_free(error);
    }
    return blend;
}

/* Without an argument, open the bundled A from the working directory or,
 * failing that, from the checkout the binary was built in. */
static char *default_glyph_path(void)
{
    if (g_file_test(DEFAULT_GLYPH, G_FILE_TEST_EXISTS))
        return g_strdup(DEFAULT_GLYPH);

    char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (exe != NULL) {
        char *dir = g_path_get_dirname(exe);
        char *path = g_build_filename(dir, "..", DEFAULT_GLYPH, NULL);
        g_free(dir);
        g_free(exe);
        if (g_file_test(path, G_FILE_TEST_EXISTS))
            return path;
        g_free(path);
    }
    return g_strdup(DEFAULT_GLYPH);
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);

    if (argc > 2) {
        g_printerr("usage: %s [outline.svg | saved" DOCUMENT_SUFFIX "]\n", argv[0]);
        return 2;
    }
    char *given = argc == 2 ? g_strdup(argv[1]) : default_glyph_path();
    char *path = g_canonicalize_filename(given, NULL);
    g_free(given);

    Editor ed = {.selected = NO_POINT, .hover = NO_POINT, .drag = NO_POINT};
    gboolean is_document;
    ed.blend = open_file(path, &is_document);
    if (ed.blend == NULL) {
        g_free(path);
        return 1;
    }
    if (is_document)
        ed.document_path = path;
    else
        ed.source_path = path;

    ed.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget *window = ed.window;
    update_title(&ed);
    g_signal_connect(window, "delete-event", G_CALLBACK(on_delete_event), &ed);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_control_key), &ed);
    g_signal_connect(window, "key-release-event", G_CALLBACK(on_control_key), &ed);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_key_press), &ed);

    GtkAccelGroup *shortcuts = gtk_accel_group_new();
    gtk_accel_group_connect(shortcuts, GDK_KEY_s, GDK_CONTROL_MASK, 0,
                            g_cclosure_new(G_CALLBACK(on_save_shortcut), &ed, NULL));
    gtk_accel_group_connect(shortcuts, GDK_KEY_e, GDK_CONTROL_MASK, 0,
                            g_cclosure_new(G_CALLBACK(on_export_shortcut), &ed, NULL));
    gtk_window_add_accel_group(GTK_WINDOW(window), shortcuts);

    ed.area = gtk_drawing_area_new();
    gtk_widget_add_events(ed.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                       GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(ed.area, "draw", G_CALLBACK(on_draw), &ed);
    g_signal_connect(ed.area, "button-press-event", G_CALLBACK(on_button_press), &ed);
    g_signal_connect(ed.area, "button-release-event", G_CALLBACK(on_button_release), &ed);
    g_signal_connect(ed.area, "motion-notify-event", G_CALLBACK(on_motion), &ed);
    g_signal_connect(ed.area, "leave-notify-event", G_CALLBACK(on_leave), &ed);

    ed.preview = gtk_drawing_area_new();
    gtk_widget_set_size_request(ed.preview, -1, PREVIEW_HEIGHT);
    g_signal_connect(ed.preview, "draw", G_CALLBACK(on_draw_preview), &ed);

    ed.preview_text = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ed.preview_text), "Type a word: the strip sets the glyph for each of its letters");
    gtk_widget_set_tooltip_text(ed.preview_text, "Preview text");
    atk_object_set_name(gtk_widget_get_accessible(ed.preview_text), "Preview text");
    g_signal_connect(ed.preview_text, "changed", G_CALLBACK(on_preview_text_changed), &ed);
    g_signal_connect(ed.preview_text, "activate", G_CALLBACK(on_preview_text_activate), &ed);
    g_signal_connect(ed.preview_text, "key-press-event", G_CALLBACK(on_preview_text_key), &ed);
    g_signal_connect(ed.preview_text, "button-press-event", G_CALLBACK(on_control_press), &ed);
    /* A saved glyph opens with its word back in the box, as if just typed. */
    if (ed.blend->preview != NULL)
        gtk_entry_set_text(GTK_ENTRY(ed.preview_text), ed.blend->preview);

    GtkWidget *weight = ed.slider = gtk_scale_new(
        GTK_ORIENTATION_HORIZONTAL,
        gtk_adjustment_new(ed.blend->weight, 0.0, 1.0, 0.01, 0.1, 0.0));
    gtk_scale_set_draw_value(GTK_SCALE(weight), FALSE);
    gtk_widget_set_tooltip_text(weight, "Weight");
    atk_object_set_name(gtk_widget_get_accessible(weight), "Weight");
    g_signal_connect(weight, "change-value", G_CALLBACK(on_weight_change_value), &ed);
    g_signal_connect(weight, "value-changed", G_CALLBACK(on_weight_changed), &ed);
    g_signal_connect(weight, "button-press-event", G_CALLBACK(on_control_press), &ed);

    /* Just wide enough for a weight, with digits of one width, so the
     * number stays put as it changes. */
    ed.weight_value = gtk_entry_new();
    GtkEntry *value = GTK_ENTRY(ed.weight_value);
    gtk_entry_set_width_chars(value, 5);
    gtk_entry_set_max_width_chars(value, 5);
    gtk_entry_set_alignment(value, 0.5);
    gtk_entry_set_input_purpose(value, GTK_INPUT_PURPOSE_NUMBER);
    PangoAttrList *figures = pango_attr_list_new();
    pango_attr_list_insert(figures, pango_attr_font_features_new("tnum=1"));
    gtk_entry_set_attributes(value, figures);
    pango_attr_list_unref(figures);
    gtk_widget_set_tooltip_text(ed.weight_value, "Weight: type one from 0 to 1 and press Enter");
    atk_object_set_name(gtk_widget_get_accessible(ed.weight_value), "Weight");
    g_signal_connect(value, "button-press-event", G_CALLBACK(on_weight_value_press), &ed);
    g_signal_connect(value, "activate", G_CALLBACK(on_weight_value_activate), &ed);
    g_signal_connect(value, "key-press-event", G_CALLBACK(on_weight_value_key), &ed);
    g_signal_connect(value, "focus-out-event", G_CALLBACK(on_weight_value_focus_out), &ed);
    update_weight_value(&ed);

    /* A click leaves the keyboard with the slider, for its arrow keys. */
    GtkWidget *masters = gtk_toggle_button_new_with_label("Masters");
    gtk_widget_set_focus_on_click(masters, FALSE);
    gtk_widget_set_tooltip_text(masters, "Show the outlines of the light and heavy masters");
    g_signal_connect(masters, "toggled", G_CALLBACK(on_masters_toggled), &ed);

    /* Beside the text whose letters it exports. Like Masters, it leaves the
     * keyboard where it was. */
    GtkWidget *export = gtk_button_new_with_label("Export SVG…");
    gtk_widget_set_focus_on_click(export, FALSE);
    gtk_widget_set_tooltip_text(export, "Save the letters in the strip, at this weight, as an SVG (Ctrl+E)");
    g_signal_connect(export, "clicked", G_CALLBACK(on_export_clicked), &ed);

    GtkWidget *text_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    g_object_set(text_row, "margin", 10, "margin-start", 16, "margin-end", 16, NULL);
    gtk_box_pack_start(GTK_BOX(text_row), gtk_label_new("Preview"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(text_row), ed.preview_text, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(text_row), export, FALSE, FALSE, 0);

    GtkWidget *weight_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    g_object_set(weight_row, "margin", 10, "margin-start", 16, "margin-end", 16, NULL);
    gtk_box_pack_start(GTK_BOX(weight_row), gtk_label_new("Light"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(weight_row), weight, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(weight_row), gtk_label_new("Heavy"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(weight_row), ed.weight_value, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(weight_row), masters, FALSE, FALSE, 0);

    GtkWidget *layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(layout), text_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(layout), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(layout), ed.preview, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(layout), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(layout), ed.area, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(layout), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(layout), weight_row, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(window), layout);
    /* The keyboard starts with the slider, not with the first control down
     * the window, the preview's text. */
    gtk_widget_grab_focus(ed.slider);

    /* Size the window so the canvas starts out at its intended size. */
    gtk_widget_show_all(layout);
    int controls_height;
    gtk_widget_get_preferred_height(layout, NULL, &controls_height);
    gtk_window_set_default_size(GTK_WINDOW(window), CANVAS_WIDTH, CANVAS_HEIGHT + controls_height);

    gtk_widget_show_all(window);
    gtk_main();

    blend_free(ed.blend);
    glyph_free(ed.press_light);
    glyph_free(ed.press_heavy);
    g_free(ed.document_path);
    g_free(ed.source_path);
    g_free(ed.export_path);
    g_free(ed.preview_word);
    return 0;
}
