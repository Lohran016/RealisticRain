// DLL entry points. The game loads every DLL in bin\win_x64\plugins and calls scs_telemetry_init on its main
// thread (after the "advanced SDK features" dialog is confirmed).

#include <windows.h>

#include "core/plugin.h"
#include "scssdk_telemetry.h"
#include "utils/log.h"
#include "utils/seh.h"

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        rr::Plugin::SetModule(module);
    }
    return TRUE;
}

// Exported through RealisticRainPlugin.def (the SDK header already declares these with C linkage).
SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version, const scs_telemetry_init_params_t* const params) {
    if (version != SCS_TELEMETRY_VERSION_1_01 && version != SCS_TELEMETRY_VERSION_1_00) return SCS_RESULT_unsupported;
    if (!params) return SCS_RESULT_invalid_parameter;
    bool ok = false;
    unsigned long code = 0;
    const bool clean = rr::GuardedInvoke(
        [&] { ok = rr::Plugin::Instance().Init(version, static_cast<const scs_telemetry_init_params_v100_t*>(params)); }, &code);
    if (!clean) {
        rr::LogError("Exception {:#010x} during initialisation; plugin disabled", code);
        return SCS_RESULT_generic_error;
    }
    return ok ? SCS_RESULT_ok : SCS_RESULT_generic_error;
}

SCSAPI_VOID scs_telemetry_shutdown(void) {
    rr::GuardedInvoke([] { rr::Plugin::Instance().Shutdown(); });
}
