#pragma once

#include "RE/Skyrim.h"

struct RaycastResult {
    bool hit;
    float distance;
    RE::NiPoint3 origin;           // The origin point of the ray
    RE::NiPoint3 hitPoint;
    RE::NiPoint3 hitNormal;
    RE::COL_LAYER collisionLayer;  // Layer of the hit object (only valid if hit == true)
    RE::TESObjectREFR* hitRef;     // The object reference that was hit (may be nullptr)
};

namespace Raycast {
    // Layer filter function type - returns true if the layer should block movement
    using LayerFilter = bool(*)(RE::COL_LAYER);

    // Cast a ray from origin in direction, returns hit info
    // maxDistance is in game units
    RaycastResult CastRay(const RE::NiPoint3& origin, const RE::NiPoint3& direction, float maxDistance);

    // Check if movement in a direction is blocked by geometry
    // Returns the allowed distance (clamped to maxDistance if no obstacle, or distance to wall minus buffer)
    float GetAllowedDistance(const RE::NiPoint3& origin, const RE::NiPoint3& direction, float maxDistance, float buffer);

    // Same as above, but only considers hits on layers that pass the filter
    // layerFilter should return true for layers that should block movement
    float GetAllowedDistance(const RE::NiPoint3& origin, const RE::NiPoint3& direction, float maxDistance, float buffer, LayerFilter layerFilter);
}
