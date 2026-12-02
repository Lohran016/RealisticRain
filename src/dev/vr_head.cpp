// The harness's vr_head (developer's tools only): the headset's pose as the game reads it from OpenVR, turned and moved.
//
// SteamVR's null headset never moves, and in VR the mouse does not turn the head: a VR test could only look straight ahead
// (the design notes, sessions s177). The plugin takes the headset's pose from IVRCompositor::WaitGetPoses for its own
// cameras (graphics/vr_eyes.h); the offset set here (RRHostApi::setVrHeadOffset) turns and moves that pose for the game and the
// plugin alike, as if the player had turned the head. "vr_head 0 0" leaves the pose as it is; detaching puts it back.

#include <sstream>

#include "dev/dev_host.h"

namespace rr::dev {

bool VrHeadCommand(std::istringstream& args) {
    // vr_head <yaw deg> <pitch deg> [roll deg] [dx dy dz cm]: yaw positive to the left, pitch up, in the head's own axes
    double yaw = 0, pitch = 0, roll = 0, dx = 0, dy = 0, dz = 0;
    args >> yaw >> pitch;
    if (!(args >> roll)) roll = 0;
    if (!(args >> dx >> dy >> dz)) dx = dy = dz = 0;
    const RRHostApi* h = Host();
    const double offset[6] = {yaw, pitch, roll, dx * 0.01, dy * 0.01, dz * 0.01};
    if (!h || !h->setVrHeadOffset || !h->setVrHeadOffset(offset)) {
        LogWarn("Harness vr_head: the game is not in VR on OpenVR (no compositor to take the headset's pose from)");
        return true;
    }
    LogInfo("Harness vr_head: yaw {:.1f} pitch {:.1f} roll {:.1f} deg, moved {:.1f} {:.1f} {:.1f} cm", yaw, pitch, roll, dx, dy, dz);
    return true;
}

void VrHeadRestore() {
    const RRHostApi* h = Host();
    const double zero[6] = {};
    if (h && h->setVrHeadOffset) h->setVrHeadOffset(zero);
}

} // namespace rr::dev
