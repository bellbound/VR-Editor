#pragma once

#include "RE/Skyrim.h"
#include <unordered_map>
#include <vector>

namespace ObjectHighlighter {

// Configuration for the highlight effect
struct HighlightConfig {
    RE::NiColor color{0.0f, 1.0f, 0.5f};  // Bright green by default
    float emissiveMult = 2.0f;             // Glow intensity
};

// Stores original material state for restoration
struct OriginalMaterialState {
    RE::NiPointer<RE::BSLightingShaderProperty> shader;
    RE::NiColor originalEmissive;
    float originalEmissiveMult;
    bool hadEmissive;
};

// Tracks highlighted geometry
struct HighlightedObject {
    RE::NiPointer<RE::NiAVObject> target;
    std::vector<OriginalMaterialState> originalStates;
};

// Initialize the highlighter system
void Initialize();

// Shutdown and cleanup
void Shutdown();

// Highlight a mesh with emissive glow effect
// Returns true if successfully highlighted
// formId is optional but recommended - allows unhighlighting even if NiAVObject* changes
bool Highlight(RE::NiAVObject* target, const HighlightConfig& config = HighlightConfig{}, RE::FormID formId = 0);

// Remove highlight from a mesh (by node pointer)
void Unhighlight(RE::NiAVObject* target);

// Remove highlight by FormID (preferred - handles cases where NiAVObject* may have changed)
void UnhighlightByFormId(RE::FormID formId);

// Remove all highlights
void UnhighlightAll();

// Check if an object is currently highlighted
bool IsHighlighted(RE::NiAVObject* target);
bool IsHighlightedByFormId(RE::FormID formId);

} // namespace ObjectHighlighter
