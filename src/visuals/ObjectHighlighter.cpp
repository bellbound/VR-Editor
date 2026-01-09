#include "ObjectHighlighter.h"
#include "../log.h"

namespace ObjectHighlighter {

namespace {
    // Global state
    bool g_initialized = false;
    std::unordered_map<RE::NiAVObject*, HighlightedObject> g_highlightedObjects;

    // Secondary lookup by FormID - handles cases where NiAVObject* changes (physics objects, disable/enable)
    std::unordered_map<RE::FormID, RE::NiAVObject*> g_formIdToNode;

    // Apply emissive highlight to a single geometry
    void ApplyHighlightToGeometry(RE::BSGeometry* geom, HighlightedObject& tracked,
                                   const HighlightConfig& config) {
        if (!geom) return;

        auto& props = geom->GetGeometryRuntimeData().properties;
        auto* shaderProp = props[RE::BSGeometry::States::kEffect].get();

        if (!shaderProp) return;

        auto* lightingShader = netimmerse_cast<RE::BSLightingShaderProperty*>(shaderProp);
        if (!lightingShader) return;

        // Store original state if not already stored
        bool found = false;
        for (auto& state : tracked.originalStates) {
            if (state.shader.get() == lightingShader) {
                found = true;
                break;
            }
        }

        if (!found) {
            OriginalMaterialState state;
            state.shader.reset(lightingShader);
            if (lightingShader->emissiveColor) {
                state.originalEmissive = *lightingShader->emissiveColor;
            } else {
                state.originalEmissive = RE::NiColor(0.0f, 0.0f, 0.0f);
            }
            state.originalEmissiveMult = lightingShader->emissiveMult;
            state.hadEmissive = lightingShader->emissiveMult > 0.01f;
            tracked.originalStates.push_back(state);
        }

        // Apply highlight effect
        if (lightingShader->emissiveColor) {
            lightingShader->emissiveColor->red = config.color.red;
            lightingShader->emissiveColor->green = config.color.green;
            lightingShader->emissiveColor->blue = config.color.blue;
        }
        lightingShader->emissiveMult = config.emissiveMult;
    }

    // Restore original material state
    void RestoreMaterial(OriginalMaterialState& state) {
        if (!state.shader) return;

        auto* lightingShader = state.shader.get();
        if (lightingShader->emissiveColor) {
            *lightingShader->emissiveColor = state.originalEmissive;
        }
        lightingShader->emissiveMult = state.originalEmissiveMult;
    }

    // Traverse scenegraph and apply highlight
    void TraverseAndHighlight(RE::NiAVObject* obj, HighlightedObject& tracked,
                               const HighlightConfig& config) {
        if (!obj) return;

        // Check if this is geometry
        if (auto* geom = obj->AsGeometry()) {
            ApplyHighlightToGeometry(static_cast<RE::BSGeometry*>(geom), tracked, config);
        }

        // If it's a node, recurse into children
        if (auto* node = obj->AsNode()) {
            for (auto& child : node->GetChildren()) {
                if (child) {
                    TraverseAndHighlight(child.get(), tracked, config);
                }
            }
        }
    }

} // anonymous namespace

void Initialize() {
    if (g_initialized) {
        spdlog::warn("ObjectHighlighter already initialized");
        return;
    }

    g_highlightedObjects.clear();
    g_formIdToNode.clear();
    g_initialized = true;
    spdlog::info("ObjectHighlighter initialized");
}

void Shutdown() {
    if (!g_initialized) return;

    UnhighlightAll();
    g_initialized = false;
    spdlog::info("ObjectHighlighter shutdown");
}

bool Highlight(RE::NiAVObject* target, const HighlightConfig& config, RE::FormID formId) {
    if (!target) {
        spdlog::warn("ObjectHighlighter: Cannot highlight null target");
        return false;
    }

    // Check if already highlighted by node pointer
    if (g_highlightedObjects.contains(target)) {
        spdlog::trace("ObjectHighlighter: Target already highlighted");
        return true;
    }

    // Check if already highlighted by FormID (node pointer may have changed)
    // If so, unhighlight the old one first
    if (formId != 0 && g_formIdToNode.contains(formId)) {
        RE::NiAVObject* oldNode = g_formIdToNode[formId];
        if (oldNode != target) {
            spdlog::trace("ObjectHighlighter: FormID {:08X} was highlighted with different node, updating", formId);
            Unhighlight(oldNode);
        }
    }

    // Create tracking entry
    HighlightedObject tracked;
    tracked.target.reset(target);

    // Apply highlight
    TraverseAndHighlight(target, tracked, config);

    // Store in maps
    g_highlightedObjects[target] = std::move(tracked);
    if (formId != 0) {
        g_formIdToNode[formId] = target;
    }

    return true;
}

void Unhighlight(RE::NiAVObject* target) {
    if (!target) return;

    auto it = g_highlightedObjects.find(target);
    if (it == g_highlightedObjects.end()) {
        return;
    }

    // Restore all original materials
    for (auto& state : it->second.originalStates) {
        RestoreMaterial(state);
    }

    g_highlightedObjects.erase(it);

    // Also clean up the FormID mapping if this node was tracked there
    for (auto formIt = g_formIdToNode.begin(); formIt != g_formIdToNode.end(); ) {
        if (formIt->second == target) {
            formIt = g_formIdToNode.erase(formIt);
        } else {
            ++formIt;
        }
    }
}

void UnhighlightByFormId(RE::FormID formId) {
    if (formId == 0) return;

    auto it = g_formIdToNode.find(formId);
    if (it == g_formIdToNode.end()) {
        spdlog::trace("ObjectHighlighter: FormID {:08X} not found in highlight map", formId);
        return;
    }

    RE::NiAVObject* target = it->second;
    g_formIdToNode.erase(it);

    // Now unhighlight using the stored node pointer
    auto objIt = g_highlightedObjects.find(target);
    if (objIt != g_highlightedObjects.end()) {
        for (auto& state : objIt->second.originalStates) {
            RestoreMaterial(state);
        }
        g_highlightedObjects.erase(objIt);
        spdlog::trace("ObjectHighlighter: Unhighlighted FormID {:08X} via stored node pointer", formId);
    }
}

void UnhighlightAll() {
    for (auto& [target, tracked] : g_highlightedObjects) {
        for (auto& state : tracked.originalStates) {
            RestoreMaterial(state);
        }
    }
    g_highlightedObjects.clear();
    g_formIdToNode.clear();
    spdlog::trace("ObjectHighlighter: Unhighlighted all objects");
}

bool IsHighlighted(RE::NiAVObject* target) {
    return target && g_highlightedObjects.contains(target);
}

bool IsHighlightedByFormId(RE::FormID formId) {
    return formId != 0 && g_formIdToNode.contains(formId);
}

} // namespace ObjectHighlighter
