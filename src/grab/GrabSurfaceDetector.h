#pragma once

#include <RE/Skyrim.h>
#include <optional>

namespace Grab {

// Result of a grab detection attempt
struct GrabDetectionResult {
    bool canGrab = false;
    RE::TESObjectREFR* hitRef = nullptr;    // The object that can be grabbed (may be nullptr for world geometry)
    RE::NiPoint3 hitPoint;                   // Where the ray hit
    RE::NiPoint3 hitNormal;                  // Surface normal at hit point
    RE::COL_LAYER collisionLayer;            // What type of surface was hit
};

// Detects grabbable surfaces/objects near VR hands using raycasts
// Similar to ClimbSurfaceDetector but returns the hit reference for manipulation
class GrabSurfaceDetector {
public:
    // Attempt to detect a grabbable object near the specified hand
    // Returns a result with canGrab=true if a valid target was found
    static GrabDetectionResult DetectGrabbable(bool isLeft);

    // Check if a collision layer represents a grabbable surface
    // Same layers as climbing: static world geometry, terrain, props, etc.
    static bool IsGrabbableLayer(RE::COL_LAYER layer);

    // Configuration
    static constexpr float DefaultRayLength = 15.0f;  // Game units

private:
    // Get hand position for raycasting
    static RE::NiPoint3 GetHandPosition(bool isLeft);

    // Cast rays in cardinal directions and return first valid hit
    static std::optional<GrabDetectionResult> CastMultiDirectionalRays(const RE::NiPoint3& origin);

    // Cast ray from HMD toward hand to detect hand-inside-object scenario
    static std::optional<GrabDetectionResult> CastRayFromHMD(const RE::NiPoint3& handPos);
};

} // namespace Grab
