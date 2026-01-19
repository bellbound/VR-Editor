#pragma once

#include <RE/Skyrim.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <shared_mutex>

namespace Persistence {

// Data stored for each created object
// Note: We store base form ID and transform, NOT the ref ID
// because refs are deleted on save and respawned dynamically
struct TrackedCreatedObject {
    RE::FormID baseFormId = 0;        // Base object for spawning
    std::string cellFormKey;          // Which cell it belongs to
    RE::NiPoint3 position;            // World position
    RE::NiPoint3 rotation;            // Rotation in degrees (for spawning)
    float scale = 1.0f;               // Object scale

    // Transient ref handle - safely tracks the object while it exists in world
    // Uses handle system to avoid dangling pointers when engine deletes refs
    // Used for deletion, NOT for persistence
    RE::ObjectRefHandle currentRefHandle;

    // Generate unique key for deduplication (position-based)
    std::string GetUniqueKey() const;
};

// CreatedObjectTracker: Tracks all dynamically created objects for streaming
//
// Purpose:
// - Track objects created during session (copies, gallery spawns, INI spawns)
// - Delete all tracked objects before game save (so they don't pollute save file)
// - Respawn objects in player's current cell after save (prevent visual pop)
// - Spawn/despawn objects on cell enter/leave
//
// Lifecycle:
// - Objects are added when created (CopyHandler, Gallery, AddedObjectsSpawner)
// - Objects are removed when deleted (DeleteHandler)
// - On pre-save: All objects deleted from world
// - On post-save: Objects in player's cell respawned
// - On cell enter: Objects for that cell spawned
// - On cell leave: Objects for that cell deleted
//
// Note: This is separate from ChangedObjectRegistry which handles INI export.
// This tracker handles the runtime spawning/despawning.
class CreatedObjectTracker {
public:
    static CreatedObjectTracker* GetSingleton();

    // ========== Object Tracking ==========

    // Add a created object to tracking
    // Called by CopyHandler, Gallery, AddedObjectsSpawner after creating a ref
    void Add(RE::TESObjectREFR* ref, RE::FormID baseFormId, const std::string& cellFormKey);

    // Remove an object from tracking (e.g., when deleted by user)
    // Matches by currentRefHandle
    void Remove(RE::TESObjectREFR* ref);

    // Remove by unique key (position-based)
    void RemoveByKey(const std::string& key);

    // Check if an object at this position is already tracked
    bool IsTracked(const std::string& cellFormKey, const RE::NiPoint3& position) const;

    // ========== Save Hooks ==========

    // Called before game save - deletes all objects from world
    // Returns the player's current cell FormKey for post-save respawn
    std::string OnPreSave();

    // Called after game save - respawns objects in the specified cell
    void OnPostSave(const std::string& playerCellFormKey);

    // ========== Cell Events ==========

    // Spawn all tracked objects for a cell (called on cell enter)
    void SpawnForCell(const std::string& cellFormKey, RE::TESObjectCELL* cell);

    // Delete all tracked objects for a cell (called on cell leave)
    void DeleteForCell(const std::string& cellFormKey);

    // ========== Query ==========

    // Get count of tracked objects
    size_t GetCount() const;

    // Get count of objects in a specific cell
    size_t GetCountForCell(const std::string& cellFormKey) const;

    // ========== Lifecycle ==========

    // Clear all tracking (called on game revert/new game)
    void Clear();

private:
    CreatedObjectTracker() = default;
    ~CreatedObjectTracker() = default;
    CreatedObjectTracker(const CreatedObjectTracker&) = delete;
    CreatedObjectTracker& operator=(const CreatedObjectTracker&) = delete;

    // Spawn a single object, returns the new ref
    RE::TESObjectREFR* SpawnObject(TrackedCreatedObject& obj, RE::TESObjectCELL* cell);

    // Delete a single object from the world
    void DeleteObject(TrackedCreatedObject& obj);

    // Get cell from FormKey
    RE::TESObjectCELL* ResolveCellFromFormKey(const std::string& cellFormKey) const;

    // ========== Data ==========

    // All tracked objects, indexed by cell FormKey for fast lookup
    std::unordered_map<std::string, std::vector<TrackedCreatedObject>> m_objectsByCell;

    // Thread safety
    mutable std::shared_mutex m_mutex;
};

} // namespace Persistence
