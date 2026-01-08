#include "GrabSurfaceDetector.h"
#include "../util/VRNodes.h"
#include "../util/Raycast.h"
#include "../log.h"
#include <cmath>

namespace Grab {

GrabDetectionResult GrabSurfaceDetector::DetectGrabbable(bool isLeft)
{
    RE::NiPoint3 handPos = GetHandPosition(isLeft);

    // Check if we got a valid position
    if (handPos.x == 0.0f && handPos.y == 0.0f && handPos.z == 0.0f) {
        return GrabDetectionResult{};
    }

    // First try cardinal directions
    if (auto result = CastMultiDirectionalRays(handPos)) {
        return *result;
    }

    // If no hit, try casting from HMD toward hand
    // This catches the case where hand is already inside a collider
    if (auto result = CastRayFromHMD(handPos)) {
        return *result;
    }

    return GrabDetectionResult{};
}

RE::NiPoint3 GrabSurfaceDetector::GetHandPosition(bool isLeft)
{
    RE::NiAVObject* handNode = isLeft ? VRNodes::GetLeftHand() : VRNodes::GetRightHand();

    if (handNode) {
        return handNode->world.translate;
    }

    return RE::NiPoint3{0.0f, 0.0f, 0.0f};
}

bool GrabSurfaceDetector::IsGrabbableLayer(RE::COL_LAYER layer)
{
    switch (layer) {
        case RE::COL_LAYER::kStatic:      // Static world geometry (walls, buildings)
        case RE::COL_LAYER::kAnimStatic:  // Animated statics (moving platforms, gates)
        case RE::COL_LAYER::kTerrain:     // Landscape/terrain
        case RE::COL_LAYER::kGround:      // Ground plane
        case RE::COL_LAYER::kTrees:       // Trees
        case RE::COL_LAYER::kProps:       // Larger props (furniture, etc.)
            return true;
        default:
            return false;
    }
}

std::optional<GrabDetectionResult> GrabSurfaceDetector::CastMultiDirectionalRays(const RE::NiPoint3& origin)
{
    // 6 cardinal directions: +X, -X, +Y, -Y, +Z, -Z
    static const RE::NiPoint3 directions[] = {
        { 1.0f,  0.0f,  0.0f},  // +X (right)
        {-1.0f,  0.0f,  0.0f},  // -X (left)
        { 0.0f,  1.0f,  0.0f},  // +Y (forward)
        { 0.0f, -1.0f,  0.0f},  // -Y (backward)
        { 0.0f,  0.0f,  1.0f},  // +Z (up)
        { 0.0f,  0.0f, -1.0f},  // -Z (down)
    };

    for (const auto& dir : directions) {
        RaycastResult result = Raycast::CastRay(origin, dir, DefaultRayLength);
        if (result.hit && IsGrabbableLayer(result.collisionLayer)) {
            spdlog::trace("GrabSurfaceDetector: Hit grabbable (layer {}) at distance {}",
                          static_cast<int>(result.collisionLayer), result.distance);

            GrabDetectionResult detection;
            detection.canGrab = true;
            detection.hitRef = result.hitRef;
            detection.hitPoint = result.hitPoint;
            detection.hitNormal = result.hitNormal;
            detection.collisionLayer = result.collisionLayer;
            return detection;
        }
    }

    return std::nullopt;
}

std::optional<GrabDetectionResult> GrabSurfaceDetector::CastRayFromHMD(const RE::NiPoint3& handPos)
{
    // Get HMD position
    RE::NiAVObject* hmdNode = VRNodes::GetHMD();
    if (!hmdNode) {
        return std::nullopt;
    }

    RE::NiPoint3 hmdPos = hmdNode->world.translate;

    // Calculate direction from HMD to hand
    RE::NiPoint3 toHand = {
        handPos.x - hmdPos.x,
        handPos.y - hmdPos.y,
        handPos.z - hmdPos.z
    };

    // Get distance from HMD to hand
    float distance = std::sqrt(toHand.x * toHand.x + toHand.y * toHand.y + toHand.z * toHand.z);
    if (distance < 0.001f) {
        return std::nullopt;
    }

    // Normalize direction
    RE::NiPoint3 direction = {
        toHand.x / distance,
        toHand.y / distance,
        toHand.z / distance
    };

    // Cast ray from HMD toward hand
    // If we hit something before reaching the hand, the hand is at/near/inside that surface
    RaycastResult result = Raycast::CastRay(hmdPos, direction, distance);

    if (result.hit && IsGrabbableLayer(result.collisionLayer)) {
        spdlog::trace("GrabSurfaceDetector: HMD ray hit grabbable (layer {}) - hand near surface",
                      static_cast<int>(result.collisionLayer));

        GrabDetectionResult detection;
        detection.canGrab = true;
        detection.hitRef = result.hitRef;
        detection.hitPoint = result.hitPoint;
        detection.hitNormal = result.hitNormal;
        detection.collisionLayer = result.collisionLayer;
        return detection;
    }

    return std::nullopt;
}

} // namespace Grab
