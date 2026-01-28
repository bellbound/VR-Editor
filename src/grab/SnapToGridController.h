#pragma once

#include "TransformSmoother.h"
#include <RE/Skyrim.h>

namespace Grab {

// Handles snap-to-grid position calculations with motion smoothing
// to prevent jarring transitions when objects snap to new grid cells.
//
// Design Notes:
// - Position snapping uses a world-aligned grid (snaps to multiples of gridSize)
// - Rotation snapping happens per-object in RemoteGrabTransformCalculator
//   to align each object's final world rotation to cardinal angles
// - Motion smoothing interpolates between grid cells to avoid jarring jumps
class SnapToGridController
{
public:
    // Configuration defaults
    static constexpr float kDefaultPositionGridSize = 10.0f;      // Position snaps to 10-unit grid
    static constexpr float kDefaultRotationGridDegrees = 15.0f;   // Rotation snaps to 15-degree increments
    static constexpr float kDefaultSmoothingSpeed = 17.0f;        // Smoothing interpolation speed

    // Enable/disable snap mode
    void SetEnabled(bool enabled);
    bool IsEnabled() const;

    // Configuration
    void SetPositionGridSize(float size);
    void SetRotationGridDegrees(float degrees);
    float GetPositionGridSize() const;
    float GetRotationGridDegrees() const;

    // Reset state (call when starting a new grab)
    void Reset();

    // Result of computing a smoothed snap
    struct SnapResult {
        RE::NiPoint3 position;  // Smoothed snapped position
        float zAngle;           // Smoothed Z angle (raw, not grid-snapped here)
    };

    // Main API: Compute smoothed snapped position and angle
    // When snap is enabled, positions are snapped to grid then smoothed
    // When snap is disabled, returns raw values unchanged
    // Parameters:
    //   rawPosition: The unsnapped center position
    //   rawAngle: The unsnapped Z rotation angle (radians)
    //   deltaTime: Frame delta time for smoothing
    // Returns: Smoothed display values (snapped if enabled)
    SnapResult ComputeSmoothedSnap(
        const RE::NiPoint3& rawPosition,
        float rawAngle,
        float deltaTime
    );

    // Static helpers (can be called without instance)
    // These are useful for one-off snapping calculations
    static RE::NiPoint3 SnapPositionToGrid(const RE::NiPoint3& pos, float gridSize);
    static float SnapAngleToGrid(float angleRad, float gridDegrees);

private:
    bool m_enabled = false;
    float m_positionGridSize = kDefaultPositionGridSize;
    float m_rotationGridDegrees = kDefaultRotationGridDegrees;

    TransformSmoother m_smoother;
    bool m_smootherInitialized = false;
};

} // namespace Grab
