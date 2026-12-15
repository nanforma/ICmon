// Uses GtkWidget colour lookup that is deprecated since GTK 4.10 but still works; silence the warning here only.
#define GDK_DISABLE_DEPRECATION_WARNINGS
#include "timeline.h"

#include <cairo.h>

#include <algorithm>
#include <cmath>

#include "i18n.h"

namespace icmon {

namespace {
constexpr double kLeft = 0, kRight = 0, kTop = 14, kBottom = 24;  // the bar spans the whole widget width; ruler below it
}

Timeline::Timeline() {
    area_ = gtk_drawing_area_new();
    gtk_widget_set_hexpand(area_, TRUE);
    gtk_widget_set_size_request(area_, 120, 78);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area_), draw_cb, this, nullptr);

    GtkEventController* mc = gtk_event_controller_motion_new();
    g_signal_connect(mc, "motion", G_CALLBACK(motion_cb), this);
    g_signal_connect(mc, "leave", G_CALLBACK(leave_cb), this);
    gtk_widget_add_controller(area_, mc);

    GtkGesture* drag = gtk_gesture_drag_new();  // a click selects, dragging moves the playback position
    g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin_cb), this);
    g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update_cb), this);
    g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end_cb), this);
    gtk_widget_add_controller(area_, GTK_EVENT_CONTROLLER(drag));
    GtkEventController* sc = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(sc, "scroll", G_CALLBACK(scroll_cb), this);
    gtk_widget_add_controller(area_, sc);
    // layout: [ bar / scrollbar (only while zoomed) ] [ zoom buttons ] - the bar is narrower by the buttons' width
    GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(left, TRUE);
    outer_ = left;
    gtk_box_append(GTK_BOX(left), area_);
    // The system's overlay scrollbar (thin, widens under the pointer, like in the lists) exists only inside a
    // GtkScrolledWindow. So: an empty content widget that is as wide as the whole day at the current zoom, in a
    // scrolled window that is as wide as the bar. The scrollbar position is mapped to the start of the view.
    scroll_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll_), TRUE);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll_), 12);  // the place is reserved: nothing jumps
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll_), FALSE);
    gtk_widget_set_hexpand(scroll_, TRUE);
    gtk_widget_set_margin_top(scroll_, 6);  // air between the time labels and the scrollbar
    spacer_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_size_request(spacer_, 1, 12);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), spacer_);
    adj_ = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll_));
    g_signal_connect(adj_, "value-changed", G_CALLBACK(+[](GtkAdjustment* a, gpointer self) {
        Timeline* t = (Timeline*)self;
        if (t->syncing_) return;
        double total = gtk_adjustment_get_upper(a);
        if (total <= 0) return;
        if (std::fabs(gtk_adjustment_get_value(a) - t->view_.start / kDaySeconds * total) < 1.5) return;  // not the user's doing
        t->follow_ = false;  // the user looks elsewhere: stop following the playing position
        View v = clamp_view(gtk_adjustment_get_value(a) / total * kDaySeconds, t->view_.len);  // dragging pans at once
        t->target_ = t->view_ = v;
        gtk_widget_queue_draw(t->area_);
    }), this);
    gtk_box_append(GTK_BOX(left), scroll_);
    g_signal_connect(area_, "resize", G_CALLBACK(+[](GtkDrawingArea*, int, int, gpointer self) {
        Timeline* t = (Timeline*)self;  // the width changed: the content width depends on it (not inside the layout pass)
        if (t->resync_id_) return;
        t->resync_id_ = g_idle_add(+[](gpointer p) -> gboolean {
            Timeline* t = (Timeline*)p;
            t->resync_id_ = 0;
            t->sync_scrollbar();
            return G_SOURCE_REMOVE;
        }, t);
    }), this);
    GtkWidget* btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    btns_ = btns;
    gtk_widget_set_valign(btns, GTK_ALIGN_CENTER);
    zin_ = gtk_button_new_from_icon_name("zoom-in-symbolic");
    zout_ = gtk_button_new_from_icon_name("zoom-out-symbolic");
    gtk_widget_set_tooltip_text(zin_, _("Zoom in"));
    gtk_widget_set_tooltip_text(zout_, _("Zoom out"));
    for (GtkWidget* b : {zin_, zout_}) {
        gtk_widget_add_css_class(b, "flat");
        gtk_widget_set_focus_on_click(b, FALSE);
        gtk_box_append(GTK_BOX(btns), b);
    }
    g_signal_connect(zin_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) { ((Timeline*)self)->zoom_step(-1); }), this);
    g_signal_connect(zout_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) { ((Timeline*)self)->zoom_step(1); }), this);
    sync_scrollbar();
    // When the window is destroyed GTK destroys this widget before our destructor runs; remember that.
    g_signal_connect(area_, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer self) {
        Timeline* t = (Timeline*)self;
        t->area_ = nullptr;
    }), this);
}

Timeline::~Timeline() {
    // Callbacks hold `this`; stop them from firing. The widget may already be gone (area_ == nullptr).
    on_hover = nullptr;
    on_click = nullptr;
    if (area_) {
        if (tick_id_) gtk_widget_remove_tick_callback(area_, tick_id_);
        if (resync_id_) g_source_remove(resync_id_);
        g_signal_handlers_disconnect_by_data(adj_, this);
        g_signal_handlers_disconnect_by_data(zin_, this);
        g_signal_handlers_disconnect_by_data(zout_, this);
        g_signal_handlers_disconnect_by_data(area_, this);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area_), nullptr, nullptr, nullptr);
    }
}

void Timeline::set_day(xm::CamTime day_start) {
    day_start_ = day_start;
    files_.clear();
    segments_.clear();
    selected_ = hover_ = -1;
    follow_ = true;
    view_ = target_ = View{};  // a new day starts zoomed out
    sync_scrollbar();
    gtk_widget_queue_draw(area_);
}

void Timeline::set_files(std::vector<xm::RecordingFile> files) {
    files_ = std::move(files);
    segments_ = day_segments(files_, day_start_);
    gtk_widget_queue_draw(area_);
}

void Timeline::set_selected(int sec) {
    if (dragging_) return;  // the user is holding the marker
    bool changed = sec != selected_;
    selected_ = sec;
    // while zoomed, the playing position must not run out of sight: scroll so that it is in the middle again
    if (changed && follow_ && sec >= 0 && target_.len < kDaySeconds - 0.5 && (sec < target_.start || sec > target_.start + target_.len))
        set_target(clamp_view(sec - target_.len / 2, target_.len), true);
    gtk_widget_queue_draw(area_);
}

void Timeline::sync_scrollbar() {
    if (!adj_) return;
    bool zoomed = target_.len < kDaySeconds - 0.5;
    double page = std::max(1, gtk_widget_get_width(scroll_));
    double total = zoomed || view_.len < kDaySeconds - 0.5 ? page * kDaySeconds / view_.len : page;
    syncing_ = true;
    gtk_widget_set_size_request(spacer_, (int)std::lround(total), 12);
    gtk_adjustment_configure(adj_, view_.start / kDaySeconds * total, 0, total, page / 20, page * 0.8, page);
    syncing_ = false;
    gtk_widget_set_sensitive(zin_, target_.len > kMinViewSeconds + 0.5);
    gtk_widget_set_sensitive(zout_, target_.len < kDaySeconds - 0.5);
}

void Timeline::set_target(View v, bool animate) {
    target_ = v;
    if (!animate) view_ = v;
    sync_scrollbar();
    if (animate) start_anim();
    gtk_widget_queue_draw(area_);
}

void Timeline::zoom_step(int dir) {
    follow_ = true;
    double centre = selected_ >= 0 ? selected_ : target_.start + target_.len / 2;
    double len = next_zoom_level(target_.len, dir);
    set_target(zoom_view_centred(target_, len / target_.len, centre), true);
}

gboolean Timeline::scroll_cb(GtkEventControllerScroll* c, double, double dy, gpointer self) {
    Timeline* t = (Timeline*)self;
    GdkModifierType m = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c));
    double bw = t->width_ - kLeft - kRight;
    if (m & GDK_CONTROL_MASK) {  // Ctrl + wheel: zoom around the pointer
        double anchor = view_second_f(t->px_, t->target_, kLeft, bw), frac = bw > 0 ? (t->px_ - kLeft) / bw : 0.5;
        t->set_target(zoom_view(t->target_, dy > 0 ? 1.25 : 0.8, anchor, std::clamp(frac, 0.0, 1.0)), true);
        return TRUE;
    }
    if (t->target_.len >= kDaySeconds - 0.5) return FALSE;  // nothing to pan: let the page scroll
    t->follow_ = false;
    t->set_target(clamp_view(t->target_.start + dy * t->target_.len * 0.1, t->target_.len), true);
    return TRUE;
}

void Timeline::start_anim() {
    if (tick_id_ || !area_) return;
    last_tick_ = 0;
    tick_id_ = gtk_widget_add_tick_callback(area_, tick_cb, this, nullptr);
}

// Smooth zoom: both ends of the view ease towards the target (time constant ~80 ms), independent of the frame rate.
gboolean Timeline::tick_cb(GtkWidget* w, GdkFrameClock* clock, gpointer self) {
    Timeline* t = (Timeline*)self;
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    double dt = t->last_tick_ ? (now - t->last_tick_) / 1e6 : 1.0 / 60;
    t->last_tick_ = now;
    double k = 1 - std::exp(-dt / 0.08);
    t->view_.start += (t->target_.start - t->view_.start) * k;
    t->view_.len += (t->target_.len - t->view_.len) * k;
    bool done = std::fabs(t->target_.start - t->view_.start) < 0.5 && std::fabs(t->target_.len - t->view_.len) < 0.5;
    if (done) t->view_ = t->target_;
    t->sync_scrollbar();
    gtk_widget_queue_draw(w);
    if (done) t->tick_id_ = 0;
    return done ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

void Timeline::draw_cb(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer self) { ((Timeline*)self)->draw(cr, w, h); }

void Timeline::motion_cb(GtkEventControllerMotion*, double x, double, gpointer self) {
    Timeline* t = (Timeline*)self;
    t->px_ = x;
    t->hover_ = view_second(x, t->view_, kLeft, t->width_ - kLeft - kRight);
    gtk_widget_queue_draw(t->area_);
    t->show_popup(x, t->hover_);
    if (t->on_hover) t->on_hover(t->hover_);
}

void Timeline::show_popup(double x, int) {
    tip_x_ = x;
    gtk_widget_queue_draw(area_);
}

void Timeline::leave_cb(GtkEventControllerMotion*, gpointer self) {
    Timeline* t = (Timeline*)self;
    t->hover_ = -1;
    gtk_widget_queue_draw(t->area_);
    t->show_popup(0, -1);
    if (t->on_hover) t->on_hover(-1);
}

void Timeline::drag_to(double x) {
    selected_ = hover_ = view_second(x, view_, kLeft, width_ - kLeft - kRight);
    gtk_widget_queue_draw(area_);
    show_popup(std::clamp(x, 0.0, (double)width_), selected_);
}

void Timeline::drag_begin_cb(GtkGestureDrag*, double x, double, gpointer self) {
    Timeline* t = (Timeline*)self;
    t->dragging_ = true;
    t->drag_x0_ = x;
    t->drag_to(x);
}

void Timeline::drag_update_cb(GtkGestureDrag*, double dx, double, gpointer self) {
    Timeline* t = (Timeline*)self;
    if (t->dragging_) t->drag_to(t->drag_x0_ + dx);
}

// Playback starts (or jumps) only when the marker is let go, so dragging does not open a stream at every pixel.
void Timeline::drag_end_cb(GtkGestureDrag*, double dx, double, gpointer self) {
    Timeline* t = (Timeline*)self;
    if (!t->dragging_) return;
    t->dragging_ = false;
    t->follow_ = true;
    int sec = view_second(t->drag_x0_ + dx, t->view_, kLeft, t->width_ - kLeft - kRight);
    if (t->on_click) t->on_click(sec);
}

static void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

void Timeline::draw(cairo_t* cr, int w, int h) {
    width_ = w;
    GdkRGBA fg;
    gtk_widget_get_color(area_, &fg);  // follows the current (light or dark) theme
    const double bw = w - kLeft - kRight, by = kTop, bh = h - kTop - kBottom;
    const double r = 4;

    // the track: darker than the window, rounded (4 px), with the recordings (blue) inside it
    cairo_save(cr);
    rounded_rect(cr, kLeft, by, bw, bh, r);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, 0.20, 0.55, 0.95, 0.90);  // recordings (regular ones; other tags have not been seen yet)
    for (const Segment& s : segments_) {
        if (s.to < view_.start || s.from > view_.start + view_.len) continue;
        double x0 = view_x(s.from, view_, kLeft, bw), x1 = view_x(s.to, view_, kLeft, bw);
        cairo_rectangle(cr, x0, by, std::max(x1 - x0, 1.0), bh);
        cairo_fill(cr);
    }
    // the recording (file) that is playing, or where the cursor rests after Stop: lightened with white at 15 %
    if (selected_ >= 0) {
        if (const xm::RecordingFile* f = file_at(files_, day_start_, selected_)) {
            double a = std::max<double>(f->begin - day_start_, 0), b = std::min<double>(f->end - day_start_, kDaySeconds);
            double x0 = view_x(a, view_, kLeft, bw), x1 = view_x(b, view_, kLeft, bw);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
            cairo_rectangle(cr, x0, by, std::max(x1 - x0, 1.0), bh);
            cairo_fill(cr);
        }
    }
    cairo_restore(cr);
    // border around the whole track, so that a recording that stops before the end of the day is easy to see
    rounded_rect(cr, kLeft + 0.5, by + 0.5, bw - 1, bh - 1, r);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.45);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    // ruler below the bar (no background): ticks, and labels at a step that fits the zoom
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.6);
    cairo_set_line_width(cr, 1.0);
    cairo_set_font_size(cr, 11);
    const RulerStep rs = ruler_step(view_.len, bw);
    const double vend = view_.start + view_.len;
    for (long long t = (long long)std::ceil(view_.start / rs.tick - 1e-9) * rs.tick; t <= vend + 1e-9 && t <= kDaySeconds; t += rs.tick) {
        double x = std::min(view_x(t, view_, kLeft, bw) + 0.5, (double)w - 0.5);
        bool lab = t % rs.label == 0 && t > 0 && t < kDaySeconds;  // no labels at the ends of the day (00:00 / 24:00)
        cairo_move_to(cr, x, by + bh + 2);
        cairo_line_to(cr, x, by + bh + (lab ? 7 : 5));
        cairo_stroke(cr);
        if (lab) {
            std::string txt = ruler_label((int)t, rs.label);
            cairo_text_extents_t e;
            cairo_text_extents(cr, txt.c_str(), &e);
            double tx = x - e.width / 2;
            if (tx >= 2 && tx + e.width <= w - 2) {  // a label that would cross the edge disappears instead of sliding
                cairo_move_to(cr, tx, by + bh + 19);
                cairo_show_text(cr, txt.c_str());
            }
        }
    }

    // hover line (thin)
    if (hover_ >= 0) {
        double x = view_x(hover_, view_, kLeft, bw) + 0.5;
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.8);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, x, by);
        cairo_line_to(cr, x, by + bh);
        cairo_stroke(cr);
    }
    // playback position: a thin red line and a small handle with rounded top corners
    if (selected_ >= 0 && selected_ >= view_.start - 8 && selected_ <= view_.start + view_.len + 8) {
        double x = view_x(selected_, view_, kLeft, bw) + 0.5;
        cairo_set_source_rgb(cr, 0.90, 0.15, 0.15);
        cairo_set_line_width(cr, 1.5);
        cairo_move_to(cr, x, by);
        cairo_line_to(cr, x, by + bh);
        cairo_stroke(cr);
        // an upside-down drop: a round head and a point at the bar
        const double r = 4.5, top = by - 12, cy = top + r;
        cairo_new_path(cr);
        cairo_arc(cr, x, cy, r, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_new_path(cr);
        cairo_move_to(cr, x - r * 0.87, cy + r * 0.5);
        cairo_line_to(cr, x + r * 0.87, cy + r * 0.5);
        cairo_line_to(cr, x, by);
        cairo_close_path(cr);
        cairo_fill(cr);
    }
    // time tip: a small dark label inside the bar at the pointer (drawn here, not as a separate popup window)
    if (hover_ >= 0) {
        const xm::RecordingFile* f = file_at(files_, day_start_, hover_);
        std::string txt = clock_text(hover_) + (f ? "" : std::string("  (") + _("no recording") + ")");
        cairo_set_font_size(cr, 11);
        cairo_text_extents_t e;
        cairo_text_extents(cr, txt.c_str(), &e);
        double pw = e.width + 12, ph = 18;
        double px = std::clamp(tip_x_ - pw / 2, 2.0, std::max(2.0, bw - pw - 2)), py = by + (bh - ph) / 2;  // centred in the bar
        rounded_rect(cr, px, py, pw, ph, 4);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.8);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_move_to(cr, px + (pw - e.width) / 2 - e.x_bearing, py + ph / 2 - e.y_bearing - e.height / 2);
        cairo_show_text(cr, txt.c_str());
    }
}

}  // namespace icmon
