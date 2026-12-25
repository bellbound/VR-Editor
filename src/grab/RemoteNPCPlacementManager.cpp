#include "RemoteNPCPlacementManager.h"
#include "../log.h"
#include "../util/PositioningUtil.h"
#include <cstring>

namespace Grab {

RemoteNPCPlacementManager* RemoteNPCPlacementManager::GetSingleton()
{
    static RemoteNPCPlacementManager instance;
    return &instance;
}

bool RemoteNPCPlacementManager::IsNPC(RE::TESObjectREFR* ref)
{
    if (!ref) {
        return false;
    }

    // Check if this is an Actor (but not the player)
    auto* actor = ref->As<RE::Actor>();
    if (!actor) {
        return false;
    }

    // Exclude the player
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (actor == player) {
        return false;
    }

    return true;
}

bool RemoteNPCPlacementManager::OnEnter(RE::Actor* npc, float initialDistance)
{
    if (!npc) {
        spdlog::warn("RemoteNPCPlacementManager::OnEnter: null NPC");
        return false;
    }

    if (m_isActive) {
        spdlog::warn("RemoteNPCPlacementManager::OnEnter: already active");
        return false;
    }

    m_npc = npc;
    m_keepAlive.reset(npc);
    m_initialPosition = npc->GetPosition();
    m_isActive = true;

    spdlog::info("RemoteNPCPlacementManager::OnEnter: Started NPC placement for {:08X} ({})",
        npc->GetFormID(), npc->GetName());

    return true;
}

std::optional<NPCMoveResult> RemoteNPCPlacementManager::OnExit()
{
    if (!m_isActive) {
        return std::nullopt;
    }

    std::optional<NPCMoveResult> result;

    if (m_npc) {
        result = NPCMoveResult{
            m_npc->GetFormID(),
            m_initialPosition,
            m_npc->GetPosition(),
            MoveCompanions()
        };

        spdlog::info("RemoteNPCPlacementManager::OnExit: Ended NPC placement for {:08X}", m_npc->GetFormID());
    }

    m_isActive = false;
    m_npc = nullptr;
    m_keepAlive.reset();
    return result;
}

std::vector<RE::NiPointer<RE::TESObjectREFR>> RemoteNPCPlacementManager::MoveCompanions()
{
    std::vector<RE::NiPointer<RE::TESObjectREFR>> companions;

    auto* race = m_npc->GetRace();
    const char* raceId = race ? race->GetFormEditorID() : nullptr;
    if (!raceId || std::strcmp(raceId, "ManakinRace") != 0) {
        return companions;
    }

    const RE::NiPoint3 delta = m_npc->GetPosition() - m_initialPosition;
    if (delta.SqrLength() < 1.0f) {
        return companions;
    }

    if (auto* marker = m_npc->GetLinkedRef(nullptr); marker && !marker->As<RE::Actor>()) {
        companions.emplace_back(marker);
    }

    if (auto* cell = m_npc->GetParentCell()) {
        constexpr RE::FormID kMannequinActivateTrig = 0x000D750D;
        constexpr float kTriggerRange = 100.0f;  // It is ~60 above the feet, the next mannequin at least as far away
        RE::TESObjectREFR* trigger = nullptr;
        float nearest = kTriggerRange * kTriggerRange;
        cell->ForEachReferenceInRange(m_initialPosition, kTriggerRange, [&](RE::TESObjectREFR* ref) {
            auto* base = ref ? ref->GetBaseObject() : nullptr;
            if (base && base->GetFormID() == kMannequinActivateTrig) {
                const float distance = (ref->GetPosition() - m_initialPosition).SqrLength();
                if (distance < nearest) {
                    nearest = distance;
                    trigger = ref;
                }
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
        if (trigger) {
            companions.emplace_back(trigger);
        }
    }

    for (const auto& ref : companions) {
        PositioningUtil::SetPositionNative(ref.get(), ref->GetPosition() + delta);
        ref->Update3DPosition(true);
        ref->Disable();
        ref->Enable(false);
        spdlog::info("RemoteNPCPlacementManager: Moved {:08X} along with mannequin {:08X}",
            ref->GetFormID(), m_npc->GetFormID());
    }
    return companions;
}

void RemoteNPCPlacementManager::SetNPCPosition(RE::Actor* npc, const RE::NiPoint3& position)
{
    npc->SetPosition(position, true);

    // Nothing updates the body of an NPC without AI, like a mannequin
    if (!npc->IsAIEnabled()) {
        npc->Update3DPosition(true);
    }
}

void RemoteNPCPlacementManager::UpdatePosition(const RE::NiPoint3& centerPos)
{
    if (!m_isActive || !m_npc) {
        return;
    }

    // Check if NPC is still valid
    if (!m_npc->Get3D()) {
        spdlog::warn("RemoteNPCPlacementManager: NPC 3D became invalid");
        OnExit();
        return;
    }

    SetNPCPosition(m_npc, centerPos);
}

} // namespace Grab
