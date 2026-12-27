#include "ChangedObjectRegistry.h"
#include "FormKeyUtil.h"
#include "../log.h"
#include <RE/P/PlayerCharacter.h>
#include <RE/T/TESObjectCELL.h>
#include <utility>

namespace Persistence {

ChangedObjectRegistry* ChangedObjectRegistry::GetSingleton()
{
    static ChangedObjectRegistry instance;
    return &instance;
}

void ChangedObjectRegistry::RegisterIfNew(RE::TESObjectREFR* ref,
                                          const RE::NiTransform& originalTransform,
                                          const Util::ActionId& actionId)
{
    if (!ref) {
        return;
    }

    std::string formKey = FormKeyUtil::BuildFormKey(ref);
    if (formKey.empty()) {
        spdlog::warn("ChangedObjectRegistry: Could not build form key for {:08X} (dynamic form?)",
            ref->GetFormID());
        return;
    }

    std::unique_lock lock(m_mutex);

    // Only register if not already present
    if (m_entries.contains(formKey)) {
        spdlog::trace("ChangedObjectRegistry: {} already registered, skipping", formKey);
        return;
    }

    ChangedObjectRuntimeData data;
    data.saveData.formKeyString = formKey;
    data.saveData.originalTransform = originalTransform;
    data.saveData.wasDeleted = false;
    data.saveData.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    data.firstChangeActionId = actionId;
    data.createdThisSession = true;

    // Capture cell info while we have access to the loaded reference
    std::string cellFormKey;
    if (auto* cell = ref->GetParentCell()) {
        cellFormKey = FormKeyUtil::BuildFormKey(cell);
        if (cellFormKey.empty()) {
            // BuildFormKey failed - cell has no source file (common for dynamically-created exterior cells)
            // Fall back to player's cell, which should be a real persistent cell
            spdlog::trace("ChangedObjectRegistry: Cell {:08X} for {} is dynamic, trying player cell as fallback",
                cell->GetFormID(), formKey);

            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                if (auto* playerCell = player->GetParentCell()) {
                    cellFormKey = FormKeyUtil::BuildFormKey(playerCell);
                    if (!cellFormKey.empty()) {
                        spdlog::trace("ChangedObjectRegistry: Using player cell {} as fallback for {}",
                            cellFormKey, formKey);
                        cell = playerCell;  // Use player's cell for editor ID too
                    } else {
                        spdlog::warn("ChangedObjectRegistry: Player cell {:08X} also has no source file",
                            playerCell->GetFormID());
                    }
                }
            }
        }
        data.saveData.cellFormKey = cellFormKey;
        if (const char* editorId = cell->GetFormEditorID(); editorId && editorId[0] != '\0') {
            data.saveData.cellEditorId = editorId;
        }
    } else {
        spdlog::warn("ChangedObjectRegistry: {} has no parent cell at registration time!", formKey);
    }

    auto timestamp = data.saveData.timestamp;
    m_entries.emplace(formKey, std::move(data));

    spdlog::info("ChangedObjectRegistry: Registered {} (cell: {}, first change: action {}, timestamp: {})",
        formKey, cellFormKey, actionId.Value(), timestamp);
}

void ChangedObjectRegistry::RegisterDeletedIfNew(RE::TESObjectREFR* ref,
                                                  RE::FormID baseFormId,
                                                  const RE::NiTransform& originalTransform,
                                                  const Util::ActionId& actionId)
{
    if (!ref) {
        return;
    }

    std::string formKey = FormKeyUtil::BuildFormKey(ref);
    bool isDynamic = formKey.empty();
    if (isDynamic) {
        // Dynamic forms (copies/gallery) use FormID directly with DYNAMIC marker
        formKey = fmt::format("0x{:08X}~DYNAMIC", ref->GetFormID());
        spdlog::trace("ChangedObjectRegistry: Using dynamic form key for deleted object: {}", formKey);
    }

    // Capture cell info while we have access to the loaded reference
    std::string cellFormKey;
    std::string cellEditorId;
    if (auto* cell = ref->GetParentCell()) {
        cellFormKey = FormKeyUtil::BuildFormKey(cell);
        if (const char* editorId = cell->GetFormEditorID(); editorId && editorId[0] != '\0') {
            cellEditorId = editorId;
        }
    }

    std::unique_lock lock(m_mutex);

    // Only register if not already present
    if (m_entries.contains(formKey)) {
        // Object already tracked - just update the deleted flag
        auto& existing = m_entries[formKey];
        existing.saveData.wasDeleted = true;
        existing.hasPendingExportChanges = true;  // Mark for BOS export

        // Build base form key if we have a valid base form
        if (baseFormId != 0) {
            auto* baseForm = RE::TESForm::LookupByID(baseFormId);
            if (baseForm) {
                existing.saveData.baseFormKey = FormKeyUtil::BuildFormKey(baseForm);
            }
        }

        // Update cell info if not already set (may have been loaded from save without it)
        if (existing.saveData.cellFormKey.empty() && !cellFormKey.empty()) {
            existing.saveData.cellFormKey = cellFormKey;
            existing.saveData.cellEditorId = cellEditorId;
        }

        spdlog::trace("ChangedObjectRegistry: {} already registered, marked as deleted", formKey);
        return;
    }

    ChangedObjectRuntimeData data;
    data.saveData.formKeyString = formKey;
    data.saveData.originalTransform = originalTransform;
    data.saveData.wasDeleted = true;
    data.saveData.cellFormKey = cellFormKey;
    data.saveData.cellEditorId = cellEditorId;
    data.saveData.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    data.firstChangeActionId = actionId;
    data.createdThisSession = true;
    data.hasPendingExportChanges = true;  // Mark for BOS export

    // Build base form key if we have a valid base form
    if (baseFormId != 0) {
        auto* baseForm = RE::TESForm::LookupByID(baseFormId);
        if (baseForm) {
            data.saveData.baseFormKey = FormKeyUtil::BuildFormKey(baseForm);
        }
    }

    m_entries.emplace(formKey, std::move(data));

    spdlog::info("ChangedObjectRegistry: Registered deleted {} (cell: {}, base: {}, first change: action {}, timestamp: {})",
        formKey, data.saveData.cellFormKey, data.saveData.baseFormKey, actionId.Value(), data.saveData.timestamp);
}

void ChangedObjectRegistry::RegisterCreatedObject(RE::TESObjectREFR* ref,
                                                   RE::FormID baseFormId,
                                                   const RE::NiTransform& transform,
                                                   const Util::ActionId& actionId)
{
    if (!ref) {
        return;
    }

    std::string formKey = FormKeyUtil::BuildFormKey(ref);
    if (formKey.empty()) {
        // Created objects are dynamic forms - use FormID directly
        formKey = fmt::format("0x{:08X}~DYNAMIC", ref->GetFormID());
        spdlog::info("ChangedObjectRegistry: Using dynamic form key for created object: {}", formKey);
    }

    // Capture cell info while we have access to the loaded reference
    std::string cellFormKey;
    std::string cellEditorId;
    if (auto* cell = ref->GetParentCell()) {
        cellFormKey = FormKeyUtil::BuildFormKey(cell);
        if (const char* editorId = cell->GetFormEditorID(); editorId && editorId[0] != '\0') {
            cellEditorId = editorId;
        }
    }

    std::unique_lock lock(m_mutex);

    // Created objects should never already exist in registry
    if (m_entries.contains(formKey)) {
        spdlog::warn("ChangedObjectRegistry: Created object {} already registered (unexpected)", formKey);
        return;
    }

    ChangedObjectRuntimeData data;
    data.saveData.formKeyString = formKey;
    data.saveData.originalTransform = transform;
    data.saveData.wasDeleted = false;
    data.saveData.wasCreated = true;  // Mark as created by this mod
    data.saveData.cellFormKey = cellFormKey;
    data.saveData.cellEditorId = cellEditorId;
    data.saveData.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    data.firstChangeActionId = actionId;
    data.createdThisSession = true;

    // Store base form key
    if (baseFormId != 0) {
        auto* baseForm = RE::TESForm::LookupByID(baseFormId);
        if (baseForm) {
            data.saveData.baseFormKey = FormKeyUtil::BuildFormKey(baseForm);
        }
    }

    // Also set current transform for BOS export
    data.currentTransform = transform;
    data.hasPendingExportChanges = true;

    m_entries.emplace(formKey, std::move(data));

    spdlog::info("ChangedObjectRegistry: Registered created object {} (cell: {}, base: {}, action {}, timestamp: {})",
        formKey, data.saveData.cellFormKey, data.saveData.baseFormKey, actionId.Value(), data.saveData.timestamp);
}

void ChangedObjectRegistry::OnActionUndone(const Util::ActionId& undoneActionId)
{
    std::unique_lock lock(m_mutex);

    // Find entries that were created by this action AND in this session
    std::vector<std::string> toRemove;

    for (const auto& [key, data] : m_entries) {
        if (data.createdThisSession && !data.exported &&
            data.firstChangeActionId == undoneActionId) {
            if (data.saveData.wasCreated) {
                m_cellsWithRemovedCopies[data.saveData.cellFormKey] = data.saveData.cellEditorId;
            }
            toRemove.push_back(key);
        }
    }

    for (const auto& key : toRemove) {
        m_entries.erase(key);
        spdlog::info("ChangedObjectRegistry: Removed {} (first-change action undone)", key);
    }

    if (!toRemove.empty()) {
        spdlog::trace("ChangedObjectRegistry: Removed {} entries on undo", toRemove.size());
    }
}

void ChangedObjectRegistry::UpdateCurrentTransform(const std::string& formKey,
                                                    const RE::NiTransform& currentTransform,
                                                    std::string_view locationName)
{
    std::unique_lock lock(m_mutex);

    auto it = m_entries.find(formKey);
    if (it == m_entries.end()) {
        spdlog::warn("ChangedObjectRegistry: Cannot update transform for unregistered key: {}", formKey);
        return;
    }

    it->second.currentTransform = currentTransform;
    it->second.locationName = std::string(locationName);
    it->second.hasPendingExportChanges = true;

    spdlog::trace("ChangedObjectRegistry: Updated current transform for {} (location: {})",
        formKey, locationName);
}

void ChangedObjectRegistry::SetDeletedState(const std::string& formKey, bool isDeleted)
{
    std::unique_lock lock(m_mutex);

    auto it = m_entries.find(formKey);
    if (it == m_entries.end()) {
        spdlog::warn("ChangedObjectRegistry: Cannot set deleted state for unregistered key: {}", formKey);
        return;
    }

    it->second.saveData.wasDeleted = isDeleted;
    it->second.hasPendingExportChanges = true;

    spdlog::trace("ChangedObjectRegistry: Set deleted state for {} to {}",
        formKey, isDeleted ? "true" : "false");
}

std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>>
ChangedObjectRegistry::GetPendingExportEntries() const
{
    std::shared_lock lock(m_mutex);

    std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>> pending;

    for (const auto& [key, data] : m_entries) {
        if (data.hasPendingExportChanges) {
            pending.emplace_back(key, &data);
        }
    }

    spdlog::trace("ChangedObjectRegistry: Found {} entries with pending export changes", pending.size());
    return pending;
}

void ChangedObjectRegistry::ClearPendingExportFlags()
{
    std::unique_lock lock(m_mutex);

    size_t cleared = 0;
    for (auto& [key, data] : m_entries) {
        // Only clear flags for non-created objects (BOS export)
        // Created objects need to keep their flag until AddedObjects export runs
        if (data.hasPendingExportChanges && !data.saveData.wasCreated) {
            data.hasPendingExportChanges = false;
            data.exported = true;
            cleared++;
        }
    }

    spdlog::trace("ChangedObjectRegistry: Cleared pending export flags on {} entries (skipped created objects)", cleared);
}

void ChangedObjectRegistry::ClearPendingExportFlagsForCreatedObjects()
{
    std::unique_lock lock(m_mutex);

    size_t cleared = 0;
    for (auto& [key, data] : m_entries) {
        // Only clear flags for created objects (AddedObjects export)
        if (data.hasPendingExportChanges && data.saveData.wasCreated) {
            data.hasPendingExportChanges = false;
            cleared++;
        }
    }

    spdlog::trace("ChangedObjectRegistry: Cleared pending export flags on {} created objects", cleared);
}

std::unordered_map<std::string, std::string> ChangedObjectRegistry::TakeCellsWithRemovedCopies()
{
    std::unique_lock lock(m_mutex);
    return std::exchange(m_cellsWithRemovedCopies, {});
}

std::optional<ChangedObjectSaveGameData> ChangedObjectRegistry::GetOriginalState(
    const std::string& formKey) const
{
    std::shared_lock lock(m_mutex);

    auto it = m_entries.find(formKey);
    if (it != m_entries.end()) {
        return it->second.saveData;
    }
    return std::nullopt;
}

bool ChangedObjectRegistry::Contains(const std::string& formKey) const
{
    std::shared_lock lock(m_mutex);
    return m_entries.contains(formKey);
}

size_t ChangedObjectRegistry::Count() const
{
    std::shared_lock lock(m_mutex);
    return m_entries.size();
}

std::vector<std::pair<std::string, ChangedObjectRuntimeData>>
ChangedObjectRegistry::ExtractEntriesForCell(const std::string& cellFormKey)
{
    std::vector<std::pair<std::string, ChangedObjectRuntimeData>> extracted;
    if (cellFormKey.empty()) {
        return extracted;
    }

    std::unique_lock lock(m_mutex);

    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->second.saveData.cellFormKey == cellFormKey) {
            if (it->second.saveData.wasCreated) {
                m_cellsWithRemovedCopies[cellFormKey] = it->second.saveData.cellEditorId;
            }
            extracted.emplace_back(it->first, std::move(it->second));
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }

    if (!extracted.empty()) {
        spdlog::info("ChangedObjectRegistry: Extracted {} entries for cell {}",
            extracted.size(), cellFormKey);
    }

    return extracted;
}

const std::unordered_map<std::string, ChangedObjectRuntimeData>&
ChangedObjectRegistry::GetAllEntries() const
{
    // Note: Caller must ensure thread safety when iterating the returned reference
    // This is used by SaveGameDataManager during save, which runs on a single thread
    std::shared_lock lock(m_mutex);
    return m_entries;
}

void ChangedObjectRegistry::LoadEntries(std::vector<ChangedObjectSaveGameData>&& entries)
{
    std::unique_lock lock(m_mutex);

    size_t loadedCount = entries.size();
    for (auto& saveData : entries) {
        // Loaded entries have no runtime link - they are permanent
        ChangedObjectRuntimeData data;
        data.saveData = std::move(saveData);
        data.firstChangeActionId = Util::ActionId();  // Invalid/default ID
        data.createdThisSession = false;  // Mark as loaded, not session-created

        m_entries.emplace(data.saveData.formKeyString, std::move(data));
    }

    spdlog::info("ChangedObjectRegistry: Loaded {} entries from save game", loadedCount);
}

void ChangedObjectRegistry::Clear()
{
    std::unique_lock lock(m_mutex);

    size_t count = m_entries.size();
    m_entries.clear();
    m_cellsWithRemovedCopies.clear();
    spdlog::info("ChangedObjectRegistry: Cleared {} entries", count);
}

void ChangedObjectRegistry::DeleteRemovedCopies()
{
    std::unique_lock lock(m_mutex);

    const size_t deleted = std::erase_if(m_entries, [](const auto& item) {
        const auto& [formKey, data] = item;
        if (!data.saveData.wasCreated || !data.saveData.wasDeleted) {
            return false;
        }
        auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(FormKeyUtil::ResolveToRuntimeFormID(formKey));
        if (ref && ref->IsDisabled()) {
            ref->SetDelete(true);
        }
        return true;
    });

    if (deleted > 0) {
        spdlog::info("ChangedObjectRegistry: Deleted {} removed copies for good", deleted);
    }
}

} // namespace Persistence
