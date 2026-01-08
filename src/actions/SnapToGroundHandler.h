#pragma once

#include "Action.h"
#include "ActionHistoryRepository.h"
#include "../selection/SelectionState.h"
#include "../selection/DelayedHighlightRefreshManager.h"
#include "../util/Raycast.h"
#include "../util/PositioningUtil.h"
#include "../log.h"
#include <vector>
#include <cmath>

namespace Actions {

// SnapToGroundHandler: Snaps selected objects to the ground below them
// Casts ray downward and places object at hit point
class SnapToGroundHandler
{
public:
    static SnapToGroundHandler* GetSingleton()
    {
        static SnapToGroundHandler instance;
        return &instance;
    }

    // Snap all currently selected objects to ground
    // Returns true if any objects were snapped
    bool SnapSelection()
    {
        auto* selectionState = Selection::SelectionState::GetSingleton();
        auto selection = selectionState->GetSelection();

        if (selection.empty()) {
            spdlog::info("SnapToGroundHandler: No objects selected to snap");
            return false;
        }

        std::vector<SingleTransform> transforms;
        transforms.reserve(selection.size());

        constexpr float kMaxRayDistance = 500.0f;
        const RE::NiPoint3 downDirection = {0.0f, 0.0f, -1.0f};

        for (const auto& info : selection) {
            if (!info.ref || !info.ref->Get3D()) continue;

            RE::NiTransform initialTransform = info.ref->Get3D()->world;
            RE::NiPoint3 initialEuler = info.ref->GetAngle();  // Capture from game data
            RE::NiPoint3 objectPos = initialTransform.translate;

            // Cast ray downward from object position
            RaycastResult result = Raycast::CastRay(objectPos, downDirection, kMaxRayDistance);

            if (!result.hit) {
                spdlog::debug("SnapToGroundHandler: No ground found within {} units for {:08X}",
                    kMaxRayDistance, info.formId);
                continue;
            }

            // Create new transform at hit point
            RE::NiTransform newTransform = initialTransform;
            newTransform.translate = result.hitPoint;

            // LOSSLESS EULER PATH: Compute Euler angles directly from surface normal
            // - Pitch and roll come from the surface normal (how tilted the ground is)
            // - Yaw is PRESERVED from the object's original rotation (no Matrix→Euler conversion!)
            // This eliminates the conversion loss that caused rotation snapping/flipping.
            RE::NiPoint3 surfaceNormal = NormalizeVector(result.hitNormal);
            RE::NiPoint3 changedEuler = PositioningUtil::SurfaceNormalToEuler(surfaceNormal, initialEuler.z);

            // Build rotation matrix from Euler angles for the transform
            newTransform.rotate = EulerToMatrix(changedEuler);

            // Apply the transform
            ApplyTransform(info.ref, newTransform, changedEuler);

            // Record for undo (with Euler angles for lossless undo/redo)
            SingleTransform st;
            st.formId = info.formId;
            st.initialTransform = initialTransform;
            st.changedTransform = newTransform;
            st.initialEulerAngles = initialEuler;
            st.changedEulerAngles = changedEuler;
            transforms.push_back(st);

            spdlog::info("SnapToGroundHandler: Snapped {:08X} to ground at ({:.1f}, {:.1f}, {:.1f})",
                info.formId, result.hitPoint.x, result.hitPoint.y, result.hitPoint.z);
        }

        if (transforms.empty()) {
            spdlog::info("SnapToGroundHandler: No objects could be snapped");
            return false;
        }

        // Record action for undo
        auto* history = ActionHistoryRepository::GetSingleton();

        if (transforms.size() == 1) {
            // Single object - use single transform action
            const auto& t = transforms[0];
            history->AddTransform(t.formId, t.initialTransform, t.changedTransform,
                                  t.initialEulerAngles, t.changedEulerAngles);
            spdlog::info("SnapToGroundHandler: Snapped {:08X} to ground", t.formId);
        } else {
            // Multiple objects - use multi-transform action
            history->AddMultiTransform(std::move(transforms));
            spdlog::info("SnapToGroundHandler: Snapped {} objects to ground", transforms.size());
        }

        // Schedule delayed highlight refresh after disable/enable destroys the 3D scene graph
        // The delay (2.0s) allows the engine to fully reconstruct the 3D representation
        for (const auto& info : selection) {
            Selection::DelayedHighlightRefreshManager::GetSingleton()->ScheduleRefresh(info.ref);
        }
        return true;
    }

private:
    SnapToGroundHandler() = default;
    ~SnapToGroundHandler() = default;
    SnapToGroundHandler(const SnapToGroundHandler&) = delete;
    SnapToGroundHandler& operator=(const SnapToGroundHandler&) = delete;

    // Normalize a vector (return world up if zero)
    RE::NiPoint3 NormalizeVector(const RE::NiPoint3& v)
    {
        float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (len > 0.001f) {
            return {v.x / len, v.y / len, v.z / len};
        }
        return {0.0f, 0.0f, 1.0f};  // Default to world up
    }

    // Build rotation matrix from Euler angles (Skyrim's ZYX order)
    RE::NiMatrix3 EulerToMatrix(const RE::NiPoint3& angles)
    {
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

    // Apply transform to object using the pre-computed Euler angles (lossless)
    void ApplyTransform(RE::TESObjectREFR* ref, const RE::NiTransform& transform, const RE::NiPoint3& eulerAngles)
    {
        if (!ref) return;

        // Use CommonLib SetPosition/SetAngle which properly persist to game data
        // We pass the Euler angles directly (no Matrix→Euler conversion!)
        ref->SetPosition(transform.translate);
        ref->SetAngle(eulerAngles);

        // Sync the 3D scene node
        ref->Update3DPosition(true);

        // Disable/Enable cycle to finalize collision
        ref->Disable();
        ref->Enable(false);
    }
};

} // namespace Actions
