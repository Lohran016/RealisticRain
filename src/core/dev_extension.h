#pragma once
// RealisticRainDev.dll (src/core/dev_api.h): the developer's tools, attached when that DLL lies in the plugins folder.
// Players never have it: then none of this does anything.

#include "core/dev_api.h"

namespace rr {

// Looks for RealisticRainDev.dll among the loaded modules and attaches it (any thread; once attached, nothing more).
// Called at start and again for a while after (the game loads the plugins folder in its own order).
void TryAttachDevExtension();
void DetachDevExtension();
// The attached extension, or null.
const RRDevExtension* DevExtension();
// Game thread (end of a telemetry frame): the functions the extension asked to run there.
void RunDevGameThreadTasks();
// Render thread, once a frame: the extension's own frame work (look_to). Its status for the harness (JSON object), or null.
void RunDevFrame(double dt);
const char* DevStatus();
// Render thread: what the test window's RRHostApi::setOverride does (RROverride), for the test harness's `nomemory on|off` -
// the drive without the engine's memory exercised without the window. Works with or without the developer DLL.
void SetDevOverride(int which, double value);

} // namespace rr
