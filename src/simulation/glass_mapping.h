#pragma once
// Maps screen pixels of the interior camera onto the windshield plane.
//
// For a pinhole camera and a plane the mapping from normalised device coordinates to plane coordinates is a
// homography: with X = (x_ndc, y_ndc, 1), h = H X, (u, v) = (h.x, h.y) / h.z, and the distance of the intersection
// along the view axis is z = (n . P0) / h.z. The CPU builds H once per frame; the GPU evaluates it per pixel.

#include "simulation/environment.h"
#include "utils/vec.h"

namespace rr::sim {

struct CameraModel {
    Vec3 eye;      // eye position, cabin space (m)
    Vec3 right;    // camera axes in cabin space
    Vec3 up;
    Vec3 forward;
    double tanHalfFovX = 0.7;
    double tanHalfFovY = 0.4;
};

struct GlassPlane {
    Vec3 origin;      // bottom-centre of the glass, cabin space
    GlassBasis basis;
    double width = 2.4;
    double height = 1.0;
};

struct Homography {
    double row[3][3] = {};
    double nDotP0 = 0.0; // numerator of the view depth
    bool valid = false;
};

// Camera axes from an SCS euler (head orientation in cabin space). Forward is -Z when the euler is zero.
CameraModel MakeCamera(const Vec3& eye, const Euler& orientation, double tanHalfFovX, double tanHalfFovY);

// Windshield plane anchored to the driver's default eye position (so it stays fixed in the cabin when the head moves).
GlassPlane MakeWindshield(const Vec3& defaultEye, double distance, double rakeDeg, double bottomRelEye, double centreX, double width,
                          double height);

Homography ScreenToGlass(const CameraModel& cam, const GlassPlane& glass);

// Evaluates the homography (tests / CPU checks). Returns false when the ray does not hit the plane in front.
bool MapNdcToGlass(const Homography& h, double xNdc, double yNdc, Vec2& glassUv, double& viewDepth);

// Inverse direction: projects a glass point to NDC (used for wiper/debug overlays). Returns false if behind the eye.
bool ProjectGlassToNdc(const CameraModel& cam, const GlassPlane& glass, Vec2 glassUv, Vec2& ndc);

} // namespace rr::sim
