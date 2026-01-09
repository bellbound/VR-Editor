#include "HandTransformController.h"
#include "../FrameCallbackDispatcher.h"
#include "../actions/ActionHistoryRepository.h"
#include "../util/VRNodes.h"
#include "../util/PositioningUtil.h"
#include "../visuals/ObjectHighlighter.h"
#include "../log.h"
#include <cmath>

namespace {
    // Helper to convert HandGrabState collision fields to PositioningUtil::CollisionState
    PositioningUtil::CollisionState ToCollisionState(const Grab::HandGrabState& hand) {
        PositioningUtil::CollisionState state;
        state.originalLayer = hand.originalCollisionLayer;
        state.wasDisabled = hand.hadCollisionDisabled;
        return state;
    }

    // Helper to update HandGrabState from PositioningUtil::CollisionState
    void FromCollisionState(Grab::HandGrabState& hand, const PositioningUtil::CollisionState& state) {
        hand.originalCollisionLayer = state.originalLayer;
        hand.hadCollisionDisabled = state.wasDisabled;
    }
} // anonymous namespace

namespace Grab {

HandTransformController* HandTransformController::GetSingleton()
{
    static HandTransformController instance;
    return &instance;
}

void HandTransformController::Initialize()
{
    if (m_initialized) {
        spdlog::warn("HandTransformController already initialized");
        return;
    }

    // Register for frame callbacks (only in edit mode)
    // NOTE: Trigger input is now owned by GrabStateManager - we just handle per-frame updates
    FrameCallbackDispatcher::GetSingleton()->Register(this, true);

    m_initialized = true;
    spdlog::info("HandTransformController initialized");
}

void HandTransformController::Shutdown()
{
    if (!m_initialized) {
        return;
    }

    // Release any grabbed objects
    if (m_twoHandState.active) {
        ReleaseBothHands();
    } else {
        if (m_leftHand.isGrabbing) Release(true);
        if (m_rightHand.isGrabbing) Release(false);
    }

    // Unregister from frame callbacks
    FrameCallbackDispatcher::GetSingleton()->Unregister(this);

    m_initialized = false;
    spdlog::info("HandTransformController shutdown");
}

bool HandTransformController::IsGrabbing() const
{
    return m_leftHand.isGrabbing || m_rightHand.isGrabbing;
}

void HandTransformController::StartGrab(RE::TESObjectREFR* ref, const RE::NiTransform& initialTransform)
{
    // Called by GrabStateManager when a nearby object is detected
    // Currently we only support right-hand grab from GrabStateManager
    // (Two-hand grab happens when left trigger is pressed while right is grabbing - not refactored yet)

    if (!ref) {
        return;
    }

    // Already grabbing?
    if (m_rightHand.isGrabbing) {
        spdlog::warn("HandTransformController::StartGrab called but right hand already grabbing");
        return;
    }

    RE::NiPoint3 handPos = GetHandPosition(false);  // Right hand

    spdlog::info("HandTransformController: StartGrab on {:08X}", ref->GetFormID());

    m_rightHand.isGrabbing = true;
    m_rightHand.grabbedRef = ref;
    m_rightHand.grabOffset = initialTransform.translate - handPos;
    m_rightHand.initialTransform = initialTransform;
    m_rightHand.initialEulerAngles = ref->GetAngle();  // Capture from game data for lossless undo
    m_rightHand.initialReachDirection = GetReachDirection(false);

    // Disable collision during grab (OMO-style)
    PositioningUtil::CollisionState collisionState;
    PositioningUtil::DisableCollision(ref, collisionState);
    FromCollisionState(m_rightHand, collisionState);

    // Initialize smoother
    m_smoother.SetCurrent(initialTransform);

    // Highlight the grabbed object
    if (auto* node = ref->Get3D()) {
        ObjectHighlighter::Highlight(node, ObjectHighlighter::HighlightConfig{}, ref->GetFormID());
    }
}

void HandTransformController::StopGrabForTransition()
{
    // Called when transitioning to RemotePlacement
    // Don't record action (will be recorded on final release)
    // Don't restore collision (still being manipulated)

    if (!m_rightHand.isGrabbing) {
        return;
    }

    spdlog::info("HandTransformController: StopGrabForTransition");

    // Clear grab state but preserve collision disable
    m_rightHand.isGrabbing = false;
    // Keep grabbedRef for reference but clear other state
    m_rightHand.grabOffset = RE::NiPoint3{0, 0, 0};
    // Note: We don't call RestoreCollision here - RemoteGrabController continues manipulation
}

void HandTransformController::OnTriggerReleased()
{
    // Called by GrabStateManager when trigger is released during HandPlacement state

    if (m_twoHandState.active) {
        ReleaseBothHands();
    } else if (m_rightHand.isGrabbing) {
        Release(false);  // Right hand
    }
}

void HandTransformController::FinalizeAfterRemoteGrab(const RE::NiTransform& finalTransform)
{
    // Called by RemoteGrabController when trigger is released during remote manipulation
    // The collision state was preserved by StopGrabForTransition()

    RE::TESObjectREFR* ref = m_rightHand.grabbedRef;
    if (!ref) {
        spdlog::warn("HandTransformController::FinalizeAfterRemoteGrab: No grabbed ref");
        return;
    }

    // Restore collision
    PositioningUtil::CollisionState collisionState = ToCollisionState(m_rightHand);
    PositioningUtil::RestoreCollision(ref, collisionState);

    // KEY FIX: After restoring collision on static objects, finalize position for Havok sync
    if (m_rightHand.hadCollisionDisabled) {
        PositioningUtil::FinalizeStaticObjectPosition(ref, finalTransform);
    }

    spdlog::info("HandTransformController: FinalizeAfterRemoteGrab on {:08X}", ref->GetFormID());

    // Clear preserved state
    m_rightHand.grabbedRef = nullptr;
    m_rightHand.hadCollisionDisabled = false;
    m_rightHand.originalCollisionLayer = RE::COL_LAYER::kUnidentified;
}

void HandTransformController::Release(bool isLeft)
{
    HandGrabState& hand = isLeft ? m_leftHand : m_rightHand;

    if (!hand.isGrabbing) {
        return;
    }

    RE::TESObjectREFR* ref = hand.grabbedRef;

    // Get final transform for action history
    // IMPORTANT: Use the smoother's current value, not Get3D()->world!
    // Update3DPosition() only syncs position, not rotation. The 3D node's
    // rotation matrix may be stale, causing undo to restore wrong rotation.
    RE::NiTransform finalTransform = m_smoother.GetCurrent();
    if (ref && ref->Get3D()) {
        // Keep scale from actual 3D node (smoother doesn't track scale changes)
        finalTransform.scale = ref->Get3D()->world.scale;
    }

    // Unhighlight the released object (use FormID to handle physics objects)
    if (ref) {
        ObjectHighlighter::UnhighlightByFormId(ref->GetFormID());
    }

    // Restore collision (OMO-style)
    PositioningUtil::CollisionState collisionState = ToCollisionState(hand);
    PositioningUtil::RestoreCollision(ref, collisionState);

    // KEY FIX: After restoring collision on static objects, we must finalize
    // the position to sync the Havok collision body with the visual mesh.
    // Without this, the collider stays at the original position!
    if (hand.hadCollisionDisabled && ref) {
        PositioningUtil::FinalizeStaticObjectPosition(ref, finalTransform);
    }

    // Record action for undo
    // Single-hand grab only changes position, not rotation, so finalEuler = initialEuler
    if (ref) {
        RecordAction(ref, hand.initialTransform, finalTransform,
                     hand.initialEulerAngles, hand.initialEulerAngles);
    }

    spdlog::info("HandTransformController: Released {} hand grab on {:08X}",
        isLeft ? "left" : "right",
        ref ? ref->GetFormID() : 0);

    // Clear state
    hand.isGrabbing = false;
    hand.grabbedRef = nullptr;
    hand.grabOffset = RE::NiPoint3{0, 0, 0};
    hand.initialReachDirection = RE::NiPoint3{0, 0, 0};
    hand.hadCollisionDisabled = false;
}

void HandTransformController::ReleaseBothHands()
{
    if (!m_twoHandState.active) {
        return;
    }

    RE::TESObjectREFR* ref = m_twoHandState.sharedRef;

    // Get final transform for action history
    // IMPORTANT: Use the smoother's current value, not Get3D()->world!
    // Update3DPosition() only syncs position, not rotation. The 3D node's
    // rotation matrix may be stale, causing undo to restore wrong rotation.
    RE::NiTransform finalTransform = m_smoother.GetCurrent();
    if (ref && ref->Get3D()) {
        // Keep scale from actual 3D node (smoother doesn't track scale changes)
        finalTransform.scale = ref->Get3D()->world.scale;
    }

    // Unhighlight the released object (use FormID to handle physics objects)
    if (ref) {
        ObjectHighlighter::UnhighlightByFormId(ref->GetFormID());
    }

    // Restore collision (only need to restore once since both hands grab same object)
    // Use the hand that originally grabbed (left hand's state has the original collision layer)
    PositioningUtil::CollisionState collisionState = ToCollisionState(m_leftHand);
    PositioningUtil::RestoreCollision(ref, collisionState);

    // KEY FIX: After restoring collision on static objects, finalize position for Havok sync
    if (m_leftHand.hadCollisionDisabled && ref) {
        PositioningUtil::FinalizeStaticObjectPosition(ref, finalTransform);
    }

    // Record action (use left hand's initial transform)
    // Two-hand grab changes rotation arbitrarily, so we convert final rotation to Euler
    if (ref) {
        RE::NiPoint3 finalEuler = PositioningUtil::MatrixToEulerAngles(finalTransform.rotate);
        RecordAction(ref, m_leftHand.initialTransform, finalTransform,
                     m_leftHand.initialEulerAngles, finalEuler);
    }

    spdlog::info("HandTransformController: Released two-hand grab on {:08X}",
        ref ? ref->GetFormID() : 0);

    // Clear all state
    m_leftHand.isGrabbing = false;
    m_leftHand.grabbedRef = nullptr;
    m_leftHand.grabOffset = RE::NiPoint3{0, 0, 0};
    m_leftHand.initialReachDirection = RE::NiPoint3{0, 0, 0};
    m_leftHand.hadCollisionDisabled = false;

    m_rightHand.isGrabbing = false;
    m_rightHand.grabbedRef = nullptr;
    m_rightHand.grabOffset = RE::NiPoint3{0, 0, 0};
    m_rightHand.initialReachDirection = RE::NiPoint3{0, 0, 0};
    m_rightHand.hadCollisionDisabled = false;

    m_twoHandState.active = false;
    m_twoHandState.sharedRef = nullptr;
}

void HandTransformController::OnFrameUpdate(float deltaTime)
{
    // State transitions are now handled by GrabStateManager
    // We just update the current grab based on hand positions

    if (m_twoHandState.active) {
        UpdateTwoHandGrab(deltaTime);
    } else {
        if (m_leftHand.isGrabbing) {
            UpdateSingleHandGrab(true, deltaTime);
        }
        if (m_rightHand.isGrabbing) {
            UpdateSingleHandGrab(false, deltaTime);
        }
    }
}

void HandTransformController::UpdateSingleHandGrab(bool isLeft, float deltaTime)
{
    HandGrabState& hand = isLeft ? m_leftHand : m_rightHand;

    if (!hand.isGrabbing || !hand.grabbedRef) {
        return;
    }

    RE::NiPoint3 handPos = GetHandPosition(isLeft);

    // Get current reach direction and calculate how much it has rotated since grab
    RE::NiPoint3 currentReachDir = GetReachDirection(isLeft);
    float deltaYaw = AngleBetweenDirections(hand.initialReachDirection, currentReachDir);

    // Rotate the grab offset around Z by the delta yaw
    // This makes the object orbit around the hand position as the player turns
    RE::NiPoint3 rotatedOffset = RotatePointAroundZ(hand.grabOffset, deltaYaw);

    // Calculate target position (hand position + rotated offset)
    RE::NiTransform target;
    target.translate = {
        handPos.x + rotatedOffset.x,
        handPos.y + rotatedOffset.y,
        handPos.z + rotatedOffset.z
    };

    // Apply yaw delta to the object's initial rotation
    // This rotates the object itself to maintain its orientation relative to the player
    RE::NiMatrix3 deltaRotation = CreateZRotation(deltaYaw);
    target.rotate = deltaRotation * hand.initialTransform.rotate;

    // Keep original scale
    if (auto* node = hand.grabbedRef->Get3D()) {
        target.scale = node->world.scale;
    } else {
        target.scale = 1.0f;
    }

    // Smooth toward target
    m_smoother.SetTarget(target);
    m_smoother.Update(deltaTime);

    // Apply smoothed transform (with Z-rotation for single-hand grab)
    ApplyTransformToObject(hand.grabbedRef, m_smoother.GetCurrent(), true);
}

void HandTransformController::UpdateTwoHandGrab(float deltaTime)
{
    if (!m_twoHandState.active || !m_twoHandState.sharedRef) {
        return;
    }

    RE::NiPoint3 leftPos = GetHandPosition(true);
    RE::NiPoint3 rightPos = GetHandPosition(false);

    // Calculate midpoint between hands
    RE::NiPoint3 midpoint = {
        (leftPos.x + rightPos.x) * 0.5f,
        (leftPos.y + rightPos.y) * 0.5f,
        (leftPos.z + rightPos.z) * 0.5f
    };

    // Calculate current hand vector (from left to right)
    RE::NiPoint3 handVector = {
        rightPos.x - leftPos.x,
        rightPos.y - leftPos.y,
        rightPos.z - leftPos.z
    };

    // Calculate average offset (object should be centered between hands)
    RE::NiPoint3 avgOffset = {
        (m_twoHandState.leftHandOffset.x + m_twoHandState.rightHandOffset.x) * 0.5f,
        (m_twoHandState.leftHandOffset.y + m_twoHandState.rightHandOffset.y) * 0.5f,
        (m_twoHandState.leftHandOffset.z + m_twoHandState.rightHandOffset.z) * 0.5f
    };

    // Target position = midpoint + average offset
    RE::NiTransform target;
    target.translate = {
        midpoint.x + avgOffset.x,
        midpoint.y + avgOffset.y,
        midpoint.z + avgOffset.z
    };

    // Calculate rotation from hand vector
    target.rotate = CalculateRotationFromHandVector(handVector);

    // Keep original scale
    if (auto* node = m_twoHandState.sharedRef->Get3D()) {
        target.scale = node->world.scale;
    } else {
        target.scale = 1.0f;
    }

    // Smooth toward target
    m_smoother.SetTarget(target);
    m_smoother.Update(deltaTime);

    // Apply smoothed transform (with rotation for two-hand grab)
    ApplyTransformToObject(m_twoHandState.sharedRef, m_smoother.GetCurrent(), true);
}

RE::NiMatrix3 HandTransformController::CalculateRotationFromHandVector(const RE::NiPoint3& handVector)
{
    // The hand vector defines the local X axis of the object
    // We derive Y and Z from this using the initial rotation as a reference

    float len = std::sqrt(handVector.x * handVector.x +
                          handVector.y * handVector.y +
                          handVector.z * handVector.z);

    if (len < 0.001f) {
        return m_twoHandState.initialObjectRotation;
    }

    // Normalize hand vector (this becomes our X axis)
    RE::NiPoint3 xAxis = {
        handVector.x / len,
        handVector.y / len,
        handVector.z / len
    };

    // Initial hand vector normalized
    float initLen = m_twoHandState.initialHandDistance;
    if (initLen < 0.001f) {
        return m_twoHandState.initialObjectRotation;
    }

    RE::NiPoint3 initX = {
        m_twoHandState.initialHandVector.x / initLen,
        m_twoHandState.initialHandVector.y / initLen,
        m_twoHandState.initialHandVector.z / initLen
    };

    // Calculate rotation from initial to current hand vector
    // Using Rodrigues' rotation formula

    // Cross product: initX x xAxis
    RE::NiPoint3 cross = {
        initX.y * xAxis.z - initX.z * xAxis.y,
        initX.z * xAxis.x - initX.x * xAxis.z,
        initX.x * xAxis.y - initX.y * xAxis.x
    };

    float crossLen = std::sqrt(cross.x * cross.x + cross.y * cross.y + cross.z * cross.z);

    // Dot product for angle
    float dot = initX.x * xAxis.x + initX.y * xAxis.y + initX.z * xAxis.z;

    // If vectors are parallel, return initial rotation
    if (crossLen < 0.0001f) {
        if (dot > 0) {
            return m_twoHandState.initialObjectRotation;
        }
        // Vectors are opposite - 180 degree rotation
        // Pick an arbitrary perpendicular axis
        RE::NiPoint3 perp = (std::abs(initX.x) < 0.9f)
            ? RE::NiPoint3{1, 0, 0}
            : RE::NiPoint3{0, 1, 0};
        cross = {
            initX.y * perp.z - initX.z * perp.y,
            initX.z * perp.x - initX.x * perp.z,
            initX.x * perp.y - initX.y * perp.x
        };
        crossLen = std::sqrt(cross.x * cross.x + cross.y * cross.y + cross.z * cross.z);
    }

    // Normalize axis of rotation
    RE::NiPoint3 axis = {cross.x / crossLen, cross.y / crossLen, cross.z / crossLen};

    // Angle of rotation
    float angle = std::atan2(crossLen, dot);

    // Build rotation matrix using Rodrigues' formula
    float c = std::cos(angle);
    float s = std::sin(angle);
    float t = 1.0f - c;

    RE::NiMatrix3 deltaRot;
    deltaRot.entry[0][0] = t * axis.x * axis.x + c;
    deltaRot.entry[0][1] = t * axis.x * axis.y - s * axis.z;
    deltaRot.entry[0][2] = t * axis.x * axis.z + s * axis.y;

    deltaRot.entry[1][0] = t * axis.x * axis.y + s * axis.z;
    deltaRot.entry[1][1] = t * axis.y * axis.y + c;
    deltaRot.entry[1][2] = t * axis.y * axis.z - s * axis.x;

    deltaRot.entry[2][0] = t * axis.x * axis.z - s * axis.y;
    deltaRot.entry[2][1] = t * axis.y * axis.z + s * axis.x;
    deltaRot.entry[2][2] = t * axis.z * axis.z + c;

    // Apply delta rotation to initial rotation
    return deltaRot * m_twoHandState.initialObjectRotation;
}

void HandTransformController::ApplyTransformToObject(RE::TESObjectREFR* ref, const RE::NiTransform& transform, bool updateRotation)
{
    if (!ref) {
        return;
    }

    // Use the shared positioning utility for consistent behavior
    PositioningUtil::ApplyTransformDuringGrab(ref, transform, updateRotation);
}

RE::NiPoint3 HandTransformController::GetHandPosition(bool isLeft)
{
    RE::NiAVObject* hand = isLeft ? VRNodes::GetLeftHand() : VRNodes::GetRightHand();
    if (hand) {
        return hand->world.translate;
    }
    return RE::NiPoint3{0, 0, 0};
}

RE::NiPoint3 HandTransformController::GetReachDirection(bool isLeft)
{
    // Get direction from player head to hand, normalized on XY plane
    RE::NiAVObject* hand = isLeft ? VRNodes::GetLeftHand() : VRNodes::GetRightHand();
    RE::NiAVObject* head = VRNodes::GetHMD();

    if (!hand || !head) {
        return RE::NiPoint3{1.0f, 0.0f, 0.0f};  // Default forward
    }

    RE::NiPoint3 handPos = hand->world.translate;
    RE::NiPoint3 headPos = head->world.translate;

    // Direction from head to hand (XY only, ignore Z)
    RE::NiPoint3 dir = {
        handPos.x - headPos.x,
        handPos.y - headPos.y,
        0.0f
    };

    // Normalize
    float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    if (len < 0.001f) {
        return RE::NiPoint3{1.0f, 0.0f, 0.0f};  // Default forward
    }

    return RE::NiPoint3{dir.x / len, dir.y / len, 0.0f};
}

float HandTransformController::AngleBetweenDirections(const RE::NiPoint3& from, const RE::NiPoint3& to)
{
    // Calculate signed angle between two 2D direction vectors on XY plane
    // Uses atan2 of cross product (z component) and dot product
    float dot = from.x * to.x + from.y * to.y;
    float cross = from.x * to.y - from.y * to.x;  // Z component of cross product
    return std::atan2(cross, dot);
}

RE::NiMatrix3 HandTransformController::CreateZRotation(float angle)
{
    float c = std::cos(angle);
    float s = std::sin(angle);

    RE::NiMatrix3 rot;
    rot.entry[0][0] = c;   rot.entry[0][1] = -s;  rot.entry[0][2] = 0;
    rot.entry[1][0] = s;   rot.entry[1][1] = c;   rot.entry[1][2] = 0;
    rot.entry[2][0] = 0;   rot.entry[2][1] = 0;   rot.entry[2][2] = 1;
    return rot;
}

RE::NiPoint3 HandTransformController::RotatePointAroundZ(const RE::NiPoint3& point, float angle)
{
    float c = std::cos(angle);
    float s = std::sin(angle);
    return RE::NiPoint3{
        point.x * c - point.y * s,
        point.x * s + point.y * c,
        point.z  // Z unchanged
    };
}

void HandTransformController::RecordAction(RE::TESObjectREFR* ref,
                                           const RE::NiTransform& initial,
                                           const RE::NiTransform& final,
                                           const RE::NiPoint3& initialEuler,
                                           const RE::NiPoint3& finalEuler)
{
    if (!ref) {
        return;
    }

    // Only record if there was actually a change
    RE::NiPoint3 posDiff = {
        final.translate.x - initial.translate.x,
        final.translate.y - initial.translate.y,
        final.translate.z - initial.translate.z
    };
    float distSq = posDiff.x * posDiff.x + posDiff.y * posDiff.y + posDiff.z * posDiff.z;

    // Threshold: at least 1 game unit of movement
    if (distSq < 1.0f) {
        spdlog::trace("HandTransformController: Movement too small, not recording action");
        return;
    }

    Actions::ActionHistoryRepository::GetSingleton()->AddTransform(
        ref->GetFormID(),
        initial,
        final,
        initialEuler,
        finalEuler
    );

    spdlog::info("HandTransformController: Recorded transform action for {:08X}", ref->GetFormID());
}

} // namespace Grab
