#include "Raycast.h"
#include <cmath>

namespace Raycast {

RaycastResult CastRay(const RE::NiPoint3& origin, const RE::NiPoint3& direction, float maxDistance) {
    RaycastResult result;
    result.hit = false;
    result.distance = maxDistance;
    result.origin = origin;
    result.hitPoint = origin + direction * maxDistance;
    result.hitNormal = {0.0f, 0.0f, 0.0f};
    result.collisionLayer = RE::COL_LAYER::kUnidentified;
    result.hitRef = nullptr;

    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player || !player->parentCell) {
        return result;
    }

    auto* physicsWorld = player->parentCell->GetbhkWorld();
    if (!physicsWorld) {
        return result;
    }

    float havokWorldScale = RE::bhkWorld::GetWorldScale();

    RE::NiPoint3 rayStart = origin;
    RE::NiPoint3 rayEnd = origin + direction * maxDistance;

    RE::bhkPickData pickData;
    pickData.rayInput.from = rayStart * havokWorldScale;
    pickData.rayInput.to = rayEnd * havokWorldScale;

    // Use default collector (bhkPickData has built-in ray output)
    physicsWorld->PickObject(pickData);

    // Check if we got a hit using the default ray hit output
    if (pickData.rayOutput.HasHit()) {
        float hitFraction = pickData.rayOutput.hitFraction;
        result.hit = true;
        result.distance = maxDistance * hitFraction;
        result.hitPoint = origin + direction * result.distance;
        result.hitNormal = {
            pickData.rayOutput.normal.quad.m128_f32[0],
            pickData.rayOutput.normal.quad.m128_f32[1],
            pickData.rayOutput.normal.quad.m128_f32[2]
        };

        // Extract collision layer and hit reference from collidable
        if (pickData.rayOutput.rootCollidable) {
            result.collisionLayer = pickData.rayOutput.rootCollidable->GetCollisionLayer();
            // Try to get the TESObjectREFR from the collidable
            result.hitRef = RE::TESHavokUtilities::FindCollidableRef(*pickData.rayOutput.rootCollidable);
        }
    }

    return result;
}

float GetAllowedDistance(const RE::NiPoint3& origin, const RE::NiPoint3& direction, float maxDistance, float buffer) {
    RaycastResult rayResult = CastRay(origin, direction, maxDistance + buffer);

    if (rayResult.hit) {
        // Wall found, limit movement to (distance - buffer), minimum 0
        float allowed = rayResult.distance - buffer;
        return allowed > 0.0f ? allowed : 0.0f;
    }

    // No wall, allow full movement
    return maxDistance;
}

float GetAllowedDistance(const RE::NiPoint3& origin, const RE::NiPoint3& direction, float maxDistance, float buffer, LayerFilter layerFilter) {
    RaycastResult rayResult = CastRay(origin, direction, maxDistance + buffer);

    // Only consider hits on layers that pass the filter
    if (rayResult.hit && layerFilter(rayResult.collisionLayer)) {
        // Wall found, limit movement to (distance - buffer), minimum 0
        float allowed = rayResult.distance - buffer;
        return allowed > 0.0f ? allowed : 0.0f;
    }

    // No blocking wall, allow full movement
    return maxDistance;
}

} // namespace Raycast
