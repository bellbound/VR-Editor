#include "UndoRedoController.h"
#include "ActionHistoryRepository.h"
#include "../FrameCallbackDispatcher.h"
#include "../grab/RemoteNPCPlacementManager.h"
#include "../selection/SelectionState.h"
#include "../util/ActionLogger.h"
#include "../util/NotificationManager.h"
#include "../util/PositioningUtil.h"
#include "../util/RotationMath.h"
#include "../persistence/ChangedObjectRegistry.h"
#include "../log.h"
#include <RE/B/BSExtraData.h>
#include <RE/E/ExtraRadius.h>
#include <cmath>
#include <optional>

namespace Actions {

UndoRedoController* UndoRedoController::GetSingleton()
{
    static UndoRedoController instance;
    return &instance;
}

void UndoRedoController::Initialize()
{
    if (m_initialized) {
        spdlog::warn("UndoRedoController already initialized");
        return;
    }

    // Register for frame callbacks (only in edit mode)
    FrameCallbackDispatcher::GetSingleton()->Register(this, true);

    // Register for A and B button presses on right controller
    // A = k_EButton_A (7), B = k_EButton_ApplicationMenu (1) on most VR controllers
    uint64_t buttonMask = vr::ButtonMaskFromId(vr::k_EButton_A) |
                          vr::ButtonMaskFromId(vr::k_EButton_ApplicationMenu);

    m_buttonCallbackId = EditModeInputManager::GetSingleton()->AddVrButtonCallback(
        buttonMask,
        [this](bool isLeft, bool isReleased, vr::EVRButtonId buttonId) {
            return this->OnButtonPressed(isLeft, isReleased, buttonId);
        }
    );

    m_initialized = true;
    spdlog::info("UndoRedoController initialized");
}

void UndoRedoController::Shutdown()
{
    if (!m_initialized) {
        return;
    }

    // Unregister from frame callbacks
    FrameCallbackDispatcher::GetSingleton()->Unregister(this);

    // Unregister input callback
    if (m_buttonCallbackId != EditModeInputManager::InvalidCallbackId) {
        EditModeInputManager::GetSingleton()->RemoveVrButtonCallback(m_buttonCallbackId);
        m_buttonCallbackId = EditModeInputManager::InvalidCallbackId;
    }

    m_initialized = false;
    spdlog::info("UndoRedoController shutdown");
}

void UndoRedoController::OnFrameUpdate(float /*deltaTime*/)
{
    // Currently no per-frame work needed
    // Double-tap detection is handled in button callbacks
}

bool UndoRedoController::OnButtonPressed(bool isLeft, bool isReleased, vr::EVRButtonId buttonId)
{
    // Only respond to right controller
    if (isLeft) {
        return false;
    }

    // Only detect on button release (tap completed)
    if (!isReleased) {
        return false;
    }

    // Check for double-tap
    if (buttonId == vr::k_EButton_A) {
        OnButtonTap(buttonId);
        if (CheckDoubleTap(buttonId)) {
            PerformUndo();
            return true;  // Consume input
        }
    } else if (buttonId == vr::k_EButton_ApplicationMenu) {
        OnButtonTap(buttonId);
        if (CheckDoubleTap(buttonId)) {
            PerformRedo();
            return true;  // Consume input
        }
    }

    return false;  // Don't consume single taps
}

void UndoRedoController::OnButtonTap(vr::EVRButtonId buttonId)
{
    auto now = std::chrono::steady_clock::now();

    TapState* state = nullptr;
    if (buttonId == vr::k_EButton_A) {
        state = &m_aButtonState;
    } else if (buttonId == vr::k_EButton_ApplicationMenu) {
        state = &m_bButtonState;
    }

    if (state) {
        state->lastTapTime = now;
        state->hasPendingTap = true;
    }
}

bool UndoRedoController::CheckDoubleTap(vr::EVRButtonId buttonId)
{
    auto now = std::chrono::steady_clock::now();

    TapState* state = nullptr;
    if (buttonId == vr::k_EButton_A) {
        state = &m_aButtonState;
    } else if (buttonId == vr::k_EButton_ApplicationMenu) {
        state = &m_bButtonState;
    }

    if (!state || !state->hasPendingTap) {
        return false;
    }

    // Check if this tap is within double-tap window of the previous tap
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - state->lastTapTime);

    // Note: We need to track two taps. The first tap sets hasPendingTap.
    // The second tap (if within threshold) triggers the action.
    // After triggering, we clear the pending tap.

    // This is the second tap - check timing
    // Actually, our logic is: each tap updates lastTapTime and sets hasPendingTap.
    // To detect double-tap, we need to see if time since PREVIOUS tap is short enough.
    // Let's restructure: track lastTapTime and check if current tap is within threshold.

    // Revised logic: we need a "previous" tap time to compare against
    // Let me simplify: store last tap time, on each tap check if elapsed < threshold
    // If yes, it's a double-tap, clear state. If no, update time for next potential.

    static std::chrono::steady_clock::time_point s_prevATapTime;
    static std::chrono::steady_clock::time_point s_prevBTapTime;
    static bool s_hasATap = false;
    static bool s_hasBTap = false;

    if (buttonId == vr::k_EButton_A) {
        if (s_hasATap) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - s_prevATapTime);
            if (elapsed.count() < kDoubleTapThreshold * 1000) {
                s_hasATap = false;  // Reset after double-tap
                spdlog::trace("UndoRedoController: Double-tap A detected ({}ms)", elapsed.count());
                return true;
            }
        }
        s_prevATapTime = now;
        s_hasATap = true;
    } else if (buttonId == vr::k_EButton_ApplicationMenu) {
        if (s_hasBTap) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - s_prevBTapTime);
            if (elapsed.count() < kDoubleTapThreshold * 1000) {
                s_hasBTap = false;  // Reset after double-tap
                spdlog::trace("UndoRedoController: Double-tap B detected ({}ms)", elapsed.count());
                return true;
            }
        }
        s_prevBTapTime = now;
        s_hasBTap = true;
    }

    return false;
}

// Set ExtraRadius on a reference if the action recorded a radius change.
// Must be called BEFORE ApplyTransformWithEuler since that function's Disable/Enable
// cycle rebuilds the NiLight from extra data (including ExtraRadius).
static void ApplyLightRadiusIfPresent(RE::FormID formId, const std::optional<float>& radius)
{
    if (!radius.has_value()) {
        return;
    }

    auto* form = RE::TESForm::LookupByID(formId);
    if (!form) {
        return;
    }
    auto* ref = form->As<RE::TESObjectREFR>();
    if (!ref) {
        return;
    }

    // ExtraRadius is a delta from the base form's radius
    auto* baseObj = ref->GetBaseObject();
    auto* light = baseObj ? baseObj->As<RE::TESObjectLIGH>() : nullptr;
    const float delta = *radius - (light ? static_cast<float>(light->data.radius) : 0.0f);

    auto* extraRadius = ref->extraList.GetByType<RE::ExtraRadius>();
    if (extraRadius) {
        extraRadius->radius = delta;
    } else {
        auto* newExtra = RE::BSExtraData::Create<RE::ExtraRadius>();
        newExtra->radius = delta;
        ref->extraList.Add(newExtra);
    }

    spdlog::trace("UndoRedoController: Set light radius={:.1f} on {:08X}", *radius, formId);
}

void UndoRedoController::PerformUndo()
{
    auto* repo = ActionHistoryRepository::GetSingleton();
    auto* notif = NotificationManager::GetSingleton();

    // Check for user-visible actions (skips single-select which is internal-only)
    if (!repo->HasUserVisibleUndo()) {
        // Show notification only once until redo is performed
        if (!m_showedNothingToUndo) {
            notif->Show("Nothing to undo");
            m_showedNothingToUndo = true;
            spdlog::info("UndoRedoController: Nothing to undo");
        }
        return;
    }

    // Loop until we find and process a user-visible action
    // Single-select actions are applied internally but not shown to user
    while (repo->CanUndo()) {
        auto action = repo->Undo();
        if (!action) {
            break;
        }

        // Notify ChangedObjectRegistry that this action was undone
        // If this was the first change to an object (and created this session),
        // the registry entry will be removed
        Util::ActionId undoneId = GetActionId(*action);
        Persistence::ChangedObjectRegistry::GetSingleton()->OnActionUndone(undoneId);

        // Check if this action is user-visible
        bool isUserVisible = IsUserVisibleAction(*action);

        // Process the undone action - apply the INITIAL state (reverse the change)
        std::visit([this, notif, isUserVisible](const auto& act) {
            using T = std::decay_t<decltype(act)>;
            if constexpr (std::is_same_v<T, TransformAction>) {
                // Apply light radius before transform (Disable/Enable rebuilds 3D from extra data)
                ApplyLightRadiusIfPresent(act.formId, act.initialRadius);

                // Use Euler angles directly for lossless undo
                ApplyTransformWithEuler(act.formId, act.initialTransform, act.initialEulerAngles);

                std::string name = Util::ActionLogger::GetDisplayName(act.formId);
                notif->Show("Undo: Move {}", name);

                // Detailed before/after logging
                Util::ActionLogger::LogHeader("Undo: Transform", 1);
                Util::ActionLogger::LogChange(1, 1, act.formId,
                    act.changedTransform.translate, act.changedEulerAngles, act.changedTransform.scale,
                    act.initialTransform.translate, act.initialEulerAngles, act.initialTransform.scale);
            } else if constexpr (std::is_same_v<T, MultiTransformAction>) {
                // Undo all transforms in the group
                for (const auto& st : act.transforms) {
                    ApplyLightRadiusIfPresent(st.formId, st.initialRadius);
                    // Use Euler angles directly for lossless undo
                    ApplyTransformWithEuler(st.formId, st.initialTransform, st.initialEulerAngles);
                }

                notif->Show("Undo: Move {} objects", act.transforms.size());

                // Detailed before/after logging for each object
                Util::ActionLogger::LogHeader("Undo: MultiTransform", act.transforms.size());
                for (int i = 0; i < static_cast<int>(act.transforms.size()); ++i) {
                    const auto& st = act.transforms[i];
                    Util::ActionLogger::LogChange(i + 1, static_cast<int>(act.transforms.size()), st.formId,
                        st.changedTransform.translate, st.changedEulerAngles, st.changedTransform.scale,
                        st.initialTransform.translate, st.initialEulerAngles, st.initialTransform.scale);
                }
            } else if constexpr (std::is_same_v<T, SelectionAction>) {
                // Always apply selection for state consistency
                ApplySelection(act.previousSelection);

                // Only show notification for multi-select actions
                if (isUserVisible) {
                    notif->Show("Undo: Selection");
                    spdlog::info("UndoRedoController: Undid selection change ({} -> {} items)",
                        act.newSelection.size(), act.previousSelection.size());
                } else {
                    spdlog::trace("UndoRedoController: Undid single-select (internal, no notification)");
                }
            } else if constexpr (std::is_same_v<T, DeleteAction>) {
                // Undo delete = Enable the disabled objects
                for (const auto& del : act.deletedObjects) {
                    EnableObject(del.formId);
                }

                notif->Show("Undo: Delete {} objects", act.deletedObjects.size());
                Util::ActionLogger::LogHeader("Undo: Delete", act.deletedObjects.size());
                for (int i = 0; i < static_cast<int>(act.deletedObjects.size()); ++i) {
                    const auto& del = act.deletedObjects[i];
                    std::string name = Util::ActionLogger::GetDisplayName(del.formId);
                    spdlog::info("  [{}/{}] {} ({:08X}) re-enabled", i + 1,
                        static_cast<int>(act.deletedObjects.size()), name, del.formId);
                }
            } else if constexpr (std::is_same_v<T, CopyAction>) {
                // Undo copy = Disable the created copies
                for (const auto& copy : act.copiedObjects) {
                    DisableObject(copy.createdFormId);
                }

                notif->Show("Undo: Duplicate {} objects", act.copiedObjects.size());
                Util::ActionLogger::LogHeader("Undo: Copy", act.copiedObjects.size());
                for (int i = 0; i < static_cast<int>(act.copiedObjects.size()); ++i) {
                    const auto& copy = act.copiedObjects[i];
                    std::string name = Util::ActionLogger::GetDisplayName(copy.createdFormId);
                    spdlog::info("  [{}/{}] {} ({:08X}) disabled", i + 1,
                        static_cast<int>(act.copiedObjects.size()), name, copy.createdFormId);
                }
            } else if constexpr (std::is_same_v<T, BatchAction>) {
                for (const auto& st : act.moved) ApplyTransformWithEuler(st.formId, st.initialTransform, st.initialEulerAngles);
                for (const auto& del : act.removed) EnableObject(del.formId);
                for (const auto& copy : act.added) DisableObject(copy.createdFormId);

                notif->Show("Undo: {}", act.label);
                spdlog::info("Undo: {} ({} moved, {} removed, {} added)",
                    act.label, act.moved.size(), act.removed.size(), act.added.size());
            }
        }, *action);

        // If this was a user-visible action, we're done
        // Otherwise, continue looping to find the next user-visible action
        if (isUserVisible) {
            break;
        }
    }

    // Reset notification state
    m_lastAction = LastAction::Undo;
    m_showedNothingToRedo = false;  // Allow redo notification again after an undo
}

void UndoRedoController::PerformRedo()
{
    auto* repo = ActionHistoryRepository::GetSingleton();
    auto* notif = NotificationManager::GetSingleton();

    if (!repo->CanRedo()) {
        // Show notification only once until undo is performed
        if (!m_showedNothingToRedo) {
            notif->Show("Nothing to redo");
            m_showedNothingToRedo = true;
            spdlog::info("UndoRedoController: Nothing to redo");
        }
        return;
    }

    auto action = repo->Redo();
    if (!action) {
        return;
    }

    // Process the redone action - apply the CHANGED state (re-apply the change)
    std::visit([this, notif](const auto& act) {
        using T = std::decay_t<decltype(act)>;
        if constexpr (std::is_same_v<T, TransformAction>) {
            // Apply light radius before transform (Disable/Enable rebuilds 3D from extra data)
            ApplyLightRadiusIfPresent(act.formId, act.changedRadius);

            // Use Euler angles directly for lossless redo
            ApplyTransformWithEuler(act.formId, act.changedTransform, act.changedEulerAngles);

            std::string name = Util::ActionLogger::GetDisplayName(act.formId);
            notif->Show("Redo: Move {}", name);

            // Detailed before/after logging
            Util::ActionLogger::LogHeader("Redo: Transform", 1);
            Util::ActionLogger::LogChange(1, 1, act.formId,
                act.initialTransform.translate, act.initialEulerAngles, act.initialTransform.scale,
                act.changedTransform.translate, act.changedEulerAngles, act.changedTransform.scale);
        } else if constexpr (std::is_same_v<T, MultiTransformAction>) {
            // Redo all transforms in the group
            for (const auto& st : act.transforms) {
                ApplyLightRadiusIfPresent(st.formId, st.changedRadius);
                // Use Euler angles directly for lossless redo
                ApplyTransformWithEuler(st.formId, st.changedTransform, st.changedEulerAngles);
            }

            notif->Show("Redo: Move {} objects", act.transforms.size());

            // Detailed before/after logging for each object
            Util::ActionLogger::LogHeader("Redo: MultiTransform", act.transforms.size());
            for (int i = 0; i < static_cast<int>(act.transforms.size()); ++i) {
                const auto& st = act.transforms[i];
                Util::ActionLogger::LogChange(i + 1, static_cast<int>(act.transforms.size()), st.formId,
                    st.initialTransform.translate, st.initialEulerAngles, st.initialTransform.scale,
                    st.changedTransform.translate, st.changedEulerAngles, st.changedTransform.scale);
            }
        } else if constexpr (std::is_same_v<T, SelectionAction>) {
            ApplySelection(act.newSelection);

            notif->Show("Redo: Selection");
            spdlog::info("UndoRedoController: Redid selection change ({} -> {} items)",
                act.previousSelection.size(), act.newSelection.size());
        } else if constexpr (std::is_same_v<T, DeleteAction>) {
            // Redo delete = Disable the objects again
            for (const auto& del : act.deletedObjects) {
                DisableObject(del.formId);
            }

            notif->Show("Redo: Delete {} objects", act.deletedObjects.size());
            Util::ActionLogger::LogHeader("Redo: Delete", act.deletedObjects.size());
            for (int i = 0; i < static_cast<int>(act.deletedObjects.size()); ++i) {
                const auto& del = act.deletedObjects[i];
                std::string name = Util::ActionLogger::GetDisplayName(del.formId);
                spdlog::info("  [{}/{}] {} ({:08X}) disabled", i + 1,
                    static_cast<int>(act.deletedObjects.size()), name, del.formId);
            }
        } else if constexpr (std::is_same_v<T, CopyAction>) {
            // Redo copy = Enable the copies again
            for (const auto& copy : act.copiedObjects) {
                EnableObject(copy.createdFormId);
            }

            notif->Show("Redo: Duplicate {} objects", act.copiedObjects.size());
            Util::ActionLogger::LogHeader("Redo: Copy", act.copiedObjects.size());
            for (int i = 0; i < static_cast<int>(act.copiedObjects.size()); ++i) {
                const auto& copy = act.copiedObjects[i];
                std::string name = Util::ActionLogger::GetDisplayName(copy.createdFormId);
                spdlog::info("  [{}/{}] {} ({:08X}) re-enabled", i + 1,
                    static_cast<int>(act.copiedObjects.size()), name, copy.createdFormId);
            }
        } else if constexpr (std::is_same_v<T, BatchAction>) {
            for (const auto& st : act.moved) ApplyTransformWithEuler(st.formId, st.changedTransform, st.changedEulerAngles);
            for (const auto& del : act.removed) DisableObject(del.formId);
            for (const auto& copy : act.added) EnableObject(copy.createdFormId);

            notif->Show("Redo: {}", act.label);
            spdlog::info("Redo: {} ({} moved, {} removed, {} added)",
                act.label, act.moved.size(), act.removed.size(), act.added.size());
        }
    }, *action);

    // Reset notification state
    m_lastAction = LastAction::Redo;
    m_showedNothingToUndo = false;  // Allow undo notification again after a redo
}

void UndoRedoController::ApplyTransform(RE::FormID formId, const RE::NiTransform& transform)
{
    // Look up the reference by FormID
    auto* form = RE::TESForm::LookupByID(formId);
    if (!form) {
        spdlog::warn("UndoRedoController: Could not find form {:08X}", formId);
        return;
    }

    auto* ref = form->As<RE::TESObjectREFR>();
    if (!ref) {
        spdlog::warn("UndoRedoController: Form {:08X} is not a reference", formId);
        return;
    }

    // Convert rotation matrix to Euler angles
    RE::NiPoint3 angles = Util::RotationMath::MatrixToEuler(transform.rotate);

    // Use native engine functions which properly sync both game data AND 3D node rotation
    // CommonLib's SetAngle only updates game data; the native function also syncs the 3D node
    // This is critical because Update3DPosition only syncs position, not rotation!
    PositioningUtil::SetPositionNative(ref, transform.translate);
    PositioningUtil::SetAngleNative(ref, angles);

    // Apply scale from the transform
    ref->SetScale(transform.scale);

    // Sync the 3D scene node with the new game data position
    ref->Update3DPosition(true);

    // Disable/Enable cycle forces Havok to rebuild collision at new position
    // This is necessary to finalize position for static objects
    ref->Disable();
    ref->Enable(false);  // false = don't reset inventory

    // Reapply highlighting if this object is still selected
    // (Enable recreates the 3D which destroys any highlight state)
    Selection::SelectionState::GetSingleton()->RefreshHighlightIfSelected(ref);

    spdlog::trace("UndoRedoController: Applied transform to {:08X} (lossy Matrix→Euler, scale={:.3f})",
        formId, transform.scale);
}

void UndoRedoController::ApplyTransformWithEuler(RE::FormID formId, const RE::NiTransform& transform,
                                                   const RE::NiPoint3& eulerAngles)
{
    // Look up the reference by FormID
    auto* form = RE::TESForm::LookupByID(formId);
    if (!form) {
        spdlog::warn("UndoRedoController: Could not find form {:08X}", formId);
        return;
    }

    auto* ref = form->As<RE::TESObjectREFR>();
    if (!ref) {
        spdlog::warn("UndoRedoController: Form {:08X} is not a reference", formId);
        return;
    }

    // NPC-aware path: Actors use SetPosition which updates the character controller.
    // No Disable/Enable cycle — that would reset AI state and break quest scripts.
    if (auto* actor = ref->As<RE::Actor>()) {
        Grab::RemoteNPCPlacementManager::SetNPCPosition(actor, transform.translate);
        spdlog::trace("UndoRedoController: Applied NPC position to {:08X}", formId);
        return;
    }

    // Standard object path below

    // Use the provided Euler angles directly (LOSSLESS - no Matrix→Euler conversion)
    PositioningUtil::SetPositionNative(ref, transform.translate);
    PositioningUtil::SetAngleNative(ref, eulerAngles);

    // Apply scale from the transform
    ref->SetScale(transform.scale);

    // Sync the 3D scene node with the new game data position
    ref->Update3DPosition(true);

    // Disable/Enable cycle forces Havok to rebuild collision at new position
    ref->Disable();
    ref->Enable(false);  // false = don't reset inventory

    // Reapply highlighting if this object is still selected
    Selection::SelectionState::GetSingleton()->RefreshHighlightIfSelected(ref);

    spdlog::trace("UndoRedoController: Applied transform to {:08X} (lossless Euler, scale={:.3f})",
        formId, transform.scale);
}

void UndoRedoController::ApplySelection(const std::vector<RE::FormID>& formIds)
{
    auto* selState = Selection::SelectionState::GetSingleton();

    // Suppress callback during undo/redo to avoid recording the change we're restoring
    selState->SetSuppressCallback(true);

    // Clear current selection
    selState->ClearAll();

    // Add each form to selection
    for (RE::FormID formId : formIds) {
        auto* form = RE::TESForm::LookupByID(formId);
        if (!form) {
            spdlog::warn("UndoRedoController: Could not find form {:08X} for selection restore", formId);
            continue;
        }

        auto* ref = form->As<RE::TESObjectREFR>();
        if (!ref) {
            spdlog::warn("UndoRedoController: Form {:08X} is not a reference for selection restore", formId);
            continue;
        }

        if (formIds.size() == 1) {
            selState->SetSingleSelection(ref);
        } else {
            selState->AddToSelection(ref);
        }
    }

    // Re-enable callback
    selState->SetSuppressCallback(false);

    spdlog::trace("UndoRedoController: Applied selection with {} items", formIds.size());
}

void UndoRedoController::EnableObject(RE::FormID formId)
{
    auto* form = RE::TESForm::LookupByID(formId);
    if (!form) {
        spdlog::warn("UndoRedoController: Could not find form {:08X} for enable", formId);
        return;
    }

    auto* ref = form->As<RE::TESObjectREFR>();
    if (!ref) {
        spdlog::warn("UndoRedoController: Form {:08X} is not a reference for enable", formId);
        return;
    }

    // Enable the object - makes it visible and interactive again
    ref->Enable(false);  // false = don't reset inventory

    spdlog::trace("UndoRedoController: Enabled object {:08X}", formId);
}

void UndoRedoController::DisableObject(RE::FormID formId)
{
    auto* form = RE::TESForm::LookupByID(formId);
    if (!form) {
        spdlog::warn("UndoRedoController: Could not find form {:08X} for disable", formId);
        return;
    }

    auto* ref = form->As<RE::TESObjectREFR>();
    if (!ref) {
        spdlog::warn("UndoRedoController: Form {:08X} is not a reference for disable", formId);
        return;
    }

    // Disable the object - hides it but keeps it in the game
    ref->Disable();

    spdlog::trace("UndoRedoController: Disabled object {:08X}", formId);
}

} // namespace Actions
