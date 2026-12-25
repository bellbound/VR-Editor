#include "SnapToGridController.h"
#include "../config/ConfigOptions.h"
#include "../config/ConfigStorage.h"
#include "../util/PositioningUtil.h"
#include "../util/RotationMath.h"
#include <algorithm>
#include <cmath>

namespace Grab {

// Bring rotation math utilities into scope
using Util::RotationMath::ExtractZRotation;

namespace {

float ClampPositionGridSize(float size)
{
    return std::clamp(size, 5.0f, 128.0f);
}

int ClampRotationSnapStops(int stops)
{
    return std::clamp(stops, 1, 360);
}

float GetPositionGridSizeFromConfig()
{
    auto* config = Config::ConfigStorage::GetSingleton();
    if (!config || !config->IsInitialized()) {
        return SnapToGridController::kDefaultPositionGridSize;
    }

    float size = config->GetFloat(Config::Options::kPositionGridSize,
        SnapToGridController::kDefaultPositionGridSize);
    return ClampPositionGridSize(size);
}

bool GetRotationSnappingEnabledFromConfig()
{
    auto* config = Config::ConfigStorage::GetSingleton();
    if (!config || !config->IsInitialized()) {
        return true;
    }

    return config->GetInt(Config::Options::kRotationSnappingEnabled, 1) != 0;
}

int GetRotationSnapStopsFromConfig()
{
    auto* config = Config::ConfigStorage::GetSingleton();
    if (!config || !config->IsInitialized()) {
        return SnapToGridController::kDefaultRotationSnapStops;
    }

    int stops = config->GetInt(Config::Options::kRotationSnappingStops,
        SnapToGridController::kDefaultRotationSnapStops);
    return ClampRotationSnapStops(stops);
}

float GetRotationGridDegreesFromConfig()
{
    int stops = GetRotationSnapStopsFromConfig();
    if (stops <= 0) {
        stops = SnapToGridController::kDefaultRotationSnapStops;
    }
    return 360.0f / static_cast<float>(stops);
}

} // namespace

void SnapToGridController::SetEnabled(bool enabled)
{
    m_enabled = enabled;
}

bool SnapToGridController::IsEnabled() const
{
    return m_enabled;
}

bool SnapToGridController::IsRotationSnappingEnabled() const
{
    return GetRotationSnappingEnabledFromConfig();
}

void SnapToGridController::SetPositionGridSize(float size)
{
    float clamped = ClampPositionGridSize(size);
    auto* config = Config::ConfigStorage::GetSingleton();
    if (config && config->IsInitialized()) {
        config->SetFloat(Config::Options::kPositionGridSize, clamped);
    }
    m_positionGridSize = clamped;
}

void SnapToGridController::SetRotationGridDegrees(float degrees)
{
    if (degrees <= 0.0f) {
        return;
    }

    int stops = static_cast<int>(std::round(360.0f / degrees));
    stops = ClampRotationSnapStops(stops);
    auto* config = Config::ConfigStorage::GetSingleton();
    if (config && config->IsInitialized()) {
        config->SetInt(Config::Options::kRotationSnappingStops, stops);
    }
    m_rotationGridDegrees = 360.0f / static_cast<float>(stops);
}

float SnapToGridController::GetPositionGridSize() const
{
    return GetPositionGridSizeFromConfig();
}

float SnapToGridController::GetRotationGridDegrees() const
{
    return GetRotationGridDegreesFromConfig();
}

float SnapToGridController::SnapYaw(float yaw) const
{
    float step = GetRotationGridDegreesFromConfig() * (3.14159265f / 180.0f);
    float offset = m_gridOverride.active ? m_gridOverride.rotationOffset : 0.0f;
    return std::round((yaw - offset) / step) * step + offset;
}

void SnapToGridController::Reset()
{
    m_smootherInitialized = false;
}

bool SnapToGridController::HasGridOverride() const
{
    return m_gridOverride.active;
}

const GridOverride& SnapToGridController::GetGridOverride() const
{
    return m_gridOverride;
}

void SnapToGridController::SetGridOverride(const GridOverride& override)
{
    m_gridOverride = override;
    m_gridOverride.active = true;
    // Reset smoother to immediately apply new grid alignment
    m_smootherInitialized = false;
}

void SnapToGridController::ClearGridOverride()
{
    m_gridOverride = GridOverride{};  // Reset to default (active = false)
    // Reset smoother to apply default grid
    m_smootherInitialized = false;
}

GridOverride SnapToGridController::ComputeGridOverride(
    const RE::NiPoint3& posA,
    const RE::NiPoint3& posB,
    float rotationA)
{
    GridOverride result;
    result.offset = posA;
    result.rotationOffset = rotationA;
    result.active = true;

    const float gridSize = GetPositionGridSizeFromConfig();

    // Closest cell size to the configured one that fits the distance a whole number of times.
    // Less than half a cell apart counts as level: a tiny cell would switch snapping off.
    auto fitScale = [gridSize](float distance) {
        float cells = std::round(std::abs(distance) / gridSize);
        return cells >= 1.0f ? std::abs(distance) / (cells * gridSize) : 1.0f;
    };

    const float dx = posB.x - posA.x;
    const float dy = posB.y - posA.y;
    const float horizontal = std::sqrt(dx * dx + dy * dy);
    if (horizontal >= gridSize * 0.5f) {
        result.direction = std::atan2(dy, dx);
        result.scale.x = result.scale.y = fitScale(horizontal);
    }
    result.scale.z = fitScale(posB.z - posA.z);
    return result;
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

    RE::NiPoint3 snapTargetCenter = SnapPosition(rawPosition);

    // Initialize snap smoother if this is the first frame with snap enabled
    if (!m_smootherInitialized) {
        RE::NiTransform initialSnap;
        initialSnap.translate = snapTargetCenter;
        // Use raw angle for smoother - the rotation grid is applied by RemoteGrabController
        initialSnap.rotate = PositioningUtil::RotationAroundZ(rawAngle);
        initialSnap.scale = 1.0f;
        m_smoother.SetCurrent(initialSnap);
        m_smootherInitialized = true;
    }

    // Set target and update snap smoother
    RE::NiTransform snapTarget;
    snapTarget.translate = snapTargetCenter;
    // Raw angle passed to smoother - the rotation grid is applied by RemoteGrabController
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

RE::NiPoint3 SnapToGridController::SnapToFinal(const RE::NiPoint3& rawPosition) const
{
    return m_enabled ? SnapPosition(rawPosition) : rawPosition;
}

RE::NiPoint3 SnapToGridController::SnapPosition(const RE::NiPoint3& pos) const
{
    const GridOverride& grid = m_gridOverride;  // An inactive one is the plain world grid
    const float size = GetPositionGridSizeFromConfig();
    auto snap = [size](float value, float scale) { return std::round(value / (size * scale)) * (size * scale); };

    RE::NiPoint3 local = Util::RotationMath::Rotate(PositioningUtil::RotationAroundZ(-grid.direction), pos - grid.offset);
    local = {snap(local.x, grid.scale.x), snap(local.y, grid.scale.y), snap(local.z, grid.scale.z)};
    return Util::RotationMath::Rotate(PositioningUtil::RotationAroundZ(grid.direction), local) + grid.offset;
}

} // namespace Grab
