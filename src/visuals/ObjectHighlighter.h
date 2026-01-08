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
bool Highlight(RE::NiAVObject* target, const HighlightConfig& config = HighlightConfig{});

// Remove highlight from a mesh
void Unhighlight(RE::NiAVObject* target);

// Remove all highlights
void UnhighlightAll();

// Check if an object is currently highlighted
bool IsHighlighted(RE::NiAVObject* target);

} // namespace ObjectHighlighter
