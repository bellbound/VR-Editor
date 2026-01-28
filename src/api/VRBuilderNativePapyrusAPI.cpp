#include "VRBuilderNativePapyrusAPI.h"
#include "../EditModeManager.h"
#include "../visuals/ObjectHighlighter.h"
#include "../ui/SelectionMenu.h"
#include "../ui/GalleryMenu.h"
#include "../log.h"

namespace API {
namespace VRBuilderNativePapyrus {

void ToggleEditMode(RE::StaticFunctionTag*)
{
    auto* mgr = EditModeManager::GetSingleton();
    if (mgr->IsInEditMode()) {
        // Exit edit mode
        ObjectHighlighter::UnhighlightAll();
        SelectionMenu::GetSingleton()->OnEditModeExit();
        GalleryMenu::GetSingleton()->OnEditModeExit();
        mgr->Exit();
        spdlog::info("VRBuilderNativePapyrusAPI: Exited edit mode via ToggleEditMode");
    } else {
        // Enter edit mode
        mgr->Enter();
        SelectionMenu::GetSingleton()->OnEditModeEnter();
        spdlog::info("VRBuilderNativePapyrusAPI: Entered edit mode via ToggleEditMode");
    }
}

bool IsInEditMode(RE::StaticFunctionTag*)
{
    return EditModeManager::GetSingleton()->IsInEditMode();
}

bool Bind(VM* a_vm)
{
    if (!a_vm) {
        spdlog::error("VRBuilderNativePapyrusAPI::Bind: VM is null");
        return false;
    }

    constexpr auto scriptName = "VRBuilderNative"sv;

    a_vm->RegisterFunction("ToggleEditMode"sv, scriptName, ToggleEditMode);
    a_vm->RegisterFunction("IsInEditMode"sv, scriptName, IsInEditMode);

    spdlog::info("VRBuilderNativePapyrusAPI: Registered native functions for '{}'", scriptName);
    return true;
}

} // namespace VRBuilderNativePapyrus
} // namespace API
