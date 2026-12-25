#pragma once

#include <RE/Skyrim.h>

namespace PositioningUtil {

// Native engine functions for position/angle updates (from OMO)
// These properly update Havok collision bodies, unlike MoveTo_Impl
void SetPositionNative(RE::TESObjectREFR* ref, const RE::NiPoint3& position);
void SetAngleNative(RE::TESObjectREFR* ref, const RE::NiPoint3& angle);

// Counter-clockwise rotation around Z (reference angles run clockwise, see RotationMath.h)
RE::NiMatrix3 RotationAroundZ(float angle);

// Multiply two matrices
RE::NiMatrix3 MultiplyMatrices(const RE::NiMatrix3& a, const RE::NiMatrix3& b);

// Check if a collision layer is considered "static" (should be disabled during grab)
bool IsStaticCollisionLayer(RE::COL_LAYER layer);

// Collision state tracking for grab operations
struct CollisionState {
    RE::COL_LAYER originalLayer = RE::COL_LAYER::kUnidentified;
    bool wasDisabled = false;
};

// Disable collision on a static object during grab (prevents physics interference)
// Returns true if collision was disabled, false if object was not static
bool DisableCollision(RE::TESObjectREFR* ref, CollisionState& outState);

// Restore collision on an object after release
void RestoreCollision(RE::TESObjectREFR* ref, CollisionState& state);

// Move and turn an object during a grab (its collision may be disabled)
void ApplyTransformDuringGrab(RE::TESObjectREFR* ref, const RE::NiPoint3& position, const RE::NiPoint3& angles);

// Finalize position after restoring collision on static objects
// This is the key fix: Havok needs a position update AFTER collision is restored
// to properly sync the collision body with the visual mesh
void FinalizeStaticObjectPosition(RE::TESObjectREFR* ref, const RE::NiTransform& transform);

// Full MoveTo implementation for cell transitions (from OMO)
// This is the "nuclear option" that fully resets Havok state
void MoveTo(RE::TESObjectREFR* ref, RE::TESObjectCELL* cell, RE::TESWorldSpace* worldspace,
            const RE::NiPoint3& position, const RE::NiPoint3& angle);

} // namespace PositioningUtil
