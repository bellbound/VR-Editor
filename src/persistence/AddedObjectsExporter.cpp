#include "AddedObjectsExporter.h"
#include "FormKeyUtil.h"
#include "../log.h"
#include <RE/T/TESObjectREFR.h>
#include <RE/T/TESForm.h>
#include <RE/T/TESModel.h>
#include <RE/T/TESObjectCELL.h>
#include <cmath>

namespace Persistence {

namespace {
    constexpr float RAD_TO_DEG = 180.0f / 3.14159265358979323846f;

    // Get a usable identifier for a cell
    std::string GetCellIdentifier(RE::TESObjectCELL* cell) {
        if (!cell) return "";

        const char* editorId = cell->GetFormEditorID();
        if (editorId && editorId[0] != '\0') {
            return editorId;
        }

        return FormKeyUtil::BuildFormKey(cell);
    }
}

AddedObjectsExporter* AddedObjectsExporter::GetSingleton()
{
    static AddedObjectsExporter instance;
    return &instance;
}

size_t AddedObjectsExporter::ExportPendingCreatedObjects()
{
    auto* registry = ChangedObjectRegistry::GetSingleton();
    const auto& allEntries = registry->GetAllEntries();

    // Filter to only created objects
    std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>> createdEntries;
    for (const auto& [formKey, data] : allEntries) {
        if (data.saveData.wasCreated && data.hasPendingExportChanges) {
            createdEntries.emplace_back(formKey, &data);
        }
    }

    if (createdEntries.empty()) {
        spdlog::trace("AddedObjectsExporter: No pending created objects to export");
        return 0;
    }

    spdlog::info("AddedObjectsExporter: Exporting {} created objects", createdEntries.size());
    size_t exported = ExportEntries(createdEntries);

    // Clear pending flags for created objects after successful export
    if (exported > 0) {
        registry->ClearPendingExportFlagsForCreatedObjects();
    }

    return exported;
}

size_t AddedObjectsExporter::ExportEntries(
    const std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>>& entries)
{
    if (entries.empty()) {
        return 0;
    }

    // Group entries by cell
    auto groupedEntries = GroupEntriesByCell(entries);

    auto* parser = AddedObjectsParser::GetSingleton();
    size_t totalExported = 0;

    for (const auto& [cellFormKey, cellData] : groupedEntries) {
        const auto& [cellEditorId, addedEntries] = cellData;

        std::string iniFileName = AddedObjectsParser::BuildIniFileName(cellEditorId, cellFormKey);
        auto vrEditorPath = parser->GetVREditorFolderPath();
        auto filePath = vrEditorPath / iniFileName;

        if (parser->WriteIniFile(filePath, cellFormKey, cellEditorId, addedEntries)) {
            totalExported += addedEntries.size();
            spdlog::info("AddedObjectsExporter: Wrote {} entries to {}",
                addedEntries.size(), iniFileName);
        } else {
            spdlog::error("AddedObjectsExporter: Failed to write {}", iniFileName);
        }
    }

    spdlog::info("AddedObjectsExporter: Exported {} entries to {} INI files",
        totalExported, groupedEntries.size());

    return totalExported;
}

AddedObjectEntry AddedObjectsExporter::ReferenceToEntry(RE::TESObjectREFR* ref, RE::FormID baseFormId)
{
    AddedObjectEntry entry;

    if (!ref) {
        return entry;
    }

    // Build base form string
    // Prefer base form's EditorID, fallback to FormKey
    RE::TESForm* baseForm = baseFormId != 0 ? RE::TESForm::LookupByID(baseFormId) : ref->GetBaseObject();
    if (baseForm) {
        const char* editorId = baseForm->GetFormEditorID();
        if (editorId && editorId[0] != '\0') {
            entry.baseFormString = editorId;
        } else {
            entry.baseFormString = FormKeyUtil::BuildFormKey(baseForm);
        }
    }

    // Get position from game data
    entry.position = ref->GetPosition();

    // Get rotation from game data (convert radians to degrees)
    RE::NiPoint3 angleRad = ref->GetAngle();
    entry.rotation = RE::NiPoint3(
        angleRad.x * RAD_TO_DEG,
        angleRad.y * RAD_TO_DEG,
        angleRad.z * RAD_TO_DEG
    );

    // Get scale
    entry.scale = ref->GetScale();

    // Populate metadata
    PopulateEntryMetadata(entry);

    return entry;
}

AddedObjectEntry AddedObjectsExporter::TransformToEntry(const RE::NiTransform& transform, const std::string& baseFormKey)
{
    AddedObjectEntry entry;

    // Build base form string from stored FormKey
    // Try to resolve it to get the EditorID if possible
    RE::FormID baseFormId = FormKeyUtil::ResolveToRuntimeFormID(baseFormKey);
    RE::TESForm* baseForm = baseFormId != 0 ? RE::TESForm::LookupByID(baseFormId) : nullptr;

    if (baseForm) {
        const char* editorId = baseForm->GetFormEditorID();
        if (editorId && editorId[0] != '\0') {
            entry.baseFormString = editorId;
        } else {
            entry.baseFormString = baseFormKey;
        }
    } else {
        // Base form not loaded - just use the stored FormKey
        entry.baseFormString = baseFormKey;
    }

    // Get position from stored transform
    entry.position = transform.translate;

    // Get rotation from stored transform matrix (convert to euler degrees)
    RE::NiPoint3 eulerRad;
    transform.rotate.ToEulerAnglesXYZ(eulerRad);
    entry.rotation = RE::NiPoint3(
        eulerRad.x * RAD_TO_DEG,
        eulerRad.y * RAD_TO_DEG,
        eulerRad.z * RAD_TO_DEG
    );

    // Get scale from stored transform
    entry.scale = transform.scale;

    // Populate metadata (will work if base form is still loaded)
    PopulateEntryMetadata(entry);

    return entry;
}

void AddedObjectsExporter::PopulateEntryMetadata(AddedObjectEntry& entry)
{
    // Try to resolve base form and get metadata
    RE::TESForm* baseForm = AddedObjectsParser::ResolveBaseForm(entry.baseFormString);
    if (!baseForm) {
        return;
    }

    // Get editor ID
    const char* editorId = baseForm->GetFormEditorID();
    if (editorId && editorId[0] != '\0') {
        entry.editorId = editorId;
    }

    // Get display name
    const char* fullName = baseForm->GetName();
    if (fullName && fullName[0] != '\0') {
        entry.displayName = fullName;
    }

    // Get mesh name from model
    auto* model = baseForm->As<RE::TESModel>();
    if (model) {
        const char* modelPath = model->GetModel();
        if (modelPath && modelPath[0] != '\0') {
            entry.meshName = modelPath;
        }
    }

    spdlog::trace("AddedObjectsExporter: Metadata for {}: editorId='{}', name='{}', mesh='{}'",
        entry.baseFormString, entry.editorId, entry.displayName, entry.meshName);
}

std::unordered_map<std::string, std::pair<std::string, std::vector<AddedObjectEntry>>>
AddedObjectsExporter::GroupEntriesByCell(
    const std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>>& entries)
{
    std::unordered_map<std::string, std::pair<std::string, std::vector<AddedObjectEntry>>> grouped;
    size_t skippedNoCell = 0;

    for (const auto& [formKey, data] : entries) {
        // Only process created objects
        if (!data->saveData.wasCreated) {
            continue;
        }

        // Use stored cell info from the registry (captured at registration time)
        std::string cellFormKey = data->saveData.cellFormKey;
        std::string cellEditorId = data->saveData.cellEditorId;

        // Try to resolve the reference to get live data
        RE::FormID runtimeFormId = FormKeyUtil::ResolveToRuntimeFormID(formKey);
        auto* form = runtimeFormId != 0 ? RE::TESForm::LookupByID(runtimeFormId) : nullptr;
        auto* ref = form ? form->As<RE::TESObjectREFR>() : nullptr;

        // If cell info wasn't stored, try to get it from the loaded reference
        if (cellFormKey.empty() && ref) {
            auto* cell = ref->GetParentCell();
            if (cell) {
                cellFormKey = FormKeyUtil::BuildFormKey(cell);
                const char* editorId = cell->GetFormEditorID();
                if (editorId && editorId[0] != '\0') {
                    cellEditorId = editorId;
                }
            }
        }

        if (cellFormKey.empty()) {
            spdlog::trace("AddedObjectsExporter: Could not determine cell for {} (cell not loaded, no stored cell info)", formKey);
            skippedNoCell++;
            continue;
        }

        // Convert to AddedObjectEntry using stored data and/or live reference
        RE::FormID baseFormId = 0;
        auto parsed = FormKeyUtil::ParseFormKey(data->saveData.baseFormKey);
        if (parsed) {
            baseFormId = FormKeyUtil::ResolveToRuntimeFormID(data->saveData.baseFormKey);
        }

        AddedObjectEntry addedEntry;
        if (ref) {
            // Reference is loaded - use live data
            addedEntry = ReferenceToEntry(ref, baseFormId);
        } else {
            // Reference not loaded - use stored transform data
            addedEntry = TransformToEntry(data->currentTransform, data->saveData.baseFormKey);
            spdlog::trace("AddedObjectsExporter: Using stored transform for {} (reference not loaded)", formKey);
        }

        if (addedEntry.baseFormString.empty()) {
            spdlog::warn("AddedObjectsExporter: Could not create entry for {} (no base form)", formKey);
            continue;
        }

        // Add to grouped map
        auto& cellGroup = grouped[cellFormKey];
        cellGroup.first = cellEditorId;  // Store editor ID
        cellGroup.second.push_back(std::move(addedEntry));
    }

    if (skippedNoCell > 0) {
        spdlog::info("AddedObjectsExporter: Skipped {} entries with no cell info (old save data or unloaded cells)",
            skippedNoCell);
    }

    spdlog::trace("AddedObjectsExporter: Grouped {} entries into {} cells",
        entries.size() - skippedNoCell, grouped.size());

    return grouped;
}

} // namespace Persistence
