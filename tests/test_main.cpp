#include "test_framework.h"

#include <cstring>

int RunModScanTool(int argc, char** argv); // mod_scan_tool.cpp: rr_tests --mod-scan <game.log.txt> [--all]
int RunScheduleSimTool(int argc, char** argv); // schedule_sim_tool.cpp: rr_tests --schedule-sim <RealisticRainSchedule.cfg> [--days N]

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--mod-scan") == 0) return RunModScanTool(argc - 2, argv + 2);
    if (argc > 1 && std::strcmp(argv[1], "--schedule-sim") == 0) return RunScheduleSimTool(argc - 2, argv + 2);
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0;
    int failedTests = 0;
    for (const auto& t : rrtest::Registry()) {
        if (filter && !std::strstr(t.name, filter)) continue;
        const int before = rrtest::FailureCount();
        std::printf("[ RUN  ] %s\n", t.name);
        t.fn();
        ++run;
        if (rrtest::FailureCount() != before) {
            ++failedTests;
            std::printf("[ FAIL ] %s\n", t.name);
        } else {
            std::printf("[  OK  ] %s\n", t.name);
        }
    }
    std::printf("\n%d tests, %d checks, %d failed tests, %d failed checks\n", run, rrtest::CheckCount(), failedTests,
                rrtest::FailureCount());
    return failedTests == 0 ? 0 : 1;
}
