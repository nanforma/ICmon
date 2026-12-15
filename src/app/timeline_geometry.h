// timeline_geometry.h - GTK-free logic of the 24-hour timeline (unit-tested).
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "archive.h"

namespace icmon {

constexpr int kDaySeconds = 86400;

struct Segment {
    int from = 0, to = 0;  // seconds since the start of the day, from < to
};

// Recordings of the day as drawable segments: clipped to the day, contiguous or overlapping neighbours
// (gap <= max_gap seconds) merged, so a day of 5-minute files draws as a few long bars.
inline std::vector<Segment> day_segments(const std::vector<xm::RecordingFile>& files, xm::CamTime day_start, int max_gap = 2) {
    std::vector<Segment> segs;
    for (const auto& f : files) {
        long long a = std::max<long long>(f.begin - day_start, 0), b = std::min<long long>(f.end - day_start, kDaySeconds);
        if (b <= a) continue;
        segs.push_back({(int)a, (int)b});
    }
    std::sort(segs.begin(), segs.end(), [](const Segment& x, const Segment& y) { return x.from < y.from; });
    std::vector<Segment> out;
    for (const auto& s : segs) {
        if (!out.empty() && s.from <= out.back().to + max_gap) out.back().to = std::max(out.back().to, s.to);
        else out.push_back(s);
    }
    return out;
}

// x in [left, left+width] -> second of the day, clamped to [0, 86400].
inline int second_from_x(double x, double left, double width) {
    if (width <= 0) return 0;
    double t = (x - left) / width * kDaySeconds;
    return (int)std::clamp(t, 0.0, (double)kDaySeconds);
}
inline double x_from_second(int sec, double left, double width) { return left + (double)sec / kDaySeconds * width; }

// The recording that contains `sec` of the day, or nullptr.
inline const xm::RecordingFile* file_at(const std::vector<xm::RecordingFile>& files, xm::CamTime day_start, int sec) {
    return xm::find_file(files, day_start + sec);
}

inline std::string clock_text(int sec) {
    sec = std::clamp(sec, 0, kDaySeconds);
    char b[16];
    snprintf(b, sizeof b, "%02d:%02d:%02d", sec / 3600 % 24, sec / 60 % 60, sec % 60);
    return b;
}

// ---- zoomable view: the visible part of the day is [start, start+len) seconds -----------------------------------
constexpr double kMinViewSeconds = 1800;  // the deepest zoom: 30 minutes across the bar

struct View {
    double start = 0, len = kDaySeconds;
};

inline View clamp_view(double start, double len) {
    len = std::clamp(len, kMinViewSeconds, (double)kDaySeconds);
    start = std::clamp(start, 0.0, kDaySeconds - len);
    return {start, len};
}

// Zoom by `factor` (< 1 = in) keeping `anchor` (second of the day) at the same relative place of the bar.
inline View zoom_view(View v, double factor, double anchor, double frac) {
    double len = std::clamp(v.len * factor, kMinViewSeconds, (double)kDaySeconds);
    return clamp_view(anchor - frac * len, len);
}

// Zoom levels of the +/- buttons: 24 h, 12 h, 6 h, 3 h, 1 h, 30 min. Next level in (dir < 0) or out (dir > 0) from `len`.
inline double next_zoom_level(double len, int dir) {
    static const double lv[] = {86400, 43200, 21600, 10800, 3600, 1800};
    if (dir > 0) {
        for (int i = 5; i >= 0; i--) if (lv[i] > len + 1) return lv[i];
        return lv[0];
    }
    for (double l : lv) if (l < len - 1) return l;
    return lv[5];
}

// Zoom by `factor` so that `centre` ends up in the middle of the bar.
inline View zoom_view_centred(View v, double factor, double centre) { return zoom_view(v, factor, centre, 0.5); }

inline double view_x(double sec, View v, double left, double width) { return left + (sec - v.start) / v.len * width; }
inline double view_second_f(double x, View v, double left, double width) {
    if (width <= 0) return v.start;
    return v.start + (x - left) / width * v.len;
}
inline int view_second(double x, View v, double left, double width) {
    return (int)std::clamp(view_second_f(x, v, left, width), 0.0, (double)kDaySeconds);
}

// Ruler: a label every `label` seconds, a tick every `tick` seconds; the smallest label step that leaves min_px per label.
struct RulerStep {
    int label, tick;
};
inline RulerStep ruler_step(double view_len, double width, double min_px = 56) {
    static const RulerStep steps[] = {{60, 10}, {120, 30}, {300, 60}, {600, 120}, {900, 300}, {1800, 300},
                                      {3600, 600}, {7200, 3600}, {14400, 3600}, {21600, 3600}};
    for (const RulerStep& s : steps)
        if (width <= 0 || s.label / view_len * width >= min_px) return s;
    return steps[sizeof steps / sizeof steps[0] - 1];
}

// Ruler label: whole hours of 2-hour steps as "HH" (24 at the end of the day), otherwise "HH:MM".
inline std::string ruler_label(int sec, int label_step) {
    char b[16];
    if (label_step >= 7200) snprintf(b, sizeof b, "%02d", sec >= kDaySeconds ? 24 : sec / 3600);
    else snprintf(b, sizeof b, "%02d:%02d", sec / 3600 % 24, sec / 60 % 60);
    return b;
}

}  // namespace icmon
