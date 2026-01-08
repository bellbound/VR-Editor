#include "RemoteGrabController.h"
#include "DeferredCollisionUpdateManager.h"
#include "../FrameCallbackDispatcher.h"
#include "../actions/ActionHistoryRepository.h"
#include "../selection/SelectionState.h"
#include "../selection/DelayedHighlightRefreshManager.h"
#include "../util/VRNodes.h"
#include "../util/PositioningUtil.h"
#include "../util/TouchingObjectsFinder.h"
#include "../visuals/RaycastRenderer.h"
#include "../visuals/ObjectHighlighter.h"
#include "../log.h"
#include <cmath>
#include <limits>

namespace {
    // Extract Z rotation angle from a rotation matrix
    // For a pure Z rotation matrix, this gives the exact angle
    float ExtractZRotation(const RE::NiMatrix3& m) {
        return std::atan2(m.entry[1][0], m.entry[0][0]);
    }

    // Build rotation matrix from Euler angles (Skyrim's ZYX order)
    // angles.x = pitch (X rotation), angles.y = roll (Y rotation), angles.z = yaw (Z rotation)
    RE::NiMatrix3 EulerToMatrix(const RE::NiPoint3& angles) {
        float cx = std::cos(angles.x);
        float sx = std::sin(angles.x);
        float cy = std::cos(angles.y);
        float sy = std::sin(angles.y);
        float cz = std::cos(angles.z);
        float sz = std::sin(angles.z);

        RE::NiMatrix3 result;
        // ZYX rotation order: first Z (yaw), then Y (roll), then X (pitch)
        result.entry[0][0] = cy * cz;
        result.entry[0][1] = -cy * sz;
        result.entry[0][2] = sy;

        result.entry[1][0] = sx * sy * cz + cx * sz;
        result.entry[1][1] = -sx * sy * sz + cx * cz;
        result.entry[1][2] = -sx * cy;

        result.entry[2][0] = -cx * sy * cz + sx * sz;
        result.entry[2][1] = cx * sy * sz + sx * cz;
        result.entry[2][2] = cx * cy;

        return result;
    }

    // Build a rotation matrix for rotation around Z axis
    RE::NiMatrix3 RotationAroundZ(float angle) {
        RE::NiMatrix3 result;
        float c = std::cos(angle);
        float s = std::sin(angle);

        result.entry[0][0] = c;
        result.entry[0][1] = -s;
        result.entry[0][2] = 0.0f;

        result.entry[1][0] = s;
        result.entry[1][1] = c;
        result.entry[1][2] = 0.0f;

        result.entry[2][0] = 0.0f;
        result.entry[2][1] = 0.0f;
        result.entry[2][2] = 1.0f;

        return result;
    }

    // Rotate a point around the Z axis at a given origin
    RE::NiPoint3 RotatePointAroundZ(const RE::NiPoint3& point, const RE::NiPoint3& origin, float angle) {
        float c = std::cos(angle);
        float s = std::sin(angle);

        // Translate to origin
        float dx = point.x - origin.x;
        float dy = point.y - origin.y;

        // Rotate
        float rx = dx * c - dy * s;
        float ry = dx * s + dy * c;

        // Translate back
        return RE::NiPoint3{
            origin.x + rx,
            origin.y + ry,
            point.z  // Z unchanged for rotation around Z axis
        };
    }
} // anonymous namespace

namespace Grab {

RemoteGrabController* RemoteGrabController::GetSingleton()
{
    static RemoteGrabController instance;
    return &instance;
}

void RemoteGrabController::Initialize()
{
    if (m_initialized) {
        spdlog::warn("RemoteGrabController already initialized");
        return;
    }

    // Register for frame callbacks (only in edit mode)
    FrameCallbackDispatcher::GetSingleton()->Register(this, true);

    // Register axis callback for right thumbstick (axis 0)
    m_axisCallbackId = InputManager::GetSingleton()->AddVrAxisCallback(0,
        [this](bool isLeft, uint32_t axisIndex, float x, float y) {
            return this->OnAxisInput(isLeft, axisIndex, x, y);
        }
    );

    // Register B-button callback for ground snap modifier
    // B button is k_EButton_ApplicationMenu on most VR controllers
    m_bButtonCallbackId = InputManager::GetSingleton()->AddVrButtonCallback(
        vr::ButtonMaskFromId(vr::k_EButton_ApplicationMenu),
        [this](bool isLeft, bool isReleased, vr::EVRButtonId buttonId) {
            return this->OnBButtonPressed(isLeft, isReleased, buttonId);
        }
    );

    m_initialized = true;
    spdlog::info("RemoteGrabController initialized");
}

void RemoteGrabController::Shutdown()
{
    if (!m_initialized) {
        return;
    }

    // Exit remote mode if active
    if (m_isActive) {
        OnExit();
    }

    // Unregister from frame callbacks
    FrameCallbackDispatcher::GetSingleton()->Unregister(this);

    // Unregister axis callback
    if (m_axisCallbackId != InputManager::InvalidCallbackId) {
        InputManager::GetSingleton()->RemoveVrAxisCallback(m_axisCallbackId);
        m_axisCallbackId = InputManager::InvalidCallbackId;
    }

    // Unregister B-button callback
    if (m_bButtonCallbackId != InputManager::InvalidCallbackId) {
        InputManager::GetSingleton()->RemoveVrButtonCallback(m_bButtonCallbackId);
        m_bButtonCallbackId = InputManager::InvalidCallbackId;
    }

    m_initialized = false;
    spdlog::info("RemoteGrabController shutdown");
}

bool RemoteGrabController::OnAxisInput(bool isLeft, uint32_t axisIndex, float x, float y)
{
    // Only care about right thumbstick
    if (isLeft) {
        return false;
    }

    // Store thumbstick values for use in OnFrameUpdate
    m_thumbstickX = x;
    m_thumbstickY = y;

    // Consume input when remote mode is active
    return m_isActive;
}

bool RemoteGrabController::OnBButtonPressed(bool isLeft, bool isReleased, vr::EVRButtonId buttonId)
{
    // Only care about right controller B button
    if (isLeft) {
        return false;
    }

    // Only consume input when remote mode is active
    if (!m_isActive) {
        return false;
    }

    // NPC mode doesn't support ground snapping
    if (m_isNPCMode) {
        return false;
    }

    // Toggle mode: only react to press, not release
    if (isReleased) {
        // Ignore release - toggle happens on press
        return true;
    }

    // Toggle ground snap on/off
    m_groundSnapEnabled = !m_groundSnapEnabled;
    spdlog::info("RemoteGrabController: B-button toggled ground snap {}", m_groundSnapEnabled ? "ON" : "OFF");

    // Consume input when remote mode is active
    return true;
}

void RemoteGrabController::OnEnter()
{
    if (m_isActive) {
        spdlog::warn("RemoteGrabController::OnEnter called but already active");
        return;
    }

    // Get selection from SelectionState
    auto* selectionState = Selection::SelectionState::GetSingleton();
    const auto& selections = selectionState->GetSelection();

    if (selections.empty()) {
        spdlog::warn("RemoteGrabController::OnEnter: Nothing selected");
        return;
    }

    // AUTO-INCLUDE TOUCHING OBJECTS:
    // Before processing the grab, find objects sitting on/touching the selection
    // and add them to the selection so they move together as a group.
    // Skip this for NPC mode (single NPC selection only).
    bool isNPCOnlySelection = (selections.size() == 1 && RemoteNPCPlacementManager::IsNPC(selections[0].ref));

    if (!isNPCOnlySelection) {
        // Build list of current selection refs (excluding NPCs)
        std::vector<RE::TESObjectREFR*> currentRefs;
        currentRefs.reserve(selections.size());
        for (const auto& sel : selections) {
            if (sel.ref && !RemoteNPCPlacementManager::IsNPC(sel.ref)) {
                currentRefs.push_back(sel.ref);
            }
        }

        if (!currentRefs.empty()) {
            Util::TouchingObjectsFinder::Config config;
            config.aabbExpansion = 5.0f;      // Expand AABB by 5 units for "touching" detection
            config.maxSearchRadius = 300.0f;  // Search within 300 units of selection
            config.clutterOnly = true;        // Only include clutter-type objects
            config.includeProps = true;       // Also include props
            config.maxTouchingObjects = 20;   // Cap at 20 additional objects

            size_t added = Util::TouchingObjectsFinder::AddTouchingObjectsToSelection(currentRefs, config);
            if (added > 0) {
                spdlog::info("RemoteGrabController::OnEnter: Auto-included {} touching objects", added);
            }
        }
    }

    // Re-fetch selection after potentially adding touching objects
    const auto& updatedSelections = selectionState->GetSelection();

    // Check if the first selected object is an NPC
    // NPC mode only supports single selection
    if (updatedSelections.size() == 1 && RemoteNPCPlacementManager::IsNPC(updatedSelections[0].ref)) {
        auto* actor = updatedSelections[0].ref->As<RE::Actor>();
        if (actor) {
            // Calculate initial distance from hand to NPC
            RE::NiPoint3 handPos = GetHandPosition();
            RE::NiPoint3 npcPos = actor->GetPosition();
            RE::NiPoint3 diff = {
                npcPos.x - handPos.x,
                npcPos.y - handPos.y,
                npcPos.z - handPos.z
            };
            float distance = std::sqrt(diff.x * diff.x + diff.y * diff.y + diff.z * diff.z);
            if (distance < kMinDistance) {
                distance = kMinDistance;
            }

            // Delegate to NPC placement manager
            if (RemoteNPCPlacementManager::GetSingleton()->OnEnter(actor, distance)) {
                m_isNPCMode = true;
                m_isActive = true;
                m_distance = distance;
                m_centerPoint = npcPos;

                // Initialize smoother for position
                RE::NiTransform centerTransform;
                centerTransform.translate = m_centerPoint;
                centerTransform.rotate = RE::NiMatrix3();  // Identity
                centerTransform.scale = 1.0f;
                m_smoother.SetCurrent(centerTransform);

                // Show the ray
                UpdateRayVisualization();

                spdlog::info("RemoteGrabController: OnEnter in NPC mode for {:08X}", actor->GetFormID());
                return;
            }
        }
    }

    // Standard object mode
    m_isNPCMode = false;

    // Build our object list with initial transforms
    m_objects.clear();
    m_objects.reserve(updatedSelections.size());

    for (const auto& sel : updatedSelections) {
        if (!sel.ref || !sel.ref->Get3D()) {
            continue;
        }

        // Skip NPCs in multi-selection (only regular objects)
        if (RemoteNPCPlacementManager::IsNPC(sel.ref)) {
            spdlog::trace("RemoteGrabController::OnEnter: Skipping NPC {:08X} in multi-selection", sel.formId);
            continue;
        }

        RemoteGrabObject obj;
        obj.ref = sel.ref;
        obj.formId = sel.formId;
        obj.initialTransform = sel.ref->Get3D()->world;
        // Capture original Euler angles directly from game data (NOT converted from matrix)
        // This allows lossless finalization: finalAngles = initial + deltaZ
        obj.initialEulerAngles = sel.ref->GetAngle();
        // offsetFromCenter will be calculated after we know the center
        m_objects.push_back(obj);
    }

    if (m_objects.empty()) {
        spdlog::warn("RemoteGrabController::OnEnter: No valid 3D objects in selection");
        return;
    }

    // Disable collisions on grabbed objects to prevent physics interference during movement
    // Exception: If player is standing on an object, its collision stays enabled
    DisableCollisionsOnEnter();

    // Calculate the center point (z = min, x/y = average)
    m_centerPoint = CalculateSelectionCenter(m_objects);

    // Calculate and store each object's offset from the center
    for (auto& obj : m_objects) {
        obj.offsetFromCenter = {
            obj.initialTransform.translate.x - m_centerPoint.x,
            obj.initialTransform.translate.y - m_centerPoint.y,
            obj.initialTransform.translate.z - m_centerPoint.z
        };
        // Note: We use initialTransform.rotate directly (no Euler angle extraction)
        // to avoid lossy Matrix→Euler→Matrix conversion that causes rotation snapping
    }

    // Calculate initial distance from hand to center
    RE::NiPoint3 handPos = GetHandPosition();
    RE::NiPoint3 diff = {
        m_centerPoint.x - handPos.x,
        m_centerPoint.y - handPos.y,
        m_centerPoint.z - handPos.z
    };
    m_distance = std::sqrt(diff.x * diff.x + diff.y * diff.y + diff.z * diff.z);

    // Enforce minimum distance
    if (m_distance < kMinDistance) {
        m_distance = kMinDistance;
    }

    // Reset rotation
    m_zRotation = 0.0f;
    m_baseRotation = RE::NiMatrix3();  // Identity

    // Snap objects to current laser pointer position
    RE::NiPoint3 targetCenter = CalculateTargetPosition();

    // Calculate the delta from old center to new center
    RE::NiPoint3 delta = {
        targetCenter.x - m_centerPoint.x,
        targetCenter.y - m_centerPoint.y,
        targetCenter.z - m_centerPoint.z
    };

    // Move all objects by this delta (snapping to laser position)
    for (auto& obj : m_objects) {
        if (!obj.ref) continue;

        RE::NiTransform newTransform = obj.initialTransform;
        newTransform.translate.x += delta.x;
        newTransform.translate.y += delta.y;
        newTransform.translate.z += delta.z;

        ApplyTransformToObject(obj.ref, newTransform);
    }

    // Update stored center point
    m_centerPoint = targetCenter;

    // Initialize smoother with current center
    RE::NiTransform centerTransform;
    centerTransform.translate = m_centerPoint;
    centerTransform.rotate = m_baseRotation;
    centerTransform.scale = 1.0f;
    m_smoother.SetCurrent(centerTransform);

    // Reset ground snap toggle to OFF for each new grab
    // User must press B to enable ground snapping; it doesn't persist between grabs
    m_groundSnapEnabled = false;

    m_isActive = true;

    // Show the ray
    UpdateRayVisualization();

    spdlog::info("RemoteGrabController: OnEnter with {} objects, distance={:.1f}",
        m_objects.size(), m_distance);
}

void RemoteGrabController::OnExit()
{
    if (!m_isActive) {
        return;
    }

    spdlog::info("RemoteGrabController: OnExit (NPC mode: {})", m_isNPCMode);

    // Hide the ray
    RaycastRenderer::Hide();

    if (m_isNPCMode) {
        // NPC mode - delegate exit to NPC placement manager
        // No undo recording or position finalization for NPCs
        RemoteNPCPlacementManager::GetSingleton()->OnExit();
    } else {
        // Standard object mode
        // Restore collisions that were disabled during the grab
        RestoreCollisionsOnExit();

        // Record actions for undo
        RecordActions();

        // Finalize positions (sync Havok, etc.)
        FinalizePositions();
    }

    // Clear state
    m_isActive = false;
    m_isNPCMode = false;
    m_objects.clear();
    m_thumbstickX = 0.0f;
    m_thumbstickY = 0.0f;

    // Reset acceleration state
    m_yHoldDuration = 0.0f;
    m_lastYDirection = 0.0f;
    m_currentSpeedMultiplier = 1.0f;

    // Reset ground snap toggle
    m_groundSnapEnabled = false;
}

void RemoteGrabController::OnFrameUpdate(float deltaTime)
{
    if (!m_isActive) {
        return;
    }

    // NPC mode has simpler logic - no rotation, no multi-object handling
    if (m_isNPCMode) {
        auto* npcManager = RemoteNPCPlacementManager::GetSingleton();
        if (!npcManager->IsActive()) {
            spdlog::warn("RemoteGrabController: NPC manager became inactive, exiting");
            OnExit();
            return;
        }

        // Only use Y-axis for distance (no rotation for NPCs)
        float absY = std::abs(m_thumbstickY);
        float stickY = 0.0f;

        if (absY > kThumbstickDeadzone) {
            float sign = (m_thumbstickY > 0.0f) ? 1.0f : -1.0f;
            stickY = sign * (absY - kThumbstickDeadzone) / (1.0f - kThumbstickDeadzone);
        }

        // Time-based acceleration for Y-axis movement (NPC mode)
        float targetMultiplier = 1.0f;
        float currentDirection = 0.0f;

        if (std::abs(stickY) > 0.01f) {
            currentDirection = (stickY > 0.0f) ? 1.0f : -1.0f;

            if (currentDirection == m_lastYDirection) {
                m_yHoldDuration += deltaTime;
            } else {
                m_yHoldDuration = deltaTime;
            }

            // Fast mode activates when: held for threshold OR object is far away
            bool shouldUseFastMode = (m_yHoldDuration >= kFastModeThreshold) ||
                                      (m_distance > kFarDistanceThreshold);

            if (shouldUseFastMode) {
                bool isApproaching = (stickY < 0.0f);
                bool isTooClose = (m_distance <= kSlowdownDistance);

                if (isApproaching && isTooClose) {
                    targetMultiplier = 1.0f;
                } else {
                    targetMultiplier = kFastMoveMultiplier;
                }
            }
        } else {
            m_yHoldDuration = 0.0f;
            currentDirection = 0.0f;
            targetMultiplier = 1.0f;
        }

        m_lastYDirection = currentDirection;

        // Smooth interpolation of speed multiplier
        if (m_currentSpeedMultiplier != targetMultiplier) {
            float transitionSpeed = 1.0f / kSpeedTransitionTime;
            if (m_currentSpeedMultiplier < targetMultiplier) {
                m_currentSpeedMultiplier += transitionSpeed * deltaTime;
                if (m_currentSpeedMultiplier > targetMultiplier) {
                    m_currentSpeedMultiplier = targetMultiplier;
                }
            } else {
                m_currentSpeedMultiplier -= transitionSpeed * deltaTime;
                if (m_currentSpeedMultiplier < targetMultiplier) {
                    m_currentSpeedMultiplier = targetMultiplier;
                }
            }
        }

        // Update distance with accelerated speed
        m_distance += stickY * kMoveSpeed * m_currentSpeedMultiplier * deltaTime;
        if (m_distance < kMinDistance) {
            m_distance = kMinDistance;
        }

        // Calculate target position
        RE::NiPoint3 targetCenter = CalculateTargetPosition();

        // Set up target transform for smoother (no rotation)
        RE::NiTransform target;
        target.translate = targetCenter;
        target.rotate = RE::NiMatrix3();  // Identity - no rotation
        target.scale = 1.0f;

        // Smooth toward target
        m_smoother.SetTarget(target);
        m_smoother.Update(deltaTime);

        // Get smoothed position
        RE::NiTransform smoothed = m_smoother.GetCurrent();

        // Update NPC position via the manager
        npcManager->UpdatePosition(smoothed.translate);

        // Store current center for ray visualization
        m_centerPoint = smoothed.translate;

        // Update ray visualization
        UpdateRayVisualization();
        return;
    }

    // Standard object mode
    // Validate objects still exist
    bool anyInvalid = false;
    for (const auto& obj : m_objects) {
        if (!obj.ref || !obj.ref->Get3D()) {
            anyInvalid = true;
            break;
        }
    }
    if (anyInvalid || m_objects.empty()) {
        spdlog::warn("RemoteGrabController: Objects became invalid, exiting");
        OnExit();
        return;
    }

    // Apply deadzone with axis isolation to prevent accidental dual-axis activation
    // Only the dominant axis (X or Y) is active; the other is zeroed
    float absX = std::abs(m_thumbstickX);
    float absY = std::abs(m_thumbstickY);

    float stickX = 0.0f;
    float stickY = 0.0f;

    // Determine which axis is dominant and apply it exclusively
    if (absX > kThumbstickDeadzone || absY > kThumbstickDeadzone) {
        if (absX > absY) {
            // X-axis (rotation) is dominant - remap [deadzone, 1.0] to [0.0, 1.0]
            float sign = (m_thumbstickX > 0.0f) ? 1.0f : -1.0f;
            stickX = sign * (absX - kThumbstickDeadzone) / (1.0f - kThumbstickDeadzone);
        } else {
            // Y-axis (distance) is dominant - remap [deadzone, 1.0] to [0.0, 1.0]
            float sign = (m_thumbstickY > 0.0f) ? 1.0f : -1.0f;
            stickY = sign * (absY - kThumbstickDeadzone) / (1.0f - kThumbstickDeadzone);
        }
    }

    // Time-based acceleration for Y-axis movement
    // Track hold duration and determine target speed multiplier
    float targetMultiplier = 1.0f;
    float currentDirection = 0.0f;

    if (std::abs(stickY) > 0.01f) {
        currentDirection = (stickY > 0.0f) ? 1.0f : -1.0f;

        // Check if direction changed or same direction
        if (currentDirection == m_lastYDirection && std::abs(stickY) > 0.92f) {
            // Same direction - accumulate hold duration
            m_yHoldDuration += deltaTime;
        } else {
            // Direction changed - reset hold duration
            m_yHoldDuration = deltaTime;
        }

        // Determine target speed multiplier
        // Fast mode activates when: held for threshold OR object is far away
        bool shouldUseFastMode = (m_yHoldDuration >= kFastModeThreshold) ||
                                  (m_distance > kFarDistanceThreshold);

        if (shouldUseFastMode) {
            // Fast mode conditions:
            // - NOT approaching player while close (within slowdown distance)
            bool isApproaching = (stickY < 0.0f);  // Negative Y = toward player
            bool isTooClose = (m_distance <= kSlowdownDistance);

            if (isApproaching && isTooClose) {
                // Moving toward player and close - force slow mode
                targetMultiplier = 1.0f;
            } else {
                // Normal fast mode
                targetMultiplier = kFastMoveMultiplier;
            }
        }
    } else {
        // Input released - reset to normal speed immediately
        m_yHoldDuration = 0.0f;
        currentDirection = 0.0f;
        targetMultiplier = 1.0f;
    }

    m_lastYDirection = currentDirection;

    // Smooth interpolation of speed multiplier
    if (m_currentSpeedMultiplier != targetMultiplier) {
        float transitionSpeed = 1.0f / kSpeedTransitionTime;
        if (m_currentSpeedMultiplier < targetMultiplier) {
            m_currentSpeedMultiplier += transitionSpeed * deltaTime;
            if (m_currentSpeedMultiplier > targetMultiplier) {
                m_currentSpeedMultiplier = targetMultiplier;
            }
        } else {
            m_currentSpeedMultiplier -= transitionSpeed * deltaTime;
            if (m_currentSpeedMultiplier < targetMultiplier) {
                m_currentSpeedMultiplier = targetMultiplier;
            }
        }
    }

    // Update distance with accelerated speed
    m_distance += stickY * kMoveSpeed * m_currentSpeedMultiplier * deltaTime;

    // Enforce minimum distance
    if (m_distance < kMinDistance) {
        m_distance = kMinDistance;
    }

    // Update Z rotation based on thumbstick X
    m_zRotation += stickX * kRotateSpeed * deltaTime;

    // Calculate target center position (at end of ray)
    // Note: Ground snap is applied per-object in UpdateAllObjects, not to the center
    RE::NiPoint3 targetCenter = CalculateTargetPosition();

    // Calculate target rotation (Z rotation from thumbstick)
    RE::NiMatrix3 targetRotation = RotationAroundZ(m_zRotation);

    // Set up target transform for smoother
    RE::NiTransform target;
    target.translate = targetCenter;
    target.rotate = targetRotation;
    target.scale = 1.0f;

    // Smooth toward target
    m_smoother.SetTarget(target);
    m_smoother.Update(deltaTime);

    // Get smoothed values
    RE::NiTransform smoothed = m_smoother.GetCurrent();

    // Update all objects
    UpdateAllObjects(smoothed.translate, smoothed.rotate);

    // Store current center for ray visualization
    m_centerPoint = smoothed.translate;

    // Update ray visualization
    UpdateRayVisualization();
}

RE::NiPoint3 RemoteGrabController::GetHandPosition() const
{
    RE::NiAVObject* hand = VRNodes::GetRightHand();
    if (hand) {
        return hand->world.translate;
    }
    return RE::NiPoint3{0, 0, 0};
}

RE::NiPoint3 RemoteGrabController::GetHandForward() const
{
    RE::NiAVObject* hand = VRNodes::GetRightHand();
    if (hand) {
        // The hand's forward direction is the Y axis of the rotation matrix
        const RE::NiMatrix3& rot = hand->world.rotate;
        return RE::NiPoint3{
            rot.entry[0][1],
            rot.entry[1][1],
            rot.entry[2][1]
        };
    }
    return RE::NiPoint3{0, 1, 0};
}

RE::NiPoint3 RemoteGrabController::CalculateSelectionCenter(const std::vector<RemoteGrabObject>& objects) const
{
    if (objects.empty()) {
        return RE::NiPoint3{0, 0, 0};
    }

    float sumX = 0.0f;
    float sumY = 0.0f;
    float minZ = (std::numeric_limits<float>::max)();  // Parens to avoid Windows max macro

    for (const auto& obj : objects) {
        const RE::NiPoint3& pos = obj.initialTransform.translate;
        sumX += pos.x;
        sumY += pos.y;
        if (pos.z < minZ) {
            minZ = pos.z;
        }
    }

    float count = static_cast<float>(objects.size());
    return RE::NiPoint3{
        sumX / count,  // Average X
        sumY / count,  // Average Y
        minZ           // Minimum Z (floor level)
    };
}

RE::NiPoint3 RemoteGrabController::CalculateTargetPosition() const
{
    RE::NiPoint3 handPos = GetHandPosition();
    RE::NiPoint3 forward = GetHandForward();

    // Normalize forward vector
    float len = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
    if (len > 0.001f) {
        forward.x /= len;
        forward.y /= len;
        forward.z /= len;
    }

    // Position = hand + forward * distance
    return RE::NiPoint3{
        handPos.x + forward.x * m_distance,
        handPos.y + forward.y * m_distance,
        handPos.z + forward.z * m_distance
    };
}

void RemoteGrabController::ApplyTransformToObject(RE::TESObjectREFR* ref, const RE::NiTransform& transform)
{
    if (!ref) {
        return;
    }

    // Use the shared positioning utility
    PositioningUtil::ApplyTransformDuringGrab(ref, transform, true);
}

void RemoteGrabController::UpdateAllObjects(const RE::NiPoint3& centerPos, const RE::NiMatrix3& rotation)
{
    // Extract the smoothed Z angle from the rotation matrix
    // This ensures both orbital position and object rotation use the SAME smoothed value
    float smoothedAngle = ExtractZRotation(rotation);

    for (auto& obj : m_objects) {
        if (!obj.ref || !obj.ref->Get3D()) {
            continue;
        }

        RE::NiTransform newTransform;
        newTransform.scale = obj.initialTransform.scale;

        // Scene graph style rotation: the entire group rotates as one unit
        // Each object both orbits around the center AND rotates its orientation

        // Rotate the offset around Z axis (orbital motion around center)
        // Uses smoothedAngle to stay in sync with object rotation
        RE::NiPoint3 rotatedOffset = RotatePointAroundZ(
            RE::NiPoint3{obj.offsetFromCenter.x, obj.offsetFromCenter.y, 0},
            RE::NiPoint3{0, 0, 0},
            smoothedAngle
        );
        rotatedOffset.z = obj.offsetFromCenter.z;

        // Calculate "floating" position = center + rotated offset
        RE::NiPoint3 floatingPos = {
            centerPos.x + rotatedOffset.x,
            centerPos.y + rotatedOffset.y,
            centerPos.z + rotatedOffset.z
        };

        // Calculate the lossless Euler angles for game data update
        // This is the key fix: we MUST update game rotation data, not just the 3D node
        // The 3D node's world.rotate is a computed property that gets overwritten by
        // Update3DPosition(), so we need the angle in game data for it to persist.
        // Note: We use NEGATIVE smoothedAngle to match the matrix rotation direction
        RE::NiPoint3 eulerAngles = {
            obj.initialEulerAngles.x,                    // Pitch unchanged
            obj.initialEulerAngles.y,                    // Roll unchanged
            obj.initialEulerAngles.z - smoothedAngle     // Yaw -= Z rotation delta (negated for correct direction)
        };

        // Ground snap mode: snap EACH object individually to the ground below it
        if (m_groundSnapEnabled) {
            RE::NiPoint3 groundPos;
            RE::NiPoint3 surfaceNormal;

            // Cast ray down from THIS object's floating position
            if (CalculateGroundSnap(floatingPos, groundPos, surfaceNormal)) {
                // Ground found - snap this object to its own ground point
                newTransform.translate = groundPos;

                // LOSSLESS EULER PATH: Compute Euler angles directly from surface normal
                // - Pitch and roll come from the surface normal (how tilted the ground is)
                // - Yaw is preserved from original + delta (no Matrix→Euler conversion!)
                float preservedYaw = obj.initialEulerAngles.z - smoothedAngle;
                eulerAngles = PositioningUtil::SurfaceNormalToEuler(surfaceNormal, preservedYaw);

                // Build rotation matrix from these Euler angles for visual updates
                newTransform.rotate = EulerToMatrix(eulerAngles);
            } else {
                // No ground found for this object - use floating position with normal rotation
                newTransform.translate = floatingPos;
                RE::NiMatrix3 deltaRotation = RotationAroundZ(-smoothedAngle);
                newTransform.rotate = PositioningUtil::MultiplyMatrices(deltaRotation, obj.initialTransform.rotate);
            }
        } else {
            // Normal mode: use floating position
            newTransform.translate = floatingPos;
            // Apply Z rotation via matrix multiplication to preserve original orientation exactly
            // This avoids lossy Matrix→Euler→Matrix round-trip that causes rotation snapping
            // R_new = R_z(-angle) * R_original
            // Note: Use NEGATIVE angle to rotate objects in the intuitive direction
            RE::NiMatrix3 deltaRotation = RotationAroundZ(-smoothedAngle);
            newTransform.rotate = PositioningUtil::MultiplyMatrices(deltaRotation, obj.initialTransform.rotate);
        }

        ApplyTransformToObject(obj.ref, newTransform);

        // Update game's angle data so rotation persists through Update3DPosition()
        // This is lossless for normal mode (initial + delta), only lossy for ground snap
        PositioningUtil::SetAngleNative(obj.ref, eulerAngles);
    }
}

void RemoteGrabController::UpdateRayVisualization()
{
    if (!m_isActive) {
        RaycastRenderer::Hide();
        return;
    }

    RE::NiPoint3 handPos = GetHandPosition();

    RaycastRenderer::LineParams line;
    line.start = handPos;
    line.end = m_centerPoint;

    if (RaycastRenderer::IsVisible()) {
        RaycastRenderer::Update(line, RaycastRenderer::BeamType::Default);
    } else {
        RaycastRenderer::Show(line, RaycastRenderer::BeamType::Default);
    }
}

void RemoteGrabController::RecordActions()
{
    // Build a list of all transforms that had meaningful movement
    std::vector<Actions::SingleTransform> transforms;
    transforms.reserve(m_objects.size());

    // Use our computed transform, not the engine's reconstruction from Get3D()->world
    // This ensures undo/redo uses the exact same rotation we intended
    RE::NiTransform smoothed = m_smoother.GetCurrent();
    float smoothedAngle = ExtractZRotation(smoothed.rotate);

    for (const auto& obj : m_objects) {
        if (!obj.ref || !obj.ref->Get3D()) {
            continue;
        }

        // Compute final transform the same way UpdateAllObjects does
        RE::NiTransform finalTransform;
        finalTransform.scale = obj.initialTransform.scale;

        RE::NiPoint3 rotatedOffset = RotatePointAroundZ(
            RE::NiPoint3{obj.offsetFromCenter.x, obj.offsetFromCenter.y, 0},
            RE::NiPoint3{0, 0, 0},
            smoothedAngle
        );
        rotatedOffset.z = obj.offsetFromCenter.z;

        finalTransform.translate = {
            smoothed.translate.x + rotatedOffset.x,
            smoothed.translate.y + rotatedOffset.y,
            smoothed.translate.z + rotatedOffset.z
        };

        // Apply Z rotation via matrix multiplication to preserve original orientation exactly
        // R_new = R_z(-angle) * R_original (negated for correct rotation direction)
        RE::NiMatrix3 deltaRotation = RotationAroundZ(-smoothedAngle);
        finalTransform.rotate = PositioningUtil::MultiplyMatrices(deltaRotation, obj.initialTransform.rotate);

        // Check if there was meaningful movement
        RE::NiPoint3 posDiff = {
            finalTransform.translate.x - obj.initialTransform.translate.x,
            finalTransform.translate.y - obj.initialTransform.translate.y,
            finalTransform.translate.z - obj.initialTransform.translate.z
        };
        float distSq = posDiff.x * posDiff.x + posDiff.y * posDiff.y + posDiff.z * posDiff.z;

        // Only include if movement was significant (> 1 unit)
        if (distSq >= 1.0f) {
            Actions::SingleTransform st;
            st.formId = obj.formId;
            st.initialTransform = obj.initialTransform;
            st.changedTransform = finalTransform;

            // Euler angles for lossless undo/redo (avoids lossy Matrix→Euler conversion)
            // Note: We use NEGATIVE smoothedAngle to match the matrix rotation direction
            st.initialEulerAngles = obj.initialEulerAngles;
            st.changedEulerAngles = {
                obj.initialEulerAngles.x,                    // Pitch unchanged
                obj.initialEulerAngles.y,                    // Roll unchanged
                obj.initialEulerAngles.z - smoothedAngle     // Yaw -= Z rotation delta (negated for correct direction)
            };

            transforms.push_back(st);
        }
    }

    if (transforms.empty()) {
        spdlog::trace("RemoteGrabController: No significant movement, skipping action record");
        return;
    }

    // Record action for undo
    auto* history = Actions::ActionHistoryRepository::GetSingleton();

    if (transforms.size() == 1) {
        // Single object - use single transform action
        const auto& t = transforms[0];
        history->AddTransform(t.formId, t.initialTransform, t.changedTransform,
                              t.initialEulerAngles, t.changedEulerAngles);
        spdlog::info("RemoteGrabController: Recorded transform action for {:08X}", t.formId);
    } else {
        // Multiple objects - use multi-transform action
        history->AddMultiTransform(std::move(transforms));
        spdlog::info("RemoteGrabController: Recorded multi-transform action for {} objects", transforms.size());
    }
}

void RemoteGrabController::FinalizePositions()
{
    // Use the current smoothed transform - DON'T read from Get3D()->world!
    // Reading from the 3D node gives us the engine's matrix reconstruction from
    // stored Euler angles, which can drift from our intended rotation due to
    // matrix↔euler conversion differences.
    RE::NiTransform smoothed = m_smoother.GetCurrent();
    float smoothedAngle = ExtractZRotation(smoothed.rotate);

    auto* deferredManager = DeferredCollisionUpdateManager::GetSingleton();

    for (const auto& obj : m_objects) {
        if (!obj.ref || !obj.ref->Get3D()) {
            continue;
        }

        // Compute final position the same way UpdateAllObjects does
        // Rotate the offset around Z axis (orbital motion around center)
        RE::NiPoint3 rotatedOffset = RotatePointAroundZ(
            RE::NiPoint3{obj.offsetFromCenter.x, obj.offsetFromCenter.y, 0},
            RE::NiPoint3{0, 0, 0},
            smoothedAngle
        );
        rotatedOffset.z = obj.offsetFromCenter.z;

        // New position = center + rotated offset
        RE::NiPoint3 finalPosition = {
            smoothed.translate.x + rotatedOffset.x,
            smoothed.translate.y + rotatedOffset.y,
            smoothed.translate.z + rotatedOffset.z
        };

        // LOSSLESS ROTATION: Use original Euler angles - Z delta (negated)
        // This avoids the lossy Matrix→Euler conversion entirely!
        // We captured initialEulerAngles directly from game data in OnEnter(),
        // so subtracting the Z delta gives us exact final angles without any conversion.
        // Note: We use NEGATIVE smoothedAngle to match the matrix rotation direction
        RE::NiPoint3 finalAngles = {
            obj.initialEulerAngles.x,                    // Pitch unchanged
            obj.initialEulerAngles.y,                    // Roll unchanged
            obj.initialEulerAngles.z - smoothedAngle     // Yaw -= Z rotation delta (negated for correct direction)
        };

        // Sync game data with final position and angles
        obj.ref->SetPosition(finalPosition);
        obj.ref->SetAngle(finalAngles);
        obj.ref->Update3DPosition(true);

        spdlog::info("RemoteGrabController: Finalized {:08X} with lossless Euler (deltaZ={:.3f})",
            obj.formId, smoothedAngle);

        // Build finalTransform for deferred manager (it stores transform for later use)
        RE::NiTransform finalTransform;
        finalTransform.translate = finalPosition;
        finalTransform.rotate = PositioningUtil::MultiplyMatrices(
            RotationAroundZ(-smoothedAngle), obj.initialTransform.rotate);
        finalTransform.scale = obj.initialTransform.scale;

        // Check if player is standing on this object - if so, defer the collision update
        // to prevent the player from falling through during Disable/Enable
        if (deferredManager->RegisterForDeferredUpdate(obj.ref, finalTransform)) {
            // Object registered for deferred update - skip immediate Disable/Enable
            spdlog::info("RemoteGrabController: Deferring collision update for {:08X} (player standing on it)",
                obj.formId);
        } else {
            // Player is not on this object - safe to update immediately
            // Disable/Enable cycle forces Havok to rebuild collision at new position
            obj.ref->Disable();
            obj.ref->Enable(false);  // false = don't reset inventory

            // Schedule delayed highlight refresh after disable/enable destroys the 3D scene graph
            // The delay (2.0s) allows the engine to fully reconstruct the 3D representation
            Selection::DelayedHighlightRefreshManager::GetSingleton()->ScheduleRefresh(obj.ref);
        }
    }
}

void RemoteGrabController::DisableCollisionsOnEnter()
{
    auto* deferredManager = DeferredCollisionUpdateManager::GetSingleton();

    for (auto& obj : m_objects) {
        if (!obj.ref || !obj.ref->Get3D()) {
            continue;
        }

        // Check if player is standing on this object - if so, keep collision enabled
        // This prevents the player from falling through objects they're standing on
        if (deferredManager->IsPlayerStandingOn(obj.ref)) {
            spdlog::info("RemoteGrabController: Keeping collision enabled for {:08X} (player is standing on it)",
                obj.formId);
            obj.collisionDisabled = false;
            continue;
        }

        // Player is not on this object - safe to disable collision during the grab
        if (PositioningUtil::DisableCollision(obj.ref, obj.collisionState)) {
            obj.collisionDisabled = true;
            spdlog::info("RemoteGrabController: Disabled collision for {:08X} on grab enter",
                obj.formId);
        } else {
            obj.collisionDisabled = false;
        }
    }
}

void RemoteGrabController::RestoreCollisionsOnExit()
{
    for (auto& obj : m_objects) {
        if (!obj.ref || !obj.collisionDisabled) {
            continue;
        }

        // Restore collision to its original state
        PositioningUtil::RestoreCollision(obj.ref, obj.collisionState);
        spdlog::info("RemoteGrabController: Restored collision for {:08X} on grab exit",
            obj.formId);

        obj.collisionDisabled = false;
    }
}

bool RemoteGrabController::CalculateGroundSnap(const RE::NiPoint3& targetPos, RE::NiPoint3& outPosition, RE::NiPoint3& outNormal) const
{
    // Cast ray straight down from target position
    const RE::NiPoint3 downDirection = {0.0f, 0.0f, -1.0f};
    RaycastResult result = Raycast::CastRay(targetPos, downDirection, kGroundRayMaxDistance);

    if (!result.hit) {
        spdlog::trace("RemoteGrabController: Ground snap raycast found no ground within {} units", kGroundRayMaxDistance);
        return false;
    }

    // Set output position to the hit point on the ground
    outPosition = result.hitPoint;

    // Return the surface normal for lossless Euler computation
    // Normalize in case the raycast returns an unnormalized normal
    float len = std::sqrt(result.hitNormal.x * result.hitNormal.x +
                          result.hitNormal.y * result.hitNormal.y +
                          result.hitNormal.z * result.hitNormal.z);
    if (len > 0.001f) {
        outNormal = {
            result.hitNormal.x / len,
            result.hitNormal.y / len,
            result.hitNormal.z / len
        };
    } else {
        // Default to world up if normal is invalid
        outNormal = {0.0f, 0.0f, 1.0f};
    }

    return true;
}

} // namespace Grab
