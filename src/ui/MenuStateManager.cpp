#include "MenuStateManager.h"
#include "SelectionMenu.h"
#include "GalleryMenu.h"
#include "openvr.h"

MenuStateManager* MenuStateManager::GetSingleton()
{
    static MenuStateManager instance;
    return &instance;
}

bool MenuStateManager::Initialize()
{
    if (m_initialized) {
        return true;
    }

    auto* api = P3DUI::GetInterface001();
    if (!api) {
        spdlog::error("MenuStateManager::Initialize - 3D UI interface not available");
        return false;
    }

    bool allRootsReady = true;

    if (!m_selectionRoot) {
        P3DUI::RootConfig rootConfig = P3DUI::RootConfig::Default("selection_menu_root", "InGamePatcherVR");
        rootConfig.interactive = true;
        rootConfig.activationButtonMask = vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Trigger);
        rootConfig.grabButtonMask = vr::ButtonMaskFromId(vr::k_EButton_Grip);
        rootConfig.eventCallback = &SelectionMenu::OnEvent;

        m_selectionRoot = api->CreateRoot(rootConfig);
        if (!m_selectionRoot) {
            spdlog::error("MenuStateManager::Initialize - Failed to create selection menu root");
            allRootsReady = false;
        }
    }

    if (!m_galleryRoot) {
        P3DUI::RootConfig rootConfig = P3DUI::RootConfig::Default("gallery_menu_root", "InGamePatcherVR");
        rootConfig.interactive = true;
        rootConfig.activationButtonMask = vr::ButtonMaskFromId(vr::k_EButton_SteamVR_Trigger);
        rootConfig.grabButtonMask = vr::ButtonMaskFromId(vr::k_EButton_Grip);
        rootConfig.eventCallback = &GalleryMenu::OnEvent;

        m_galleryRoot = api->CreateRoot(rootConfig);
        if (!m_galleryRoot) {
            spdlog::error("MenuStateManager::Initialize - Failed to create gallery menu root");
            allRootsReady = false;
        }
    }

    if (m_selectionRoot) {
        SelectionMenu::GetSingleton()->SetupMenu();
    }

    if (m_galleryRoot) {
        GalleryMenu::GetSingleton()->SetupMenu();
    }

    m_initialized = allRootsReady;
    return allRootsReady;
}
