// rr_tests --schedule-sim <RealisticRainSchedule.cfg> [--days N] [--from DAY] [--step MINUTES]
// The rain schedule minute by minute, without the game, as CSV on stdout (tools/schedule_plot.py draws it): what each kind of rain
// looks like, where the random spread puts them, before any session in the game. A summary per day goes to stderr.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "simulation/rain_schedule.h"

using namespace rr::sim;

int RunScheduleSimTool(int argc, char** argv) {
    if (argc < 1) {
        std::fprintf(stderr, "usage: rr_tests --schedule-sim <RealisticRainSchedule.cfg> [--days N] [--from DAY] [--step MINUTES]\n");
        return 2;
    }
    std::ifstream in(argv[0], std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot read %s\n", argv[0]);
        return 2;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ScheduleParse p = ParseSchedule(text);
    for (const auto& w : p.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    if (!p.schedule.enabled) {
        std::fprintf(stderr, "note: the schedule is switched off in the file; simulated as if on\n");
        p.schedule.enabled = true;
    }
    int days = 7, from = 0;
    double step = 1.0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--days") == 0) days = std::clamp(std::atoi(argv[i + 1]), 1, 366);
        else if (std::strcmp(argv[i], "--from") == 0) from = std::atoi(argv[i + 1]);
        else if (std::strcmp(argv[i], "--step") == 0) step = std::clamp(std::atof(argv[i + 1]), 0.05, 60.0);
    }
    std::printf("minutes,day,weekday,time,phase,intensity,lightning,bad_weather,slot,kind\n");
    static const char* kDays[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    for (int d = from; d < from + days; ++d) {
        double wetMinutes = 0.0, cloudyMinutes = 0.0, peak = 0.0;
        for (double m = d * static_cast<double>(kDayMinutes); m < (d + 1) * static_cast<double>(kDayMinutes); m += step) {
            const ScheduleState st = Evaluate(p.schedule, m);
            const int minuteOfDay = static_cast<int>(m - d * static_cast<double>(kDayMinutes));
            std::printf("%.2f,%d,%s,%s,%s,%.4f,%.3f,%d,%d,%s\n", m, d, kDays[WeekdayOf(d)], ClockTimeText(minuteOfDay).c_str(), PhaseName(st.phase),
                        st.intensity, st.lightning, st.badWeather ? 1 : 0, st.slot + 1, st.slot >= 0 ? KindName(st.kind) : "");
            if (st.intensity > 0.0) wetMinutes += step;
            if (st.badWeather) cloudyMinutes += step;
            peak = std::max(peak, st.intensity);
        }
        std::fprintf(stderr, "day %d (%s): rain %.0f min, sky closed %.0f min, peak %.2f\n", d, kDays[WeekdayOf(d)], wetMinutes, cloudyMinutes, peak);
    }
    return 0;
}
