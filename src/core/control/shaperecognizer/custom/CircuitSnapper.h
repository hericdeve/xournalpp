/*
 * Xournal++
 *
 * Circuit Component Geometric Snapper & Lead Stretcher
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <vector>

#include "CircuitFeatureClassifier.h"
#include "CircuitTemplate.h"
#include "control/tools/SnapToGridInputHandler.h"
#include "model/Point.h"
#include "model/Stroke.h"

namespace xoj::circuit {

class CircuitSnapper {
public:
    static auto snapCircuit(const CircuitTemplate* tpl, const Point& startPt, const Point& endPt,
                            const Stroke* styleSource, bool orthoSnap = true,
                            SnapToGridInputHandler* snappingHandler = nullptr,
                            double bodyStartRatio = 0.0, double bodyEndRatio = 0.0) -> std::unique_ptr<Stroke>;

    static auto snapCircuitComposite(const CircuitTemplate* tpl, const Point& startPt, const Point& endPt,
                                    const Stroke* styleSource, bool orthoSnap = true,
                                    SnapToGridInputHandler* snappingHandler = nullptr,
                                    double bodyStartRatio = 0.0, double bodyEndRatio = 0.0)
            -> std::vector<std::unique_ptr<Stroke>>;

    static auto snapBjtTransistor(const BjtTransistorMatch& match, const Stroke* styleSource)
            -> std::vector<std::unique_ptr<Stroke>>;

    static auto snapMosfetTransistor(const MosfetTransistorMatch& match, const Stroke* styleSource)
            -> std::vector<std::unique_ptr<Stroke>>;

    static auto snapParallelCapacitor(const ParallelCapacitorMatch& match, const Stroke* styleSource)
            -> std::vector<std::unique_ptr<Stroke>>;

    static auto snapAngle(double angle, double cardinalTolerance = 0.44, double diagonalTolerance = 0.14) -> double;
};

}  // namespace xoj::circuit
