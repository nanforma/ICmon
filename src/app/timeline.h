// timeline.h - GTK4 widget: 24-hour bar showing which parts of the day have recordings on the camera's SD card.
// Drawn with Cairo in a GtkDrawingArea. Shows ARCHIVE data only (not live view, not local PC recordings).
#pragma once
#include <gtk/gtk.h>

#include <functional>
#include <vector>

#include "archive.h"
#include "timeline_geometry.h"

namespace icmon {

class Timeline {
public:
    Timeline();
    ~Timeline();
    Timeline(const Timeline&) = delete;
    Timeline& operator=(const Timeline&) = delete;

    GtkWidget* widget() const { return outer_; }       // bar + scrollbar
    GtkWidget* zoom_widget() const { return btns_; }  // the two zoom buttons; the owner places them (the status row)

    void set_day(xm::CamTime day_start);                          // clears recordings and the selection
    void set_files(std::vector<xm::RecordingFile> files);         // recordings of that day
    void set_selected(int second_of_day);                         // -1 = none

    std::function<void(int)> on_hover;  // second of the day under the pointer; -1 when the pointer leaves
    std::function<void(int)> on_click;  // second of the day that was clicked

    const std::vector<xm::RecordingFile>& files() const { return files_; }
    xm::CamTime day_start() const { return day_start_; }

private:
    static void draw_cb(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer self);
    static void motion_cb(GtkEventControllerMotion*, double x, double y, gpointer self);
    static void leave_cb(GtkEventControllerMotion*, gpointer self);
    static void drag_begin_cb(GtkGestureDrag*, double x, double y, gpointer self);
    static void drag_update_cb(GtkGestureDrag*, double dx, double dy, gpointer self);
    static void drag_end_cb(GtkGestureDrag*, double dx, double dy, gpointer self);
    void drag_to(double x);
    void show_popup(double x, int sec);  // the time tip is drawn in the bar (a popover window flickered)
    double tip_x_ = 0;
    bool dragging_ = false;
    bool follow_ = true;  // keep the playing position in view; the user's own scrolling switches it off
    double drag_x0_ = 0;
    void draw(cairo_t* cr, int w, int h);

    // zoom: view_ is what is drawn now, target_ what the smooth animation moves it to
    void zoom_step(int dir);                    // buttons: centred on the selected position, else on the view centre
    void set_target(View v, bool animate);
    void sync_scrollbar();
    void start_anim();
    static gboolean tick_cb(GtkWidget*, GdkFrameClock* clock, gpointer self);
    static gboolean scroll_cb(GtkEventControllerScroll*, double dx, double dy, gpointer self);
    GtkWidget* outer_ = nullptr;
    GtkWidget* btns_ = nullptr;
    GtkWidget* scroll_ = nullptr;   // GtkScrolledWindow: the system's overlay scrollbar
    GtkWidget* spacer_ = nullptr;   // its content: as wide as the whole day would be at the current zoom
    GtkAdjustment* adj_ = nullptr;  // the scrolled window's own adjustment (pixels)
    guint resync_id_ = 0;
    GtkWidget* zin_ = nullptr;
    GtkWidget* zout_ = nullptr;
    View view_, target_;
    guint tick_id_ = 0;
    gint64 last_tick_ = 0;
    bool syncing_ = false;
    double px_ = 0;  // last pointer x, the anchor of the wheel zoom

    GtkWidget* area_ = nullptr;
    xm::CamTime day_start_ = 0;
    std::vector<xm::RecordingFile> files_;
    std::vector<Segment> segments_;
    int selected_ = -1, hover_ = -1;
    int width_ = 0;
};

}  // namespace icmon
