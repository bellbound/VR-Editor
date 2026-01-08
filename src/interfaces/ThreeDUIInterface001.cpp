// Consumer-side implementation of P3DUI interface acquisition
// Requests the interface from the 3DUI plugin via SKSE messaging

#include "ThreeDUIInterface001.h"
#include "../log.h"
#include <SKSE/SKSE.h>

namespace P3DUI {

// Message structure must match 3DUI's P3DUIMessage
struct P3DUIMessage {
    enum { kMessage_QueryInterface = 0x3D01F001 };  // Must match 3DUI's identifier
    void* (*GetApiFunction)(unsigned int revisionNumber) = nullptr;
};

// Cached interface pointer
static Interface001* g_p3duiInterface = nullptr;

Interface001* GetInterface001() {
    // Return cached interface if already acquired
    if (g_p3duiInterface) {
        return g_p3duiInterface;
    }

    auto* messaging = SKSE::GetMessagingInterface();
    if (!messaging) {
        spdlog::error("P3DUI::GetInterface001: SKSE messaging interface not available");
        return nullptr;
    }

    // Send query to 3DUI plugin
    P3DUIMessage message;
    bool dispatched = messaging->Dispatch(
        P3DUIMessage::kMessage_QueryInterface,
        &message,
        sizeof(P3DUIMessage*),
        "3DUI"
    );

    if (!dispatched) {
        spdlog::warn("P3DUI::GetInterface001: Message dispatch to 3DUI failed - is 3DUI installed?");
    }

    if (!message.GetApiFunction) {
        spdlog::error("P3DUI::GetInterface001: Failed to get API function from 3DUI");
        return nullptr;
    }

    // Request version 1 of the interface
    g_p3duiInterface = static_cast<Interface001*>(message.GetApiFunction(1));

    if (g_p3duiInterface) {
        spdlog::info("P3DUI::GetInterface001: Successfully obtained interface (version {}, build {})",
            g_p3duiInterface->GetInterfaceVersion(),
            g_p3duiInterface->GetBuildNumber());
    } else {
        spdlog::error("P3DUI::GetInterface001: GetApiFunction returned nullptr");
    }

    return g_p3duiInterface;
}

} // namespace P3DUI
