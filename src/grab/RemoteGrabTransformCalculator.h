#pragma once

#include <RE/Skyrim.h>
#include <vector>

namespace Grab {

struct RemoteGrabObject;

struct ComputedObjectTransform {
    RE::NiTransform transform;
    RE::NiPoint3 eulerAngles;      // Same rotation as transform.rotate, as reference angles
    bool groundSnapped = false;
};

// Where the grabbed group is, relative to how it was picked up
struct GroupPlacement {
    RE::NiPoint3 center;
    float angle = 0.0f;            // Counter-clockwise turn around world Z, radians
    RE::NiMatrix3 handRotation;    // Precise rotation by the left hand, on top of the turn
    float scale = 1.0f;            // Multiplier on the initial scale
};

// Places one object of the grabbed group. The preview, the undo record and the final
// position all use this, so they agree.
class RemoteGrabTransformCalculator
{
public:
    // groundRayIgnored: the grabbed objects, so none of them counts as ground
    static ComputedObjectTransform Calculate(
        const RemoteGrabObject& obj,
        const GroupPlacement& placement,
        bool groundSnap,
        const std::vector<RE::TESObjectREFR*>& groundRayIgnored
    );
};

} // namespace Grab
