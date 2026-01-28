#include "SnapToGridController.h"
#include "../util/PositioningUtil.h"
#include "../util/RotationMath.h"
#include <cmath>

namespace Grab {

// Bring rotation math utilities into scope
using Util::RotationMath::ExtractZRotation;

void SnapToGridController::SetEnabled(bool enabled)
{
    m_enabled = enabled;
}

bool SnapToGridController::IsEnabled() const
{
    return m_enabled;
}

void SnapToGridController::SetPositionGridSize(float size)
{
    m_positionGridSize = size;
}

void SnapToGridController::SetRotationGridDegrees(float degrees)
{
    m_rotationGridDegrees = degrees;
}

float SnapToGridController::GetPositionGridSize() const
{
    return m_positionGridSize;
}

float SnapToGridController::GetRotationGridDegrees() const
{
    return m_rotationGridDegrees;
}

void SnapToGridController::Reset()
{
    m_smootherInitialized = false;
}

SnapToGridController::SnapResult SnapToGridController::ComputeSmoothedSnap(
    const RE::NiPoint3& rawPosition,
    float rawAngle,
    float deltaTime)
{
    SnapResult result;

    if (!m_enabled) {
        // Snap disabled - use raw values, reset smoother state
        result.position = rawPosition;
        result.zAngle = rawAngle;
        m_smootherInitialized = false;
        return result;
    }

    // Position snapping: snap to world-aligned grid cells
    // Note: Rotation grid snapping is NOT done here - it happens per-object
    // in RemoteGrabTransformCalculator to align each object's final world rotation
    RE::NiPoint3 snapTargetCenter = SnapPositionToGrid(rawPosition, m_positionGridSize);

    // Initialize snap smoother if this is the first frame with snap enabled
    if (!m_smootherInitialized) {
        RE::NiTransform initialSnap;
        initialSnap.translate = snapTargetCenter;
        // Use raw angle for smoother - rotation grid snapping happens per-object
        initialSnap.rotate = PositioningUtil::RotationAroundZ(rawAngle);
        initialSnap.scale = 1.0f;
        m_smoother.SetCurrent(initialSnap);
        m_smootherInitialized = true;
    }

    // Set target and update snap smoother
    RE::NiTransform snapTarget;
    snapTarget.translate = snapTargetCenter;
    // Raw angle passed to smoother - final world rotation snapping is per-object
    snapTarget.rotate = PositioningUtil::RotationAroundZ(rawAngle);
    snapTarget.scale = 1.0f;

    m_smoother.SetSpeed(kDefaultSmoothingSpeed);
    m_smoother.SetTarget(snapTarget);
    m_smoother.Update(deltaTime);

    // Use smoothed snap values
    RE::NiTransform smoothedSnap = m_smoother.GetCurrent();
    result.position = smoothedSnap.translate;
    result.zAngle = ExtractZRotation(smoothedSnap.rotate);

    return result;
}

RE::NiPoint3 SnapToGridController::SnapPositionToGrid(const RE::NiPoint3& pos, float gridSize)
{
    return RE::NiPoint3{
        std::round(pos.x / gridSize) * gridSize,
        std::round(pos.y / gridSize) * gridSize,
        std::round(pos.z / gridSize) * gridSize
    };
}

float SnapToGridController::SnapAngleToGrid(float angleRad, float gridDegrees)
{
    float gridRad = gridDegrees * (3.14159265f / 180.0f);
    return std::round(angleRad / gridRad) * gridRad;
}

} // namespace Grab
