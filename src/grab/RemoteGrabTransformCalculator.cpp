#include "RemoteGrabTransformCalculator.h"
#include "RemoteGrabController.h"
#include "../util/RotationMath.h"
#include "../util/PositioningUtil.h"
#include "../util/Raycast.h"
#include <cmath>

namespace Grab {

RE::NiPoint3 RemoteGrabTransformCalculator::CalculateRotatedOffset(
    const RE::NiPoint3& offset,
    float angle)
{
    RE::NiPoint3 rotated = Util::RotationMath::RotatePointAroundZ(
        RE::NiPoint3{offset.x, offset.y, 0},
        RE::NiPoint3{0, 0, 0},
        angle
    );
    rotated.z = offset.z;
    return rotated;
}

RE::NiPoint3 RemoteGrabTransformCalculator::CalculateFloatingPosition(
    const RemoteGrabObject& obj,
    const RE::NiPoint3& centerPos,
    float smoothedAngle)
{
    RE::NiPoint3 rotatedOffset = CalculateRotatedOffset(obj.offsetFromCenter, smoothedAngle);

    return RE::NiPoint3{
        centerPos.x + rotatedOffset.x,
        centerPos.y + rotatedOffset.y,
        centerPos.z + rotatedOffset.z
    };
}

ComputedObjectTransform RemoteGrabTransformCalculator::Calculate(
    const RemoteGrabObject& obj,
    const RE::NiPoint3& centerPos,
    float smoothedAngle,
    bool groundSnapEnabled)
{
    RE::NiPoint3 floatingPos = CalculateFloatingPosition(obj, centerPos, smoothedAngle);

    if (groundSnapEnabled) {
        return CalculateWithGroundSnap(obj, floatingPos, smoothedAngle);
    } else {
        return CalculateFloating(obj, floatingPos, smoothedAngle);
    }
}

ComputedObjectTransform RemoteGrabTransformCalculator::CalculateFloating(
    const RemoteGrabObject& obj,
    const RE::NiPoint3& floatingPos,
    float smoothedAngle)
{
    ComputedObjectTransform result;
    result.groundSnapped = false;

    result.transform.scale = obj.initialTransform.scale;
    result.transform.translate = floatingPos;

    // Apply Z rotation via matrix multiplication to preserve original orientation exactly
    // This avoids lossy Matrix->Euler->Matrix round-trip that causes rotation snapping
    // R_new = R_z(-angle) * R_original
    // Note: Use NEGATIVE angle to rotate objects in the intuitive direction
    RE::NiMatrix3 deltaRotation = PositioningUtil::RotationAroundZ(-smoothedAngle);
    result.transform.rotate = PositioningUtil::MultiplyMatrices(deltaRotation, obj.initialTransform.rotate);

    // Lossless Euler angles for game data update
    // Final angles = initial + delta (no matrix conversion needed)
    result.eulerAngles = RE::NiPoint3{
        obj.initialEulerAngles.x,                    // Pitch unchanged
        obj.initialEulerAngles.y,                    // Roll unchanged
        obj.initialEulerAngles.z - smoothedAngle     // Yaw -= Z rotation delta (negated for correct direction)
    };

    return result;
}

ComputedObjectTransform RemoteGrabTransformCalculator::CalculateWithGroundSnap(
    const RemoteGrabObject& obj,
    const RE::NiPoint3& floatingPos,
    float smoothedAngle)
{
    // Cast ray straight down from floating position
    const RE::NiPoint3 downDirection = {0.0f, 0.0f, -1.0f};
    RaycastResult rayResult = Raycast::CastRay(floatingPos, downDirection, RemoteGrabController::kGroundRayMaxDistance);

    if (!rayResult.hit) {
        // No ground found - fall back to floating transform
        return CalculateFloating(obj, floatingPos, smoothedAngle);
    }

    ComputedObjectTransform result;
    result.groundSnapped = true;

    result.transform.scale = obj.initialTransform.scale;
    result.transform.translate = rayResult.hitPoint;

    // Normalize surface normal
    RE::NiPoint3 normal = rayResult.hitNormal;
    float len = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
    if (len > 0.001f) {
        normal.x /= len;
        normal.y /= len;
        normal.z /= len;
    } else {
        // Default to world up if normal is invalid
        normal = {0.0f, 0.0f, 1.0f};
    }

    // LOSSLESS EULER PATH: Compute Euler angles directly from surface normal
    // - Pitch and roll come from the surface normal (how tilted the ground is)
    // - Yaw is preserved from original + delta (no Matrix->Euler conversion!)
    float preservedYaw = obj.initialEulerAngles.z - smoothedAngle;
    result.eulerAngles = PositioningUtil::SurfaceNormalToEuler(normal, preservedYaw);

    // Build rotation matrix from these Euler angles for visual updates
    result.transform.rotate = Util::RotationMath::EulerToMatrix(result.eulerAngles);

    return result;
}

} // namespace Grab
