#pragma once
// The headset's eyes as the VR runtime describes them (the design notes): where each eye stands and how it is turned in
// the head (the IPD, and the cant of headsets whose displays are not parallel), and its field of view, which a real headset makes
// asymmetric. Read from the runtime connection the game itself opened - nothing is initialised here.
//
// Only OpenVR (SteamVR) so far: the game loads openvr_api.dll and calls VR_Init; VR_GetGenericInterface then hands this process
// the same IVRSystem. The game's raindrops gave the other eye's place before (RainSystem::ReadViewTurns), but only while the game
// rains - on the null headset with the plugin's rain alone the other eye had no water at all (session s177i).

#include <string>

namespace rr::vr {

struct Eye {
    // eye -> head (OpenVR's HmdMatrix34_t: a rotation and the eye's position, in the head's axes: x right, y up, z back), metres
    double toHead[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    // tangents of the half angles from the eye's axis (OpenVR's GetProjectionRaw): left < 0 < right, up > 0 > down here
    double tanLeft = -1.0, tanRight = 1.0, tanUp = 1.0, tanDown = -1.0;
};

struct Eyes {
    bool valid = false;
    Eye left, right;
    std::string source; // "IVRSystem_021" and the like
};

// The eyes from OpenVR, if the game runs on it and the runtime answers; false otherwise (out untouched).
bool QueryOpenVrEyes(Eyes& out);

// The other eye's camera from the main one's, in the main eye's axes (x right, y up, z back): `turn` maps a direction in the main
// eye's axes into the other's (as RainSystem's PlaceTurn::turn), `position` is where the other eye stands.
void RelativeEye(const Eye& main, const Eye& other, double turn[3][3], double position[3]);

// The headset's pose the game renders with (OpenVR): IVRCompositor::WaitGetPoses goes through the plugin (its entry in the
// compositor's table), and the pose of device 0 is kept after each call. In VR the game turns its camera with the headset, which
// the telemetry's head does not tell: with the camera from the telemetry, the water stayed put when the head turned (s177j).
// A test offset (SetPoseOffset; the developer DLL's vr_head) turns and moves that pose first, for the game and for the plugin
// alike: SteamVR's null headset never moves by itself.
struct HeadPose {
    bool valid = false;
    double rot[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; // head -> tracking space (x right, y up, z back)
    double pos[3] = {};                                   // metres, tracking space
    unsigned long long count = 0;                         // poses taken so far
};
bool HookOpenVrPoses();                    // true once hooked (idempotent)
void UnhookOpenVrPoses();                  // the table's entry back (plugin shutdown)
HeadPose LastHeadPose();                   // the last pose the game was handed
void SetPoseOffset(const double offset[6]); // yaw, pitch, roll (deg, the head's own axes: yaw left, pitch up), dx, dy, dz (m); zeros: none

} // namespace rr::vr
