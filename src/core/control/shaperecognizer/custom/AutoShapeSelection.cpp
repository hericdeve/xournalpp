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

#include "AutoShapeSelection.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <set>
#include <vector>

#include "CircuitDecomposer.h"
#include "CircuitFeatureClassifier.h"
#include "control/Control.h"
#include "control/shaperecognizer/ShapeRecognizer.h"
#include "control/shaperecognizer/custom/CircuitSnapper.h"
#include "control/shaperecognizer/custom/CustomShapeManager.h"
#include "control/tools/EditSelection.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "model/Document.h"
#include "model/ElementInsertionPosition.h"
#include "model/Layer.h"
#include "model/PageRef.h"
#include "model/Stroke.h"
#include "model/XojPage.h"
#include "undo/DeleteUndoAction.h"
#include "undo/GroupUndoAction.h"
#include "undo/InsertUndoAction.h"
#include "undo/RecognizerUndoAction.h"
#include "undo/UndoRedoHandler.h"
#include "util/Rectangle.h"
#include "util/i18n.h"

namespace xoj::circuit {

namespace {

auto pointToSegmentDist(const Point& p, const Point& a, const Point& b, Point* outProj = nullptr) -> double {
    double dx = b.x - a.x;
    double dy = b.y - a.y;
    double lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-6) {
        if (outProj) *outProj = a;
        return p.lineLengthTo(a);
    }
    double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / lenSq, 0.0, 1.0);
    Point proj(a.x + t * dx, a.y + t * dy);
    if (outProj) *outProj = proj;
    return p.lineLengthTo(proj);
}

/**
 * Snaps a stroke into a straight line if its points deviate minimally from the chord connecting its ends.
 */
auto snapStraightWire(const Stroke* stroke) -> std::unique_ptr<Stroke> {
    const size_t count = stroke->getPointCount();
    if (count < 2) {
        return nullptr;
    }

    // Protection: NEVER flatten a stroke that has alternating oscillations or resembles a component
    auto featClass = CircuitFeatureClassifier::classify(stroke);
    if (featClass == CircuitFeatureClass::ResistorIeee || featClass == CircuitFeatureClass::Inductor ||
        featClass == CircuitFeatureClass::SineWave || featClass == CircuitFeatureClass::Ground ||
        featClass == CircuitFeatureClass::Arrow) {
        return nullptr;
    }

    auto feat = CircuitFeatureClassifier::extractFeatures(stroke);
    if (feat.alternatingExtremaCount >= 2 || feat.positivePeakCount >= 2 || feat.negativeValleyCount >= 2) {
        return nullptr;
    }

    const Point& p0 = stroke->getPoint(0);
    const Point& p1 = stroke->getPoint(count - 1);
    const double dx = p1.x - p0.x;
    const double dy = p1.y - p0.y;
    const double chordLen = std::hypot(dx, dy);

    if (chordLen < 12.0) {
        return nullptr;
    }

    // Check maximum perpendicular distance of points to the chord
    double maxPerpDist = 0.0;
    for (size_t i = 1; i + 1 < count; ++i) {
        const Point& pt = stroke->getPoint(i);
        const double perpDist = std::abs((p1.y - p0.y) * pt.x - (p1.x - p0.x) * pt.y + p1.x * p0.y - p1.y * p0.x) / chordLen;
        maxPerpDist = std::max(maxPerpDist, perpDist);
    }

    // Allow natural hand waviness (up to 10px or 8% of chord) on straight wires
    if (maxPerpDist > std::min(10.0, chordLen * 0.08) || feat.sinuosity > 1.15) {
        return nullptr;
    }

    // Snap to 0 deg or 90 deg if close (Manhattan wire routing)
    double angle = std::atan2(dy, dx);
    const double snapThreshold = 25.0 * (M_PI / 180.0);
    Point endPt = p1;

    if (std::abs(angle) < snapThreshold || std::abs(std::abs(angle) - M_PI) < snapThreshold) {
        endPt.y = p0.y;
    } else if (std::abs(std::abs(angle) - M_PI / 2.0) < snapThreshold) {
        endPt.x = p0.x;
    }

    auto out = std::make_unique<Stroke>(*stroke);
    std::vector<Point> pts;
    pts.push_back(p0);
    pts.push_back(endPt);
    out->setPointVector(std::move(pts));
    return out;
}

/**
 * Snaps an L-shaped corner wire into two orthogonal perpendicular segments.
 */
auto snapCornerWire(const Stroke* stroke) -> std::unique_ptr<Stroke> {
    const size_t count = stroke->getPointCount();
    if (count < 4) {
        return nullptr;
    }

    auto featClass = CircuitFeatureClassifier::classify(stroke);
    if (featClass == CircuitFeatureClass::ResistorIeee || featClass == CircuitFeatureClass::Inductor ||
        featClass == CircuitFeatureClass::Ground || featClass == CircuitFeatureClass::Arrow) {
        return nullptr;
    }

    const Point& p0 = stroke->getPoint(0);
    const Point& p1 = stroke->getPoint(count - 1);
    const double chordLen = std::hypot(p1.x - p0.x, p1.y - p0.y);
    if (chordLen < 22.0) {
        return nullptr;
    }

    // Find point of maximum perpendicular distance from the start-to-end chord
    double maxDist = 0.0;
    size_t cornerIdx = 0;
    for (size_t i = 1; i + 1 < count; ++i) {
        const Point& pt = stroke->getPoint(i);
        const double d = std::abs((p1.y - p0.y) * pt.x - (p1.x - p0.x) * pt.y + p1.x * p0.y - p1.y * p0.x) / chordLen;
        if (d > maxDist) {
            maxDist = d;
            cornerIdx = i;
        }
    }

    if (maxDist < 12.0 || cornerIdx == 0 || cornerIdx + 1 >= count) {
        return nullptr;
    }

    const Point& pc = stroke->getPoint(cornerIdx);

    // Form orthogonal corner: either (p0.x, p1.y) or (p1.x, p0.y)
    Point cornerA(p0.x, p1.y);
    Point cornerB(p1.x, p0.y);
    const double distA = std::hypot(pc.x - cornerA.x, pc.y - cornerA.y);
    const double distB = std::hypot(pc.x - cornerB.x, pc.y - cornerB.y);

    Point chosenCorner = (distA < distB) ? cornerA : cornerB;
    const double bestDist = std::min(distA, distB);

    if (bestDist > std::min(28.0, chordLen * 0.28)) {
        return nullptr;
    }

    // Verify each leg of the L-wire does not deviate excessively from its orthogonal segment
    const auto& pts = stroke->getPointVector();
    for (size_t i = 0; i <= cornerIdx; ++i) {
        if (pointToSegmentDist(pts[i], p0, chosenCorner) > 14.0) return nullptr;
    }
    for (size_t i = cornerIdx; i < count; ++i) {
        if (pointToSegmentDist(pts[i], chosenCorner, p1) > 14.0) return nullptr;
    }

    auto out = std::make_unique<Stroke>(*stroke);
    std::vector<Point> outPts;
    outPts.push_back(p0);
    outPts.push_back(chosenCorner);
    outPts.push_back(p1);
    out->setPointVector(std::move(outPts));
    return out;
}

/**
 * Detects hand-drawn multi-stroke ground symbols:
 *   1. A vertical stem stroke with 2 to 4 short horizontal strokes beneath it, OR
 *   2. 2 to 4 descending horizontal bars stacked under an existing wire or component.
 */
struct MultiStrokeGround {
    Stroke* stem = nullptr;
    std::vector<Stroke*> bars;
    Point topPt{0.0, 0.0};
    Point bottomPt{0.0, 0.0};
};

auto detectMultiStrokeGrounds(const std::vector<Stroke*>& candidates,
                              const std::set<Stroke*>& excluded = {}) -> std::vector<MultiStrokeGround> {
    std::vector<MultiStrokeGround> grounds;
    std::set<Stroke*> consumed = excluded;

    // Phase 1: Stem + Bars (either an explicit vertical stem OR the vertical bottom tail of a already-consumed component dogleg!)
    for (Stroke* s1: candidates) {
        if (!s1 || s1->getPointCount() < 2) continue;
        const auto& pts1 = s1->getPointVector();
        bool s1AlreadyConsumed = (consumed.count(s1) > 0);
        Point topP = pts1.front();
        Point botP = pts1.back();
        if (!s1AlreadyConsumed) {
            auto box1 = s1->getBoundingBox();
            double dx = pts1.back().x - pts1.front().x;
            double dy = pts1.back().y - pts1.front().y;
            double dist = std::hypot(dx, dy);
            // Must be strictly vertical (width <= 8px) — never consume a slanted BJT dogleg as a ground stem!
            if (dist < 6.0 || dist > 140.0 || box1.width > std::max(7.5, dist * 0.20)) continue;
            double angle = std::atan2(dy, dx);
            bool isDownwards = (std::abs(angle - M_PI / 2.0) < 0.25);
            bool isUpwards = (std::abs(angle + M_PI / 2.0) < 0.25);
            if (!isDownwards && !isUpwards) continue;
            auto s1Feat = CircuitFeatureClassifier::extractFeatures(s1);
            if (s1Feat.sinuosity > 1.15 || s1Feat.alternatingExtremaCount > 0) continue;
            topP = isDownwards ? pts1.front() : pts1.back();
            botP = isDownwards ? pts1.back() : pts1.front();
        } else {
            // If s1 was already consumed (e.g. BJT emitter dogleg), check all points of s1 to find the lowest point
            botP = pts1.front();
            for (const auto& pt: pts1) {
                if (pt.y > botP.y) botP = pt;
            }
            topP = botP;
        }

        // Look for horizontal bars beneath botP
        std::vector<Stroke*> matchingBars;
        for (Stroke* s2: candidates) {
            if (s2 == s1 || consumed.count(s2) || s2->getPointCount() < 2) continue;
            auto box2 = s2->getBoundingBox();
            double bLen = box2.width;
            // Require ground bars in Phase 1 to have width < 28px (never consume a 30-40px wire lead!)
            if (bLen < 2.5 || bLen > 28.0 || box2.height > std::max(5.5, bLen * 0.55)) continue;
            // Never consume a closed loop (e.g. open terminal ring) as a ground bar!
            const auto& pts2 = s2->getPointVector();
            if (pts2.size() >= 6 && pts2.front().lineLengthTo(pts2.back()) <= std::hypot(box2.width, box2.height) * 0.55) continue;

            Point barCenter(box2.x + box2.width * 0.5, box2.y + box2.height * 0.5);
            if (std::abs(barCenter.x - botP.x) > 16.0) continue;

            double vertDist = barCenter.y - botP.y;
            if (vertDist >= -4.0 && vertDist <= 30.0) {
                matchingBars.push_back(s2);
            }
        }

        if (matchingBars.size() >= 2 && matchingBars.size() <= 4) {
            std::sort(matchingBars.begin(), matchingBars.end(), [](Stroke* a, Stroke* b) {
                return a->getBoundingBox().y < b->getBoundingBox().y;
            });

            // Verify top bar is close to botP (within 18px vertically)
            if (matchingBars.front()->getBoundingBox().y - botP.y > 18.0) continue;

            // Verify top bar is strictly wider than bottom bar (descending ground pyramid)
            double topW = matchingBars.front()->getBoundingBox().width;
            double botW = matchingBars.back()->getBoundingBox().width;
            if (topW <= botW + 1.5) continue;

            // Also include any small 3rd/4th ground bar directly below matchingBars.back() (even if w < 2.5px)
            for (Stroke* sExtra: candidates) {
                if (!sExtra || consumed.count(sExtra) ||
                    std::find(matchingBars.begin(), matchingBars.end(), sExtra) != matchingBars.end())
                    continue;
                auto bE = sExtra->getBoundingBox();
                if (bE.width <= botW + 4.0 && bE.height <= 6.0 &&
                    std::abs((bE.x + bE.width * 0.5) - botP.x) <= 18.0 &&
                    bE.y >= matchingBars.back()->getBoundingBox().y &&
                    bE.y - matchingBars.back()->getBoundingBox().y <= 18.0) {
                    matchingBars.push_back(sExtra);
                }
            }

            MultiStrokeGround g;
            g.stem = s1AlreadyConsumed ? nullptr : s1;
            g.bars = matchingBars;
            double topBarY = matchingBars.front()->getBoundingBox().y;
            double botBarY = matchingBars.back()->getBoundingBox().y + matchingBars.back()->getBoundingBox().height;
            g.topPt = s1AlreadyConsumed ? Point(botP.x, std::min(botP.y, topBarY - 6.0)) : topP;
            g.bottomPt = Point(botP.x, std::max(botBarY, g.topPt.y + 12.0));
            grounds.push_back(g);

            if (!s1AlreadyConsumed) consumed.insert(s1);
            for (auto* b: matchingBars) {
                consumed.insert(b);
            }
        }
    }

    // Phase 2: Direct horizontal bar stack without an explicit separate stem stroke
    std::vector<Stroke*> remainingHori;
    for (Stroke* s: candidates) {
        if (!s || consumed.count(s) || s->getPointCount() < 2) continue;
        auto box = s->getBoundingBox();
        double w = box.width;
        double h = box.height;
        const auto& pts = s->getPointVector();
        if (pts.size() >= 6 && pts.front().lineLengthTo(pts.back()) <= std::hypot(w, h) * 0.55) continue;
        if (w >= 2.5 && w <= 45.0 && h <= std::max(5.5, w * 0.55)) {
            remainingHori.push_back(s);
        }
    }

    std::sort(remainingHori.begin(), remainingHori.end(), [](Stroke* a, Stroke* b) {
        return a->getBoundingBox().y < b->getBoundingBox().y;
    });

    for (size_t i = 0; i < remainingHori.size(); ++i) {
        Stroke* bTop = remainingHori[i];
        if (consumed.count(bTop)) continue;

        auto boxTop = bTop->getBoundingBox();
        double centerX = boxTop.x + boxTop.width * 0.5;
        std::vector<Stroke*> stack;
        stack.push_back(bTop);

        for (size_t j = i + 1; j < remainingHori.size(); ++j) {
            Stroke* bNext = remainingHori[j];
            if (consumed.count(bNext)) continue;

            auto boxNext = bNext->getBoundingBox();
            double nextCenterX = boxNext.x + boxNext.width * 0.5;
            double dy = boxNext.y - stack.back()->getBoundingBox().y;

            if (std::abs(nextCenterX - centerX) <= 16.0 && dy >= 1.5 && dy <= 22.0) {
                stack.push_back(bNext);
                if (stack.size() == 3) break;
            }
        }

        if (stack.size() >= 2) {
            double topW = stack.front()->getBoundingBox().width;
            double botW = stack.back()->getBoundingBox().width;
            if (topW <= botW + 1.5) continue;

            // Require at least 3 stacked horizontal bars when there is no explicit vertical stem stroke!
            // (2 parallel horizontal strokes without a stem are a capacitor or wire pair, NOT a ground!)
            for (size_t j = 0; j < remainingHori.size(); ++j) {
                Stroke* bExtra = remainingHori[j];
                if (consumed.count(bExtra) || std::find(stack.begin(), stack.end(), bExtra) != stack.end()) continue;
                auto boxE = bExtra->getBoundingBox();
                double eCenterX = boxE.x + boxE.width * 0.5;
                double dyE = boxE.y - stack.back()->getBoundingBox().y;
                if (std::abs(eCenterX - centerX) <= 16.0 && dyE >= 1.0 && dyE <= 18.0 && boxE.width <= botW + 3.0) {
                    stack.push_back(bExtra);
                }
            }
            if (stack.size() < 3) continue;

            MultiStrokeGround g;
            g.stem = nullptr;
            g.bars = stack;
            double topY = stack.front()->getBoundingBox().y;
            double botY = stack.back()->getBoundingBox().y + stack.back()->getBoundingBox().height;
            g.topPt = Point(centerX, std::min(topY - 6.0, topY - (botY - topY) * 0.4));
            g.bottomPt = Point(centerX, std::max(botY, g.topPt.y + 12.0));
            grounds.push_back(g);

            for (auto* b: stack) {
                consumed.insert(b);
            }
        }
    }

    return grounds;
}

/**
 * Snaps an interior stroke inside an AC source circle into a clean mathematical sine wave.
 */
auto snapSineWave(const Stroke* stroke, const Point& circleCenter, double circleRadius) -> std::unique_ptr<Stroke> {
    if (!stroke || stroke->getPointCount() < 4) return nullptr;

    auto featClass = CircuitFeatureClassifier::classify(stroke);
    auto feat = CircuitFeatureClassifier::extractFeatures(stroke);

    if (featClass != CircuitFeatureClass::SineWave &&
        !(feat.positivePeakCount >= 1 && feat.negativeValleyCount >= 1 && feat.alternatingExtremaCount <= 3)) {
        return nullptr;
    }

    auto box = stroke->getBoundingBox();
    Point strokeCenter(box.x + box.width * 0.5, box.y + box.height * 0.5);

    if (strokeCenter.lineLengthTo(circleCenter) > circleRadius * 0.60) {
        return nullptr;
    }

    double waveWidth = std::clamp(circleRadius * 1.1, 10.0, circleRadius * 1.6);
    double waveHeight = std::clamp(circleRadius * 0.45, 4.0, circleRadius * 0.70);

    auto out = std::make_unique<Stroke>(*stroke);
    std::vector<Point> pts;
    constexpr int NUM_PTS = 25;
    for (int i = 0; i <= NUM_PTS; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(NUM_PTS);
        double x = (circleCenter.x - waveWidth * 0.5) + t * waveWidth;
        double y = circleCenter.y - std::sin(t * 2.0 * M_PI) * waveHeight;
        pts.emplace_back(x, y);
    }
    out->setPointVector(std::move(pts));
    return out;
}

/**
 * Phase 6: Unified Node-Graph Junction & Orthogonal Wire Layout
 * Aligns wire endpoints and corner vertices to component pins, node markers, T-junctions,
 * and shared wire junctions without distorting component symbols or tilting orthogonal wires.
 */
void resolveCircuitWireTopology(AutoShapePlan& plan) {
    // 1. Collect all fixed pins (from NodeMarkers, ComponentSymbols, and untouched clean geometric strokes)
    std::vector<Point> fixedPins = plan.fixedPins;
    for (const auto& entry: plan.shapedEntries) {
        if (entry.role == ShapedElementRole::ComponentSymbol || entry.role == ShapedElementRole::NodeMarker) {
            for (const auto& pin: entry.terminalPins) {
                fixedPins.push_back(pin);
            }
        }
    }

    // 2. Dock wire endpoints (both 2-point straight wires and 3-point L-corner wires) to nearby fixedPins
    constexpr double PIN_DOCK_RADIUS = 24.0;
    for (auto& entry: plan.shapedEntries) {
        if (entry.role != ShapedElementRole::WireSegment && entry.role != ShapedElementRole::CornerWire) {
            continue;
        }
        Stroke* s = entry.stroke.get();
        if (!s || s->getPointCount() < 2) continue;

        auto pts = s->getPointVector();
        bool changed = false;

        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            Point& pt = (endIdx == 0) ? pts.front() : pts.back();
            double bestDist = PIN_DOCK_RADIUS;
            const Point* bestPin = nullptr;
            for (const auto& pin: fixedPins) {
                double d = pt.lineLengthTo(pin);
                if (d <= bestDist) {
                    bestDist = d;
                    bestPin = &pin;
                }
            }
            if (bestPin) {
                pt = *bestPin;
                changed = true;
            }
        }

        if (changed) {
            if (pts.size() == 2) {
                // Re-orthogonalize 2-point wire if close to horizontal/vertical
                double dx = pts[1].x - pts[0].x;
                double dy = pts[1].y - pts[0].y;
                if (std::abs(dx) >= std::abs(dy) * 2.5) {
                    // Check if one end is pinned to a fixedPin
                    bool startPinned = false, endPinned = false;
                    for (const auto& pin: fixedPins) {
                        if (pts[0].lineLengthTo(pin) < 1.0) startPinned = true;
                        if (pts[1].lineLengthTo(pin) < 1.0) endPinned = true;
                    }
                    if (startPinned && !endPinned) pts[1].y = pts[0].y;
                    else if (endPinned && !startPinned) pts[0].y = pts[1].y;
                } else if (std::abs(dy) >= std::abs(dx) * 2.5) {
                    bool startPinned = false, endPinned = false;
                    for (const auto& pin: fixedPins) {
                        if (pts[0].lineLengthTo(pin) < 1.0) startPinned = true;
                        if (pts[1].lineLengthTo(pin) < 1.0) endPinned = true;
                    }
                    if (startPinned && !endPinned) pts[1].x = pts[0].x;
                    else if (endPinned && !startPinned) pts[0].x = pts[1].x;
                }
            } else if (pts.size() == 3) {
                // Keep L-corner strictly orthogonal when endpoints dock to pins!
                double d0x = std::abs(pts[1].x - pts[0].x);
                double d0y = std::abs(pts[1].y - pts[0].y);
                if (d0x < d0y) {
                    // First leg is vertical, second leg is horizontal
                    pts[1].x = pts[0].x;
                    pts[1].y = pts[2].y;
                } else {
                    // First leg is horizontal, second leg is vertical
                    pts[1].y = pts[0].y;
                    pts[1].x = pts[2].x;
                }
            }
            s->setPointVector(std::move(pts));
        }
    }

    // 3. Union-Find clustering of free wire endpoints that meet at corners/junctions
    struct WireEndRef {
        size_t entryIdx;
        bool isStart;
        Point pt;
        bool isHori;
        bool isVert;
        bool isLockedToPin;
    };
    std::vector<WireEndRef> wireEnds;

    for (size_t i = 0; i < plan.shapedEntries.size(); ++i) {
        auto& entry = plan.shapedEntries[i];
        if (entry.role != ShapedElementRole::WireSegment && entry.role != ShapedElementRole::CornerWire) {
            continue;
        }
        Stroke* s = entry.stroke.get();
        if (!s || s->getPointCount() < 2) continue;
        const auto& pts = s->getPointVector();

        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            bool isStart = (endIdx == 0);
            Point pt = isStart ? pts.front() : pts.back();
            Point adjPt = isStart ? pts[1] : pts[pts.size() - 2];
            double dx = std::abs(pt.x - adjPt.x);
            double dy = std::abs(pt.y - adjPt.y);
            bool isHori = (dy < 1.5 && dx >= 5.0);
            bool isVert = (dx < 1.5 && dy >= 5.0);
            bool locked = false;
            for (const auto& pin: fixedPins) {
                if (pt.lineLengthTo(pin) < 1.5) {
                    locked = true;
                    break;
                }
            }
            wireEnds.push_back({i, isStart, pt, isHori, isVert, locked});
        }
    }

    const size_t m = wireEnds.size();
    std::vector<size_t> parent(m);
    std::iota(parent.begin(), parent.end(), 0);
    auto findRoot = [&](size_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };

    constexpr double JUNCTION_RADIUS = 18.0;
    for (size_t i = 0; i < m; ++i) {
        for (size_t j = i + 1; j < m; ++j) {
            if (wireEnds[i].entryIdx == wireEnds[j].entryIdx) continue;
            if (wireEnds[i].pt.lineLengthTo(wireEnds[j].pt) <= JUNCTION_RADIUS) {
                size_t ri = findRoot(i);
                size_t rj = findRoot(j);
                if (ri != rj) parent[rj] = ri;
            }
        }
    }

    // Compute exact junction coordinates per cluster:
    // If a cluster has a horizontal wire and a vertical wire meeting, use exact (vert.x, hori.y)
    // so neither wire gets tilted by arithmetic averaging!
    for (size_t root = 0; root < m; ++root) {
        std::vector<size_t> cluster;
        for (size_t i = 0; i < m; ++i) {
            if (findRoot(i) == root) cluster.push_back(i);
        }
        if (cluster.size() < 2) continue;

        Point targetPt(0.0, 0.0);
        bool hasLocked = false;
        for (size_t idx: cluster) {
            if (wireEnds[idx].isLockedToPin) {
                targetPt = wireEnds[idx].pt;
                hasLocked = true;
                break;
            }
        }

        if (!hasLocked) {
            bool hasVert = false, hasHori = false;
            double vertX = 0.0, horiY = 0.0;
            double sumX = 0.0, sumY = 0.0;
            for (size_t idx: cluster) {
                sumX += wireEnds[idx].pt.x;
                sumY += wireEnds[idx].pt.y;
                if (wireEnds[idx].isVert && !hasVert) {
                    hasVert = true;
                    vertX = wireEnds[idx].pt.x;
                }
                if (wireEnds[idx].isHori && !hasHori) {
                    hasHori = true;
                    horiY = wireEnds[idx].pt.y;
                }
            }
            targetPt.x = hasVert ? vertX : (sumX / static_cast<double>(cluster.size()));
            targetPt.y = hasHori ? horiY : (sumY / static_cast<double>(cluster.size()));
        }

        for (size_t idx: cluster) {
            if (wireEnds[idx].isLockedToPin) continue;
            Stroke* s = plan.shapedEntries[wireEnds[idx].entryIdx].stroke.get();
            auto pts = s->getPointVector();
            if (wireEnds[idx].isStart) {
                pts.front() = targetPt;
                if (pts.size() == 2) {
                    if (wireEnds[idx].isHori) pts.back().y = targetPt.y;
                    else if (wireEnds[idx].isVert) pts.back().x = targetPt.x;
                } else if (pts.size() == 3) {
                    double d0x = std::abs(pts[1].x - wireEnds[idx].pt.x);
                    double d0y = std::abs(pts[1].y - wireEnds[idx].pt.y);
                    if (d0x <= d0y) pts[1].x = targetPt.x;
                    else pts[1].y = targetPt.y;
                }
            } else {
                pts.back() = targetPt;
                if (pts.size() == 2) {
                    if (wireEnds[idx].isHori) pts.front().y = targetPt.y;
                    else if (wireEnds[idx].isVert) pts.front().x = targetPt.x;
                } else if (pts.size() == 3) {
                    double d2x = std::abs(pts[1].x - wireEnds[idx].pt.x);
                    double d2y = std::abs(pts[1].y - wireEnds[idx].pt.y);
                    if (d2x <= d2y) pts[1].x = targetPt.x;
                    else pts[1].y = targetPt.y;
                }
            }
            s->setPointVector(std::move(pts));
        }
    }

    // 4. T-Junction Snapping: snap free wire endpoints onto perpendicular wire rails
    for (size_t i = 0; i < plan.shapedEntries.size(); ++i) {
        auto& entry = plan.shapedEntries[i];
        if (entry.role != ShapedElementRole::WireSegment) continue;
        Stroke* s = entry.stroke.get();
        if (!s || s->getPointCount() != 2) continue;

        auto pts = s->getPointVector();
        double dx = std::abs(pts[1].x - pts[0].x);
        double dy = std::abs(pts[1].y - pts[0].y);
        bool isVert = (dx < 2.0 && dy >= 8.0);
        bool isHori = (dy < 2.0 && dx >= 8.0);
        if (!isVert && !isHori) continue;

        bool modified = false;
        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            Point& pt = (endIdx == 0) ? pts[0] : pts[1];
            for (size_t j = 0; j < plan.shapedEntries.size(); ++j) {
                if (i == j) continue;
                const auto& railEntry = plan.shapedEntries[j];
                if (railEntry.role != ShapedElementRole::WireSegment) continue;
                const Stroke* rail = railEntry.stroke.get();
                if (!rail || rail->getPointCount() != 2) continue;
                const auto& rPts = rail->getPointVector();
                bool railHori = (std::abs(rPts[1].y - rPts[0].y) < 1.5 && std::abs(rPts[1].x - rPts[0].x) >= 20.0);
                bool railVert = (std::abs(rPts[1].x - rPts[0].x) < 1.5 && std::abs(rPts[1].y - rPts[0].y) >= 20.0);

                if (isVert && railHori) {
                    double railY = rPts[0].y;
                    double minX = std::min(rPts[0].x, rPts[1].x) - 10.0;
                    double maxX = std::max(rPts[0].x, rPts[1].x) + 10.0;
                    if (std::abs(pt.y - railY) <= 18.0 && pt.x >= minX && pt.x <= maxX) {
                        pt.y = railY;
                        modified = true;
                        break;
                    }
                } else if (isHori && railVert) {
                    double railX = rPts[0].x;
                    double minY = std::min(rPts[0].y, rPts[1].y) - 10.0;
                    double maxY = std::max(rPts[0].y, rPts[1].y) + 10.0;
                    if (std::abs(pt.x - railX) <= 18.0 && pt.y >= minY && pt.y <= maxY) {
                        pt.x = railX;
                        modified = true;
                        break;
                    }
                }
            }
        }
        if (modified) {
            s->setPointVector(std::move(pts));
        }
    }
}

}  // namespace

auto AutoShapeSelection::computePlan(const std::vector<Stroke*>& candidates,
                                     CustomShapeManager* customMgr) -> AutoShapePlan {
    AutoShapePlan plan;
    if (candidates.empty()) {
        return plan;
    }

    std::set<Stroke*> consumedStrokes;

    // =========================================================================
    // Phase 1: Idempotence & Multi-Stroke Component Detection
    // =========================================================================
    // 1.1 Detect multi-stroke grounds FIRST so horizontal ground bars beneath an emitter or source leg
    //     are recognized as a ground symbol and never swallowed as branches of a BJT/MOSFET or capacitor!
    auto multiGrounds = detectMultiStrokeGrounds(candidates, consumedStrokes);
    for (const auto& g: multiGrounds) {
        if (g.stem) consumedStrokes.insert(g.stem);
        for (Stroke* b: g.bars) consumedStrokes.insert(b);
    }

    auto bjtMatches = CircuitFeatureClassifier::detectBjtTransistors(candidates, consumedStrokes);
    for (const auto& bjt: bjtMatches) {
        consumedStrokes.insert(bjt.baseBar);
        consumedStrokes.insert(bjt.emitter);
        consumedStrokes.insert(bjt.collector);
        if (bjt.baseLead) consumedStrokes.insert(bjt.baseLead);
        if (bjt.arrowStroke) consumedStrokes.insert(bjt.arrowStroke);
        for (Stroke* sExtra: bjt.extraConsumedStrokes) consumedStrokes.insert(sExtra);
    }

    auto mosfetMatches = CircuitFeatureClassifier::detectMosfetTransistors(candidates, consumedStrokes);
    for (const auto& mos: mosfetMatches) {
        consumedStrokes.insert(mos.channelBar);
        consumedStrokes.insert(mos.gateStroke);
        consumedStrokes.insert(mos.drainStroke);
        consumedStrokes.insert(mos.sourceStroke);
        if (mos.arrowStroke) consumedStrokes.insert(mos.arrowStroke);
    }

    // Re-run multi-stroke grounds in case horizontal ground bars were drawn directly underneath a BJT/MOSFET leg!
    auto postGrounds = detectMultiStrokeGrounds(candidates, consumedStrokes);
    for (const auto& g: postGrounds) {
        if (g.stem) consumedStrokes.insert(g.stem);
        for (Stroke* b: g.bars) consumedStrokes.insert(b);
        multiGrounds.push_back(g);
    }

    auto capMatches = CircuitFeatureClassifier::detectParallelCapacitors(candidates, consumedStrokes);
    for (const auto& cap: capMatches) {
        consumedStrokes.insert(cap.plate1);
        consumedStrokes.insert(cap.plate2);
    }

    // Now mark remaining clean geometric strokes (e.g. already-shaped wires, triangles, rectangles, circles)
    // as untouched so they are NEVER turned into text, dots, or re-snapped!
    for (Stroke* s: candidates) {
        if (!s || consumedStrokes.count(s)) continue;
        if (CircuitFeatureClassifier::isCleanGeometricStroke(s)) {
            plan.untouchedStrokes.insert(s);
            const auto& pts = s->getPointVector();
            if (pts.size() >= 2 && pts.front().lineLengthTo(pts.back()) > 1.0) {
                plan.fixedPins.push_back(pts.front());
                plan.fixedPins.push_back(pts.back());
            }
        }
    }

    std::set<Stroke*> excludedFromTextAndDots = consumedStrokes;
    excludedFromTextAndDots.insert(plan.untouchedStrokes.begin(), plan.untouchedStrokes.end());

    // =========================================================================
    // Phase 2: Topology-Aware Handwriting & Text Clustering
    // =========================================================================
    std::set<Stroke*> protectedHandwriting =
            CircuitDecomposer::clusterTextBlocks(candidates, excludedFromTextAndDots);

    // =========================================================================
    // Phase 3: Node Markers (Open Terminal Rings & Solder Junction Dots)
    // =========================================================================
    std::set<Stroke*> excludedFromMarkers = excludedFromTextAndDots;
    excludedFromMarkers.insert(protectedHandwriting.begin(), protectedHandwriting.end());

    auto nodeMarkers = CircuitFeatureClassifier::detectNodeMarkers(candidates, excludedFromMarkers);
    std::set<Stroke*> nodeMarkerStrokes;
    for (const auto& marker: nodeMarkers) {
        if (marker.originalStroke) {
            nodeMarkerStrokes.insert(marker.originalStroke);
        }
    }

    for (Stroke* s: candidates) {
        if (!s || excludedFromTextAndDots.count(s) || nodeMarkerStrokes.count(s)) continue;
        if (CircuitFeatureClassifier::isHandwritingOrAnnotation(s)) {
            protectedHandwriting.insert(s);
        }
    }

    for (Stroke* sText: protectedHandwriting) {
        plan.untouchedStrokes.insert(sText);
    }

    // Synthesize Node Markers
    for (const auto& marker: nodeMarkers) {
        if (!marker.originalStroke || consumedStrokes.count(marker.originalStroke)) continue;

        auto sNew = std::make_unique<Stroke>();
        sNew->applyStyleFrom(marker.originalStroke);

        if (marker.type == CircuitNodeMarkerType::OPEN_TERMINAL) {
            sNew->setFill(-1);
            constexpr int NUM_PTS = 24;
            for (int i = 0; i <= NUM_PTS; ++i) {
                double angle = (2.0 * M_PI * i) / static_cast<double>(NUM_PTS);
                sNew->addPoint(Point(marker.center.x + marker.radius * std::cos(angle),
                                     marker.center.y + marker.radius * std::sin(angle)));
            }
        } else {
            sNew->setFill(255);
            constexpr int NUM_PTS = 16;
            for (int i = 0; i <= NUM_PTS; ++i) {
                double angle = (2.0 * M_PI * i) / static_cast<double>(NUM_PTS);
                sNew->addPoint(Point(marker.center.x + marker.radius * std::cos(angle),
                                     marker.center.y + marker.radius * std::sin(angle)));
            }
        }

        plan.strokesToRemove.push_back(marker.originalStroke);
        plan.shapedEntries.push_back({std::move(sNew), ShapedElementRole::NodeMarker, {marker.center}});
        consumedStrokes.insert(marker.originalStroke);
    }

    // =========================================================================
    // Phase 4: Emit Multi-Stroke Circuit Symbols (Grounds, Capacitors, BJTs, MOSFETs)
    // =========================================================================

    // 4.1 Multi-stroke Grounds
    auto groundTpl = customMgr ? customMgr->getTemplateById("ground") : nullptr;
    for (const auto& g: multiGrounds) {
        const Stroke* styleSrc = g.stem ? g.stem : (g.bars.empty() ? nullptr : g.bars.front());
        std::vector<std::unique_ptr<Stroke>> compStrokes;
        if (groundTpl) {
            compStrokes = CircuitSnapper::snapCircuitComposite(groundTpl, g.topPt, g.bottomPt, styleSrc, true);
        } else {
            CustomShapeManager fallbackMgr;
            auto fbTpl = fallbackMgr.getTemplateById("ground");
            compStrokes = CircuitSnapper::snapCircuitComposite(fbTpl, g.topPt, g.bottomPt, styleSrc, true);
        }
        if (compStrokes.empty()) continue;

        // Wait: if the ground bars were drawn directly beneath an existing vertical leg (g.stem == nullptr),
        // snapCircuitComposite("ground") still generates 4 strokes (1 short vertical stem + 3 horizontal bars).
        if (g.stem) plan.strokesToRemove.push_back(g.stem);
        for (Stroke* b: g.bars) plan.strokesToRemove.push_back(b);

        for (size_t k = 0; k < compStrokes.size(); ++k) {
            std::vector<Point> pins;
            if (k == 0) pins.push_back(g.topPt);
            plan.shapedEntries.push_back({std::move(compStrokes[k]), ShapedElementRole::ComponentSymbol, std::move(pins)});
        }
    }

    // 4.2 Parallel-Plate Capacitors
    for (const auto& cap: capMatches) {
        const Stroke* styleSrc = cap.plate1 ? cap.plate1 : cap.plate2;
        auto capStrokes = CircuitSnapper::snapParallelCapacitor(cap, styleSrc);
        if (capStrokes.empty()) continue;

        plan.strokesToRemove.push_back(cap.plate1);
        plan.strokesToRemove.push_back(cap.plate2);

        for (size_t k = 0; k < capStrokes.size(); ++k) {
            std::vector<Point> pins;
            if (k == 0) {
                pins.push_back(cap.plate1Center);
                pins.push_back(cap.plate2Center);
            }
            plan.shapedEntries.push_back({std::move(capStrokes[k]), ShapedElementRole::ComponentSymbol, std::move(pins)});
        }
    }

    // 4.3 BJT Transistors
    for (const auto& match: bjtMatches) {
        const Stroke* styleSrc = match.baseBar;
        auto bjtStrokes = CircuitSnapper::snapBjtTransistor(match, styleSrc);
        if (bjtStrokes.empty()) continue;

        plan.strokesToRemove.push_back(match.baseBar);
        plan.strokesToRemove.push_back(match.emitter);
        plan.strokesToRemove.push_back(match.collector);
        if (match.baseLead) plan.strokesToRemove.push_back(match.baseLead);
        if (match.arrowStroke) plan.strokesToRemove.push_back(match.arrowStroke);
        for (Stroke* sExtra: match.extraConsumedStrokes) plan.strokesToRemove.push_back(sExtra);

        for (size_t k = 0; k < bjtStrokes.size(); ++k) {
            std::vector<Point> pins;
            if (k == 0) {
                pins.push_back(match.basePin);
                pins.push_back(match.collectorPin);
                pins.push_back(match.emitterPin);
            }
            plan.shapedEntries.push_back({std::move(bjtStrokes[k]), ShapedElementRole::ComponentSymbol, std::move(pins)});
        }
    }

    // 4.4 MOSFET Transistors
    for (const auto& mos: mosfetMatches) {
        const Stroke* styleSrc = mos.channelBar;
        auto mosStrokes = CircuitSnapper::snapMosfetTransistor(mos, styleSrc);
        if (mosStrokes.empty()) continue;

        plan.strokesToRemove.push_back(mos.channelBar);
        plan.strokesToRemove.push_back(mos.gateStroke);
        plan.strokesToRemove.push_back(mos.drainStroke);
        plan.strokesToRemove.push_back(mos.sourceStroke);
        if (mos.arrowStroke) plan.strokesToRemove.push_back(mos.arrowStroke);

        for (size_t k = 0; k < mosStrokes.size(); ++k) {
            std::vector<Point> pins;
            if (k == 0) {
                pins.push_back(mos.gatePin);
                pins.push_back(mos.drainPin);
                pins.push_back(mos.sourcePin);
            }
            plan.shapedEntries.push_back({std::move(mosStrokes[k]), ShapedElementRole::ComponentSymbol, std::move(pins)});
        }
    }

    // =========================================================================
    // Phase 4.5: Split Continuous Wire Rails at Intermediate Solder Junction Dots
    // =========================================================================
    std::vector<Point> junctionSplitPoints;
    for (const auto& marker: nodeMarkers) {
        if (marker.type == CircuitNodeMarkerType::SOLDER_JUNCTION) {
            junctionSplitPoints.push_back(marker.center);
        }
    }

    std::vector<std::unique_ptr<Stroke>> ownedSplitStrokes;
    std::vector<Stroke*> activeSingleStrokes;
    for (Stroke* s: candidates) {
        if (!s || consumedStrokes.count(s) || plan.untouchedStrokes.count(s) || s->getPointCount() < 2) {
            continue;
        }
        if (!junctionSplitPoints.empty()) {
            auto splits = CircuitDecomposer::splitStrokeAtPoints(s, junctionSplitPoints);
            if (!splits.empty()) {
                plan.strokesToRemove.push_back(s);
                consumedStrokes.insert(s);
                for (auto& sub: splits) {
                    activeSingleStrokes.push_back(sub.get());
                    ownedSplitStrokes.push_back(std::move(sub));
                }
                continue;
            }
        }
        activeSingleStrokes.push_back(s);
    }

    auto isOwnedSplit = [&](const Stroke* s) {
        for (const auto& ow: ownedSplitStrokes) {
            if (ow.get() == s) return true;
        }
        return false;
    };

    // =========================================================================
    // Phase 5: Single-Stroke Recognition (Isolated ShapeRecognizer per stroke!)
    // =========================================================================
    CustomShapeManager localFallbackMgr;
    CustomShapeManager* activeMgr = customMgr ? customMgr : &localFallbackMgr;

    for (Stroke* stroke: activeSingleStrokes) {
        if (!stroke || stroke->getPointCount() < 2) continue;

        bool fromSplit = isOwnedSplit(stroke);
        std::unique_ptr<Stroke> replacement = nullptr;
        ShapedElementRole role = ShapedElementRole::WireSegment;
        std::vector<Point> pins;

        // Try 0.5: Compound L-Corner Wire + Component Decomposition (e.g. vertical wire + horizontal resistor/inductor drawn in 1 stroke!)
        // Must run BEFORE whole-stroke recognition ONLY when the stroke has a genuine L-corner (2 parts: 1 wire + 1 component)
        // whose chord is tilted > 12 degrees from horizontal/vertical!
        if (activeMgr) {
            const Point& sp0 = stroke->getPoint(0);
            const Point& sp1 = stroke->getPoint(stroke->getPointCount() - 1);
            double sdx = std::abs(sp1.x - sp0.x);
            double sdy = std::abs(sp1.y - sp0.y);
            bool isChordTilted = (sdx > 10.0 && sdy > 10.0 && sdx < sdy * 4.5 && sdy < sdx * 4.5);
            if (isChordTilted) {
                auto decomposedParts = CircuitDecomposer::decomposeCompoundStroke(stroke);
                if (decomposedParts.size() == 2 &&
                    ((decomposedParts[0].isWireLead && decomposedParts[1].isResistorBody) ||
                     (decomposedParts[0].isResistorBody && decomposedParts[1].isWireLead))) {
                    bool bodyMatched = false;
                    std::vector<ShapedStrokeEntry> stagedEntries;

                    for (auto& part: decomposedParts) {
                        if (part.isResistorBody) {
                            auto compStrokes = activeMgr->recognizeComposite(part.stroke.get(), nullptr, 0.55);
                            if (!compStrokes.empty()) {
                                bodyMatched = true;
                                for (auto& sNew: compStrokes) {
                                    std::vector<Point> bPins;
                                    if (sNew->getPointCount() >= 2) {
                                        bPins.push_back(sNew->getPoint(0));
                                        bPins.push_back(sNew->getPoint(sNew->getPointCount() - 1));
                                    }
                                    stagedEntries.push_back(
                                            {std::move(sNew), ShapedElementRole::ComponentSymbol, std::move(bPins)});
                                }
                            }
                        } else if (part.isWireLead) {
                            auto corner = snapCornerWire(part.stroke.get());
                            if (corner) {
                                stagedEntries.push_back({std::move(corner), ShapedElementRole::CornerWire, {}});
                            } else {
                                auto wire = snapStraightWire(part.stroke.get());
                                if (wire) {
                                    stagedEntries.push_back({std::move(wire), ShapedElementRole::WireSegment, {}});
                                } else if (part.stroke->getPointCount() >= 2) {
                                    Point lp0 = part.stroke->getPoint(0);
                                    Point lp1 = part.stroke->getPoint(part.stroke->getPointCount() - 1);
                                    double ldx = lp1.x - lp0.x;
                                    double ldy = lp1.y - lp0.y;
                                    if (std::abs(ldx) >= std::abs(ldy) * 2.0) lp1.y = lp0.y;
                                    else if (std::abs(ldy) >= std::abs(ldx) * 2.0) lp1.x = lp0.x;
                                    auto simpleLead = std::make_unique<Stroke>(*part.stroke);
                                    simpleLead->setPointVector({lp0, lp1});
                                    stagedEntries.push_back({std::move(simpleLead), ShapedElementRole::WireSegment, {}});
                                }
                            }
                        }
                    }

                    if (bodyMatched) {
                        if (!fromSplit) plan.strokesToRemove.push_back(stroke);
                        for (auto& se: stagedEntries) {
                            plan.shapedEntries.push_back(std::move(se));
                        }
                        continue;
                    }
                }
            }
        }

        // Try 1: Custom SVG circuit symbols (resistor, inductor, capacitor, diode, single-stroke ground)
        if (activeMgr) {
            auto resCheck = CircuitRecognizer::recognize(stroke, activeMgr->getTemplates(), 0.60);
            if (resCheck.matched && resCheck.matchedTemplate) {
                Point termStart = resCheck.terminalStart;
                Point termEnd = resCheck.terminalEnd;

                for (const auto& marker: nodeMarkers) {
                    if (termStart.lineLengthTo(marker.center) <= 24.0) termStart = marker.center;
                    if (termEnd.lineLengthTo(marker.center) <= 24.0) termEnd = marker.center;
                }

                auto compStrokes = activeMgr->snapShapeComposite(
                        resCheck.matchedTemplate, termStart, termEnd, stroke, true, nullptr,
                        resCheck.bodyStartRatio, resCheck.bodyEndRatio);

                if (compStrokes.size() > 1) {
                    if (!fromSplit) plan.strokesToRemove.push_back(stroke);
                    for (size_t k = 0; k < compStrokes.size(); ++k) {
                        std::vector<Point> subPins;
                        if (k == 0) {
                            subPins.push_back(termStart);
                            subPins.push_back(termEnd);
                        }
                        plan.shapedEntries.push_back(
                                {std::move(compStrokes[k]), ShapedElementRole::ComponentSymbol, std::move(subPins)});
                    }
                    continue;
                } else if (compStrokes.size() == 1) {
                    replacement = std::move(compStrokes[0]);
                    role = ShapedElementRole::ComponentSymbol;
                    if (replacement->getPointCount() >= 2) {
                        pins.push_back(replacement->getPoint(0));
                        pins.push_back(replacement->getPoint(replacement->getPointCount() - 1));
                    }
                }
            }
        }

        // Try 1.5: Safe, Transactional Compound Stroke Decomposition
        // ONLY commit decomposition if the body part actually matches a circuit component template!
        if (!replacement && activeMgr) {
            auto decomposedParts = CircuitDecomposer::decomposeCompoundStroke(stroke);
            if (!decomposedParts.empty()) {
                bool bodyMatched = false;
                std::vector<ShapedStrokeEntry> stagedEntries;

                for (auto& part: decomposedParts) {
                    if (part.isResistorBody) {
                        auto compStrokes = activeMgr->recognizeComposite(part.stroke.get(), nullptr, 0.55);
                        if (!compStrokes.empty()) {
                            bodyMatched = true;
                            for (auto& sNew: compStrokes) {
                                std::vector<Point> bPins;
                                if (sNew->getPointCount() >= 2) {
                                    bPins.push_back(sNew->getPoint(0));
                                    bPins.push_back(sNew->getPoint(sNew->getPointCount() - 1));
                                }
                                stagedEntries.push_back(
                                        {std::move(sNew), ShapedElementRole::ComponentSymbol, std::move(bPins)});
                            }
                        }
                    } else if (part.isWireLead) {
                        auto corner = snapCornerWire(part.stroke.get());
                        if (corner) {
                            stagedEntries.push_back({std::move(corner), ShapedElementRole::CornerWire, {}});
                        } else {
                            auto wire = snapStraightWire(part.stroke.get());
                            if (wire) {
                                stagedEntries.push_back({std::move(wire), ShapedElementRole::WireSegment, {}});
                            } else if (part.stroke->getPointCount() >= 2) {
                                // Force 2-point orthogonal wire lead so it participates in 2-point Manhattan alignment
                                Point lp0 = part.stroke->getPoint(0);
                                Point lp1 = part.stroke->getPoint(part.stroke->getPointCount() - 1);
                                double ldx = lp1.x - lp0.x;
                                double ldy = lp1.y - lp0.y;
                                if (std::abs(ldx) >= std::abs(ldy) * 2.0) lp1.y = lp0.y;
                                else if (std::abs(ldy) >= std::abs(ldx) * 2.0) lp1.x = lp0.x;
                                auto simpleLead = std::make_unique<Stroke>(*part.stroke);
                                simpleLead->setPointVector({lp0, lp1});
                                stagedEntries.push_back({std::move(simpleLead), ShapedElementRole::WireSegment, {}});
                            }
                        }
                    }
                }

                if (bodyMatched) {
                    if (!fromSplit) plan.strokesToRemove.push_back(stroke);
                    for (auto& se: stagedEntries) {
                        plan.shapedEntries.push_back(std::move(se));
                    }
                    continue;
                }
            }
        }

        // Try 2: Arrow Recognition
        if (!replacement) {
            Point shaftStart, tip;
            if (CircuitFeatureClassifier::detectArrow(stroke, shaftStart, tip)) {
                double dx = tip.x - shaftStart.x;
                double dy = tip.y - shaftStart.y;
                double len = std::hypot(dx, dy);
                if (len >= 16.0) {
                    double angle = std::atan2(dy, dx);
                    constexpr double SNAP_TOL = 25.0 * (M_PI / 180.0);
                    if (std::abs(angle) < SNAP_TOL || std::abs(std::abs(angle) - M_PI) < SNAP_TOL) {
                        tip.y = shaftStart.y;
                        len = std::abs(tip.x - shaftStart.x);
                        angle = (tip.x >= shaftStart.x) ? 0.0 : M_PI;
                    } else if (std::abs(std::abs(angle) - M_PI * 0.5) < SNAP_TOL) {
                        tip.x = shaftStart.x;
                        len = std::abs(tip.y - shaftStart.y);
                        angle = (tip.y >= shaftStart.y) ? (M_PI * 0.5) : (-M_PI * 0.5);
                    }

                    double headLen = std::clamp(len * 0.35, 6.0, 16.0);
                    double headAngle = M_PI / 6.0;

                    auto arrowStroke = std::make_unique<Stroke>(*stroke);
                    std::vector<Point> aPts;
                    aPts.reserve(6);
                    aPts.push_back(shaftStart);
                    aPts.push_back(tip);
                    aPts.emplace_back(tip.x - headLen * std::cos(angle - headAngle),
                                      tip.y - headLen * std::sin(angle - headAngle));
                    aPts.push_back(tip);
                    aPts.emplace_back(tip.x - headLen * std::cos(angle + headAngle),
                                      tip.y - headLen * std::sin(angle + headAngle));
                    arrowStroke->setPointVector(std::move(aPts));
                    replacement = std::move(arrowStroke);
                    role = ShapedElementRole::ComponentSymbol;
                    pins.push_back(shaftStart);
                    pins.push_back(tip);
                }
            }
        }

        // Try 3: Standard geometric shapes (circles, ellipses, rects, triangles)
        // CRITICAL FIX: Instantiate a fresh ShapeRecognizer per stroke so its segment queue
        // NEVER fuses separate strokes across the selection into phantom triangles/rectangles!
        // Also require closed shapes (triangle/rect/circle) to come from roughly closed strokes.
        if (!replacement) {
            const auto& sPts = stroke->getPointVector();
            auto sBox = stroke->getBoundingBox();
            double sDiag = std::hypot(sBox.width, sBox.height);
            bool isRoughlyClosed = (sDiag >= 12.0 && sPts.front().lineLengthTo(sPts.back()) <= sDiag * 0.32);

            if (isRoughlyClosed) {
                ShapeRecognizer isolatedRecognizer;
                auto recogElement = isolatedRecognizer.recognizePatterns(stroke, 10.0);
                if (recogElement && recogElement->getType() == ELEMENT_STROKE) {
                    auto* sRecog = static_cast<Stroke*>(recogElement.get());
                    double aspect = (sBox.width > 0 && sBox.height > 0)
                                            ? (std::max(sBox.width, sBox.height) / std::min(sBox.width, sBox.height))
                                            : 100.0;
                    if (aspect <= 4.0 || sRecog->getPointCount() > 16) {
                        replacement.reset(static_cast<Stroke*>(recogElement.release()));
                        role = ShapedElementRole::ComponentSymbol;
                    }
                }
            }
        }

        // Try 3.5: AC Source internal sine wave inside a circle
        if (!replacement) {
            for (const auto& otherEntry: plan.shapedEntries) {
                if (otherEntry.role == ShapedElementRole::ComponentSymbol && otherEntry.stroke) {
                    auto box = otherEntry.stroke->getBoundingBox();
                    if (std::abs(box.width - box.height) <= std::max(box.width, box.height) * 0.25 &&
                        std::max(box.width, box.height) >= 20.0) {
                        Point center(box.x + box.width * 0.5, box.y + box.height * 0.5);
                        double radius = (box.width + box.height) * 0.25;
                        replacement = snapSineWave(stroke, center, radius);
                        if (replacement) {
                            role = ShapedElementRole::ComponentSymbol;
                            break;
                        }
                    }
                }
            }
        }

        // Try 4: L-shaped corner wire
        if (!replacement) {
            replacement = snapCornerWire(stroke);
            if (replacement) {
                role = ShapedElementRole::CornerWire;
            }
        }

        // Try 5: Straight connecting wire
        if (!replacement) {
            replacement = snapStraightWire(stroke);
            if (replacement) {
                role = ShapedElementRole::WireSegment;
            }
        }

        if (replacement) {
            if (!fromSplit) plan.strokesToRemove.push_back(stroke);
            plan.shapedEntries.push_back({std::move(replacement), role, std::move(pins)});
        } else if (fromSplit) {
            // Preserve unshaped split sub-stroke so no wire segment disappears
            plan.shapedEntries.push_back({std::make_unique<Stroke>(*stroke), ShapedElementRole::WireSegment, {}});
        }
    }

    // =========================================================================
    // Phase 6: Node-Graph Junction & Orthogonal Wire Layout
    // =========================================================================
    resolveCircuitWireTopology(plan);

    return plan;
}

auto AutoShapeSelection::autoShapeSelectedContent(Control* control) -> bool {
    if (!control || !control->getWindow() || !control->getWindow()->getXournal()) {
        return false;
    }

    EditSelection* selection = control->getWindow()->getXournal()->getSelection();
    if (!selection) {
        return false;
    }

    PageRef page = selection->getSourcePage();
    Layer* layer = selection->getSourceLayer();
    XojPageView* view = selection->getView();
    if (!page || !layer || !view) {
        return false;
    }

    CustomShapeManager* customMgr = control->getCustomShapeManager();

    std::vector<const Element*> selectedElementPtrs;
    std::vector<Stroke*> previewCandidates;
    for (const Element* e: selection->getElementsView()) {
        if (e && e->getType() == ELEMENT_STROKE) {
            selectedElementPtrs.push_back(e);
            previewCandidates.push_back(const_cast<Stroke*>(static_cast<const Stroke*>(e)));
        }
    }

    if (selectedElementPtrs.empty()) {
        return false;
    }

    // Fast pre-check before clearing selection
    auto previewPlan = computePlan(previewCandidates, customMgr);
    if (previewPlan.shapedEntries.empty()) {
        return false;
    }

    // 1. Finalize active selection so all elements are placed back in the layer with updated positions
    control->getWindow()->getXournal()->clearSelection();

    Document* doc = control->getDocument();
    if (!doc) {
        return false;
    }

    std::vector<Stroke*> candidates;
    for (const auto& elem: layer->getElements()) {
        if (elem && elem->getType() == ELEMENT_STROKE) {
            auto it = std::find(selectedElementPtrs.begin(), selectedElementPtrs.end(), elem.get());
            if (it != selectedElementPtrs.end()) {
                candidates.push_back(static_cast<Stroke*>(elem.get()));
            }
        }
    }

    if (candidates.empty()) {
        return false;
    }

    auto plan = computePlan(candidates, customMgr);
    if (plan.shapedEntries.empty()) {
        return false;
    }

    auto groupUndo = std::make_unique<GroupUndoAction>();
    auto delAction = std::make_unique<DeleteUndoAction>(page, false);
    std::vector<Element*> newlyShapedElements;

    {
        std::lock_guard lock(*doc);
        for (Stroke* sOrig: plan.strokesToRemove) {
            auto rem = layer->removeElement(sOrig);
            if (rem.e) {
                delAction->addElement(layer, std::move(rem.e), rem.pos);
            }
        }

        for (auto& entry: plan.shapedEntries) {
            if (!entry.stroke) continue;
            Stroke* ptr = entry.stroke.get();
            layer->addElement(std::move(entry.stroke));
            newlyShapedElements.push_back(ptr);
            groupUndo->addAction(std::make_unique<InsertUndoAction>(page, layer, ptr));
        }
    }

    groupUndo->addAction(std::move(delAction));
    control->getUndoRedoHandler()->addUndoAction(std::move(groupUndo));

    // Reselect shaped components and untouched elements
    InsertionOrderRef refs;
    for (const auto& elem: layer->getElements()) {
        if (!elem) continue;
        bool isSelected = false;
        for (Element* rep: newlyShapedElements) {
            if (elem.get() == rep) {
                isSelected = true;
                break;
            }
        }
        if (!isSelected) {
            for (const Element* orig: selectedElementPtrs) {
                if (elem.get() == orig) {
                    isSelected = true;
                    break;
                }
            }
        }
        if (isSelected) {
            Element::Index idx = layer->indexOf(elem.get());
            if (idx != Element::InvalidIndex) {
                refs.emplace_back(elem.get(), idx);
            }
        }
    }

    if (!refs.empty()) {
        std::sort(refs.begin(), refs.end());
        size_t pageNo = doc->indexOf(page);
        XojPageView* targetView = control->getWindow()->getXournal()->getViewFor(pageNo);
        if (!targetView) {
            targetView = view;
        }
        auto newSel = SelectionFactory::createFromElementsOnActiveLayer(control, page, targetView, refs);
        if (newSel) {
            control->getWindow()->getXournal()->setSelection(newSel.release());
        }
    }

    Range totalRange(0.0, 0.0, page->getWidth(), page->getHeight());
    page->fireRangeChanged(totalRange);
    view->getXournal()->repaintSelection(true);

    return true;
}

}  // namespace xoj::circuit
