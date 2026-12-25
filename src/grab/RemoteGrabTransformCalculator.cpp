#include "RemoteGrabTransformCalculator.h"
#include "RemoteGrabController.h"
#include "../util/RotationMath.h"
#include "../util/PositioningUtil.h"
#include "../util/Raycast.h"

namespace Grab {

using namespace Util::RotationMath;

namespace {

RaycastResult FindGround(const RE::NiPoint3& position, const std::vector<RE::TESObjectREFR*>& ignored)
{
    constexpr RE::NiPoint3 down{0.0f, 0.0f, -1.0f};
    constexpr float kLift = 200.0f;

    RaycastResult ground = Raycast::CastRayIgnoring(position, down, RemoteGrabController::kGroundRayMaxDistance, ignored);
    if (!ground.hit) {
        // Dragged into the floor: look for the surface just above
        ground = Raycast::CastRayIgnoring({position.x, position.y, position.z + kLift}, down, kLift, ignored);
    }
    return ground;
}

} // namespace

ComputedObjectTransform RemoteGrabTransformCalculator::Calculate(
    const RemoteGrabObject& obj,
    const GroupPlacement& placement,
    bool groundSnap,
    const std::vector<RE::TESObjectREFR*>& groundRayIgnored)
{
    const RE::NiMatrix3 turn = PositioningUtil::RotationAroundZ(placement.angle);
    const RE::NiMatrix3 groupRotation = PositioningUtil::MultiplyMatrices(placement.handRotation, turn);

    ComputedObjectTransform result;
    result.transform.scale = obj.initialTransform.scale * placement.scale;
    result.transform.translate = placement.center + Rotate(groupRotation, obj.offsetFromCenter * placement.scale);

    if (groundSnap) {
        RaycastResult ground = FindGround(result.transform.translate, groundRayIgnored);
        if (ground.hit) {
            RE::NiPoint3 normal = ground.hitNormal;
            if (Normalize(normal) <= 0.001f) {
                normal = {0.0f, 0.0f, 1.0f};
            }
            // Reference yaw runs clockwise, the turn counter-clockwise
            RE::NiPoint3 onGround = SurfaceNormalToEuler(normal, obj.initialEulerAngles.z - placement.angle);

            result.groundSnapped = true;
            result.transform.translate = ground.hitPoint;
            result.transform.rotate = PositioningUtil::MultiplyMatrices(placement.handRotation, EulerToMatrix(onGround));
            result.eulerAngles = MatrixToEuler(result.transform.rotate);
            return result;
        }
    }

    result.transform.rotate = PositioningUtil::MultiplyMatrices(groupRotation, EulerToMatrix(obj.initialEulerAngles));
    // An object that was only moved keeps its exact angles
    result.eulerAngles = groupRotation == RE::NiMatrix3() ? obj.initialEulerAngles : MatrixToEuler(result.transform.rotate);
    return result;
}

} // namespace Grab
