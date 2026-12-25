#include "PositioningUtil.h"
#include "RotationMath.h"
#include "../log.h"
#include <cmath>

namespace PositioningUtil {

void SetPositionNative(RE::TESObjectREFR* ref, const RE::NiPoint3& position)
{
    if (!ref) return;
    using func_t = void(RE::TESObjectREFR*, const RE::NiPoint3&);
    REL::Relocation<func_t> func{RELOCATION_ID(19363, 19790)};
    func(ref, position);
}

void SetAngleNative(RE::TESObjectREFR* ref, const RE::NiPoint3& angle)
{
    if (!ref) return;
    using func_t = void(RE::TESObjectREFR*, const RE::NiPoint3&);
    REL::Relocation<func_t> func{RELOCATION_ID(19359, 19786)};
    func(ref, angle);
}

RE::NiMatrix3 RotationAroundZ(float angle)
{
    RE::NiMatrix3 result;
    float c = std::cos(angle);
    float s = std::sin(angle);

    result.entry[0][0] = c;
    result.entry[0][1] = -s;
    result.entry[0][2] = 0.0f;

    result.entry[1][0] = s;
    result.entry[1][1] = c;
    result.entry[1][2] = 0.0f;

    result.entry[2][0] = 0.0f;
    result.entry[2][1] = 0.0f;
    result.entry[2][2] = 1.0f;

    return result;
}

RE::NiMatrix3 MultiplyMatrices(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
{
    RE::NiMatrix3 result;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            result.entry[i][j] =
                a.entry[i][0] * b.entry[0][j] +
                a.entry[i][1] * b.entry[1][j] +
                a.entry[i][2] * b.entry[2][j];
        }
    }
    return result;
}

bool IsStaticCollisionLayer(RE::COL_LAYER layer)
{
    switch (layer) {
        case RE::COL_LAYER::kUnidentified:
        case RE::COL_LAYER::kStatic:
        case RE::COL_LAYER::kTrees:
        case RE::COL_LAYER::kAnimStatic:
        case RE::COL_LAYER::kTerrain:
        case RE::COL_LAYER::kTrap:
        case RE::COL_LAYER::kGround:
        case RE::COL_LAYER::kPortal:
            return true;
        default:
            return false;
    }
}

bool DisableCollision(RE::TESObjectREFR* ref, CollisionState& outState)
{
    outState.wasDisabled = false;
    outState.originalLayer = RE::COL_LAYER::kUnidentified;

    if (!ref) return false;

    auto* node = ref->Get3D();
    if (!node) return false;

    outState.originalLayer = node->GetCollisionLayer();

    if (IsStaticCollisionLayer(outState.originalLayer)) {
        node->SetCollisionLayer(RE::COL_LAYER::kNonCollidable);
        outState.wasDisabled = true;
        spdlog::info("PositioningUtil: Disabled collision on {:08X} (was layer {})",
            ref->GetFormID(), static_cast<int>(outState.originalLayer));
        return true;
    }

    spdlog::trace("PositioningUtil: {:08X} layer {} is not static, skipping collision disable",
        ref->GetFormID(), static_cast<int>(outState.originalLayer));
    return false;
}

void RestoreCollision(RE::TESObjectREFR* ref, CollisionState& state)
{
    if (!ref || !state.wasDisabled) return;

    auto* node = ref->Get3D();
    if (!node) return;

    auto currentLayer = node->GetCollisionLayer();
    if (currentLayer != state.originalLayer) {
        node->SetCollisionLayer(state.originalLayer);
        spdlog::info("PositioningUtil: Restored collision on {:08X} to layer {}",
            ref->GetFormID(), static_cast<int>(state.originalLayer));
    }

    state.wasDisabled = false;
}

void ApplyTransformDuringGrab(RE::TESObjectREFR* ref, const RE::NiPoint3& position, const RE::NiPoint3& angles)
{
    if (!ref || !ref->Get3D()) return;

    // Update3DPosition rebuilds the node from the game data, so set both first
    SetPositionNative(ref, position);
    SetAngleNative(ref, angles);
    ref->Update3DPosition(true);
}

void FinalizeStaticObjectPosition(RE::TESObjectREFR* ref, const RE::NiTransform& transform)
{
    if (!ref) return;

    // KEY FIX: After restoring collision, we need to do a final position update
    // to sync the Havok collision body with the visual mesh.
    //
    // OMO uses ref->SetPosition(ref->GetPosition()) which calls the CommonLib
    // wrapper that does additional Havok sync. We replicate this behavior.
    //
    // The native SetPositionNative alone doesn't fully sync Havok when collision
    // was previously disabled.

    RE::NiPoint3 angles = Util::RotationMath::MatrixToEuler(transform.rotate);

    // Use the CommonLib SetPosition/SetAngle which may do additional sync
    ref->SetPosition(transform.translate);
    ref->SetAngle(angles);

    // Final 3D position update
    ref->Update3DPosition(true);

    spdlog::info("PositioningUtil: Finalized static object {:08X} position for Havok sync",
        ref->GetFormID());
}

void MoveTo(RE::TESObjectREFR* ref, RE::TESObjectCELL* cell, RE::TESWorldSpace* worldspace,
            const RE::NiPoint3& position, const RE::NiPoint3& angle)
{
    if (!ref) return;

    using func_t = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*,
                        RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
    REL::Relocation<func_t> func{RELOCATION_ID(56227, 56626)};
    func(ref, RE::ObjectRefHandle(), cell, worldspace, position, angle);
}

} // namespace PositioningUtil
