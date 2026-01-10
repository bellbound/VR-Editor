#pragma once

#include <RE/Skyrim.h>
#include <memory>
#include <string>
#include <Windows.h>
#include "../log.h"
#include "../interfaces/ThreeDUIInterface001.h"
#include "../IFrameUpdateListener.h"
#include "../FrameCallbackDispatcher.h"
#include "../EditModeInputManager.h"
#include "../EditModeManager.h"
#include "../selection/SelectionState.h"
#include "../selection/DelayedHighlightRefreshManager.h"
#include "../actions/UndoRedoController.h"
#include "../actions/DeleteHandler.h"
#include "../actions/SnapToGroundHandler.h"
#include "../actions/CopyHandler.h"
#include "../actions/ResetRotationHandler.h"
#include "../actions/ActionHistoryRepository.h"
#include "../util/VRNodes.h"
#include "../gallery/GalleryManager.h"
#include "../persistence/ChangedObjectRegistry.h"
#include "../grab/RemoteGrabController.h"
#include "MenuViewportManager.h"
#include "SelectionMenuHelpers.h"
#include "openvr.h"

// Selection action types for the menu
enum class SelectionAction {
    None,
    Delete,
    SnapToGround,
    Copy
};

// Context menu states - controls what the context-dependent wheel displays
enum class ContextMenuState {
    Hidden,           // No selection - shows only close handle orb
    SelectionMode,    // Object selected - snap/copy/delete/save-to-gallery
    GalleryBrowse     // Browsing gallery - gallery items + back button
};

// Callback when a selection action is chosen
typedef void (*SelectionActionCallback)(SelectionAction action);

class SelectionMenu : public IFrameUpdateListener
{
public:
    static SelectionMenu* GetSingleton()
    {
        static SelectionMenu instance;
        return &instance;
    }

    // Initialize the 3D UI subsystems
    bool Initialize()
    {
        if (m_initialized) {
            spdlog::warn("SelectionMenu::Initialize - Already initialized");
            return true;
        }

        // Get the 3D UI interface - this initializes all subsystems
        m_api = P3DUI::GetInterface001();
        if (!m_api) {
            spdlog::error("SelectionMenu::Initialize - Failed to get 3D UI interface");
            return false;
        }

        // Check for interface version compatibility
        uint32_t interfaceVersion = m_api->GetInterfaceVersion();
        if (interfaceVersion > P3DUI::P3DUI_INTERFACE_VERSION) {
            spdlog::warn("SelectionMenu::Initialize - 3DUI interface version {} is newer than expected version {}",
                interfaceVersion, P3DUI::P3DUI_INTERFACE_VERSION);
            RE::DebugNotification("[In-Game Patcher] Incompatible 3DUI Version detected");
            RE::DebugNotification("[In-Game Patcher] Please update to the latest version");
        }

        // Register for frame callbacks (only in edit mode)
        FrameCallbackDispatcher::GetSingleton()->Register(this, true);

        spdlog::info("SelectionMenu::Initialize - 3D UI subsystems initialized successfully (version {})", interfaceVersion);
        m_initialized = true;
        return true;
    }

    void Shutdown()
    {
        // Unregister from frame callbacks
        FrameCallbackDispatcher::GetSingleton()->Unregister(this);

        if (m_root) {
            m_root->SetVisible(false);
        }
        m_initialized = false;
    }

    // Called by EditModeTransitioner when entering edit mode
    void OnEditModeEnter()
    {
        Show();
    }

    // Called by EditModeTransitioner when exiting edit mode
    void OnEditModeExit()
    {
        // Just hide the menu - don't trigger Exit() again since we're already exiting
        if (m_root && m_root->IsVisible()) {
            m_root->SetVisible(false);
            spdlog::info("SelectionMenu::OnEditModeExit - Menu hidden");
        }
    }

    // One-time setup (called lazily on first Show)
    // Also calculates and sets initial position based on HMD
    bool SetupMenu()
    {
        if (m_root) {
            return true;  // Already setup
        }

        if (!m_initialized || !m_api) {
            spdlog::error("SelectionMenu::SetupMenu - Not initialized");
            return false;
        }

        spdlog::info("SelectionMenu::SetupMenu - Creating menu via public API");

        // === Create Root with interaction and event handling ===
        P3DUI::RootConfig rootConfig = P3DUI::RootConfig::Default("selection_menu_root", "InGamePatcherVR");
        rootConfig.interactive = true;
        rootConfig.activationButtonMask = vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Trigger);
        rootConfig.grabButtonMask = vr::ButtonMaskFromId(vr::k_EButton_Grip);
        rootConfig.eventCallback = &SelectionMenu::OnEvent;

        m_root = m_api->CreateRoot(rootConfig);
        if (!m_root) {
            spdlog::error("SelectionMenu::SetupMenu - Failed to create root");
            return false;
        }

        // === Set initial position based on HMD ===
        // Position at hip height, 30 units forward in HMD facing direction
        PositionMenuAtHMDForward();

        // Configure VR anchor (HMD for facing) and face the player
        m_root->SetVRAnchor(P3DUI::VRAnchorType::HMD);
        m_root->SetFacingMode(P3DUI::FacingMode::Full);

        // === Create Context Dependent ScrollWheel ===
        // Single wheel that swaps its elements based on selection state
        P3DUI::ScrollWheelConfig wheelConfig = P3DUI::ScrollWheelConfig::Default("context_dependent_wheel");
        wheelConfig.radius = 50.0f;
        wheelConfig.itemSpacing = 12.0f;
        wheelConfig.ringSpacing = 8.0f;
        wheelConfig.firstRingSpacing = 15.0f;

        m_contextDependentWheel = m_api->CreateScrollWheel(wheelConfig);
        if (m_contextDependentWheel) {
            m_root->AddChild(m_contextDependentWheel);
        }

        // === Create Collapsed Mode Orb ===
        // This orb is shown when the menu is collapsed (user not looking at it)
        // Same appearance and behavior as the main anchor orb
        P3DUI::ElementConfig collapsedOrbConfig = P3DUI::ElementConfig::Default("collapsed_orb");
        collapsedOrbConfig.modelPath = "meshes\\3DUI\\orb.nif";
        collapsedOrbConfig.scale = 0.3f;
        collapsedOrbConfig.facingMode = P3DUI::FacingMode::None;
        collapsedOrbConfig.isAnchorHandle = true;  // Allows grabbing to reposition

        m_collapsedOrb = m_api->CreateElement(collapsedOrbConfig);
        if (m_collapsedOrb) {
            m_root->AddChild(m_collapsedOrb);
            m_collapsedOrb->SetVisible(false);  // Start hidden (menu starts expanded)
        }

        // === Create Tool Row ===
        P3DUI::RowConfig toolRowConfig = P3DUI::RowConfig::Default("tool_row");
        toolRowConfig.itemSpacing = 10.0f;
        toolRowConfig.alignment = P3DUI::RowAlignment::Center;

        m_toolRow = m_api->CreateRow(toolRowConfig);
        if (m_toolRow) {
            m_root->AddChild(m_toolRow);
            m_toolRow->SetLocalPosition(0, 0, -10.5f);  // Position below the wheel
        }

        // === Create Selection Count Text ===
        P3DUI::TextConfig textConfig = P3DUI::TextConfig::Default("selection_count_text");
        textConfig.text = L"";  // Initially empty
        textConfig.scale = 2.5f;
        textConfig.facingMode = P3DUI::FacingMode::YawOnly;

        m_selectionCountText = m_api->CreateText(textConfig);
        if (m_selectionCountText) {
            m_root->AddChild(m_selectionCountText);
            m_selectionCountText->SetLocalPosition(0, 0, -18.0f);  // Position below tool row
        }

        spdlog::info("SelectionMenu::SetupMenu - Setup complete");
        return true;
    }

    void Show()
    {
        if (!m_initialized) return;
        if (IsMenuOpen()) return;

        // Lazy setup if needed
        if (!m_root && !SetupMenu()) {
            return;
        }

        spdlog::info("SelectionMenu::Show - Opening menu");

        // Reset to initial state
        m_contextMenuState = ContextMenuState::Hidden;

        // Reset viewport manager - menu starts expanded
        m_viewportManager.Reset();
        if (m_collapsedOrb) {
            m_collapsedOrb->SetVisible(false);
        }

        // Populate menus based on current selection
        auto* selectionState = Selection::SelectionState::GetSingleton();
        if (selectionState->GetSelectionCount() > 0) {
            m_contextMenuState = ContextMenuState::SelectionMode;
            PopulateSelectionModeWheel();
        } else {
            // No selection - show just the close orb
            PopulateHiddenModeWheel();
        }
        PopulateToolRow();

        // Update visibility based on current selection state
        UpdateSelectionMenuVisibility();

        // Show menu
        m_root->SetVisible(true);

        spdlog::info("SelectionMenu::Show - Menu opened");
    }

    // Close the menu - this exits edit mode
    void Close()
    {
        if (!m_root || !m_root->IsVisible()) {
            return;
        }

        // Hide menu
        m_root->SetVisible(false);

        spdlog::info("SelectionMenu::Close - Menu closed, exiting edit mode");

        // Exit edit mode (this will trigger OnEditModeExit, but menu is already hidden)
        EditModeManager::GetSingleton()->Exit();
    }

    // Update context dependent wheel visibility based on SelectionState
    void UpdateSelectionMenuVisibility()
    {
        if (!m_root || !m_root->IsVisible()) return;

        auto* selectionState = Selection::SelectionState::GetSingleton();
        size_t count = selectionState->GetSelectionCount();

        // Determine new state based on current selection and gallery browse mode
        if (m_contextMenuState == ContextMenuState::GalleryBrowse) {
            // Stay in gallery browse mode - it's explicitly entered/exited
            if (m_contextDependentWheel) {
                m_contextDependentWheel->SetVisible(true);
            }
        } else {
            // Auto-transition between Hidden and SelectionMode based on selection
            ContextMenuState newState = (count > 0)
                ? ContextMenuState::SelectionMode
                : ContextMenuState::Hidden;

            if (newState != m_contextMenuState) {
                SetContextMenuState(newState);
            }

            // Wheel is always visible now (Hidden state shows just the close orb)
            if (m_contextDependentWheel) {
                m_contextDependentWheel->SetVisible(true);
            }

            // Always refresh the save button when in selection mode to reflect
            // whether the current selection is in the gallery
            if (m_contextMenuState == ContextMenuState::SelectionMode) {
                RefreshSaveToGalleryButton();
            }
        }

        // Tool row is always visible when menu is open
        if (m_toolRow) {
            m_toolRow->SetVisible(true);
        }

        // Update gallery button visibility
        UpdateGalleryButtonVisibility();

        // Update selection count text
        UpdateSelectionCountText(count);

        spdlog::info("SelectionMenu::UpdateSelectionMenuVisibility - count: {}, state: {}",
            count, static_cast<int>(m_contextMenuState));
    }

    // Set the context menu state and repopulate the wheel
    void SetContextMenuState(ContextMenuState newState)
    {
        if (m_contextMenuState == newState) return;

        m_contextMenuState = newState;

        switch (newState) {
            case ContextMenuState::Hidden:
                PopulateHiddenModeWheel();
                if (m_contextDependentWheel) {
                    m_contextDependentWheel->SetVisible(true);
                }
                break;

            case ContextMenuState::SelectionMode:
                PopulateSelectionModeWheel();
                if (m_contextDependentWheel) {
                    m_contextDependentWheel->SetVisible(true);
                }
                break;

            case ContextMenuState::GalleryBrowse:
                PopulateGalleryBrowseWheel();
                if (m_contextDependentWheel) {
                    m_contextDependentWheel->SetVisible(true);
                }
                break;
        }

        // Update tool row to reflect state (gallery vs back button)
        PopulateToolRow();

        spdlog::info("SelectionMenu::SetContextMenuState - transitioned to state {}",
            static_cast<int>(newState));
    }

    // Update gallery button visibility in tool row
    void UpdateGalleryButtonVisibility()
    {
        // Gallery button should only be visible if there are gallery items
        // and we're not already in gallery browse mode
        auto* gallery = Gallery::GalleryManager::GetSingleton();
        bool showGalleryButton = !gallery->IsEmpty() && m_contextMenuState != ContextMenuState::GalleryBrowse;
        bool showBackButton = m_contextMenuState == ContextMenuState::GalleryBrowse;

        if (m_galleryButton) {
            m_galleryButton->SetVisible(showGalleryButton);
        }
        if (m_backButton) {
            m_backButton->SetVisible(showBackButton);
        }
    }

    bool IsMenuOpen() const
    {
        return m_root && m_root->IsVisible();
    }

    // Set callback for when a selection action is chosen
    void SetSelectionActionCallback(SelectionActionCallback callback)
    {
        m_selectionActionCallback = callback;
    }

    // IFrameUpdateListener interface
    void OnFrameUpdate(float deltaTime) override
    {
        if (!IsMenuOpen()) {
            return;
        }

        // Get menu world position for viewport check
        RE::NiPoint3 menuPos = GetMenuWorldPosition();

        // Update viewport manager and check if state changed
        if (m_viewportManager.Update(menuPos)) {
            // State changed - update visibility
            SetViewportExpandedState(m_viewportManager.IsExpanded());
        }
    }

private:
    SelectionMenu() = default;
    ~SelectionMenu() = default;
    SelectionMenu(const SelectionMenu&) = delete;
    SelectionMenu& operator=(const SelectionMenu&) = delete;

    // Get the menu's current world position for viewport calculations
    RE::NiPoint3 GetMenuWorldPosition() const
    {
        if (!m_root) {
            return RE::NiPoint3{0, 0, 0};
        }

        // Use 3DUI's actual world position calculation
        // ProjectileDriver::GetWorldPosition() for root drivers returns anchor + localPosition
        // without applying rotation, so we must match that here
        float x, y, z;
        m_root->GetWorldPosition(x, y, z);
        return RE::NiPoint3{x, y, z};
    }

    // Set the menu to expanded (full) or collapsed (orb only) state
    void SetViewportExpandedState(bool expanded)
    {
        if (!m_root) return;

        if (expanded) {
            // Show full menu, hide collapsed orb
            if (m_contextDependentWheel) {
                // Wheel is always visible (Hidden state shows just the close orb)
                m_contextDependentWheel->SetVisible(true);
            }
            if (m_toolRow) {
                m_toolRow->SetVisible(true);
            }
            if (m_selectionCountText) {
                m_selectionCountText->SetVisible(
                    Selection::SelectionState::GetSingleton()->GetSelectionCount() > 0);
            }
            if (m_collapsedOrb) {
                m_collapsedOrb->SetVisible(false);
            }

            spdlog::info("SelectionMenu: Expanded to full menu");
        } else {
            // Hide full menu, show collapsed orb
            if (m_contextDependentWheel) {
                m_contextDependentWheel->SetVisible(false);
            }
            if (m_toolRow) {
                m_toolRow->SetVisible(false);
            }
            if (m_selectionCountText) {
                m_selectionCountText->SetVisible(false);
            }
            if (m_collapsedOrb) {
                m_collapsedOrb->SetVisible(true);
            }

            spdlog::info("SelectionMenu: Collapsed to orb only");
        }
    }

    // Position the menu relative to HMD: forward and at hip height
    // Since VRAnchor is HMD, local position is relative to the headset
    void PositionMenuAtHMDForward()
    {
        if (!m_root) return;

        // Position is relative to HMD since we use VRAnchorType::HMD
        // X = left/right, Y = forward/back, Z = up/down
        constexpr float kForwardDistance = 20.0f;   // Forward from HMD (closer to player)
        constexpr float kHipHeightOffset = -45.0f;  // Below HMD (hip height)

        m_root->SetLocalPosition(0.0f, kForwardDistance, kHipHeightOffset);

        spdlog::info("SelectionMenu::PositionMenuAtHMDForward - Position set to (0, {:.1f}, {:.1f}) relative to HMD",
            kForwardDistance, kHipHeightOffset);
    }

    // Update the selection count text based on number of selected items
    // Priority: 1) DisplayName, 2) Mesh file name, 3) "1 Item Selected"
    void UpdateSelectionCountText(size_t count)
    {
        if (!m_selectionCountText) return;

        if (count == 0) {
            m_selectionCountText->SetText(L"");
            m_selectionCountText->SetVisible(false);
        } else if (count == 1) {
            // Single selection: try DisplayName first, then mesh file name, then fallback
            std::wstring displayText = L"1 Item Selected";  // Fallback

            auto* selectionState = Selection::SelectionState::GetSingleton();
            RE::TESObjectREFR* selected = selectionState->GetFirstSelected();

            if (selected) {
                // Priority 1: Try to get display name (e.g., "Iron Sword", "Wooden Barrel")
                const char* displayName = SelectionMenuHelpers::GetDisplayNameFromRef(selected);
                if (displayName && displayName[0] != '\0') {
                    // Convert to wide string
                    displayText = std::wstring(displayName, displayName + strlen(displayName));
                }
                // Priority 2: Fall back to mesh file name
                else {
                    const char* meshPath = SelectionMenuHelpers::GetMeshPathFromRef(selected);
                    if (meshPath && meshPath[0] != '\0') {
                        std::wstring fileName = SelectionMenuHelpers::ExtractFileNameFromPath(meshPath);
                        if (!fileName.empty()) {
                            displayText = fileName;
                        }
                    }
                }
            }

            m_selectionCountText->SetText(displayText.c_str());
            m_selectionCountText->SetVisible(true);
        } else {
            // Multi-selection: show count
            wchar_t buffer[64];
            swprintf_s(buffer, 64, L"%zu Items Selected", count);
            m_selectionCountText->SetText(buffer);
            m_selectionCountText->SetVisible(true);
        }
    }

    // Static event callback - routes to singleton instance
    static bool OnEvent(const P3DUI::Event* event)
    {
        return GetSingleton()->HandleEvent(event);
    }

    // Instance event handler
    bool HandleEvent(const P3DUI::Event* event)
    {
        if (!event || !event->sourceID) return false;

        std::string id(event->sourceID);

        // Handle activation events
        if (event->type == P3DUI::EventType::Activate) {
            // Close handle - close menu (exits edit mode)
            // All anchor orbs (close_handle, gallery_anchor, collapsed_orb) have the same behavior
            if (id == "close_handle" || id == "gallery_anchor" || id == "collapsed_orb") {
                spdlog::info("SelectionMenu: Anchor orb '{}' activated - closing menu", id);
                Close();
                return true;
            }

            // === Context Dependent Menu Actions (SelectionMode) ===
            if (id == "action_snap") {
                spdlog::info("SelectionMenu: Snap to Ground action selected");
                Actions::SnapToGroundHandler::GetSingleton()->SnapSelection();
                return true;
            }
            if (id == "action_delete") {
                spdlog::info("SelectionMenu: Delete action selected");
                Actions::DeleteHandler::GetSingleton()->DeleteSelection();
                UpdateSelectionMenuVisibility();  // Selection changed
                return true;
            }
            if (id == "action_copy") {
                spdlog::info("SelectionMenu: Copy action selected");
                Actions::CopyHandler::GetSingleton()->CopySelection();
                UpdateSelectionMenuVisibility();  // Selection changed to new copies
                return true;
            }
            if (id == "action_reset_rotation") {
                spdlog::info("SelectionMenu: Reset Rotation action selected");
                Actions::ResetRotationHandler::GetSingleton()->ResetSelection();
                return true;
            }

            // === Gallery Actions (SelectionMode) ===
            if (id == "action_save_to_gallery") {
                spdlog::info("SelectionMenu: Save to Gallery action selected");
                auto* selState = Selection::SelectionState::GetSingleton();
                auto* selected = selState->GetFirstSelected();
                if (selected) {
                    auto* gallery = Gallery::GalleryManager::GetSingleton();
                    gallery->AddObject(selected);
                    RefreshSaveToGalleryButton();  // Switch to "remove" icon
                    UpdateGalleryButtonVisibility();  // Show gallery button if first item

                    // Log all gallery items after save
                    const auto& items = gallery->GetObjects();
                    spdlog::info("=== Gallery Contents ({} items) ===", items.size());
                    for (size_t i = 0; i < items.size(); i++) {
                        const auto& item = items[i];
                        spdlog::info("  [{}] '{}' mesh='{}' scale={:.3f}",
                            i, item.displayName, item.meshPath, item.targetScale);
                    }
                    spdlog::info("=== End Gallery Contents ===");
                }
                return true;
            }
            if (id == "action_remove_from_gallery") {
                spdlog::info("SelectionMenu: Remove from Gallery action selected");
                auto* selState = Selection::SelectionState::GetSingleton();
                auto* selected = selState->GetFirstSelected();
                if (selected) {
                    auto* gallery = Gallery::GalleryManager::GetSingleton();
                    std::string meshPath = gallery->GetMeshPath(selected);
                    gallery->RemoveObject(meshPath);
                    RefreshSaveToGalleryButton();  // Switch to "save" icon
                    UpdateGalleryButtonVisibility();  // Hide gallery button if empty
                }
                return true;
            }

            // === Gallery Browse Actions ===
            // Gallery item click - place object and auto-select
            if (id.rfind("gallery_item_", 0) == 0) {  // starts_with for C++17
                std::string indexStr = id.substr(13);  // after "gallery_item_"
                try {
                    size_t index = std::stoul(indexStr);
                    auto* gallery = Gallery::GalleryManager::GetSingleton();
                    const auto& items = gallery->GetObjects();
                    if (index < items.size()) {
                        spdlog::info("SelectionMenu: Gallery item {} clicked - placing '{}'",
                            index, items[index].displayName);
                        auto* placed = gallery->PlaceObject(items[index]);
                        if (placed) {
                            // Record undo action for gallery placement
                            // Using CopyAction since the undo/redo semantics are identical:
                            // Undo = disable (hide) the placed object
                            // Redo = enable (show) it again
                            Util::ActionId actionId = Util::UUID::Generate();

                            // Build transform from placed object
                            RE::NiTransform transform;
                            if (auto* node = placed->Get3D()) {
                                transform = node->world;
                            } else {
                                transform.translate = placed->GetPosition();
                                transform.scale = 1.0f;
                            }

                            // Get base form ID for persistence tracking
                            RE::FormID baseFormId = 0;
                            if (auto* baseObj = placed->GetBaseObject()) {
                                baseFormId = baseObj->GetFormID();
                            }

                            // Register with ChangedObjectRegistry for persistence
                            Persistence::ChangedObjectRegistry::GetSingleton()->RegisterCreatedObject(
                                placed, baseFormId, transform, actionId);

                            // Record CopyAction for undo support
                            // originalFormId is 0 since this is from gallery, not a copy of existing ref
                            Actions::SingleCopy copy;
                            copy.originalFormId = 0;
                            copy.createdFormId = placed->GetFormID();
                            copy.transform = transform;

                            std::vector<Actions::SingleCopy> copies;
                            copies.push_back(copy);
                            Actions::CopyAction action(std::move(copies));
                            action.actionId = actionId;
                            Actions::ActionHistoryRepository::GetSingleton()->Add(std::move(action));

                            spdlog::info("SelectionMenu: Recorded gallery placement action for {:08X}",
                                placed->GetFormID());
                        }
                        // Gallery stays open - no state change
                    }
                } catch (const std::exception& e) {
                    spdlog::error("SelectionMenu: Failed to parse gallery item index: {}", e.what());
                }
                return true;
            }

            // === Tool Row Actions ===
            if (id == "tool_gallery") {
                spdlog::info("SelectionMenu: Gallery tool selected - opening gallery");

                // Log all gallery items when opening
                auto* gallery = Gallery::GalleryManager::GetSingleton();
                const auto& items = gallery->GetObjects();
                spdlog::info("=== Opening Gallery ({} items) ===", items.size());
                for (size_t i = 0; i < items.size(); i++) {
                    const auto& item = items[i];
                    spdlog::info("  [{}] '{}' mesh='{}' scale={:.3f}",
                        i, item.displayName, item.meshPath, item.targetScale);
                }
                spdlog::info("=== End Gallery Contents ===");

                SetContextMenuState(ContextMenuState::GalleryBrowse);
                return true;
            }
            if (id == "tool_back") {
                spdlog::info("SelectionMenu: Back tool selected - closing gallery");
                auto* selState = Selection::SelectionState::GetSingleton();
                SetContextMenuState(selState->GetSelectionCount() > 0
                    ? ContextMenuState::SelectionMode
                    : ContextMenuState::Hidden);
                return true;
            }
            if (id == "tool_undo") {
                spdlog::info("SelectionMenu: Undo tool selected");
                Actions::UndoRedoController::GetSingleton()->PerformUndo();
                return true;
            }
            if (id == "tool_redo") {
                spdlog::info("SelectionMenu: Redo tool selected");
                Actions::UndoRedoController::GetSingleton()->PerformRedo();
                return true;
            }
            if (id == "tool_group_move") {
                bool newState = !Grab::RemoteGrabController::IsGroupMoveEnabled();
                Grab::RemoteGrabController::SetGroupMoveEnabled(newState);
                spdlog::info("SelectionMenu: Group Move toggled to {}", newState ? "ON" : "OFF");
                // Refresh tool row to update button appearance
                PopulateToolRow();
                return true;
            }
        }

        return false;
    }

    void NotifySelectionAction(SelectionAction action)
    {
        if (m_selectionActionCallback) {
            m_selectionActionCallback(action);
        }
    }

    // Populate the context dependent scroll wheel for hidden mode (no selection)
    // Shows: just a close handle orb in the center
    void PopulateHiddenModeWheel()
    {
        if (!m_contextDependentWheel || !m_api) return;

        m_contextDependentWheel->Clear();

        // Close handle (anchor) - central orb that closes the menu
        P3DUI::ElementConfig closeConfig = P3DUI::ElementConfig::Default("close_handle");
        closeConfig.modelPath = "meshes\\3DUI\\orb.nif";
        closeConfig.scale = 0.3f;
        closeConfig.facingMode = P3DUI::FacingMode::None;
        closeConfig.isAnchorHandle = true;

        auto* closeHandle = m_api->CreateElement(closeConfig);
        if (closeHandle) {
            m_contextDependentWheel->AddChild(closeHandle);
        }

        spdlog::info("SelectionMenu::PopulateHiddenModeWheel - Added close handle orb");
    }

    // Populate the context dependent scroll wheel for selection mode
    // Shows: close handle, snap, copy, delete, save/remove gallery
    void PopulateSelectionModeWheel()
    {
        if (!m_contextDependentWheel || !m_api) return;

        m_contextDependentWheel->Clear();

        // Close handle (anchor) - always first
        P3DUI::ElementConfig closeConfig = P3DUI::ElementConfig::Default("close_handle");
        closeConfig.modelPath = "meshes\\3DUI\\orb.nif";
        closeConfig.scale = 0.3f;
        closeConfig.facingMode = P3DUI::FacingMode::None;
        closeConfig.isAnchorHandle = true;

        auto* closeHandle = m_api->CreateElement(closeConfig);
        if (closeHandle) {
            m_contextDependentWheel->AddChild(closeHandle);
        }

        // Snap to Ground button
        P3DUI::ElementConfig snapConfig = P3DUI::ElementConfig::Default("action_snap");
        snapConfig.texturePath = "textures\\VRBuildMode\\down.dds";
        snapConfig.tooltip = L"Snap to Ground";
        snapConfig.scale = 0.4f;
        snapConfig.facingMode = P3DUI::FacingMode::None;

        auto* snapButton = m_api->CreateElement(snapConfig);
        if (snapButton) {
            m_contextDependentWheel->AddChild(snapButton);
        }

        // Copy/Duplicate button
        P3DUI::ElementConfig copyConfig = P3DUI::ElementConfig::Default("action_copy");
        copyConfig.texturePath = "textures\\VRBuildMode\\copy.dds";
        copyConfig.tooltip = L"Duplicate";
        copyConfig.scale = 0.4f;
        copyConfig.facingMode = P3DUI::FacingMode::None;

        auto* copyButton = m_api->CreateElement(copyConfig);
        if (copyButton) {
            m_contextDependentWheel->AddChild(copyButton);
        }

        // Delete button
        P3DUI::ElementConfig deleteConfig = P3DUI::ElementConfig::Default("action_delete");
        deleteConfig.texturePath = "textures\\VRBuildMode\\trash.dds";
        deleteConfig.tooltip = L"Delete";
        deleteConfig.scale = 0.4f;
        deleteConfig.facingMode = P3DUI::FacingMode::None;

        auto* deleteButton = m_api->CreateElement(deleteConfig);
        if (deleteButton) {
            m_contextDependentWheel->AddChild(deleteButton);
        }

        // Reset Rotation button
        P3DUI::ElementConfig resetRotConfig = P3DUI::ElementConfig::Default("action_reset_rotation");
        resetRotConfig.texturePath = "textures\\VRBuildMode\\reset-rotation.dds";
        resetRotConfig.tooltip = L"Reset Rotation";
        resetRotConfig.scale = 0.4f;
        resetRotConfig.facingMode = P3DUI::FacingMode::None;

        auto* resetRotButton = m_api->CreateElement(resetRotConfig);
        if (resetRotButton) {
            m_contextDependentWheel->AddChild(resetRotButton);
        }

        // Save to Gallery / Remove from Gallery button
        // Only shown for single selection (multi-select doesn't support gallery save)
        auto* selectionState = Selection::SelectionState::GetSingleton();
        size_t selectionCount = selectionState->GetSelectionCount();

        if (selectionCount == 1) {
            auto* selected = selectionState->GetFirstSelected();
            auto* gallery = Gallery::GalleryManager::GetSingleton();
            bool isInGallery = selected && gallery->IsInGallery(selected);

            P3DUI::ElementConfig galleryActionConfig = P3DUI::ElementConfig::Default(
                isInGallery ? "action_remove_from_gallery" : "action_save_to_gallery");
            galleryActionConfig.texturePath = isInGallery
                ? "textures\\VRBuildMode\\save_highlight.dds"
                : "textures\\VRBuildMode\\save.dds";
            galleryActionConfig.tooltip = isInGallery ? L"Remove from Gallery" : L"Save to Gallery";
            galleryActionConfig.scale = 0.4f;
            galleryActionConfig.facingMode = P3DUI::FacingMode::None;

            m_saveToGalleryButton = m_api->CreateElement(galleryActionConfig);
            if (m_saveToGalleryButton) {
                m_contextDependentWheel->AddChild(m_saveToGalleryButton);
            }
        } else {
            m_saveToGalleryButton = nullptr;
        }

        spdlog::info("SelectionMenu::PopulateSelectionModeWheel - Added {} action buttons + close handle (selectionCount: {})",
            selectionCount == 1 ? 6 : 5, selectionCount);
    }

    // Populate the context dependent scroll wheel for gallery browse mode
    // Shows: orb anchor + all gallery items as mesh previews (auto-scaled)
    void PopulateGalleryBrowseWheel()
    {
        if (!m_contextDependentWheel || !m_api) return;

        m_contextDependentWheel->Clear();

        // Orb anchor handle (same as selection mode) - for grabbing/closing
        P3DUI::ElementConfig orbConfig = P3DUI::ElementConfig::Default("gallery_anchor");
        orbConfig.modelPath = "meshes\\3DUI\\orb.nif";
        orbConfig.scale = 0.3f;
        orbConfig.facingMode = P3DUI::FacingMode::None;
        orbConfig.isAnchorHandle = true;

        auto* orbHandle = m_api->CreateElement(orbConfig);
        if (orbHandle) {
            m_contextDependentWheel->AddChild(orbHandle);
        }

        // Add all gallery items as mesh previews with auto-calculated scale
        // Items are sorted: grouped by plugin, newest first within groups, groups ordered by newest item
        auto* gallery = Gallery::GalleryManager::GetSingleton();
        const auto items = gallery->GetSortedObjects();

        for (size_t i = 0; i < items.size(); i++) {
            const auto& item = items[i];

            // Create element with mesh preview
            std::string elementId = "gallery_item_" + std::to_string(i);
            P3DUI::ElementConfig itemConfig = P3DUI::ElementConfig::Default(elementId.c_str());

            // Use the stored mesh path for 3D preview
            if (!item.meshPath.empty()) {
                itemConfig.modelPath = item.meshPath.c_str();
            } else {
                // Fallback to a default mesh if no mesh path
                itemConfig.modelPath = "meshes\\3DUI\\orb.nif";
            }

            // Convert display name to wide string for tooltip
            std::wstring tooltip(item.displayName.begin(), item.displayName.end());
            itemConfig.tooltip = tooltip.c_str();
            itemConfig.scale = item.targetScale;  // Auto-calculated scale based on bounding box
            itemConfig.facingMode = P3DUI::FacingMode::None;

            auto* itemElement = m_api->CreateElement(itemConfig);
            if (itemElement) {
                m_contextDependentWheel->AddChild(itemElement);
            }
        }

        spdlog::info("SelectionMenu::PopulateGalleryBrowseWheel - Added {} gallery items + orb anchor",
            items.size());
    }

    // Refresh the save/remove gallery button without repopulating entire wheel
    void RefreshSaveToGalleryButton()
    {
        if (m_contextMenuState != ContextMenuState::SelectionMode) return;

        // Re-populate the entire wheel to update the button
        // (simpler than trying to swap individual elements)
        PopulateSelectionModeWheel();
    }

    // Populate the tool row with utility buttons
    // Layout: [Gallery OR Back] [Undo] [Redo]
    void PopulateToolRow()
    {
        if (!m_toolRow || !m_api) return;

        m_toolRow->Clear();
        m_galleryButton = nullptr;
        m_backButton = nullptr;
        m_groupMoveButton = nullptr;

        auto* gallery = Gallery::GalleryManager::GetSingleton();
        bool inGalleryMode = (m_contextMenuState == ContextMenuState::GalleryBrowse);
        bool hasGalleryItems = !gallery->IsEmpty();

        // Gallery button - opens gallery browse mode (only shown when not in gallery mode and has items)
        if (!inGalleryMode && hasGalleryItems) {
            P3DUI::ElementConfig galleryConfig = P3DUI::ElementConfig::Default("tool_gallery");
            galleryConfig.texturePath = "textures\\VRBuildMode\\gallery.dds";
            galleryConfig.tooltip = L"Open Gallery";
            galleryConfig.scale = 0.3f;
            galleryConfig.facingMode = P3DUI::FacingMode::None;

            m_galleryButton = m_api->CreateElement(galleryConfig);
            if (m_galleryButton) {
                m_toolRow->AddChild(m_galleryButton);
            }
        }

        // Back button - closes gallery browse mode (only shown when in gallery mode)
        if (inGalleryMode) {
            P3DUI::ElementConfig backConfig = P3DUI::ElementConfig::Default("tool_back");
            backConfig.texturePath = "textures\\VRBuildMode\\back.dds";
            backConfig.tooltip = L"Back";
            backConfig.scale = 0.3f;
            backConfig.facingMode = P3DUI::FacingMode::None;

            m_backButton = m_api->CreateElement(backConfig);
            if (m_backButton) {
                m_toolRow->AddChild(m_backButton);
            }
        }

        // Undo button
        P3DUI::ElementConfig undoConfig = P3DUI::ElementConfig::Default("tool_undo");
        undoConfig.texturePath = "textures\\VRBuildMode\\undo.dds";
        undoConfig.tooltip = L"Undo";
        undoConfig.scale = 0.3f;
        undoConfig.facingMode = P3DUI::FacingMode::None;

        auto* undoButton = m_api->CreateElement(undoConfig);
        if (undoButton) {
            m_toolRow->AddChild(undoButton);
        }

        // Redo button
        P3DUI::ElementConfig redoConfig = P3DUI::ElementConfig::Default("tool_redo");
        redoConfig.texturePath = "textures\\VRBuildMode\\redo.dds";
        redoConfig.tooltip = L"Redo";
        redoConfig.scale = 0.3f;
        redoConfig.facingMode = P3DUI::FacingMode::None;

        auto* redoButton = m_api->CreateElement(redoConfig);
        if (redoButton) {
            m_toolRow->AddChild(redoButton);
        }

        // Group Move toggle button - shows highlighted when enabled
        bool groupMoveEnabled = Grab::RemoteGrabController::IsGroupMoveEnabled();
        P3DUI::ElementConfig groupMoveConfig = P3DUI::ElementConfig::Default("tool_group_move");
        groupMoveConfig.texturePath = groupMoveEnabled
            ? "textures\\VRBuildMode\\group-move-highlight.dds"
            : "textures\\VRBuildMode\\group-move.dds";
        groupMoveConfig.tooltip = groupMoveEnabled ? L"Group Move: ON" : L"Group Move: OFF";
        groupMoveConfig.scale = 0.3f;
        groupMoveConfig.facingMode = P3DUI::FacingMode::None;

        m_groupMoveButton = m_api->CreateElement(groupMoveConfig);
        if (m_groupMoveButton) {
            m_toolRow->AddChild(m_groupMoveButton);
        }

        spdlog::info("SelectionMenu::PopulateToolRow - Added {} tool buttons (inGalleryMode: {}, hasGalleryItems: {}, groupMove: {})",
            (inGalleryMode ? 4 : (hasGalleryItems ? 4 : 3)), inGalleryMode, hasGalleryItems, groupMoveEnabled);
    }

    P3DUI::Interface001* m_api = nullptr;
    P3DUI::Root* m_root = nullptr;
    P3DUI::Container* m_contextDependentWheel = nullptr;
    P3DUI::Container* m_toolRow = nullptr;
    P3DUI::Text* m_selectionCountText = nullptr;

    // Gallery-related UI elements
    P3DUI::Element* m_galleryButton = nullptr;      // "Open Gallery" in tool row
    P3DUI::Element* m_backButton = nullptr;         // "Back" in tool row (replaces gallery when browsing)
    P3DUI::Element* m_saveToGalleryButton = nullptr; // "Save to Gallery" / "Remove from Gallery" in context wheel

    // Tool row toggle buttons
    P3DUI::Element* m_groupMoveButton = nullptr;    // "Group Move" toggle in tool row

    // Collapsed mode orb (shown when menu is collapsed due to user not looking at it)
    P3DUI::Element* m_collapsedOrb = nullptr;

    // Viewport manager for collapsed/expanded state based on HMD direction
    UI::MenuViewportManager m_viewportManager;

    // Context menu state (UI only - doesn't affect EditMode)
    ContextMenuState m_contextMenuState = ContextMenuState::Hidden;

    bool m_initialized = false;

    SelectionActionCallback m_selectionActionCallback = nullptr;
};
