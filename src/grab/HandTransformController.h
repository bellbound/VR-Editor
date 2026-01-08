#pragma once

#include "../IFrameUpdateListener.h"
#include "TransformSmoother.h"
#include <RE/Skyrim.h>
#include <optional>

namespace Grab {

// Per-hand grab state
struct HandGrabState {
    bool isGrabbing = false;
    RE::TESObjectREFR* grabbedRef = nullptr;

    // The offset from hand to object center at grab time (in world space)
    // This allows the object to follow the hand while maintaining relative position
    RE::NiPoint3 grabOffset;

    // Original transform when grab started (for undo)
    RE::NiTransform initialTransform;

    // Original Euler angles from game data (for lossless undo)
    RE::NiPoint3 initialEulerAngles;

    // Initial direction from player head to hand at grab time (normalized, XY only)
    // Used to track how the player's reach direction changes during grab
    RE::NiPoint3 initialReachDirection;

    // Original collision layer (for restoring after release)
    // We disable collision during grab to prevent physics interference
    RE::COL_LAYER originalCollisionLayer = RE::COL_LAYER::kUnidentified;
    bool hadCollisionDisabled = false;
};

// Tracks whether we have a two-hand grab on the same object
struct TwoHandGrabState {
    bool active = false;
    RE::TESObjectREFR* sharedRef = nullptr;

    // Each hand's offset from object center at grab time
    RE::NiPoint3 leftHandOffset;
    RE::NiPoint3 rightHandOffset;

    // Initial rotation at grab time (world space)
    RE::NiMatrix3 initialObjectRotation;

    // Initial vector between hands at grab time
    RE::NiPoint3 initialHandVector;  // From left to right hand
    float initialHandDistance = 0.0f;
};

// HandTransformController: Allows VR motion control to move/rotate static objects
//
// NOTE: This controller no longer owns trigger input. GrabStateManager owns trigger
// and calls StartGrab/OnTriggerReleased when appropriate.
//
// Single-hand grab:
//   - Object follows hand position (smoothed)
//   - Z-rotation (yaw) follows hand rotation - object rotates as if physically held
//   - Rotation happens around the grab point, not object center
//   - Offset from grab moment preserved
//
// Two-hand grab (both hands on same object):
//   - Object position = midpoint between hands (smoothed)
//   - Object rotation = derived from vector between hands
//   - If one hand releases, the other releases too
//
// Action history:
//   - Transform changes recorded only when releasing object (not every frame)
class HandTransformController : public IFrameUpdateListener
{
public:
    static HandTransformController* GetSingleton();

    void Initialize();
    void Shutdown();

    bool IsInitialized() const { return m_initialized; }

    // IFrameUpdateListener interface
    void OnFrameUpdate(float deltaTime) override;

    // Called by GrabStateManager to start/stop grabbing
    void StartGrab(RE::TESObjectREFR* ref, const RE::NiTransform& initialTransform);
    void StopGrabForTransition();  // Stop grab without recording action (transitioning to remote)
    void OnTriggerReleased();      // Release and record action

    // Called by RemoteGrabController when releasing after remote manipulation
    // Restores collision and finalizes position for Havok sync
    void FinalizeAfterRemoteGrab(const RE::NiTransform& finalTransform);

    // Check if either hand is currently grabbing
    bool IsGrabbing() const;
    bool IsLeftGrabbing() const { return m_leftHand.isGrabbing; }
    bool IsRightGrabbing() const { return m_rightHand.isGrabbing; }

    // Check if we have a two-hand grab active
    bool IsTwoHandGrab() const { return m_twoHandState.active; }

    // Get the currently grabbed object for the right hand
    RE::TESObjectREFR* GetRightGrabbedRef() const { return m_rightHand.grabbedRef; }

    // Get the initial transform for recording undo when remote mode ends
    const RE::NiTransform& GetRightInitialTransform() const { return m_rightHand.initialTransform; }

private:
    HandTransformController() = default;
    ~HandTransformController() = default;
    HandTransformController(const HandTransformController&) = delete;
    HandTransformController& operator=(const HandTransformController&) = delete;

    // Grab/release logic (internal)
    void Release(bool isLeft);
    void ReleaseBothHands();  // For two-hand grab

    // Update object transform based on current hand positions
    void UpdateSingleHandGrab(bool isLeft, float deltaTime);
    void UpdateTwoHandGrab(float deltaTime);

    // Apply transform to object
    // updateRotation: false for single-hand grab (position only), true for two-hand grab
    void ApplyTransformToObject(RE::TESObjectREFR* ref, const RE::NiTransform& transform, bool updateRotation = true);

    // Get current hand position
    RE::NiPoint3 GetHandPosition(bool isLeft);

    // Get the normalized horizontal direction from player head to hand (XY plane only)
    RE::NiPoint3 GetReachDirection(bool isLeft);

    // Calculate the signed angle (radians) between two 2D direction vectors on XY plane
    float AngleBetweenDirections(const RE::NiPoint3& from, const RE::NiPoint3& to);

    // Create a rotation matrix for rotation around Z-axis by given angle
    RE::NiMatrix3 CreateZRotation(float angle);

    // Rotate a point around the Z-axis by given angle
    RE::NiPoint3 RotatePointAroundZ(const RE::NiPoint3& point, float angle);

    // Calculate rotation from hand-to-hand vector
    RE::NiMatrix3 CalculateRotationFromHandVector(const RE::NiPoint3& handVector);

    // Record action to history (with Euler angles for lossless undo/redo)
    void RecordAction(RE::TESObjectREFR* ref,
                      const RE::NiTransform& initial, const RE::NiTransform& final,
                      const RE::NiPoint3& initialEuler, const RE::NiPoint3& finalEuler);

    bool m_initialized = false;

    // Per-hand state
    HandGrabState m_leftHand;
    HandGrabState m_rightHand;

    // Two-hand grab state (when both hands grab same object)
    TwoHandGrabState m_twoHandState;

    // Transform smoother for the currently grabbed object
    TransformSmoother m_smoother;
};

} // namespace Grab
