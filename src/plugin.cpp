#include "log.h"
#include "util/InputManager.h"
#include "util/MenuChecker.h"
#include "interfaces/higgsinterface001.h"
#include "interfaces/ThreeDUIInterface001.h"
#include "EditModeManager.h"
#include "EditModeInputManager.h"
#include "FrameCallbackDispatcher.h"
#include "EditModeTransitioner.h"
#include "EditModeStateManager.h"
#include "selection/SelectionState.h"
#include "selection/DelayedHighlightRefreshManager.h"
#include "grab/HandTransformController.h"
#include "grab/RemoteGrabController.h"
#include "grab/RemoteSelectionController.h"
#include "grab/DeferredCollisionUpdateManager.h"
#include "visuals/ObjectHighlighter.h"
#include "actions/UndoRedoController.h"
#include "ui/SelectionMenu.h"
#include "persistence/SaveGameDataManager.h"

// =============================================================================
// Cell Event Sink - exits edit mode when player changes cells to prevent crashes
// =============================================================================
// When the player moves to a new cell, references from the old cell become invalid.
// If we're in edit mode with hover/selection on those references, we'd crash.
// This sink detects cell changes and safely exits edit mode first.
class CellEventSink : public RE::BSTEventSink<RE::TESCellAttachDetachEvent>
{
public:
	static CellEventSink* GetSingleton()
	{
		static CellEventSink instance;
		return &instance;
	}

	RE::BSEventNotifyControl ProcessEvent(
		const RE::TESCellAttachDetachEvent* a_event,
		RE::BSTEventSource<RE::TESCellAttachDetachEvent>*) override
	{
		if (!a_event || a_event->attached) {
			return RE::BSEventNotifyControl::kContinue;
		}

		// Only exit edit mode if the player is being detached from a cell
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (player && a_event->reference.get() == player) {
			if (EditModeManager::GetSingleton()->IsInEditMode()) {
				spdlog::info("CellEventSink: Player detached from cell, exiting edit mode to prevent crash");
				EditModeManager::GetSingleton()->Exit();
			}
		}

		return RE::BSEventNotifyControl::kContinue;
	}

private:
	CellEventSink() = default;
	~CellEventSink() = default;
	CellEventSink(const CellEventSink&) = delete;
	CellEventSink& operator=(const CellEventSink&) = delete;
};

// Global interface pointers - available throughout the application
// g_higgsInterface is declared extern in higgsinterface001.h
// g_p3duiInterface is internal to ThreeDUIInterface001.cpp but accessible via P3DUI::GetInterface001()

// Flag to track if input systems have been initialized
static bool g_inputSystemsInitialized = false;

// Initialize input-related systems. Called on first game load/new game.
// Deferred from DataLoaded to allow 3DUI to register its VR input callbacks first.
void InitializeInputSystems()
{
	if (g_inputSystemsInitialized) {
		return;
	}

	spdlog::info("Initializing input systems (deferred initialization)");

	// Initialize InputManager (needs OpenVR hook API)
	// This registers with SkyrimVRTools - done AFTER 3DUI so 3DUI callbacks fire first
	InputManager::GetSingleton()->Initialize();

	// Initialize EditModeInputManager (needs InputManager)
	EditModeInputManager::GetSingleton()->Initialize();

	// Initialize EditModeTransitioner (needs InputManager and FrameCallbackDispatcher)
	EditModeTransitioner::GetSingleton()->Initialize();

	// Initialize grab controllers (order matters: individual controllers first, then state manager)
	Grab::HandTransformController::GetSingleton()->Initialize();
	Grab::RemoteGrabController::GetSingleton()->Initialize();
	Grab::RemoteSelectionController::GetSingleton()->Initialize();

	// Initialize EditModeStateManager - coordinates selection and placement states
	// Must be after individual controllers since it owns trigger input
	EditModeStateManager::GetSingleton()->Initialize();

	// Initialize UndoRedoController (needs EditModeInputManager and FrameCallbackDispatcher)
	Actions::UndoRedoController::GetSingleton()->Initialize();

	g_inputSystemsInitialized = true;
	spdlog::info("Input systems initialized");
}

void MessageHandler(SKSE::MessagingInterface::Message* a_msg)
{
	switch (a_msg->type) {
	case SKSE::MessagingInterface::kPostLoad:
		spdlog::info("PostLoad");
		break;

	case SKSE::MessagingInterface::kPostPostLoad:
		spdlog::info("PostPostLoad - Registering HIGGS interface");
		{
			auto* messaging = SKSE::GetMessagingInterface();

			// Register HIGGS interface (doesn't need game data, safe at PostPostLoad)
			HiggsPluginAPI::GetHiggsInterface001(messaging);
			if (g_higgsInterface) {
				spdlog::info("HIGGS interface registered! Build number: {}", g_higgsInterface->GetBuildNumber());
			} else {
				spdlog::warn("HIGGS interface not available - HIGGS may not be installed");
			}
		}
		break;

	case SKSE::MessagingInterface::kDataLoaded:
		spdlog::info("DataLoaded - Initializing managers (except input - deferred to allow 3DUI to register first)");

		// Register 3DUI interface (needs TESDataHandler, must wait for DataLoaded)
		{
			auto* p3dui = P3DUI::GetInterface001();
			if (p3dui) {
				spdlog::info("3DUI interface registered! Version: {}, Build: {}",
					p3dui->GetInterfaceVersion(), p3dui->GetBuildNumber());
			} else {
				spdlog::warn("3DUI interface not available - 3DUI.dll may not be installed");
			}
		}

		// Register menu event handler for input blocking during menus
		MenuChecker::RegisterEventSink();

		// Initialize EditModeManager (needs HIGGS interface)
		EditModeManager::GetSingleton()->Initialize();

		// Initialize FrameCallbackDispatcher
		FrameCallbackDispatcher::GetSingleton()->Initialize();

		// Initialize DeferredCollisionUpdateManager (needs FrameCallbackDispatcher)
		// This runs even outside edit mode to complete pending collision updates
		Grab::DeferredCollisionUpdateManager::GetSingleton()->Initialize();

		// Initialize ObjectHighlighter (visual feedback for selection)
		ObjectHighlighter::Initialize();

		// Initialize SelectionState (stores what objects are selected)
		Selection::SelectionState::GetSingleton()->Initialize();

		// Initialize DelayedHighlightRefreshManager (needs FrameCallbackDispatcher)
		// Handles delayed re-application of highlights after Disable/Enable cycles
		Selection::DelayedHighlightRefreshManager::GetSingleton()->Initialize();

		// Initialize SelectionMenu (needs 3DUI interface)
		SelectionMenu::GetSingleton()->Initialize();

		// Register cell event sink - exits edit mode when player changes cells
		if (auto* sourceHolder = RE::ScriptEventSourceHolder::GetSingleton()) {
			sourceHolder->AddEventSink<RE::TESCellAttachDetachEvent>(CellEventSink::GetSingleton());
			spdlog::info("Registered cell attach/detach event sink");
		}

		break;

	case SKSE::MessagingInterface::kPreLoadGame:
		spdlog::info("PreLoadGame");
		break;

	case SKSE::MessagingInterface::kPostLoadGame:
		spdlog::info("PostLoadGame");

		// Initialize input systems now - after 3DUI has registered with SkyrimVRTools
		// This ensures 3DUI input callbacks fire first and can consume events
		InitializeInputSystems();

		// Notify user if VR interactivity is unavailable due to missing dependency
		if (InputManager::GetSingleton()->IsSkyrimVRToolsMissing()) {
			RE::DebugNotification("InGamePatcher VR: SkyrimVRTools not found - VR interactions disabled");
			spdlog::warn("Displayed user notification: SkyrimVRTools missing");
		}
		break;

	case SKSE::MessagingInterface::kNewGame:
		spdlog::info("NewGame");

		// Initialize input systems now - after 3DUI has registered with SkyrimVRTools
		// This ensures 3DUI input callbacks fire first and can consume events
		InitializeInputSystems();

		// Notify user if VR interactivity is unavailable due to missing dependency
		if (InputManager::GetSingleton()->IsSkyrimVRToolsMissing()) {
			RE::DebugNotification("InGamePatcher VR: SkyrimVRTools not found - VR interactions disabled");
			spdlog::warn("Displayed user notification: SkyrimVRTools missing");
		}
		break;
	}
}

SKSEPluginLoad(const SKSE::LoadInterface *skse) {
	SKSE::Init(skse);
	SetupLog();

	spdlog::info("InGamePatcher VR loading...");

	// Install main thread hook for frame updates (must be done early)
	if (!FrameCallbackDispatcher::InstallHook()) {
		spdlog::error("Failed to install FrameCallbackDispatcher hook");
		return false;
	}

	auto messaging = SKSE::GetMessagingInterface();
	if (!messaging->RegisterListener("SKSE", MessageHandler)) {
		spdlog::error("Failed to register SKSE message listener");
		return false;
	}

	// Register serialization callbacks for save/load persistence
	auto* serialization = SKSE::GetSerializationInterface();
	if (serialization) {
		Persistence::SaveGameDataManager::GetSingleton()->Initialize(serialization);
		spdlog::info("Registered serialization callbacks for ChangedObjectRegistry");
	} else {
		spdlog::warn("Serialization interface not available - changed objects will not persist");
	}

	spdlog::info("InGamePatcher VR loaded successfully");
	return true;
}
