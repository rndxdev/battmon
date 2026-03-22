#include <gtk/gtk.h>
#include <libnotify/notify.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BAT_PATH "/sys/class/power_supply/BAT0/"
#define CHARGE_THRESHOLD 80
#define POLL_INTERVAL_MS 3000

typedef struct {
    GtkWidget *window;
    GtkWidget *level_bar;
    GtkWidget *pct_label;
    GtkWidget *status_label;
    GtkWidget *rate_label;
    GtkWidget *health_label;
    GtkWidget *time_label;
    gboolean threshold_notified;
} BattMon;

static int read_int(const char *file) {
    char path[256];
    snprintf(path, sizeof(path), BAT_PATH "%s", file);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int val;
    if (fscanf(f, "%d", &val) != 1) val = -1;
    fclose(f);
    return val;
}

static void read_str(const char *file, char *buf, size_t len) {
    char path[256];
    snprintf(path, sizeof(path), BAT_PATH "%s", file);
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(buf, len, "unknown"); return; }
    if (!fgets(buf, len, f)) snprintf(buf, len, "unknown");
    fclose(f);
    buf[strcspn(buf, "\n")] = '\0';
}

static void get_color(int pct, double *r, double *g, double *b) {
    if (pct >= 80)      { *r = 0.18; *g = 0.80; *b = 0.44; } // green
    else if (pct >= 50) { *r = 0.20; *g = 0.60; *b = 0.86; } // blue
    else if (pct >= 20) { *r = 0.95; *g = 0.77; *b = 0.06; } // yellow
    else                { *r = 0.91; *g = 0.30; *b = 0.24; } // red
}

static gboolean draw_battery(GtkWidget *widget, cairo_t *cr, gpointer data) {
    int pct = GPOINTER_TO_INT(data);
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);

    // battery body outline
    double bx = w * 0.15, by = h * 0.05;
    double bw = w * 0.65, bh = h * 0.9;
    double radius = 12.0;

    // rounded rect
    cairo_new_sub_path(cr);
    cairo_arc(cr, bx + bw - radius, by + radius, radius, -G_PI/2, 0);
    cairo_arc(cr, bx + bw - radius, by + bh - radius, radius, 0, G_PI/2);
    cairo_arc(cr, bx + radius, by + bh - radius, radius, G_PI/2, G_PI);
    cairo_arc(cr, bx + radius, by + radius, radius, G_PI, 3*G_PI/2);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.85, 0.85, 0.85);
    cairo_set_line_width(cr, 3.0);
    cairo_stroke(cr);

    // battery tip
    double tx = bx + bw, ty = by + bh * 0.3;
    double tw = w * 0.06, th = bh * 0.4;
    cairo_new_sub_path(cr);
    cairo_arc(cr, tx + tw - 4, ty + 4, 4, -G_PI/2, 0);
    cairo_arc(cr, tx + tw - 4, ty + th - 4, 4, 0, G_PI/2);
    cairo_line_to(cr, tx, ty + th);
    cairo_line_to(cr, tx, ty);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.85, 0.85, 0.85);
    cairo_fill(cr);

    // fill level
    double pad = 6.0;
    double fill_max_w = bw - pad * 2;
    double fill_w = fill_max_w * (pct / 100.0);
    double fill_h = bh - pad * 2;

    double r, g, b;
    get_color(pct, &r, &g, &b);

    // gradient fill
    cairo_pattern_t *pat = cairo_pattern_create_linear(bx + pad, 0, bx + pad + fill_w, 0);
    cairo_pattern_add_color_stop_rgba(pat, 0.0, r, g, b, 0.7);
    cairo_pattern_add_color_stop_rgba(pat, 1.0, r, g, b, 1.0);

    double fx = bx + pad, fy = by + pad;
    double fr = 8.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, fx + fill_w - fr, fy + fr, fr, -G_PI/2, 0);
    cairo_arc(cr, fx + fill_w - fr, fy + fill_h - fr, fr, 0, G_PI/2);
    cairo_arc(cr, fx + fr, fy + fill_h - fr, fr, G_PI/2, G_PI);
    cairo_arc(cr, fx + fr, fy + fr, fr, G_PI, 3*G_PI/2);
    cairo_close_path(cr);
    cairo_set_source(cr, pat);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);

    // percentage text centered on battery
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 42);
    char txt[8];
    snprintf(txt, sizeof(txt), "%d%%", pct);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, txt, &ext);
    cairo_move_to(cr, bx + (bw - ext.width) / 2 - ext.x_bearing,
                      by + (bh - ext.height) / 2 - ext.y_bearing);
    cairo_show_text(cr, txt);

    return FALSE;
}

static gboolean update(gpointer user_data) {
    BattMon *mon = (BattMon *)user_data;

    int pct = read_int("capacity");
    int current = read_int("current_now");  // microamps
    int voltage = read_int("voltage_now");  // microvolts
    int charge_now = read_int("charge_now");
    int charge_full = read_int("charge_full");
    int charge_full_design = read_int("charge_full_design");

    char status[32];
    read_str("status", status, sizeof(status));

    if (pct < 0) return TRUE;

    // power in watts
    double watts = (current / 1e6) * (voltage / 1e6);

    // health
    double health = 0;
    if (charge_full_design > 0)
        health = (charge_full / (double)charge_full_design) * 100.0;

    // time estimate
    char time_str[64];
    if (strcmp(status, "Discharging") == 0 && current > 0) {
        double hours = (charge_now / (double)current);
        int h = (int)hours;
        int m = (int)((hours - h) * 60);
        snprintf(time_str, sizeof(time_str), "%dh %dm remaining", h, m);
    } else if (strcmp(status, "Charging") == 0 && current > 0) {
        double hours = ((charge_full - charge_now) / (double)current);
        int h = (int)hours;
        int m = (int)((hours - h) * 60);
        snprintf(time_str, sizeof(time_str), "%dh %dm to full", h, m);
    } else {
        snprintf(time_str, sizeof(time_str), "--");
    }

    // update labels
    char buf[128];

    snprintf(buf, sizeof(buf),
        "<span font='48' weight='bold'>%d%%</span>", pct);
    gtk_label_set_markup(GTK_LABEL(mon->pct_label), buf);

    double r, g, b;
    get_color(pct, &r, &g, &b);

    char status_icon[16];
    if (strcmp(status, "Charging") == 0)
        snprintf(status_icon, sizeof(status_icon), "+++");
    else if (strcmp(status, "Discharging") == 0)
        snprintf(status_icon, sizeof(status_icon), "---");
    else
        snprintf(status_icon, sizeof(status_icon), " = ");

    snprintf(buf, sizeof(buf),
        "<span font='14' foreground='#%.2x%.2x%.2x'>%s  %s</span>",
        (int)(r*255), (int)(g*255), (int)(b*255), status_icon, status);
    gtk_label_set_markup(GTK_LABEL(mon->status_label), buf);

    snprintf(buf, sizeof(buf),
        "<span font='13'>%.1f W</span>", watts);
    gtk_label_set_markup(GTK_LABEL(mon->rate_label), buf);

    snprintf(buf, sizeof(buf),
        "<span font='13'>Health: %.1f%%</span>", health);
    gtk_label_set_markup(GTK_LABEL(mon->health_label), buf);

    snprintf(buf, sizeof(buf),
        "<span font='13'>%s</span>", time_str);
    gtk_label_set_markup(GTK_LABEL(mon->time_label), buf);

    // update the drawing area
    GList *children = gtk_container_get_children(GTK_CONTAINER(mon->window));
    GtkWidget *main_box = children->data;
    g_list_free(children);

    children = gtk_container_get_children(GTK_CONTAINER(main_box));
    for (GList *l = children; l; l = l->next) {
        if (GTK_IS_DRAWING_AREA(l->data)) {
            g_signal_handlers_disconnect_by_func(l->data, draw_battery, NULL);
            g_signal_connect(l->data, "draw",
                G_CALLBACK(draw_battery), GINT_TO_POINTER(pct));
            gtk_widget_queue_draw(l->data);
            break;
        }
    }
    g_list_free(children);

    // threshold notification
    if (strcmp(status, "Charging") == 0 && pct >= CHARGE_THRESHOLD && !mon->threshold_notified) {
        NotifyNotification *n = notify_notification_new(
            "Battery Charge Target Hit",
            "Battery reached 80% — unplug to preserve battery health!",
            "battery-full-charged");
        notify_notification_set_urgency(n, NOTIFY_URGENCY_CRITICAL);
        notify_notification_show(n, NULL);
        g_object_unref(n);
        mon->threshold_notified = TRUE;
    }
    if (pct < CHARGE_THRESHOLD)
        mon->threshold_notified = FALSE;

    return TRUE;
}

static void apply_css(void) {
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "window { background: #1e1e2e; }"
        "label { color: #cdd6f4; }"
        , -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

int main(int argc, char *argv[]) {
    gtk_init(&argc, &argv);
    notify_init("battmon");
    apply_css();

    BattMon mon = {0};

    mon.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(mon.window), "battmon");
    gtk_window_set_default_size(GTK_WINDOW(mon.window), 380, 420);
    gtk_window_set_resizable(GTK_WINDOW(mon.window), FALSE);
    g_signal_connect(mon.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 20);
    gtk_container_add(GTK_CONTAINER(mon.window), vbox);

    // title
    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title),
        "<span font='16' weight='bold' foreground='#89b4fa'>battmon</span>");
    gtk_box_pack_start(GTK_BOX(vbox), title, FALSE, FALSE, 4);

    // battery drawing
    GtkWidget *draw = gtk_drawing_area_new();
    gtk_widget_set_size_request(draw, 340, 120);
    int pct = read_int("capacity");
    g_signal_connect(draw, "draw", G_CALLBACK(draw_battery), GINT_TO_POINTER(pct));
    gtk_box_pack_start(GTK_BOX(vbox), draw, FALSE, FALSE, 8);

    // percentage
    mon.pct_label = gtk_label_new(NULL);
    gtk_box_pack_start(GTK_BOX(vbox), mon.pct_label, FALSE, FALSE, 0);

    // status
    mon.status_label = gtk_label_new(NULL);
    gtk_box_pack_start(GTK_BOX(vbox), mon.status_label, FALSE, FALSE, 2);

    // separator
    gtk_box_pack_start(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 8);

    // stats grid
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 20);
    gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);

    GtkWidget *rate_icon = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(rate_icon), "<span font='13' foreground='#f9e2af'>Power</span>");
    mon.rate_label = gtk_label_new(NULL);
    gtk_grid_attach(GTK_GRID(grid), rate_icon, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), mon.rate_label, 1, 0, 1, 1);

    GtkWidget *health_icon = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(health_icon), "<span font='13' foreground='#a6e3a1'>Health</span>");
    mon.health_label = gtk_label_new(NULL);
    gtk_grid_attach(GTK_GRID(grid), health_icon, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), mon.health_label, 1, 1, 1, 1);

    GtkWidget *time_icon = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(time_icon), "<span font='13' foreground='#89b4fa'>Time</span>");
    mon.time_label = gtk_label_new(NULL);
    gtk_grid_attach(GTK_GRID(grid), time_icon, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), mon.time_label, 1, 2, 1, 1);

    gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

    // poll every 3 seconds
    g_timeout_add(POLL_INTERVAL_MS, update, &mon);
    update(&mon);

    gtk_widget_show_all(mon.window);
    gtk_main();

    notify_uninit();
    return 0;
}
