/*
 * Xournal++
 *
 * Auto Shape Selection Tool
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <set>
#include <vector>

#include "model/Point.h"
#include "model/Stroke.h"

class Control;

namespace xoj::circuit {

class CustomShapeManager;

enum class ShapedElementRole {
    WireSegment,
    CornerWire,
    ComponentSymbol,
    NodeMarker
};

struct ShapedStrokeEntry {
    std::unique_ptr<Stroke> stroke;
    ShapedElementRole role = ShapedElementRole::WireSegment;
    std::vector<Point> terminalPins;
};

struct AutoShapePlan {
    std::vector<Stroke*> strokesToRemove;
    std::vector<ShapedStrokeEntry> shapedEntries;
    std::set<Stroke*> untouchedStrokes;
    std::vector<Point> fixedPins;
};

class AutoShapeSelection {
public:
    /**
     * Pure, UI-independent planning function for auto-shaping a set of strokes.
     */
    static auto computePlan(const std::vector<Stroke*>& candidates,
                            CustomShapeManager* customMgr) -> AutoShapePlan;

    /**
     * Auto-shape all applicable strokes within the currently active EditSelection.
     * Returns true if any stroke was recognized and transformed.
     */
    static auto autoShapeSelectedContent(Control* control) -> bool;
};

}  // namespace xoj::circuit
