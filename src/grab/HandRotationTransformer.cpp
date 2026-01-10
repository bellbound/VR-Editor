#include "HandRotationTransformer.h"
#include "../util/VRNodes.h"
#include "../util/PositioningUtil.h"
#include "../log.h"
#include <cmath>

namespace Grab {

void HandRotationTransformer::Start(bool forLeftHand)
{
    m_forLeftHand = forLeftHand;
    m_startHandRotation = GetHandRotation();
    m_rawRotationDelta = RE::NiMatrix3();  // Identity
    m_smoothedRotation = RE::NiMatrix3();  // Identity
    m_isActive = true;

    spdlog::trace("HandRotationTransformer: Started for {} hand", forLeftHand ? "left" : "right");
}

void HandRotationTransformer::Update(float deltaTime)
{
    if (!m_isActive) {
        return;
    }

    // Get current hand rotation
    RE::NiMatrix3 currentHandRotation = GetHandRotation();

    // Calculate delta: how much the hand has rotated since Start()
    // delta = current * inverse(start)
    RE::NiMatrix3 startInverse = InvertRotation(m_startHandRotation);
    RE::NiMatrix3 handDelta = MultiplyRotations(currentHandRotation, startInverse);

    // INVERT the rotation: we want the object to rotate opposite to hand movement
    // This makes the control feel more intuitive (like steering a wheel)
    m_rawRotationDelta = InvertRotation(handDelta);

    // Smooth the rotation using exponential interpolation
    // This prevents jerky movement
    if (deltaTime > 0.0f && deltaTime < 0.1f) {
        float t = 1.0f - std::exp(-m_smoothingSpeed * deltaTime);
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;

        m_smoothedRotation = TransformSmoother::LerpRotation(m_smoothedRotation, m_rawRotationDelta, t);
    }
}

void HandRotationTransformer::Finish()
{
    if (!m_isActive) {
        return;
    }

    // "Bake in" the current smoothed rotation into the accumulated rotation
    // This prevents the rotation from snapping back when we release the trigger
    m_accumulatedRotation = MultiplyRotations(m_smoothedRotation, m_accumulatedRotation);

    // Reset for next gesture
    m_rawRotationDelta = RE::NiMatrix3();
    m_smoothedRotation = RE::NiMatrix3();
    m_isActive = false;

    spdlog::trace("HandRotationTransformer: Finished, rotation baked into accumulated");
}

RE::NiPoint3 HandRotationTransformer::GetEulerDelta() const
{
    return PositioningUtil::MatrixToEulerAngles(m_smoothedRotation);
}

RE::NiPoint3 HandRotationTransformer::GetAccumulatedEulerDelta() const
{
    return PositioningUtil::MatrixToEulerAngles(m_accumulatedRotation);
}

void HandRotationTransformer::Reset()
{
    m_isActive = false;
    m_startHandRotation = RE::NiMatrix3();
    m_rawRotationDelta = RE::NiMatrix3();
    m_smoothedRotation = RE::NiMatrix3();
    m_accumulatedRotation = RE::NiMatrix3();
}

RE::NiMatrix3 HandRotationTransformer::GetHandRotation() const
{
    RE::NiAVObject* hand = m_forLeftHand ? VRNodes::GetLeftHand() : VRNodes::GetRightHand();
    if (hand) {
        return hand->world.rotate;
    }
    return RE::NiMatrix3();  // Identity
}

RE::NiMatrix3 HandRotationTransformer::InvertRotation(const RE::NiMatrix3& m)
{
    // For rotation matrices, the inverse is the transpose
    RE::NiMatrix3 result;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            result.entry[i][j] = m.entry[j][i];
        }
    }
    return result;
}

RE::NiMatrix3 HandRotationTransformer::MultiplyRotations(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
{
    return PositioningUtil::MultiplyMatrices(a, b);
}

} // namespace Grab
