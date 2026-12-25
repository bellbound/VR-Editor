#pragma once

#include "TransformSmoother.h"
#include <RE/Skyrim.h>

namespace Grab {

// Grid aligned to two objects: A is the origin, one axis runs through B, and both lie on grid points
struct GridOverride {
    RE::NiPoint3 offset{0, 0, 0};   // Grid origin
    RE::NiPoint3 scale{1, 1, 1};    // Cell size per grid axis, as a multiple of the configured size
    float direction = 0.0f;         // Counter-clockwise turn of the grid around world Z, radians
    float rotationOffset = 0.0f;    // Rotation steps start at A's yaw, radians
    bool active = false;
};

// Handles snap-to-grid position calculations with motion smoothing
// to prevent jarring transitions when objects snap to new grid cells.
//
// Design Notes:
// - Position snapping uses a world-aligned grid (snaps to multiples of gridSize)
// - Rotation snapping aligns the first grabbed object's yaw; the group turns with it
// - Motion smoothing interpolates between grid cells to avoid jarring jumps
// - Grid Override: Can align grid to two reference positions (selection-based alignment)
class SnapToGridController
{
public:
    // Configuration defaults
    static constexpr float kDefaultPositionGridSize = 20.0f;      // Position snaps to 20-unit grid
    static constexpr int kDefaultRotationSnapStops = 24;          // Rotation snaps to 24 stops (15°)
    static constexpr float kDefaultRotationGridDegrees = 360.0f / kDefaultRotationSnapStops;
    static constexpr float kDefaultSmoothingSpeed = 16.0f;        // Smoothing interpolation speed

    // Enable/disable snap mode
    void SetEnabled(bool enabled);
    bool IsEnabled() const;
    bool IsRotationSnappingEnabled() const;

    // Configuration
    void SetPositionGridSize(float size);
    void SetRotationGridDegrees(float degrees);
    float GetPositionGridSize() const;
    float GetRotationGridDegrees() const;

    // Snap a reference yaw (radians) to the rotation steps, or to those of the override
    float SnapYaw(float yaw) const;

    // Grid Override - align grid to two reference positions
    // When override is active, the grid is offset and scaled to match selection positions
    bool HasGridOverride() const;
    const GridOverride& GetGridOverride() const;
    void SetGridOverride(const GridOverride& override);
    void ClearGridOverride();

    // Compute a grid override that aligns grid points to two positions
    // Parameters:
    //   posA: First reference position (grid will pass through this point)
    //   posB: Second reference position (grid will also pass through this point)
    //   rotationA: Z rotation of first object (rotation steps will align to this)
    // Returns: GridOverride that aligns the grid to both positions
    static GridOverride ComputeGridOverride(
        const RE::NiPoint3& posA,
        const RE::NiPoint3& posB,
        float rotationA
    );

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

    // Snap position directly to grid without motion smoothing.
    // Use this for finalization (on grab release) to get the exact grid position
    // that matches what ComputeSmoothedSnap converges toward.
    // Handles grid override if active.
    RE::NiPoint3 SnapToFinal(const RE::NiPoint3& rawPosition) const;

private:
    RE::NiPoint3 SnapPosition(const RE::NiPoint3& pos) const;

    bool m_enabled = false;
    float m_positionGridSize = kDefaultPositionGridSize;
    float m_rotationGridDegrees = kDefaultRotationGridDegrees;

    // Grid override for selection-based alignment
    GridOverride m_gridOverride;

    TransformSmoother m_smoother;
    bool m_smootherInitialized = false;
};

} // namespace Grab
