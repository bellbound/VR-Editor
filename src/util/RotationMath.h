#pragma once

#include <RE/Skyrim.h>

namespace Util::RotationMath {

// Skyrim's convention for reference angles, as in the engine's Update3DPosition:
//   matrix = X(angle.x) * Y(angle.y) * Z(angle.z), column vectors, each CLOCKWISE.
// So a yaw of +a is a rotation by -a in the usual counter-clockwise maths.
// CommonLib's NiMatrix3::ToEulerAnglesXYZ is not usable: its fast atan2 flips the sign
// of angles below 45 degrees.
RE::NiMatrix3 EulerToMatrix(const RE::NiPoint3& angles);
RE::NiPoint3 MatrixToEuler(const RE::NiMatrix3& m);

// Angles that point an object's up axis along a unit surface normal, turned by yaw around it
RE::NiPoint3 SurfaceNormalToEuler(const RE::NiPoint3& normal, float yaw);

RE::NiPoint3 Rotate(const RE::NiMatrix3& m, const RE::NiPoint3& p);

// Counter-clockwise angle of a pure Z rotation (inverse of PositioningUtil::RotationAroundZ)
float ExtractZRotation(const RE::NiMatrix3& m);

// Rotate a point around the Z axis at a given origin
RE::NiPoint3 RotatePointAroundZ(const RE::NiPoint3& point, const RE::NiPoint3& origin, float angle);

// Normalize a vector in-place, returns original length
float Normalize(RE::NiPoint3& v);

// Calculate distance between two points
float Distance(const RE::NiPoint3& a, const RE::NiPoint3& b);

// Calculate squared distance between two points (faster, no sqrt)
float DistanceSquared(const RE::NiPoint3& a, const RE::NiPoint3& b);

} // namespace Util::RotationMath
