#include "CircuitDecomposer.h"

#include <algorithm>
#include <cmath>
#include <queue>

#include "CircuitFeatureClassifier.h"
#include "CircuitTemplate.h"

namespace xoj::circuit {

auto CircuitDecomposer::clusterTextBlocks(const std::vector<Stroke*>& candidates,
                                          const std::set<Stroke*>& excludedStrokes) -> std::set<Stroke*> {
    std::set<Stroke*> protectedStrokes;
    if (candidates.empty()) {
        return protectedStrokes;
    }

    // Identify endpoints of large circuit strokes (wires/components with diag > 48px)
    // so short strokes directly connected to circuit wires are never mistaken for text!
    std::vector<Point> circuitEndpoints;
    for (Stroke* s: candidates) {
        if (!s || s->getPointCount() < 2 || excludedStrokes.count(s)) continue;
        auto box = s->getBoundingBox();
        double diag = std::hypot(box.width, box.height);
        if (diag >= 48.0) {
            const auto& pts = s->getPointVector();
            circuitEndpoints.push_back(pts.front());
            circuitEndpoints.push_back(pts.back());
        }
    }

    auto touchesCircuitEndpoint = [&](const Stroke* s) -> bool {
        if (circuitEndpoints.empty() || !s || s->getPointCount() < 2) return false;
        const auto& pts = s->getPointVector();
        for (const auto& cp: circuitEndpoints) {
            if (pts.front().lineLengthTo(cp) <= 12.0 || pts.back().lineLengthTo(cp) <= 12.0) {
                return true;
            }
        }
        return false;
    };

    // Step 1: Gather candidate text/character strokes
    std::vector<Stroke*> charCandidates;
    for (Stroke* s: candidates) {
        if (!s || s->getPointCount() < 2 || excludedStrokes.count(s)) continue;

        // Strokes attached to long circuit wires are part of the schematic (e.g. capacitor plates, ground stems, leads)
        if (touchesCircuitEndpoint(s)) {
            continue;
        }

        auto box = s->getBoundingBox();
        double maxDim = std::max(box.width, box.height);
        double minDim = std::min(box.width, box.height);
        double diag = std::hypot(box.width, box.height);

        // Isolated tiny dots/commas: only include if they are close to another small character candidate
        if (diag < 6.0) {
            bool nearOtherSmall = false;
            for (Stroke* other: candidates) {
                if (other == s || !other || excludedStrokes.count(other)) continue;
                auto oBox = other->getBoundingBox();
                double oMax = std::max(oBox.width, oBox.height);
                if (oMax >= 6.0 && oMax <= 40.0) {
                    double dx = std::max({0.0, box.x - (oBox.x + oBox.width), oBox.x - (box.x + box.width)});
                    double dy = std::max({0.0, box.y - (oBox.y + oBox.height), oBox.y - (box.y + box.height)});
                    if (std::hypot(dx, dy) <= 16.0) {
                        nearOtherSmall = true;
                        break;
                    }
                }
            }
            if (nearOtherSmall) {
                charCandidates.push_back(s);
            }
            continue;
        }

        // Allow 2-point strokes ONLY if they represent compact vertical/slanted digits ('1', '/') of height <= 26px
        // arranged horizontally next to another compact character (within 14px in X and overlapping in Y)
        if (s->getPointCount() == 2) {
            if (maxDim <= 26.0 && box.height >= box.width * 1.5) {
                bool hasHorizontalCharNeighbor = false;
                for (Stroke* other: candidates) {
                    if (other == s || !other || excludedStrokes.count(other)) continue;
                    auto oBox = other->getBoundingBox();
                    double oMax = std::max(oBox.width, oBox.height);
                    if (oMax <= 32.0 && !touchesCircuitEndpoint(other)) {
                        double dx = std::max({0.0, box.x - (oBox.x + oBox.width), oBox.x - (box.x + box.width)});
                        double dy = std::max({0.0, box.y - (oBox.y + oBox.height), oBox.y - (box.y + box.height)});
                        // Must be side-by-side horizontally (not stacked vertically like ground bars!)
                        if (dx <= 14.0 && dy <= 6.0 && std::abs((box.x + box.width * 0.5) - (oBox.x + oBox.width * 0.5)) >= 3.0) {
                            hasHorizontalCharNeighbor = true;
                            break;
                        }
                    }
                }
                if (hasHorizontalCharNeighbor) {
                    charCandidates.push_back(s);
                }
            }
            continue;
        }

        if (CircuitFeatureClassifier::isCleanGeometricStroke(s)) {
            continue;
        }

        if (CircuitFeatureClassifier::isHandwritingOrAnnotation(s)) {
            charCandidates.push_back(s);
            continue;
        }

        // Multi-point compact character strokes
        if (maxDim <= 32.0 && minDim >= 3.0) {
            auto feat = CircuitFeatureClassifier::extractFeatures(s);
            double maxPerp = std::max(feat.maxPerpPositive, feat.maxPerpNegative);
            if (feat.chordLength <= 32.0 && maxPerp > std::max(2.5, feat.chordLength * 0.15)) {
                charCandidates.push_back(s);
            }
        }
    }

    if (charCandidates.empty()) {
        return protectedStrokes;
    }

    // Step 2: Build adjacency graph based on Euclidean bounding box distance
    const size_t n = charCandidates.size();
    std::vector<std::vector<size_t>> adj(n);
    constexpr double TEXT_PROXIMITY = 20.0;

    for (size_t i = 0; i < n; ++i) {
        auto boxA = charCandidates[i]->getBoundingBox();
        for (size_t j = i + 1; j < n; ++j) {
            auto boxB = charCandidates[j]->getBoundingBox();

            double dx = 0.0;
            if (boxA.x > boxB.x + boxB.width) {
                dx = boxA.x - (boxB.x + boxB.width);
            } else if (boxB.x > boxA.x + boxA.width) {
                dx = boxB.x - (boxA.x + boxA.width);
            }

            double dy = 0.0;
            if (boxA.y > boxB.y + boxB.height) {
                dy = boxA.y - (boxB.y + boxB.height);
            } else if (boxB.y > boxA.y + boxA.height) {
                dy = boxB.y - (boxA.y + boxA.height);
            }

            double dist = std::hypot(dx, dy);
            if (dist <= TEXT_PROXIMITY) {
                adj[i].push_back(j);
                adj[j].push_back(i);
            }
        }
    }

    // Step 3: Find connected components and mark all cluster strokes
    std::vector<bool> visited(n, false);
    for (size_t i = 0; i < n; ++i) {
        if (visited[i]) continue;

        std::vector<size_t> component;
        std::queue<size_t> q;
        q.push(i);
        visited[i] = true;

        while (!q.empty()) {
            size_t u = q.front();
            q.pop();
            component.push_back(u);

            for (size_t v: adj[u]) {
                if (!visited[v]) {
                    visited[v] = true;
                    q.push(v);
                }
            }
        }

        if (component.size() >= 2) {
            // Multi-character word or number cluster ("R1", "22K", "RE", "1,5", "RC", "2K", "34K")
            for (size_t idx: component) {
                protectedStrokes.insert(charCandidates[idx]);
            }
        } else if (component.size() == 1) {
            Stroke* s = charCandidates[component[0]];
            auto bbox = s->getBoundingBox();
            double diag = std::hypot(bbox.width, bbox.height);

            if (diag > 20.0) {
                if (CircuitFeatureClassifier::isHandwritingOrAnnotation(s)) {
                    protectedStrokes.insert(s);
                }
            } else {
                // For tiny strokes (diag <= 20.0), only protect if it has cursive sinuosity.
                // Simple dots or small loops are left available as candidate circuit node markers.
                auto feat = CircuitFeatureClassifier::extractFeatures(s);
                if (feat.sinuosity > 1.35) {
                    protectedStrokes.insert(s);
                }
            }
        }
    }

    return protectedStrokes;
}

auto CircuitDecomposer::computeAverageVertexAngle(const Stroke* stroke) -> double {
    if (!stroke || stroke->getPointCount() < 4) {
        return 180.0;
    }

    const auto& origPts = stroke->getPointVector();
    double arcLen = 0.0;
    for (size_t i = 0; i + 1 < origPts.size(); ++i) {
        arcLen += origPts[i].lineLengthTo(origPts[i + 1]);
    }
    if (arcLen < 15.0) {
        return 180.0;
    }

    // Resample with ~2px dense spacing
    size_t sampleCount = std::clamp(static_cast<size_t>(arcLen / 2.0), size_t(32), size_t(256));
    auto pts = CircuitTemplate::resampleEquidistant(origPts, sampleCount);
    if (pts.size() < 12) {
        return 180.0;
    }

    const size_t k = std::clamp(static_cast<size_t>(pts.size() / 24), size_t(2), size_t(5));

    std::vector<double> angles;
    for (size_t i = k; i + k < pts.size(); ++i) {
        Point u(pts[i - k].x - pts[i].x, pts[i - k].y - pts[i].y);
        Point v(pts[i + k].x - pts[i].x, pts[i + k].y - pts[i].y);

        double lenU = std::hypot(u.x, u.y);
        double lenV = std::hypot(v.x, v.y);
        if (lenU < 1e-4 || lenV < 1e-4) continue;

        double dot = (u.x * v.x + u.y * v.y) / (lenU * lenV);
        dot = std::clamp(dot, -1.0, 1.0);
        double angleDeg = std::acos(dot) * (180.0 / M_PI);

        if (angleDeg < 140.0) {
            angles.push_back(angleDeg);
        }
    }

    if (angles.empty()) {
        return 180.0;
    }

    std::sort(angles.begin(), angles.end());
    size_t count = std::max(size_t(1), angles.size() / 2);
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        sum += angles[i];
    }
    return sum / static_cast<double>(count);
}

auto CircuitDecomposer::decomposeCompoundStroke(const Stroke* stroke) -> std::vector<DecomposedStrokePart> {
    std::vector<DecomposedStrokePart> parts;
    if (!stroke || stroke->getPointCount() < 8) {
        return parts;
    }

    auto feat = CircuitFeatureClassifier::extractFeatures(stroke);
    const auto& origPts = stroke->getPointVector();
    double totalArc = feat.arcLength;
    if (totalArc < 35.0) {
        return parts;
    }

    size_t sampleCount = std::clamp(static_cast<size_t>(feat.arcLength / 2.0), size_t(64), size_t(256));
    auto sampledPts = CircuitTemplate::resampleEquidistant(origPts, sampleCount);
    if (sampledPts.size() < 20) {
        return parts;
    }

    // Check if the stroke has a sharp L-corner separating a straight vertical/horizontal wire leg
    // from a horizontal/vertical oscillating component (resistor or inductor)!
    // Find point of maximum perpendicular distance from the start-to-end chord:
    const Point& p0 = sampledPts.front();
    const Point& p1 = sampledPts.back();
    double chordLen = p0.lineLengthTo(p1);
    if (chordLen >= 25.0) {
        double maxDist = 0.0;
        size_t cornerIdx = 0;
        for (size_t i = 4; i + 4 < sampledPts.size(); ++i) {
            const Point& pt = sampledPts[i];
            double d = std::abs((p1.y - p0.y) * pt.x - (p1.x - p0.x) * pt.y + p1.x * p0.y - p1.y * p0.x) / chordLen;
            if (d > maxDist) {
                maxDist = d;
                cornerIdx = i;
            }
        }

        if (maxDist >= 18.0 && cornerIdx >= 6 && cornerIdx + 6 < sampledPts.size()) {
            auto sSub1 = std::make_unique<Stroke>();
            sSub1->applyStyleFrom(stroke);
            std::vector<Point> pts1(sampledPts.begin(), sampledPts.begin() + cornerIdx + 1);
            sSub1->setPointVector(std::move(pts1));

            auto sSub2 = std::make_unique<Stroke>();
            sSub2->applyStyleFrom(stroke);
            std::vector<Point> pts2(sampledPts.begin() + cornerIdx, sampledPts.end());
            sSub2->setPointVector(std::move(pts2));

            auto c1 = CircuitFeatureClassifier::classify(sSub1.get());
            auto c2 = CircuitFeatureClassifier::classify(sSub2.get());
            bool sub1IsComp = (c1 == CircuitFeatureClass::ResistorIeee || c1 == CircuitFeatureClass::Inductor);
            bool sub2IsComp = (c2 == CircuitFeatureClass::ResistorIeee || c2 == CircuitFeatureClass::Inductor);
            bool sub1IsWire = (c1 == CircuitFeatureClass::StraightWire ||
                               CircuitFeatureClassifier::extractFeatures(sSub1.get()).sinuosity <= 1.15);
            bool sub2IsWire = (c2 == CircuitFeatureClass::StraightWire ||
                               CircuitFeatureClassifier::extractFeatures(sSub2.get()).sinuosity <= 1.15);

            if (sub1IsWire && sub2IsComp) {
                parts.push_back({std::move(sSub1), false, true});
                parts.push_back({std::move(sSub2), true, false});
                return parts;
            } else if (sub1IsComp && sub2IsWire) {
                parts.push_back({std::move(sSub1), true, false});
                parts.push_back({std::move(sSub2), false, true});
                return parts;
            } else if (!sub1IsWire && !sub2IsWire) {
                // If cornerIdx landed inside a coil/zig-zag and split a component in half,
                // walk outward toward the start or end to find the actual 90-degree wire corner!
                for (size_t k = 6; k < cornerIdx; ++k) {
                    auto candWire = std::make_unique<Stroke>();
                    candWire->applyStyleFrom(stroke);
                    candWire->setPointVector(std::vector<Point>(sampledPts.begin(), sampledPts.begin() + k + 1));
                    auto wf = CircuitFeatureClassifier::extractFeatures(candWire.get());
                    if (wf.sinuosity > 1.12 || wf.alternatingExtremaCount > 0) break;
                    // Check if the direction turns by ~60-120 deg at k
                    if (k + 6 < sampledPts.size()) {
                        Point uVec(sampledPts[k].x - sampledPts[0].x, sampledPts[k].y - sampledPts[0].y);
                        Point vVec(sampledPts.back().x - sampledPts[k].x, sampledPts.back().y - sampledPts[k].y);
                        double lu = std::hypot(uVec.x, uVec.y), lv = std::hypot(vVec.x, vVec.y);
                        if (lu >= 18.0 && lv >= 25.0 && std::abs(uVec.x * vVec.x + uVec.y * vVec.y) <= 0.45 * lu * lv) {
                            auto candComp = std::make_unique<Stroke>();
                            candComp->applyStyleFrom(stroke);
                            candComp->setPointVector(std::vector<Point>(sampledPts.begin() + k, sampledPts.end()));
                            auto cc = CircuitFeatureClassifier::classify(candComp.get());
                            if (cc == CircuitFeatureClass::ResistorIeee || cc == CircuitFeatureClass::Inductor) {
                                parts.push_back({std::move(candWire), false, true});
                                parts.push_back({std::move(candComp), true, false});
                                return parts;
                            }
                        }
                    }
                }
            }
        }
    }

    // Never decompose a stroke that already classifies as an Inductor into sub-parts,
    // because looped/arched inductor coils can fool baseline extrema splitting into cutting off one coil!
    if (CircuitFeatureClassifier::classify(stroke) == CircuitFeatureClass::Inductor) {
        return parts;
    }

    if (!feat.hasOscillatingBody || feat.alternatingExtremaCount < 4) {
        return parts;
    }

    // Require genuine zig-zag/coil teeth in the oscillating body
    if (feat.bodySinuosity < 1.20) {
        return parts;
    }

    size_t bStartIdx = feat.extrema.front().index;
    size_t bEndIdx = feat.extrema.back().index;

    if (bStartIdx >= sampledPts.size() || bEndIdx >= sampledPts.size() || bStartIdx >= bEndIdx) {
        return parts;
    }

    // Walk outward from the first and last peak/valley back to where the stroke meets the baseline (|v| <= 2px)
    // so the entry/exit ramps of the resistor/inductor stay with the body instead of leaving a gap!
    double cosA = std::cos(-feat.chordAngle);
    double sinA = std::sin(-feat.chordAngle);
    auto getPerpV = [&](const Point& p) {
        double px = p.x - feat.chordStart.x;
        double py = p.y - feat.chordStart.y;
        return std::abs(sinA * px + cosA * py);
    };

    while (bStartIdx > 0 && getPerpV(sampledPts[bStartIdx]) > 2.0) {
        bStartIdx--;
    }
    while (bEndIdx + 1 < sampledPts.size() && getPerpV(sampledPts[bEndIdx]) > 2.0) {
        bEndIdx++;
    }

    double lead1Dist = sampledPts.front().lineLengthTo(sampledPts[bStartIdx]);
    double lead2Dist = sampledPts[bEndIdx].lineLengthTo(sampledPts.back());

    if (lead1Dist < 12.0 && lead2Dist < 12.0) {
        return parts;
    }

    if (lead1Dist >= 10.0 && bStartIdx >= 3) {
        auto sLead1 = std::make_unique<Stroke>();
        sLead1->applyStyleFrom(stroke);
        std::vector<Point> pList;
        for (size_t i = 0; i <= bStartIdx; ++i) {
            pList.push_back(sampledPts[i]);
        }
        sLead1->setPointVector(std::move(pList));
        parts.push_back({std::move(sLead1), false, true});
    }

    {
        auto sBody = std::make_unique<Stroke>();
        sBody->applyStyleFrom(stroke);
        std::vector<Point> pList;
        for (size_t i = bStartIdx; i <= bEndIdx; ++i) {
            pList.push_back(sampledPts[i]);
        }
        sBody->setPointVector(std::move(pList));
        parts.push_back({std::move(sBody), true, false});
    }

    if (lead2Dist >= 10.0 && bEndIdx + 3 <= sampledPts.size()) {
        auto sLead2 = std::make_unique<Stroke>();
        sLead2->applyStyleFrom(stroke);
        std::vector<Point> pList;
        for (size_t i = bEndIdx; i < sampledPts.size(); ++i) {
            pList.push_back(sampledPts[i]);
        }
        sLead2->setPointVector(std::move(pList));
        parts.push_back({std::move(sLead2), false, true});
    }

    return parts;
}

auto CircuitDecomposer::splitStrokeAtPoints(const Stroke* stroke,
                                            const std::vector<Point>& splitPoints,
                                            double maxDist,
                                            double minEndpointDist)
        -> std::vector<std::unique_ptr<Stroke>> {
    std::vector<std::unique_ptr<Stroke>> result;
    if (!stroke || stroke->getPointCount() < 2 || splitPoints.empty()) {
        return result;
    }

    const auto& pts = stroke->getPointVector();

    auto feat = CircuitFeatureClassifier::extractFeatures(stroke);
    if (feat.sinuosity > 1.25 || feat.alternatingExtremaCount > 0) {
        return result; // Do not split components
    }

    struct SplitCandidate {
        size_t segIdx;
        Point proj;
        double distAlongStroke;
    };
    std::vector<SplitCandidate> candidates;

    std::vector<double> cumLen(pts.size(), 0.0);
    for (size_t i = 1; i < pts.size(); ++i) {
        cumLen[i] = cumLen[i - 1] + pts[i - 1].lineLengthTo(pts[i]);
    }
    double totalLen = cumLen.back();

    for (const auto& sp: splitPoints) {
        double bestDist = maxDist;
        size_t bestSeg = 0;
        Point bestProj;
        bool found = false;

        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            Point a = pts[i];
            Point b = pts[i + 1];
            double segDx = b.x - a.x;
            double segDy = b.y - a.y;
            double segLenSq = segDx * segDx + segDy * segDy;
            if (segLenSq < 1e-4) continue;

            double t = std::clamp(((sp.x - a.x) * segDx + (sp.y - a.y) * segDy) / segLenSq, 0.0, 1.0);
            Point proj(a.x + t * segDx, a.y + t * segDy);
            double d = sp.lineLengthTo(proj);

            if (d <= bestDist) {
                double distAlong = cumLen[i] + a.lineLengthTo(proj);
                if (distAlong >= minEndpointDist && (totalLen - distAlong) >= minEndpointDist) {
                    bestDist = d;
                    bestSeg = i;
                    bestProj = proj;
                    found = true;
                }
            }
        }

        if (found) {
            double distAlong = cumLen[bestSeg] + pts[bestSeg].lineLengthTo(bestProj);
            candidates.push_back({bestSeg, bestProj, distAlong});
        }
    }

    if (candidates.empty()) {
        return result;
    }

    std::sort(candidates.begin(), candidates.end(), [](const SplitCandidate& a, const SplitCandidate& b) {
        return a.distAlongStroke < b.distAlongStroke;
    });

    std::vector<SplitCandidate> uniqueSplits;
    for (const auto& c: candidates) {
        if (uniqueSplits.empty() || (c.distAlongStroke - uniqueSplits.back().distAlongStroke) >= minEndpointDist) {
            uniqueSplits.push_back(c);
        }
    }

    size_t curPtIdx = 0;
    for (size_t sIdx = 0; sIdx <= uniqueSplits.size(); ++sIdx) {
        auto sub = std::make_unique<Stroke>();
        sub->applyStyleFrom(stroke);

        if (sIdx == 0) {
            for (size_t i = 0; i <= uniqueSplits[0].segIdx; ++i) {
                sub->addPoint(pts[i]);
            }
            sub->addPoint(uniqueSplits[0].proj);
            curPtIdx = uniqueSplits[0].segIdx + 1;
        } else if (sIdx == uniqueSplits.size()) {
            sub->addPoint(uniqueSplits.back().proj);
            for (size_t i = curPtIdx; i < pts.size(); ++i) {
                sub->addPoint(pts[i]);
            }
        } else {
            sub->addPoint(uniqueSplits[sIdx - 1].proj);
            for (size_t i = curPtIdx; i <= uniqueSplits[sIdx].segIdx; ++i) {
                sub->addPoint(pts[i]);
            }
            sub->addPoint(uniqueSplits[sIdx].proj);
            curPtIdx = uniqueSplits[sIdx].segIdx + 1;
        }

        if (sub->getPointCount() >= 2) {
            result.push_back(std::move(sub));
        }
    }

    return result;
}

}  // namespace xoj::circuit
