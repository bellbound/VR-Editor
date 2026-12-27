#pragma once

#include "EntryMetadata.h"
#include <RE/N/NiTransform.h>
#include <string>
#include <vector>
#include <optional>
#include <unordered_map>
#include <filesystem>

namespace Persistence {

// Record flag for "Initially Disabled" - used for deleted references
// See: https://en.uesp.net/wiki/Skyrim_Mod:Mod_File_Format#Records
// When undeleting, we simply remove the flags() property (no need for flagsC)
constexpr uint32_t INITIALLY_DISABLED_FLAG = 0x00000800;

// Represents a single transform entry in a BOS INI file
// Format: origRefID|posA(x,y,z),rotA(rx,ry,rz),scaleA(percent)|100
//
// Comment format (above each entry):
// ; EditorId|DisplayName|MeshPath
struct BOSTransformEntry {
    std::string formKeyString;       // "0x10C0E3~Skyrim.esm"
    RE::NiPoint3 position;           // Absolute position
    RE::NiPoint3 rotation;           // Absolute rotation (degrees)
    float scale = 1.0f;              // Absolute scale

    // Metadata for comments (not serialized to INI line itself)
    // Uses shared EntryMetadata format for parsing/generation
    std::string editorId;            // Editor ID of the reference (e.g., "WhiterunDragonStatue01")
    std::string displayName;         // Display name if available (e.g., "Dragon Statue")
    std::string meshName;            // Mesh/model name (e.g., "architecture/whiterun/wrdragonstatue01.nif")
    std::string formTypeName;        // Form type code (e.g., "LIGH", "STAT") - fallback when other metadata unavailable
    bool isDeleted = false;          // True if this is a "deleted" reference (uses Initially Disabled flag)

    // Convert to BOS INI line format
    std::string ToIniLine() const;

    // Generate a comment line describing this entry
    // Uses unified pipe-separated format: ; EditorId|DisplayName|MeshPath
    std::string ToCommentLine() const;

    // Parse from BOS INI line (returns nullopt if invalid)
    // Also extracts plugin name from formKeyString
    static std::optional<BOSTransformEntry> FromIniLine(std::string_view line);

    // Apply metadata from a parsed comment line
    void ApplyMetadataFromComment(std::string_view commentLine);

    // Get metadata as EntryMetadata struct (for unified handling)
    EntryMetadata GetMetadata() const;

    // Set metadata from EntryMetadata struct
    void SetMetadata(const EntryMetadata& metadata);

    // Get plugin name extracted from formKeyString
    std::string GetPluginName() const;
};

// Represents all entries for a single cell's INI file
struct BOSCellData {
    std::string cellFormKey;         // "0x3C~Skyrim.esm"
    std::string cellEditorId;        // "WhiterunExterior01" (may be empty)
    std::string iniFileName;         // "VREditor_{cellId}_SWAP.ini"
    std::vector<BOSTransformEntry> entries;
};

// Data for writing a cell section (used for both single-file and per-cell modes)
struct CellSectionData {
    std::string cellFormKey;          // Cell's FormKey (e.g., "0x3C~Skyrim.esm")
    std::string cellEditorId;         // Cell's EditorID if available
    std::vector<BOSTransformEntry> entries;  // All entries for this cell
};

// BaseObjectSwapperParser: Handles reading/writing BOS _SWAP.ini files
//
// Purpose:
// - Parse existing INI files to detect previously edited references
// - Write/update INI files with new transform data
// - Validate entries before writing
//
// File Format:
// - Per-cell mode: VREditor_{cellId}_SWAP.ini per cell
// - Single-file mode: VREditor_SWAP.ini for all cells
// - Located in Data folder
// - Contains [Transforms] section with absolute position/rotation entries
class BaseObjectSwapperParser {
public:
    static BaseObjectSwapperParser* GetSingleton();

    // ========== Reading ==========

    // Parse a single INI file and return all transform entries
    // Returns empty vector if file doesn't exist or is empty
    std::vector<BOSTransformEntry> ParseIniFile(const std::filesystem::path& filePath) const;

    // Check if a specific reference exists in an INI file
    bool ContainsReference(const std::filesystem::path& filePath,
                          const std::string& formKeyString) const;

    // Get all VREditor_*_SWAP.ini files in Data folder
    std::vector<std::filesystem::path> FindAllVREditorIniFiles() const;

    // ========== Writing ==========

    // Write entries to an INI file
    // If file exists, merges with existing entries (updating duplicates)
    // Returns true on success
    bool WriteIniFile(const std::filesystem::path& filePath,
                      const std::vector<BOSTransformEntry>& entries) const;

    // Write a cell's data to its INI file
    // Creates the file if it doesn't exist
    bool WriteCellData(const BOSCellData& data) const;

    // Write multiple cells to a single consolidated INI file
    // Used when per-cell mode is disabled
    // File path is the consolidated file (e.g., Data/VREditor_SWAP.ini)
    bool WriteConsolidatedIniFile(const std::filesystem::path& filePath,
                                   const std::vector<CellSectionData>& cellSections) const;

    // Take a cell's edits out of the single file and of its own file. The game may hold the swap
    // files open, so the result goes to the latest files, which replace them at the next start.
    void RemoveCell(const std::string& cellEditorId, const std::string& cellFormKey) const;

    // ========== Content Generation Helpers ==========

    // Write the file header (title, description)
    // Does NOT write plugin list - that's per-cell in consolidated mode
    static void WriteFileHeader(std::ostream& out);

    // Write a cell section with header and all entries
    // cellName: The display name for the cell (editor ID or formkey)
    // cellFormKey: The stable FormKey for the cell
    // entries: The entries to write
    // plugins: Set of plugin names referenced by entries
    // out: The output stream to write to
    static void WriteCellSection(std::ostream& out,
                                  const std::string& cellName,
                                  const std::string& cellFormKey,
                                  const std::vector<const BOSTransformEntry*>& movedEntries,
                                  const std::vector<const BOSTransformEntry*>& deletedEntries,
                                  const std::set<std::string>& plugins);

    // ========== Utilities ==========

    // Get the Data folder path (where _SWAP.ini files live for BOS)
    std::filesystem::path GetDataFolderPath() const;

    // Get the VREditor subfolder path (Data/VREditor/)
    // This is where session files and other VREditor-specific files are stored
    // Creates the folder if it doesn't exist
    std::filesystem::path GetVREditorFolderPath() const;

    // Build INI filename for a cell (the main _SWAP.ini file BOS reads)
    // Uses cellEditorId if available, otherwise uses sanitized cellFormKey
    static std::string BuildIniFileName(std::string_view cellEditorId, std::string_view cellFormKey);

    // Build latest INI filename for a cell (the _SWAP_latest.ini file we write to during gameplay)
    // This file is not locked by BOS since it doesn't know about it
    // Located in Data/ folder alongside the main _SWAP.ini files
    static std::string BuildLatestIniFileName(std::string_view cellEditorId, std::string_view cellFormKey);

    // Get the latest file path corresponding to a swap file path
    // Both files are in Data/ folder: "VREditor_Whiterun_SWAP.ini" -> "VREditor_Whiterun_SWAP_latest.ini"
    static std::filesystem::path GetLatestFilePath(const std::filesystem::path& swapFilePath);

    // Get the swap file path corresponding to a latest file path
    // e.g., "VREditor_Whiterun_SWAP_latest.ini" -> "VREditor_Whiterun_SWAP.ini"
    static std::filesystem::path GetSwapFilePath(const std::filesystem::path& latestFilePath);

    // Apply any pending latest files to their corresponding swap files
    // Should be called on game start BEFORE BOS loads its INI files
    // This copies _SWAP_latest.ini contents to _SWAP.ini so BOS sees our changes
    void ApplyPendingLatestFiles() const;

    // Sanitize a string for use in filename
    static std::string SanitizeForFilename(std::string_view input);

    // Format a float with reasonable precision (no trailing zeros)
    static std::string FormatFloat(float value);

    // Parse a property string like "posA(1.0,2.0,3.0),rotA(0,0,90),scaleA(150)" (scaleA is percent)
    static bool ParsePropertyString(std::string_view props, BOSTransformEntry& entry);

private:
    bool WriteSections(const std::filesystem::path& path, const std::vector<CellSectionData>& sections) const;

    BaseObjectSwapperParser() = default;
    ~BaseObjectSwapperParser() = default;
    BaseObjectSwapperParser(const BaseObjectSwapperParser&) = delete;
    BaseObjectSwapperParser& operator=(const BaseObjectSwapperParser&) = delete;

    // Parse a consolidated INI file, returning entries grouped by cell FormKey
    // Reads "; Cell FormKey:" comments to determine cell associations
    // Returns map of cellFormKey -> (cellEditorId, entries)
    std::unordered_map<std::string, std::pair<std::string, std::vector<BOSTransformEntry>>>
    ParseConsolidatedIniFile(const std::filesystem::path& filePath) const;
};

} // namespace Persistence
