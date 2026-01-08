#pragma once

#include <RE/N/NiTransform.h>
#include <string>
#include <vector>
#include <optional>
#include <unordered_map>
#include <filesystem>

namespace Persistence {

// Z-coordinate used for "deleted" references (far below the playable world)
// Skyrim's playable area is roughly Z: -30000 to +30000
constexpr float DELETED_REFERENCE_Z = -100000.0f;

// Represents a single transform entry in a BOS INI file
// Format: origRefID|posA(x,y,z),rotA(rx,ry,rz),scaleA(s)|100
struct BOSTransformEntry {
    std::string formKeyString;       // "0x10C0E3~Skyrim.esm"
    RE::NiPoint3 position;           // Absolute position
    RE::NiPoint3 rotation;           // Absolute rotation (degrees)
    float scale = 1.0f;              // Absolute scale

    // Metadata for comments (not serialized to INI line itself)
    std::string editorId;            // Editor ID of the reference (e.g., "WhiterunDragonStatue01")
    std::string displayName;         // Display name if available (e.g., "Dragon Statue")
    std::string meshName;            // Mesh/model name (e.g., "architecture/whiterun/wrdragonstatue01.nif")
    std::string pluginName;          // Source plugin (e.g., "Skyrim.esm")
    bool isDeleted = false;          // True if this is a "deleted" reference (moved below map)

    // Convert to BOS INI line format
    std::string ToIniLine() const;

    // Generate a comment line describing this entry
    std::string ToCommentLine() const;

    // Parse from BOS INI line (returns nullopt if invalid)
    static std::optional<BOSTransformEntry> FromIniLine(std::string_view line);
};

// Represents all entries for a single location's INI file
struct BOSLocationData {
    std::string locationName;
    std::string iniFileName;         // "VREditor_{locationName}_SWAP.ini"
    std::vector<BOSTransformEntry> entries;
};

// BaseObjectSwapperParser: Handles reading/writing BOS _SWAP.ini files
//
// Purpose:
// - Parse existing INI files to detect previously edited references
// - Write/update INI files with new transform data
// - Validate entries before writing
//
// File Format:
// - Files are named: VREditor_{location name}_SWAP.ini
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

    // Write a location's data to its INI file
    // Creates the file if it doesn't exist
    bool WriteLocationData(const BOSLocationData& data) const;

    // ========== Utilities ==========

    // Get the Data folder path
    std::filesystem::path GetDataFolderPath() const;

    // Build INI filename for a location
    // Sanitizes location name for filesystem safety
    static std::string BuildIniFileName(std::string_view locationName);

    // Sanitize a string for use in filename
    static std::string SanitizeForFilename(std::string_view input);

    // Format a float with reasonable precision (no trailing zeros)
    static std::string FormatFloat(float value);

    // Parse a property string like "posA(1.0,2.0,3.0),rotA(0,0,90),scaleA(1.5)"
    static bool ParsePropertyString(std::string_view props, BOSTransformEntry& entry);

private:
    BaseObjectSwapperParser() = default;
    ~BaseObjectSwapperParser() = default;
    BaseObjectSwapperParser(const BaseObjectSwapperParser&) = delete;
    BaseObjectSwapperParser& operator=(const BaseObjectSwapperParser&) = delete;
};

} // namespace Persistence
