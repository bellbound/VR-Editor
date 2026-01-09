#include "BaseObjectSwapperExporter.h"
#include "FormKeyUtil.h"
#include "../log.h"
#include <RE/T/TESObjectREFR.h>
#include <RE/T/TESForm.h>
#include <RE/T/TESModel.h>
#include <RE/E/ExtraTextDisplayData.h>
#include <cmath>

namespace Persistence {

namespace {
    // Helper to format form ID as hex string
    std::string FormatFormID(RE::FormID formId) {
        char buffer[16];
        snprintf(buffer, sizeof(buffer), "%08X", formId);
        return buffer;
    }

    // Helper to get a usable identifier for a form (editor ID preferred, else form ID)
    std::string GetFormIdentifier(RE::TESForm* form) {
        if (!form) return "";

        // Prefer editor ID
        const char* editorId = form->GetFormEditorID();
        if (editorId && editorId[0] != '\0') {
            return editorId;
        }

        // Fall back to form ID
        return FormatFormID(form->GetFormID());
    }

    // Get a fallback location name from form key when locationName is empty
    std::string GetFallbackLocationName(const std::string& formKey) {
        RE::FormID runtimeFormId = FormKeyUtil::ResolveToRuntimeFormID(formKey);
        if (runtimeFormId == 0) {
            return "Unknown";
        }

        auto* form = RE::TESForm::LookupByID(runtimeFormId);
        auto* ref = form ? form->As<RE::TESObjectREFR>() : nullptr;
        if (!ref) {
            return "Unknown";
        }

        // Try current location
        auto* location = ref->GetCurrentLocation();
        if (location) {
            const char* name = location->GetFullName();
            if (name && name[0] != '\0') {
                return name;
            }
            std::string identifier = GetFormIdentifier(location);
            if (!identifier.empty()) {
                return identifier;
            }
        }

        // Try parent cell
        auto* cell = ref->GetParentCell();
        if (cell) {
            // Try cell's parent location display name + cell form ID
            auto* cellLocation = cell->GetLocation();
            if (cellLocation) {
                const char* cellLocName = cellLocation->GetFullName();
                if (cellLocName && cellLocName[0] != '\0') {
                    return std::string(cellLocName) + "_" + FormatFormID(cell->GetFormID());
                }
            }

            // Use cell's identifier (editor ID or form ID)
            std::string cellIdentifier = GetFormIdentifier(cell);
            if (!cellIdentifier.empty()) {
                return cellIdentifier;
            }
        }

        return "Unknown";
    }
} // anonymous namespace

BaseObjectSwapperExporter* BaseObjectSwapperExporter::GetSingleton()
{
    static BaseObjectSwapperExporter instance;
    return &instance;
}

size_t BaseObjectSwapperExporter::ExportPendingChanges()
{
    auto* registry = ChangedObjectRegistry::GetSingleton();
    auto pendingEntries = registry->GetPendingExportEntries();

    if (pendingEntries.empty()) {
        spdlog::trace("BaseObjectSwapperExporter: No pending changes to export");
        return 0;
    }

    size_t exported = ExportEntries(pendingEntries);

    // Clear pending flags on success
    if (exported > 0) {
        registry->ClearPendingExportFlags();
    }

    return exported;
}

size_t BaseObjectSwapperExporter::ExportEntries(
    const std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>>& entries)
{
    if (entries.empty()) {
        return 0;
    }

    // Group entries by location
    auto groupedEntries = GroupEntriesByLocation(entries);

    auto* parser = BaseObjectSwapperParser::GetSingleton();
    size_t totalExported = 0;

    for (const auto& [locationName, bosEntries] : groupedEntries) {
        std::string iniFileName = BaseObjectSwapperParser::BuildIniFileName(locationName);
        auto dataPath = parser->GetDataFolderPath();
        auto filePath = dataPath / iniFileName;

        if (parser->WriteIniFile(filePath, bosEntries)) {
            totalExported += bosEntries.size();
            spdlog::info("BaseObjectSwapperExporter: Wrote {} entries to {}",
                bosEntries.size(), iniFileName);
        } else {
            spdlog::error("BaseObjectSwapperExporter: Failed to write {}", iniFileName);
        }
    }

    spdlog::info("BaseObjectSwapperExporter: Exported {} entries to {} INI files",
        totalExported, groupedEntries.size());

    return totalExported;
}

BOSTransformEntry BaseObjectSwapperExporter::TransformToBOSEntry(
    const std::string& formKey,
    const RE::NiTransform& transform,
    bool isDeleted)
{
    BOSTransformEntry entry;
    entry.formKeyString = formKey;
    entry.isDeleted = isDeleted;

    // Try to get position/rotation from game data (ref->data) instead of NiTransform.
    // BOS writes to ref->data.location and ref->data.angle, so we must read from
    // the same source to avoid coordinate mismatches between scene graph and game data.
    RE::FormID runtimeFormId = FormKeyUtil::ResolveToRuntimeFormID(formKey);
    auto* form = runtimeFormId != 0 ? RE::TESForm::LookupByID(runtimeFormId) : nullptr;
    auto* ref = form ? form->As<RE::TESObjectREFR>() : nullptr;

    if (ref) {
        // Use game data (matches what BOS will write to)
        entry.position = ref->GetPosition();

        // Convert game data angles (radians) to degrees for INI
        constexpr float RAD_TO_DEG = 180.0f / 3.14159265358979323846f;
        RE::NiPoint3 angleRad = ref->GetAngle();
        entry.rotation = RE::NiPoint3(
            angleRad.x * RAD_TO_DEG,
            angleRad.y * RAD_TO_DEG,
            angleRad.z * RAD_TO_DEG
        );

        // Use scale from game data
        entry.scale = ref->GetScale();
    } else {
        // Fallback to NiTransform if reference not available (shouldn't normally happen)
        entry.position = transform.translate;
        entry.rotation = MatrixToEulerDegrees(transform.rotate);
        entry.scale = transform.scale;

        spdlog::warn("BaseObjectSwapperExporter: Could not resolve {} to reference, using NiTransform fallback",
            formKey);
    }

    // Populate metadata from game data
    PopulateEntryMetadata(entry);

    return entry;
}

void BaseObjectSwapperExporter::PopulateEntryMetadata(BOSTransformEntry& entry)
{
    // Parse the form key to get plugin name
    auto parsed = FormKeyUtil::ParseFormKey(entry.formKeyString);
    if (parsed) {
        entry.pluginName = parsed->pluginName;
    }

    // Try to resolve to runtime FormID and get reference info
    RE::FormID runtimeFormId = FormKeyUtil::ResolveToRuntimeFormID(entry.formKeyString);
    if (runtimeFormId == 0) {
        spdlog::trace("BaseObjectSwapperExporter: Could not resolve {} to runtime FormID",
            entry.formKeyString);
        return;
    }

    // Look up the form
    auto* form = RE::TESForm::LookupByID(runtimeFormId);
    if (!form) {
        spdlog::trace("BaseObjectSwapperExporter: Form {:08X} not found", runtimeFormId);
        return;
    }

    // Get editor ID
    const char* editorId = form->GetFormEditorID();
    if (editorId && editorId[0] != '\0') {
        entry.editorId = editorId;
    }

    // Try to get display name if it's a reference
    auto* ref = form->As<RE::TESObjectREFR>();
    if (ref) {
        // Get the display name (respects ExtraTextDisplayData)
        const char* displayName = ref->GetDisplayFullName();
        if (displayName && displayName[0] != '\0') {
            entry.displayName = displayName;
        }

        // Get base object for additional metadata
        auto* baseObj = ref->GetBaseObject();
        if (baseObj) {
            // If no editor ID on reference, try to get it from base object
            if (entry.editorId.empty()) {
                const char* baseEditorId = baseObj->GetFormEditorID();
                if (baseEditorId && baseEditorId[0] != '\0') {
                    entry.editorId = baseEditorId;
                }
            }

            // Get mesh name from base object's model
            auto* model = baseObj->As<RE::TESModel>();
            if (model) {
                const char* modelPath = model->GetModel();
                if (modelPath && modelPath[0] != '\0') {
                    entry.meshName = modelPath;
                }
            }
        }
    }

    spdlog::trace("BaseObjectSwapperExporter: Metadata for {}: editorId='{}', name='{}', mesh='{}', plugin='{}'",
        entry.formKeyString, entry.editorId, entry.displayName, entry.meshName, entry.pluginName);
}

RE::NiPoint3 BaseObjectSwapperExporter::MatrixToEulerDegrees(const RE::NiMatrix3& matrix)
{
    // Use CommonLib's built-in conversion method
    RE::NiPoint3 eulerRadians;
    matrix.ToEulerAnglesXYZ(eulerRadians);

    // Convert radians to degrees
    constexpr float RAD_TO_DEG = 180.0f / 3.14159265358979323846f;

    return RE::NiPoint3(
        eulerRadians.x * RAD_TO_DEG,
        eulerRadians.y * RAD_TO_DEG,
        eulerRadians.z * RAD_TO_DEG
    );
}

std::unordered_map<std::string, std::vector<BOSTransformEntry>>
BaseObjectSwapperExporter::GroupEntriesByLocation(
    const std::vector<std::pair<std::string, const ChangedObjectRuntimeData*>>& entries)
{
    std::unordered_map<std::string, std::vector<BOSTransformEntry>> grouped;
    size_t skippedCreated = 0;

    for (const auto& [formKey, data] : entries) {
        // Skip objects that were created by this mod (e.g., via copy/duplicate)
        // BOS is for modifying existing world objects, not for spawning new ones
        if (data->saveData.wasCreated) {
            skippedCreated++;
            spdlog::trace("BaseObjectSwapperExporter: Skipping created object {} (not suitable for BOS)",
                formKey);
            continue;
        }

        // Determine location name (derive from form key if not set)
        std::string location = data->locationName;
        if (location.empty()) {
            location = GetFallbackLocationName(formKey);
        }

        // Convert to BOS entry, passing the deleted flag from save data
        BOSTransformEntry bosEntry = TransformToBOSEntry(
            formKey,
            data->currentTransform,
            data->saveData.wasDeleted
        );

        grouped[location].push_back(std::move(bosEntry));
    }

    if (skippedCreated > 0) {
        spdlog::info("BaseObjectSwapperExporter: Skipped {} created objects (not exportable to BOS)",
            skippedCreated);
    }

    spdlog::trace("BaseObjectSwapperExporter: Grouped {} entries into {} locations",
        entries.size() - skippedCreated, grouped.size());

    return grouped;
}

} // namespace Persistence
