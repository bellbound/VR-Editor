#include "RotationMath.h"
#include <cmath>

namespace Util::RotationMath {

float ExtractZRotation(const RE::NiMatrix3& m)
{
    return std::atan2(m.entry[1][0], m.entry[0][0]);
}

RE::NiMatrix3 EulerToMatrix(const RE::NiPoint3& angles)
{
    float cx = std::cos(angles.x);
    float sx = std::sin(angles.x);
    float cy = std::cos(angles.y);
    float sy = std::sin(angles.y);
    float cz = std::cos(angles.z);
    float sz = std::sin(angles.z);

    RE::NiMatrix3 result;
    result.entry[0][0] = cy * cz;
    result.entry[0][1] = cy * sz;
    result.entry[0][2] = -sy;

    result.entry[1][0] = sx * sy * cz - cx * sz;
    result.entry[1][1] = sx * sy * sz + cx * cz;
    result.entry[1][2] = sx * cy;

    result.entry[2][0] = cx * sy * cz + sx * sz;
    result.entry[2][1] = cx * sy * sz - sx * cz;
    result.entry[2][2] = cx * cy;

    return result;
}

RE::NiPoint3 MatrixToEuler(const RE::NiMatrix3& m)
{
    RE::NiPoint3 angles;
    float cosY = std::sqrt(m.entry[1][2] * m.entry[1][2] + m.entry[2][2] * m.entry[2][2]);
    angles.y = std::atan2(-m.entry[0][2], cosY);

    if (cosY > 1e-4f) {
        angles.x = std::atan2(m.entry[1][2], m.entry[2][2]);
        angles.z = std::atan2(m.entry[0][1], m.entry[0][0]);
    } else {
        // Gimbal lock: X and Z turn about the same axis, so put everything into X
        angles.x = std::atan2(-m.entry[2][1], m.entry[1][1]);
        angles.z = 0.0f;
    }
    return angles;
}

RE::NiPoint3 SurfaceNormalToEuler(const RE::NiPoint3& normal, float yaw)
{
    // Solves EulerToMatrix's Z column (-sinY, sinX*cosY, cosX*cosY) = normal
    float cosY = std::sqrt(normal.y * normal.y + normal.z * normal.z);
    return RE::NiPoint3{
        cosY > 1e-4f ? std::atan2(normal.y, normal.z) : 0.0f,
        std::atan2(-normal.x, cosY),
        yaw
    };
}

RE::NiPoint3 Rotate(const RE::NiMatrix3& m, const RE::NiPoint3& p)
{
    return RE::NiPoint3{
        m.entry[0][0] * p.x + m.entry[0][1] * p.y + m.entry[0][2] * p.z,
        m.entry[1][0] * p.x + m.entry[1][1] * p.y + m.entry[1][2] * p.z,
        m.entry[2][0] * p.x + m.entry[2][1] * p.y + m.entry[2][2] * p.z
    };
}

RE::NiPoint3 RotatePointAroundZ(const RE::NiPoint3& point, const RE::NiPoint3& origin, float angle)
{
    float c = std::cos(angle);
    float s = std::sin(angle);

    // Translate to origin
    float dx = point.x - origin.x;
    float dy = point.y - origin.y;

    // Rotate
    float rx = dx * c - dy * s;
    float ry = dx * s + dy * c;

    // Translate back
    return RE::NiPoint3{
        origin.x + rx,
        origin.y + ry,
        point.z  // Z unchanged for rotation around Z axis
    };
}

float Normalize(RE::NiPoint3& v)
{
    float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len > 0.001f) {
        v.x /= len;
        v.y /= len;
        v.z /= len;
    }
    return len;
}

float Distance(const RE::NiPoint3& a, const RE::NiPoint3& b)
{
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float dz = b.z - a.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float DistanceSquared(const RE::NiPoint3& a, const RE::NiPoint3& b)
{
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float dz = b.z - a.z;
    return dx * dx + dy * dy + dz * dz;
}

} // namespace Util::RotationMath
