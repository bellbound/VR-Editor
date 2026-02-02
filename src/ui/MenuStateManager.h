#pragma once

#include "../interfaces/ThreeDUIInterface001.h"
#include "../log.h"
#include "../util/MenuChecker.h"

// MenuStateManager: Owns menu roots and initializes menus during PostLoadGame.
class MenuStateManager
{
public:
    static MenuStateManager* GetSingleton();

    bool Initialize();

    P3DUI::Root* GetSelectionRoot() const { return m_selectionRoot; }
    P3DUI::Root* GetGalleryRoot() const { return m_galleryRoot; }

    bool IsSelectionBlockingMenuOpen() const
    {
        return MenuChecker::IsGameStopped()
            || (m_selectionRoot && m_selectionRoot->IsVisible());
    }

private:
    MenuStateManager() = default;
    ~MenuStateManager() = default;
    MenuStateManager(const MenuStateManager&) = delete;
    MenuStateManager& operator=(const MenuStateManager&) = delete;

    P3DUI::Root* m_selectionRoot = nullptr;
    P3DUI::Root* m_galleryRoot = nullptr;
    bool m_initialized = false;
};
