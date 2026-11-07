/*
 * Xournal++
 *
 * Circuit Structural Feature Classifier
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include "CircuitFeatureClassifier.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

#include "CircuitDecomposer.h"
#include "CircuitTemplate.h"

namespace xoj::circuit {

namespace {

// Point-to-segment distance and parameter t in [0, 1]
auto pointToSegmentDist(const Point& p, const Point& a, const Point& b, double* outT = nullptr) -> double {
    double dx = b.x - a.x;
    double dy = b.y - a.y;
    double lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-6) {
        if (outT) *outT = 0.0;
        return p.lineLengthTo(a);
    }
    double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / lenSq, 0.0, 1.0);
    if (outT) *outT = t;
    Point proj(a.x + t * dx, a.y + t * dy);
    return p.lineLengthTo(proj);
}

// Strict segment-segment intersection (excluding shared endpoints)
auto segmentsProperlyIntersect(const Point& a, const Point& b, const Point& c, const Point& d) -> bool {
    auto cross = [](const Point& o, const Point& p, const Point& q) {
        return (p.x - o.x) * (q.y - o.y) - (p.y - o.y) * (q.x - o.x);
    };
    double d1 = cross(c, d, a);
    double d2 = cross(c, d, b);
    double d3 = cross(a, b, c);
    double d4 = cross(a, b, d);
    return ((d1 > 1e-5 && d2 < -1e-5) || (d1 < -1e-5 && d2 > 1e-5)) &&
           ((d3 > 1e-5 && d4 < -1e-5) || (d3 < -1e-5 && d4 > 1e-5));
}

auto computeRdpCount(const std::vector<Point>& pts, size_t start, size_t end, double eps) -> size_t {
    if (end <= start + 1) return 1;
    double maxDist = 0.0;
    size_t maxIdx = start;
    const Point& a = pts[start];
    const Point& b = pts[end];
    for (size_t i = start + 1; i < end; ++i) {
        double d = pointToSegmentDist(pts[i], a, b);
        if (d > maxDist) {
            maxDist = d;
            maxIdx = i;
        }
    }
    if (maxDist > eps) {
        return computeRdpCount(pts, start, maxIdx, eps) + computeRdpCount(pts, maxIdx, end, eps);
    }
    return 1;
}

auto computeLocalVertexAngle(const std::vector<Point>& pts, size_t idx, size_t step) -> double {
    size_t i0 = (idx > step) ? (idx - step) : 0;
    size_t i1 = std::min(pts.size() - 1, idx + step);
    if (i0 >= idx || i1 <= idx) return 180.0;
    Point u(pts[i0].x - pts[idx].x, pts[i0].y - pts[idx].y);
    Point v(pts[i1].x - pts[idx].x, pts[i1].y - pts[idx].y);
    double lu = std::hypot(u.x, u.y);
    double lv = std::hypot(v.x, v.y);
    if (lu < 1e-4 || lv < 1e-4) return 180.0;
    double dot = std::clamp((u.x * v.x + u.y * v.y) / (lu * lv), -1.0, 1.0);
    return std::acos(dot) * (180.0 / M_PI);
}

}  // namespace

auto CircuitFeatureClassifier::isCleanGeometricStroke(const Stroke* stroke) -> bool {
    if (!stroke || stroke->getPointCount() < 2) {
        return false;
    }

    const auto& pts = stroke->getPointVector();
    const size_t n = pts.size();

    // 1. Exact 2-point straight line (line tool or snapped wire/bar/plate)
    if (n == 2) {
        return pts.front().lineLengthTo(pts.back()) >= 1.0;
    }

    // 2. Exact 3-point orthogonal corner or arrowhead
    if (n == 3) {
        double dx1 = std::abs(pts[1].x - pts[0].x);
        double dy1 = std::abs(pts[1].y - pts[0].y);
        double dx2 = std::abs(pts[2].x - pts[1].x);
        double dy2 = std::abs(pts[2].y - pts[1].y);
        bool ortho1 = (dx1 < 1e-2 || dy1 < 1e-2);
        bool ortho2 = (dx2 < 1e-2 || dy2 < 1e-2);
        if (ortho1 && ortho2) {
            return true;
        }
    }

    // 3. Closed polygon with 4 to 6 vertices (triangle, rectangle, pentagon from ShapeRecognizer)
    if (n >= 4 && n <= 6 && pts.front().lineLengthTo(pts.back()) < 0.05) {
        return true;
    }

    // 4. Clean circle / node marker ring (generated with uniform points and <1.5% radial variance)
    if (n >= 16 && pts.front().lineLengthTo(pts.back()) < 0.5) {
        Point center(0.0, 0.0);
        for (size_t i = 0; i + 1 < n; ++i) {
            center.x += pts[i].x;
            center.y += pts[i].y;
        }
        center.x /= static_cast<double>(n - 1);
        center.y /= static_cast<double>(n - 1);
        double meanR = 0.0;
        for (size_t i = 0; i + 1 < n; ++i) {
            meanR += pts[i].lineLengthTo(center);
        }
        meanR /= static_cast<double>(n - 1);
        if (meanR >= 2.0) {
            double varR = 0.0;
            for (size_t i = 0; i + 1 < n; ++i) {
                double d = pts[i].lineLengthTo(center) - meanR;
                varR += d * d;
            }
            double stdR = std::sqrt(varR / static_cast<double>(n - 1));
            if (stdR / meanR < 0.015) {
                return true;
            }
        }
    }

    return false;
}

auto CircuitFeatureClassifier::extractFeatures(const Stroke* stroke) -> StrokeStructuralFeatures {
    StrokeStructuralFeatures feat;
    if (!stroke || stroke->getPointCount() < 2) {
        return feat;
    }

    const auto& pts = stroke->getPointVector();
    feat.chordStart = pts.front();
    feat.chordEnd = pts.back();

    double dx = feat.chordEnd.x - feat.chordStart.x;
    double dy = feat.chordEnd.y - feat.chordStart.y;
    feat.chordLength = std::hypot(dx, dy);

    // Compute arc length on raw points even for 2-point strokes
    feat.arcLength = 0.0;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        feat.arcLength += pts[i].lineLengthTo(pts[i + 1]);
    }
    feat.sinuosity = (feat.chordLength > 1e-3) ? (feat.arcLength / feat.chordLength) : 1.0;

    if (pts.size() < 4 || feat.chordLength < 5.0) {
        return feat;
    }

    feat.chordAngle = std::atan2(dy, dx);
    double cosA = std::cos(-feat.chordAngle);
    double sinA = std::sin(-feat.chordAngle);

    // Resample with dense equidistant sampling (every 1.5 - 2.0 px) so no sharp teeth are missed
    size_t sampleCount = std::clamp(static_cast<size_t>(feat.arcLength / 2.0), size_t(64), size_t(256));
    auto sampledPts = CircuitTemplate::resampleEquidistant(pts, sampleCount);
    if (sampledPts.size() < 16) {
        return feat;
    }

    // Count self-intersections on a coarsened polyline (~4px step) to detect looped inductors
    {
        std::vector<Point> coarsePts;
        coarsePts.reserve(sampledPts.size() / 2 + 2);
        for (size_t i = 0; i < sampledPts.size(); i += 2) {
            coarsePts.push_back(sampledPts[i]);
        }
        if (coarsePts.back().lineLengthTo(sampledPts.back()) > 0.5) {
            coarsePts.push_back(sampledPts.back());
        }
        for (size_t i = 0; i + 1 < coarsePts.size(); ++i) {
            for (size_t j = i + 3; j + 1 < coarsePts.size(); ++j) {
                if (segmentsProperlyIntersect(coarsePts[i], coarsePts[i + 1], coarsePts[j], coarsePts[j + 1])) {
                    feat.selfIntersectionCount++;
                    break; // count at most 1 loop per entering segment
                }
            }
        }
    }

    // Compute hand tremor RMS against a 7-point smoothed curve
    {
        double sqErrSum = 0.0;
        size_t errCnt = 0;
        for (size_t i = 3; i + 3 < sampledPts.size(); ++i) {
            double sx = 0.0, sy = 0.0;
            for (int k = -3; k <= 3; ++k) {
                sx += sampledPts[i + k].x;
                sy += sampledPts[i + k].y;
            }
            sx /= 7.0;
            sy /= 7.0;
            double ex = sampledPts[i].x - sx;
            double ey = sampledPts[i].y - sy;
            sqErrSum += ex * ex + ey * ey;
            errCnt++;
        }
        feat.tremorRms = (errCnt > 0) ? std::sqrt(sqErrSum / static_cast<double>(errCnt)) : 0.0;
    }

    std::vector<double> uVals;
    std::vector<double> vVals;
    uVals.reserve(sampledPts.size());
    vVals.reserve(sampledPts.size());

    for (const auto& p: sampledPts) {
        double px = p.x - feat.chordStart.x;
        double py = p.y - feat.chordStart.y;
        double u = (cosA * px - sinA * py) / feat.chordLength;
        double v = sinA * px + cosA * py;
        uVals.push_back(u);
        vVals.push_back(v);

        if (v > 0.0) {
            feat.maxPerpPositive = std::max(feat.maxPerpPositive, v);
        } else {
            feat.maxPerpNegative = std::max(feat.maxPerpNegative, -v);
        }
    }

    if (feat.chordLength < 15.0) {
        return feat;
    }

    // Smooth v values with 5-point binomial filter to suppress hand tremor
    std::vector<double> vSmooth = vVals;
    for (size_t i = 2; i + 2 < vVals.size(); ++i) {
        vSmooth[i] = (vVals[i - 2] + 4.0 * vVals[i - 1] + 6.0 * vVals[i] + 4.0 * vVals[i + 1] + vVals[i + 2]) / 16.0;
    }

    // 1. Find all raw local extrema (peaks and valleys of vSmooth)
    struct RawExtremum {
        size_t index;
        double u;
        double v;
        bool isPeak;
    };
    std::vector<RawExtremum> rawExtrema;
    for (size_t i = 1; i + 1 < vSmooth.size(); ++i) {
        if (vSmooth[i] > vSmooth[i - 1] && vSmooth[i] >= vSmooth[i + 1]) {
            rawExtrema.push_back({i, uVals[i], vVals[i], true});
        } else if (vSmooth[i] < vSmooth[i - 1] && vSmooth[i] <= vSmooth[i + 1]) {
            rawExtrema.push_back({i, uVals[i], vVals[i], false});
        }
    }

    // 2. Scale- and noise-aware peak-to-peak amplitude hysteresis:
    // Gentle hand waviness (e.g. 3pt wave on a 150pt wire) must NOT trigger component extrema.
    const double strokeW = std::max(1.0, stroke->getWidth());
    const double minAmp = std::max({3.5 * strokeW, 5.0 * feat.tremorRms, 0.06 * feat.chordLength, 4.5});
    const double minExcursion = std::max({1.8 * strokeW, 0.03 * feat.chordLength, 2.2});

    std::vector<StrokeExtremum> significant;
    const size_t angleStep = std::clamp(sampledPts.size() / 24, size_t(2), size_t(5));

    for (const auto& ex: rawExtrema) {
        double vAngle = computeLocalVertexAngle(sampledPts, ex.index, angleStep);
        if (significant.empty()) {
            if (std::abs(ex.v) >= minExcursion) {
                significant.push_back({ex.index, ex.u, ex.v, ex.isPeak, vAngle});
            }
        } else {
            auto& last = significant.back();
            if (ex.isPeak == last.isPositive) {
                // Same direction: keep the more extreme point
                if (ex.isPeak && ex.v > last.v) {
                    last = {ex.index, ex.u, ex.v, ex.isPeak, vAngle};
                } else if (!ex.isPeak && ex.v < last.v) {
                    last = {ex.index, ex.u, ex.v, ex.isPeak, vAngle};
                }
            } else {
                // Opposite direction: require significant transition amplitude
                if (std::abs(ex.v - last.v) >= minAmp) {
                    significant.push_back({ex.index, ex.u, ex.v, ex.isPeak, vAngle});
                }
            }
        }
    }

    feat.extrema = std::move(significant);
    feat.alternatingExtremaCount = feat.extrema.size();

    double peakAngleSum = 0.0;
    size_t peakAngleCnt = 0;
    double valleyAngleSum = 0.0;
    size_t valleyAngleCnt = 0;

    for (const auto& ex: feat.extrema) {
        if (ex.isPositive) {
            peakAngleSum += ex.vertexAngleDeg;
            peakAngleCnt++;
            if (ex.v >= minExcursion) {
                feat.positivePeakCount++;
            }
        } else {
            valleyAngleSum += ex.vertexAngleDeg;
            valleyAngleCnt++;
            if (ex.v <= -minExcursion) {
                feat.negativeValleyCount++;
            }
        }
    }

    if (peakAngleCnt > 0) feat.avgPeakAngleDeg = peakAngleSum / static_cast<double>(peakAngleCnt);
    if (valleyAngleCnt > 0) feat.avgValleyAngleDeg = valleyAngleSum / static_cast<double>(valleyAngleCnt);

    // Compute peak-to-peak amplitude median/CV and spacing CV
    if (feat.extrema.size() >= 2) {
        std::vector<double> amps;
        std::vector<double> spacings;
        for (size_t i = 0; i + 1 < feat.extrema.size(); ++i) {
            amps.push_back(std::abs(feat.extrema[i + 1].v - feat.extrema[i].v));
            double du = std::abs(feat.extrema[i + 1].u - feat.extrema[i].u);
            spacings.push_back(du);
        }
        std::vector<double> sortedAmps = amps;
        std::sort(sortedAmps.begin(), sortedAmps.end());
        feat.peakToPeakMedian = sortedAmps[sortedAmps.size() / 2];

        auto computeCv = [](const std::vector<double>& vals) {
            if (vals.size() < 2) return 0.0;
            double mean = std::accumulate(vals.begin(), vals.end(), 0.0) / static_cast<double>(vals.size());
            if (mean < 1e-5) return 0.0;
            double sq = 0.0;
            for (double x: vals) sq += (x - mean) * (x - mean);
            return std::sqrt(sq / static_cast<double>(vals.size())) / mean;
        };
        feat.amplitudeCv = computeCv(amps);
        feat.spacingCv = computeCv(spacings);
    }

    // If alternating extrema exist, identify active oscillating body range
    if (feat.alternatingExtremaCount >= 2) {
        feat.bodyStartU = std::clamp(feat.extrema.front().u - 0.03, 0.0, 1.0);
        feat.bodyEndU = std::clamp(feat.extrema.back().u + 0.03, 0.0, 1.0);
        size_t bStart = feat.extrema.front().index;
        size_t bEnd = feat.extrema.back().index;
        double bodyChord = sampledPts[bStart].lineLengthTo(sampledPts[bEnd]);
        if (bodyChord < 1.0) {
            bodyChord = 1.0;
        }
        double bodyArc = 0.0;
        for (size_t k = bStart; k < bEnd && k + 1 < sampledPts.size(); ++k) {
            bodyArc += sampledPts[k].lineLengthTo(sampledPts[k + 1]);
        }
        feat.bodySinuosity = (bodyChord > 0.0) ? (bodyArc / bodyChord) : 1.0;
        feat.hasOscillatingBody = true;
    }

    // Check if motion is unipolar (e.g. inductor coils)
    // Also detect inductor coils whose bottom loops or cusps dip moderately below the lead line!
    double maxPos = feat.maxPerpPositive;
    double maxNeg = feat.maxPerpNegative;
    if (maxPos > 0.0 || maxNeg > 0.0) {
        if (maxNeg <= 0.35 * maxPos && (feat.positivePeakCount >= 2 || feat.extrema.size() >= 4)) {
            feat.isUnipolar = true;
        } else if (maxPos <= 0.35 * maxNeg && (feat.negativeValleyCount >= 2 || feat.extrema.size() >= 4)) {
            feat.isUnipolar = true;
        } else if (feat.selfIntersectionCount >= 2 && (maxNeg <= 0.55 * maxPos || maxPos <= 0.55 * maxNeg)) {
            feat.isUnipolar = true;
        } else if (feat.extrema.size() >= 5 && (feat.avgPeakAngleDeg >= feat.avgValleyAngleDeg + 20.0 ||
                                                feat.avgValleyAngleDeg >= feat.avgPeakAngleDeg + 20.0)) {
            // Arched inductor coils have rounded arches on one side and sharp cusps on the other
            if (maxNeg <= 0.45 * maxPos || maxPos <= 0.45 * maxNeg) {
                feat.isUnipolar = true;
            }
        }
    }

    return feat;
}

auto CircuitFeatureClassifier::detectArrow(const Stroke* stroke, Point& outShaftStart, Point& outTip) -> bool {
    if (!stroke || stroke->getPointCount() < 4) {
        return false;
    }

    const auto& pts = stroke->getPointVector();
    const size_t n = pts.size();

    double totalArc = 0.0;
    for (size_t i = 0; i + 1 < n; ++i) {
        totalArc += pts[i].lineLengthTo(pts[i + 1]);
    }
    if (totalArc < 18.0) {
        return false;
    }

    // Case 1: Shaft first, then arrowhead at the end (start at pts[0], tip at max distance)
    const Point& p0 = pts.front();
    double maxDist0 = 0.0;
    size_t tipIdx0 = 0;
    for (size_t i = 1; i < n; ++i) {
        double d = pts[i].lineLengthTo(p0);
        if (d > maxDist0) {
            maxDist0 = d;
            tipIdx0 = i;
        }
    }

    if (maxDist0 >= 16.0 && tipIdx0 >= 1 && tipIdx0 + 1 < n) {
        double shaftArc0 = 0.0;
        for (size_t i = 0; i < tipIdx0; ++i) {
            shaftArc0 += pts[i].lineLengthTo(pts[i + 1]);
        }
        // Shaft is roughly straight
        if (shaftArc0 / maxDist0 <= 1.22) {
            double headArc0 = 0.0;
            for (size_t i = tipIdx0; i + 1 < n; ++i) {
                headArc0 += pts[i].lineLengthTo(pts[i + 1]);
            }
            if (headArc0 >= 4.0 && headArc0 <= std::max(30.0, maxDist0 * 0.65)) {
                bool headNearTip = true;
                for (size_t i = tipIdx0 + 1; i < n; ++i) {
                    if (pts[i].lineLengthTo(pts[tipIdx0]) > std::max(18.0, maxDist0 * 0.50)) {
                        headNearTip = false;
                        break;
                    }
                }
                // Verify the arrowhead actually folds back toward the shaft (acute angle at tip < 82 degrees),
                // NOT a ~120-degree BJT or L-wire dogleg bend!
                Point shaftVec(pts[tipIdx0].x - p0.x, pts[tipIdx0].y - p0.y);
                Point headVec(pts.back().x - pts[tipIdx0].x, pts.back().y - pts[tipIdx0].y);
                double sLen = std::hypot(shaftVec.x, shaftVec.y);
                double hLen = std::hypot(headVec.x, headVec.y);
                bool foldsBack = (sLen > 1.0 && hLen > 1.0 && (shaftVec.x * headVec.x + shaftVec.y * headVec.y) < -0.10 * sLen * hLen);
                if (headNearTip && foldsBack) {
                    outShaftStart = p0;
                    outTip = pts[tipIdx0];
                    return true;
                }
            }
        }
    }

    // Case 2: Arrowhead first, then shaft to pts.back()
    const Point& pEnd = pts.back();
    double maxDistEnd = 0.0;
    size_t tipIdxEnd = 0;
    for (size_t i = 0; i + 1 < n; ++i) {
        double d = pts[i].lineLengthTo(pEnd);
        if (d > maxDistEnd) {
            maxDistEnd = d;
            tipIdxEnd = i;
        }
    }

    if (maxDistEnd >= 16.0 && tipIdxEnd >= 1 && tipIdxEnd + 1 <= n) {
        double shaftArcEnd = 0.0;
        for (size_t i = tipIdxEnd; i + 1 < n; ++i) {
            shaftArcEnd += pts[i].lineLengthTo(pts[i + 1]);
        }
        if (shaftArcEnd / maxDistEnd <= 1.22) {
            double headArcEnd = 0.0;
            for (size_t i = 0; i < tipIdxEnd; ++i) {
                headArcEnd += pts[i].lineLengthTo(pts[i + 1]);
            }
            if (headArcEnd >= 4.0 && headArcEnd <= std::max(28.0, maxDistEnd * 0.65)) {
                bool headNearTip = true;
                for (size_t i = 0; i < tipIdxEnd; ++i) {
                    if (pts[i].lineLengthTo(pts[tipIdxEnd]) > std::max(18.0, maxDistEnd * 0.45)) {
                        headNearTip = false;
                        break;
                    }
                }
                Point shaftVec(pts[tipIdxEnd].x - pEnd.x, pts[tipIdxEnd].y - pEnd.y);
                Point headVec(pts.front().x - pts[tipIdxEnd].x, pts.front().y - pts[tipIdxEnd].y);
                double sLen = std::hypot(shaftVec.x, shaftVec.y);
                double hLen = std::hypot(headVec.x, headVec.y);
                bool foldsBack = (sLen > 1.0 && hLen > 1.0 && (shaftVec.x * headVec.x + shaftVec.y * headVec.y) < -0.10 * sLen * hLen);
                if (headNearTip && foldsBack) {
                    outShaftStart = pEnd;
                    outTip = pts[tipIdxEnd];
                    return true;
                }
            }
        }
    }

    return false;
}

auto CircuitFeatureClassifier::detectSingleStrokeGround(const Stroke* stroke, Point& outTopPt, Point& outBottomPt) -> bool {
    if (!stroke || stroke->getPointCount() < 4) {
        return false;
    }

    auto feat = extractFeatures(stroke);
    if (feat.alternatingExtremaCount >= 3 || feat.bodySinuosity > 1.25) {
        return false;
    }

    auto bbox = stroke->getBoundingBox();
    if (bbox.height < 14.0 || bbox.width < 10.0) {
        return false;
    }

    const auto& pts = stroke->getPointVector();
    const Point& p0 = pts.front();

    if (p0.y > bbox.y + bbox.height * 0.35) {
        return false;
    }
    double centerX = bbox.x + bbox.width * 0.5;
    if (std::abs(p0.x - centerX) > bbox.width * 0.35) {
        return false;
    }

    for (const auto& p: pts) {
        if (p.y < bbox.y + bbox.height * 0.50) {
            if (std::abs(p.x - centerX) > bbox.width * 0.28) {
                return false;
            }
        }
    }

    double botMinX = 1e9;
    double botMaxX = -1e9;
    size_t botPointCount = 0;

    for (const auto& p: pts) {
        if (p.y >= bbox.y + bbox.height * 0.65) {
            botMinX = std::min(botMinX, p.x);
            botMaxX = std::max(botMaxX, p.x);
            botPointCount++;
        }
    }

    if (botPointCount >= 2 && (botMaxX - botMinX) >= bbox.width * 0.60) {
        outTopPt = Point(centerX, bbox.y);
        outBottomPt = Point(centerX, bbox.y + bbox.height);
        return true;
    }

    return false;
}

auto CircuitFeatureClassifier::classify(const Stroke* stroke) -> CircuitFeatureClass {
    if (!stroke || stroke->getPointCount() < 2) {
        return CircuitFeatureClass::Unknown;
    }

    const auto& pts = stroke->getPointVector();
    if (pts.size() == 2) {
        return (pts.front().lineLengthTo(pts.back()) >= 5.0) ? CircuitFeatureClass::StraightWire
                                                            : CircuitFeatureClass::Unknown;
    }

    // 0. Check Arrow
    Point shaftStart, tip;
    if (detectArrow(stroke, shaftStart, tip)) {
        return CircuitFeatureClass::Arrow;
    }

    auto feat = extractFeatures(stroke);
    auto bbox = stroke->getBoundingBox();
    double maxDim = std::max(bbox.width, bbox.height);
    double minDim = std::min(bbox.width, bbox.height);
    double aspect = (minDim > 0.0) ? (maxDim / minDim) : 100.0;

    // 0.5 Protect unattached cursive handwriting (e.g. "mmm", "un", "w") from becoming Inductors/Resistors:
    // Cursive text has no straight wire leads at its ends, has compact height, and high oscillation density.
    if (minDim <= 28.0 && maxDim <= 85.0 && feat.extrema.size() >= 6) {
        double leadStartRatio = feat.extrema.front().u;
        double leadEndRatio = 1.0 - feat.extrema.back().u;
        double extremaDensity = static_cast<double>(feat.extrema.size()) / std::max(1.0, feat.chordLength);
        // No leading/trailing wire leads (starts oscillating immediately) and very dense humps
        if (leadStartRatio <= 0.12 && leadEndRatio <= 0.12 && extremaDensity >= 0.15) {
            return CircuitFeatureClass::Unknown;
        }
    }

    // 1. Inductor vs Resistor discrimination
    // Require genuine multi-cycle oscillation and significant peak-to-peak amplitude relative to chord
    bool hasSignificantOscillation =
            (feat.extrema.size() >= 4 || feat.alternatingExtremaCount >= 4) &&
            feat.peakToPeakMedian >= std::max(5.5, feat.chordLength * 0.065) &&
            (feat.sinuosity >= 1.22 || (feat.hasOscillatingBody && feat.bodySinuosity >= 1.20));

    if (hasSignificantOscillation && feat.chordLength >= 22.0) {
        // Case A: Looped inductor (self-intersections from coil loops)
        if (feat.selfIntersectionCount >= 2) {
            return CircuitFeatureClass::Inductor;
        }

        // Case B: Unipolar arched inductor (arches on one side of baseline, cusps on the other)
        if (feat.isUnipolar && feat.chordLength >= 28.0) {
            bool outerIsPositive = (feat.maxPerpPositive >= feat.maxPerpNegative);
            double outerAngle = outerIsPositive ? feat.avgPeakAngleDeg : feat.avgValleyAngleDeg;
            double innerAngle = outerIsPositive ? feat.avgValleyAngleDeg : feat.avgPeakAngleDeg;
            if (outerAngle >= 68.0 || outerAngle > innerAngle + 10.0 ||
                feat.positivePeakCount >= 3 || feat.negativeValleyCount >= 3) {
                return CircuitFeatureClass::Inductor;
            }
        }

        // Case C: Zig-zag Resistor (IEEE)
        if (maxDim >= 24.0 && aspect >= 1.25) {
            return CircuitFeatureClass::ResistorIeee;
        }
    }

    // Also support classic 3-tooth synthetic resistor (used in unit tests with few points)
    if (feat.chordLength >= 22.0 && feat.positivePeakCount >= 2 && feat.negativeValleyCount >= 2 &&
        feat.peakToPeakMedian >= std::max(6.0, feat.chordLength * 0.10) && feat.sinuosity >= 1.25) {
        return CircuitFeatureClass::ResistorIeee;
    }

    // 2. Check Single-Stroke Ground (only if not an oscillating resistor/inductor)
    Point topPt, botPt;
    if (detectSingleStrokeGround(stroke, topPt, botPt)) {
        return CircuitFeatureClass::Ground;
    }

    // 3. Straight Wire:
    double maxPerp = std::max(feat.maxPerpPositive, feat.maxPerpNegative);
    if (maxPerp <= std::min(8.0, feat.chordLength * 0.07) && feat.alternatingExtremaCount == 0 && feat.sinuosity <= 1.08) {
        return CircuitFeatureClass::StraightWire;
    }

    return CircuitFeatureClass::Unknown;
}

auto CircuitFeatureClassifier::isHandwritingOrAnnotation(const Stroke* stroke) -> bool {
    if (!stroke || stroke->getPointCount() < 2) {
        return true;
    }

    auto bbox = stroke->getBoundingBox();
    double w = bbox.width;
    double h = bbox.height;
    double maxDim = std::max(w, h);
    double minDim = std::min(w, h);
    double diag = std::hypot(w, h);
    double aspect = (minDim > 0.0) ? (maxDim / minDim) : 100.0;

    // 0. Tiny isolated dots, commas, decimal points, or accents (diag < 6.0)
    if (diag < 6.0) {
        return true;
    }

    // Machine-clean geometric strokes (2-point lines >= 6px, corners, polygons) are NEVER handwriting
    if (isCleanGeometricStroke(stroke)) {
        return false;
    }

    // 0.5 Unattached cursive words (e.g. "mmm", "w"): high oscillation density with no wire leads
    auto feat = extractFeatures(stroke);
    if (minDim <= 28.0 && maxDim <= 85.0 && feat.extrema.size() >= 6) {
        double leadStartRatio = feat.extrema.front().u;
        double leadEndRatio = 1.0 - feat.extrema.back().u;
        double extremaDensity = static_cast<double>(feat.extrema.size()) / std::max(1.0, feat.chordLength);
        if (leadStartRatio <= 0.12 && leadEndRatio <= 0.12 && extremaDensity >= 0.15) {
            return true;
        }
    }

    // Never classify circuit components, arrows, or grounds as handwriting
    auto featClass = classify(stroke);
    if (featClass == CircuitFeatureClass::ResistorIeee || featClass == CircuitFeatureClass::Inductor ||
        featClass == CircuitFeatureClass::SineWave || featClass == CircuitFeatureClass::Arrow ||
        featClass == CircuitFeatureClass::Ground || featClass == CircuitFeatureClass::StraightWire) {
        return false;
    }

    // Straight segments (capacitor plates, ground bars, BJT base bars, short wire segments)
    // have low perpendicular deviation from their chord — NEVER classify straight segments as handwriting!
    double maxPerp = std::max(feat.maxPerpPositive, feat.maxPerpNegative);
    if (maxPerp <= std::max(2.5, feat.chordLength * 0.14) && feat.alternatingExtremaCount == 0 && maxDim >= 5.0 && aspect >= 2.2) {
        return false;
    }

    // 1. Tiny curly strokes (accents, small commas, letter fragments) that are NOT straight ground bars
    if (diag < 16.0 && maxPerp > std::max(2.0, feat.chordLength * 0.14)) {
        return true;
    }

    // 2. Check if stroke could be a circle (e.g. AC/DC source or junction node)
    const auto& pts = stroke->getPointVector();
    bool isClosed = pts.front().lineLengthTo(pts.back()) <= maxDim * 0.40;
    if (aspect <= 1.45 && isClosed && maxDim >= 6.0) {
        return false;
    }

    // 3. Compact character-sized strokes ('R', 's', '5', '0', '3', '4', 'K', '2', 'u', 'F', 'V', 'w', etc.)
    // Require substantial width AND height (aspect < 2.5) and genuine multi-segment letter turns
    if (minDim >= 4.0 && maxDim <= 48.0 && aspect < 2.5 && feat.sinuosity > 1.15) {
        return true;
    }

    // 4. Characters or cursive with high sinuosity:
    if (feat.sinuosity > 1.25 && maxDim < 55.0 && aspect < 3.5) {
        return true;
    }

    return false;
}

auto CircuitFeatureClassifier::detectBjtTransistors(const std::vector<Stroke*>& candidates,
                                                    const std::set<Stroke*>& excludedStrokes)
        -> std::vector<BjtTransistorMatch> {
    std::vector<BjtTransistorMatch> matches;
    if (candidates.size() < 3) {
        return matches;
    }

    std::set<Stroke*> consumed = excludedStrokes;

    for (Stroke* sBase: candidates) {
        if (!sBase || sBase->getPointCount() < 2 || consumed.count(sBase)) continue;

        auto box = sBase->getBoundingBox();
        double w = box.width;
        double h = box.height;
        double len = std::hypot(w, h);
        if (len < 16.0 || len > 180.0) continue;

        const auto& pts = sBase->getPointVector();
        double chordDist = pts.front().lineLengthTo(pts.back());
        if (chordDist < 14.0) continue;

        auto baseFeat = extractFeatures(sBase);
        double baseMaxPerp = std::max(baseFeat.maxPerpPositive, baseFeat.maxPerpNegative);
        if (baseFeat.sinuosity > 1.25 || baseMaxPerp > std::max(4.0, chordDist * 0.14) || baseFeat.alternatingExtremaCount > 0) continue;

        bool isVert = (h >= w * 2.2);
        bool isHori = (w >= h * 2.2);
        if (!isVert && !isHori) continue;

        Point baseA = pts.front();
        Point baseB = pts.back();
        if (isVert && baseA.y > baseB.y) std::swap(baseA, baseB);
        if (isHori && baseA.x > baseB.x) std::swap(baseA, baseB);
        Point baseMid((baseA.x + baseB.x) * 0.5, (baseA.y + baseB.y) * 0.5);
        double touchTol = std::clamp(chordDist * 0.35, 14.0, 28.0);

        // Candidate branch touching the interior of the base bar (NOT the very tips, which would be a U-bend or corner!)
        struct BranchCandidate {
            Stroke* stroke = nullptr;
            double barParamT = 0.5;
            Point touchPt;
            Point farEndPt;
            Point initialDir; // unit vector leaving the base bar over the first ~15-25px
            Point kneePt;
            bool hasDogleg = false;
            bool hasBuiltInArrow = false;
            bool arrowTowardsBase = false;
        };

        std::vector<BranchCandidate> sidePosBranches; // right (if vert) or below (if hori)
        std::vector<BranchCandidate> sideNegBranches; // left (if vert) or above (if hori)
        Stroke* baseLeadStroke = nullptr;
        Point baseLeadFarPt = baseMid;

        for (Stroke* sOther: candidates) {
            if (sOther == sBase || !sOther || sOther->getPointCount() < 2 || consumed.count(sOther)) continue;
            auto otherFeat = extractFeatures(sOther);
            if (otherFeat.alternatingExtremaCount >= 2) continue; // never consume resistors/inductors

            const auto& oPts = sOther->getPointVector();
            // Find the closest point anywhere along sOther to the base bar segment [baseA, baseB]
            double bestDist = 1e9;
            double bestTBar = 0.5;
            size_t bestIdx = 0;
            for (size_t k = 0; k < oPts.size(); ++k) {
                double tk = 0.0;
                double dk = pointToSegmentDist(oPts[k], baseA, baseB, &tk);
                if (dk < bestDist) {
                    bestDist = dk;
                    bestTBar = tk;
                    bestIdx = k;
                }
            }

            if (bestDist > touchTol) continue;

            // Check if sOther touches near one of its ends (within first/last 30% of points or 18px of an endpoint)
            double dEnd0 = oPts[bestIdx].lineLengthTo(oPts.front());
            double dEnd1 = oPts[bestIdx].lineLengthTo(oPts.back());
            if (std::min(dEnd0, dEnd1) > std::max(18.0, chordDist * 0.40)) continue;

            bool touchesAtStart = (dEnd0 <= dEnd1);
            double tBar = bestTBar;
            Point touchPt = oPts[bestIdx];
            Point farPt = touchesAtStart ? oPts.back() : oPts.front();

            if (touchPt.lineLengthTo(farPt) < 12.0) continue;

            // Never consume closed circular loops (e.g. terminal rings) or short ticks (< 14px diagonal) as BJT legs!
            auto oBox = sOther->getBoundingBox();
            double oDiag = std::hypot(oBox.width, oBox.height);
            if (oDiag < 14.0 || oPts.front().lineLengthTo(oPts.back()) <= oDiag * 0.60) continue;

            // Find point ~35% of chordDist away from touchPt along the stroke to measure initial departure angle
            double departStep = std::clamp(chordDist * 0.35, 12.0, 28.0);
            Point departPt = farPt;
            if (touchesAtStart) {
                for (size_t k = bestIdx; k < oPts.size(); ++k) {
                    if (oPts[k].lineLengthTo(touchPt) >= departStep) {
                        departPt = oPts[k];
                        break;
                    }
                }
            } else {
                for (size_t k = bestIdx + 1; k-- > 0;) {
                    if (oPts[k].lineLengthTo(touchPt) >= departStep) {
                        departPt = oPts[k];
                        break;
                    }
                }
            }

            double dLen = touchPt.lineLengthTo(departPt);
            if (dLen < 6.0) continue;
            Point initDir((departPt.x - touchPt.x) / dLen, (departPt.y - touchPt.y) / dLen);

            BranchCandidate bc;
            bc.stroke = sOther;
            bc.barParamT = tBar;
            bc.touchPt = touchPt;
            bc.farEndPt = farPt;
            bc.initialDir = initDir;

            // Check if this stroke has a built-in arrow
            Point aStart, aTip;
            if (detectArrow(sOther, aStart, aTip)) {
                bc.hasBuiltInArrow = true;
                bc.arrowTowardsBase = (aTip.lineLengthTo(baseMid) < aStart.lineLengthTo(baseMid));
                // If arrow was drawn at the tip, the emitter pin is at the tip (or far end)
                if (aTip.lineLengthTo(touchPt) > farPt.lineLengthTo(touchPt)) {
                    bc.farEndPt = aTip;
                }
            }

            // Check if the stroke has a dogleg knee (slanted from base bar, then vertical/horizontal wire)
            double maxPerp = 0.0;
            size_t kneeIdx = 0;
            for (size_t k = 1; k + 1 < oPts.size(); ++k) {
                double d = pointToSegmentDist(oPts[k], touchPt, bc.farEndPt);
                if (d > maxPerp) {
                    maxPerp = d;
                    kneeIdx = k;
                }
            }
            if (maxPerp >= 4.0) {
                bc.hasDogleg = true;
                bc.kneePt = oPts[kneeIdx];
                // Recompute initialDir toward the knee so a long dogleg tail doesn't skew the departure angle!
                double kLen = touchPt.lineLengthTo(bc.kneePt);
                if (kLen >= 6.0) {
                    bc.initialDir = Point((bc.kneePt.x - touchPt.x) / kLen, (bc.kneePt.y - touchPt.y) / kLen);
                }
            }

            // Reject separate V-shaped arrowheads (strokes that fold back sharply < 100 deg at their vertex)
            // from being added to ceBranches as a BJT leg — they will be matched as separateArrow below!
            if (bc.hasDogleg && oDiag <= chordDist * 0.70) {
                Point uV(bc.kneePt.x - oPts.front().x, bc.kneePt.y - oPts.front().y);
                Point vV(oPts.back().x - bc.kneePt.x, oPts.back().y - bc.kneePt.y);
                double lu = std::hypot(uV.x, uV.y), lv = std::hypot(vV.x, vV.y);
                if (lu > 1.0 && lv > 1.0 && (uV.x * vV.x + uV.y * vV.y) < -0.15 * lu * lv) {
                    continue;
                }
            }
            // Also reject short horizontal ground bars (< 35px wide, nearly horizontal) from being BJT branches,
            // EXCEPT when they touch the vertical base bar near its midpoint (0.20 <= t <= 0.80), which is the Base Lead!
            if (isVert && oBox.width <= 35.0 && oBox.height <= std::max(5.0, oBox.width * 0.35) &&
                std::abs(bc.initialDir.y) < 0.25 && (bc.barParamT < 0.20 || bc.barParamT > 0.80)) {
                continue;
            }

            bool onPosSide = isVert ? (departPt.x > baseMid.x + 4.0) : (departPt.y > baseMid.y + 4.0);
            bool onNegSide = isVert ? (departPt.x < baseMid.x - 4.0) : (departPt.y < baseMid.y - 4.0);

            if (onPosSide) {
                sidePosBranches.push_back(bc);
            } else if (onNegSide) {
                sideNegBranches.push_back(bc);
            }
        }

        // Choose which side has the collector & emitter pair (must have >= 2 branches)
        auto& ceBranches = (sidePosBranches.size() >= 2) ? sidePosBranches : sideNegBranches;
        auto& oppBranches = (sidePosBranches.size() >= 2) ? sideNegBranches : sidePosBranches;
        if (ceBranches.size() < 2) continue;

        // Sort along the base bar parameter t
        std::sort(ceBranches.begin(), ceBranches.end(),
                  [](const BranchCandidate& a, const BranchCandidate& b) { return a.barParamT < b.barParamT; });

        BranchCandidate bTop = ceBranches.front();
        BranchCandidate bBot = ceBranches.back();

        // CRITICAL: Reject U-bends and capacitor plates!
        // 1. At least one branch must leave the base bar at an oblique angle (|dir.x| and |dir.y| both >= 0.22, ~13-77 deg),
        //    AND the two branches must diverge away from each other along the bar axis!
        double barAxisDiff = isVert ? (bBot.initialDir.y - bTop.initialDir.y) : (bBot.initialDir.x - bTop.initialDir.x);
        bool topIsOblique = (std::abs(bTop.initialDir.x) >= 0.16 && std::abs(bTop.initialDir.y) >= 0.16);
        bool botIsOblique = (std::abs(bBot.initialDir.x) >= 0.16 && std::abs(bBot.initialDir.y) >= 0.16);

        if ((!topIsOblique && !botIsOblique) || barAxisDiff < 0.20) {
            continue;
        }

        // 2. Look for a separate arrowhead stroke touching either bTop or bBot
        Stroke* separateArrow = nullptr;
        bool emitterIsTop = false;
        bool isPnp = false;
        bool hasEmitterArrow = false;

        // First check if a separate short V-shaped arrowhead stroke exists near bBot or bTop
        for (Stroke* sArr: candidates) {
            if (!sArr || sArr == sBase || sArr == bTop.stroke || sArr == bBot.stroke ||
                (!oppBranches.empty() && sArr == oppBranches.front().stroke) || consumed.count(sArr))
                continue;
            auto aBox = sArr->getBoundingBox();
            double aDiag = std::hypot(aBox.width, aBox.height);
            if (aDiag < 4.0 || aDiag > std::max(28.0, chordDist * 0.65)) continue;
            // Never consume a closed circular ring (e.g. open terminal ring) as an arrowhead!
            const auto& aPts = sArr->getPointVector();
            if (aPts.size() >= 6 && aPts.front().lineLengthTo(aPts.back()) <= aDiag * 0.45) continue;

            Point aCenter(aBox.x + aBox.width * 0.5, aBox.y + aBox.height * 0.5);
            Point bBotSlantEnd = bBot.hasDogleg ? bBot.kneePt : bBot.farEndPt;
            Point bTopSlantEnd = bTop.hasDogleg ? bTop.kneePt : bTop.farEndPt;

            double dBot = pointToSegmentDist(aCenter, bBot.touchPt, bBotSlantEnd);
            double dTop = pointToSegmentDist(aCenter, bTop.touchPt, bTopSlantEnd);
            double dBotFull = pointToSegmentDist(aCenter, bBot.touchPt, bBot.farEndPt);
            double dTopFull = pointToSegmentDist(aCenter, bTop.touchPt, bTop.farEndPt);
            double dBotKnee = bBot.hasDogleg ? aCenter.lineLengthTo(bBot.kneePt) : 1e9;
            double dTopKnee = bTop.hasDogleg ? aCenter.lineLengthTo(bTop.kneePt) : 1e9;
            double bestBot = std::min({dBot, dBotFull, dBotKnee});
            double bestTop = std::min({dTop, dTopFull, dTopKnee});
            if (std::min(bestBot, bestTop) <= std::max(touchTol, 18.0)) {
                separateArrow = sArr;
                hasEmitterArrow = true;
                emitterIsTop = (bestTop < bestBot);
                const auto& ref = emitterIsTop ? bTop : bBot;
                Point slantEnd = ref.hasDogleg ? ref.kneePt : ref.farEndPt;
                isPnp = (aCenter.lineLengthTo(ref.touchPt) < aCenter.lineLengthTo(slantEnd));
                break;
            }
        }

        if (!separateArrow) {
            if (bBot.hasBuiltInArrow) {
                hasEmitterArrow = true;
                emitterIsTop = false;
                isPnp = bBot.arrowTowardsBase;
            } else if (bTop.hasBuiltInArrow) {
                hasEmitterArrow = true;
                emitterIsTop = true;
                isPnp = bTop.arrowTowardsBase;
            }
        }

        // Look for optional base lead on the opposite side of the base bar
        for (const auto& opp: oppBranches) {
            if (opp.barParamT >= 0.20 && opp.barParamT <= 0.80) {
                baseLeadStroke = opp.stroke;
                baseLeadFarPt = opp.farEndPt;
                break;
            }
        }

        // Require either an emitter arrow OR an explicit opposite-side base lead (prevents accidental 3-wire matches)
        if (!hasEmitterArrow && !baseLeadStroke) {
            continue;
        }

        const BranchCandidate& emiBranch = emitterIsTop ? bTop : bBot;
        const BranchCandidate& colBranch = emitterIsTop ? bBot : bTop;

        BjtTransistorMatch match;
        match.baseBar = sBase;
        match.emitter = emiBranch.stroke;
        match.collector = colBranch.stroke;
        match.baseLead = baseLeadStroke;
        match.arrowStroke = separateArrow;
        match.isPnp = isPnp;
        match.isVertical = isVert;
        match.baseCenter = baseMid;
        match.baseBarHalfLen = std::clamp(chordDist * 0.5, 12.0, 28.0);

        match.collectorPin = colBranch.farEndPt;
        match.emitterPin = emiBranch.farEndPt;
        match.hasCollectorDogleg = colBranch.hasDogleg;
        match.collectorKnee = colBranch.kneePt;
        match.hasEmitterDogleg = emiBranch.hasDogleg;
        match.emitterKnee = emiBranch.kneePt;

        if (baseLeadStroke) {
            match.basePin = baseLeadFarPt;
        } else {
            bool leadsOnPos = (sidePosBranches.size() >= 2);
            if (isVert) {
                match.basePin = Point(leadsOnPos ? (baseMid.x - 16.0) : (baseMid.x + 16.0), baseMid.y);
            } else {
                match.basePin = Point(baseMid.x, leadsOnPos ? (baseMid.y - 16.0) : (baseMid.y + 16.0));
            }
        }

        consumed.insert(sBase);
        consumed.insert(match.emitter);
        consumed.insert(match.collector);
        if (match.baseLead) consumed.insert(match.baseLead);
        if (match.arrowStroke) consumed.insert(match.arrowStroke);

        // Also consume any extra wire stub that was part of the collector or emitter dogleg
        // (e.g. if the user drew the slanted leg and vertical tail as two separate strokes!)
        for (Stroke* sTail: candidates) {
            if (!sTail || consumed.count(sTail) || sTail->getPointCount() < 2) continue;
            auto tBox = sTail->getBoundingBox();
            double tDiag = std::hypot(tBox.width, tBox.height);
            const auto& tPts = sTail->getPointVector();
            // Never consume closed rings/dots or short non-wire strokes as dogleg tails!
            if (tDiag < 12.0 || tPts.front().lineLengthTo(tPts.back()) <= tDiag * 0.65) continue;
            auto tFeat = extractFeatures(sTail);
            if (tFeat.alternatingExtremaCount >= 2 || tFeat.sinuosity > 1.20) continue;
            if (tPts.front().lineLengthTo(match.collectorPin) <= 16.0) {
                match.collectorKnee = match.collectorPin;
                match.hasCollectorDogleg = true;
                match.collectorPin = tPts.back();
                match.extraConsumedStrokes.push_back(sTail);
                consumed.insert(sTail);
            } else if (tPts.back().lineLengthTo(match.collectorPin) <= 16.0) {
                match.collectorKnee = match.collectorPin;
                match.hasCollectorDogleg = true;
                match.collectorPin = tPts.front();
                match.extraConsumedStrokes.push_back(sTail);
                consumed.insert(sTail);
            } else if (tPts.front().lineLengthTo(match.emitterPin) <= 16.0) {
                match.emitterKnee = match.emitterPin;
                match.hasEmitterDogleg = true;
                match.emitterPin = tPts.back();
                match.extraConsumedStrokes.push_back(sTail);
                consumed.insert(sTail);
            } else if (tPts.back().lineLengthTo(match.emitterPin) <= 16.0) {
                match.emitterKnee = match.emitterPin;
                match.hasEmitterDogleg = true;
                match.emitterPin = tPts.front();
                match.extraConsumedStrokes.push_back(sTail);
                consumed.insert(sTail);
            }
        }

        matches.push_back(match);
    }

    return matches;
}

auto CircuitFeatureClassifier::detectMosfetTransistors(const std::vector<Stroke*>& candidates,
                                                       const std::set<Stroke*>& excludedStrokes)
        -> std::vector<MosfetTransistorMatch> {
    std::vector<MosfetTransistorMatch> matches;
    if (candidates.size() < 3) {
        return matches;
    }

    std::set<Stroke*> consumed = excludedStrokes;

    for (Stroke* sBar: candidates) {
        if (!sBar || sBar->getPointCount() < 2 || consumed.count(sBar)) continue;

        auto box = sBar->getBoundingBox();
        double w = box.width;
        double h = box.height;
        if (h < 22.0 || h > 95.0 || h < w * 2.5) continue; // vertical channel bar

        auto barFeat = extractFeatures(sBar);
        if (barFeat.sinuosity > 1.12 || barFeat.alternatingExtremaCount > 0) continue;

        const auto& pts = sBar->getPointVector();
        Point barTop = (pts.front().y < pts.back().y) ? pts.front() : pts.back();
        Point barBot = (pts.front().y < pts.back().y) ? pts.back() : pts.front();
        Point barMid((barTop.x + barBot.x) * 0.5, (barTop.y + barBot.y) * 0.5);
        double barLen = barTop.lineLengthTo(barBot);

        // Look for:
        // 1) A gate lead approaching from left/right (or parallel gate bar)
        // 2) Two channel legs (drain & source) leaving horizontally on the opposite side (often with vertical doglegs)
        // 3) Either an built-in arrow on one channel leg or a separate arrowhead stroke near one leg
        struct LegCandidate {
            Stroke* stroke = nullptr;
            double yTouch = 0.0;
            Point touchPt;
            Point farEndPt;
            bool hasArrow = false;
        };

        std::vector<LegCandidate> rightLegs;
        std::vector<LegCandidate> leftLegs;

        for (Stroke* sOther: candidates) {
            if (!sOther || sOther == sBar || sOther->getPointCount() < 2 || consumed.count(sOther)) continue;
            auto oFeat = extractFeatures(sOther);
            if (oFeat.alternatingExtremaCount >= 2) continue;

            const auto& oPts = sOther->getPointVector();
            double t0 = 0.0, t1 = 0.0;
            double d0 = pointToSegmentDist(oPts.front(), barTop, barBot, &t0);
            double d1 = pointToSegmentDist(oPts.back(), barTop, barBot, &t1);
            if (std::min(d0, d1) > 14.0) continue;

            bool atStart = (d0 <= d1);
            Point touchPt = atStart ? oPts.front() : oPts.back();
            Point farPt = atStart ? oPts.back() : oPts.front();
            if (touchPt.lineLengthTo(farPt) < 12.0) continue;

            // Never consume closed circular loops (e.g. terminal rings) or short ticks (< 14px diagonal) as MOSFET legs!
            auto oBox = sOther->getBoundingBox();
            double oDiag = std::hypot(oBox.width, oBox.height);
            if (oDiag < 14.0 || oPts.front().lineLengthTo(oPts.back()) <= oDiag * 0.60) continue;

            // Check initial departure direction (must be strictly horizontal, within ~16 deg of horizontal)
            // so slanted BJT collector/emitter legs (~30 deg) are NEVER mistaken for MOSFET channel legs!
            Point departPt = farPt;
            if (atStart) {
                for (const auto& p: oPts) {
                    if (p.lineLengthTo(touchPt) >= 14.0) {
                        departPt = p;
                        break;
                    }
                }
            } else {
                for (auto it = oPts.rbegin(); it != oPts.rend(); ++it) {
                    if (it->lineLengthTo(touchPt) >= 14.0) {
                        departPt = *it;
                        break;
                    }
                }
            }

            double dx = departPt.x - touchPt.x;
            double dy = departPt.y - touchPt.y;
            if (std::abs(dx) < std::abs(dy) * 2.5) continue; // must leave horizontally (< 22 deg)!

            LegCandidate lc;
            lc.stroke = sOther;
            lc.yTouch = touchPt.y;
            lc.touchPt = touchPt;
            lc.farEndPt = farPt;

            Point aStart, aTip;
            if (detectArrow(sOther, aStart, aTip)) {
                lc.hasArrow = true;
            }

            if (dx > 0) {
                rightLegs.push_back(lc);
            } else {
                leftLegs.push_back(lc);
            }
        }

        // Need 2 legs on one side (drain & source) and 1 gate lead on the opposite side
        bool channelOnRight = (rightLegs.size() >= 2 && leftLegs.size() >= 1);
        bool channelOnLeft = (!channelOnRight && leftLegs.size() >= 2 && rightLegs.size() >= 1);
        if (!channelOnRight && !channelOnLeft) continue;

        auto& dsLegs = channelOnRight ? rightLegs : leftLegs;
        auto& gateLegs = channelOnRight ? leftLegs : rightLegs;

        std::sort(dsLegs.begin(), dsLegs.end(),
                  [](const LegCandidate& a, const LegCandidate& b) { return a.yTouch < b.yTouch; });

        LegCandidate drainLeg = dsLegs.front();
        LegCandidate sourceLeg = dsLegs.back();
        if (std::abs(sourceLeg.yTouch - drainLeg.yTouch) < barLen * 0.25) continue;

        // CRITICAL: Distinguish MOSFET from BJT!
        // In a MOSFET, the drain and source legs leave the channel bar horizontally at two widely separated Y positions
        // near the top and bottom of the channel bar (spacing >= 45% of barLen) and stay horizontal over their initial segment.
        if (std::abs(sourceLeg.yTouch - drainLeg.yTouch) < barLen * 0.45) continue;

        // Check for separate arrow stroke near sourceLeg or drainLeg FIRST
        Stroke* separateArrow = nullptr;
        bool hasArrow = false;
        for (Stroke* sArr: candidates) {
            if (!sArr || sArr == sBar || sArr == drainLeg.stroke || sArr == sourceLeg.stroke ||
                sArr == gateLegs.front().stroke || consumed.count(sArr))
                continue;
            auto aBox = sArr->getBoundingBox();
            double aDiag = std::hypot(aBox.width, aBox.height);
            if (aDiag < 4.0 || aDiag > barLen * 0.85) continue;
            const auto& aPts = sArr->getPointVector();
            if (aPts.size() >= 6 && aPts.front().lineLengthTo(aPts.back()) <= aDiag * 0.45) continue;
            Point aCenter(aBox.x + aBox.width * 0.5, aBox.y + aBox.height * 0.5);
            if (aCenter.lineLengthTo(sourceLeg.touchPt) <= 32.0 || aCenter.lineLengthTo(drainLeg.touchPt) <= 32.0) {
                separateArrow = sArr;
                hasArrow = true;
                break;
            }
        }
        if (!hasArrow) {
            hasArrow = (drainLeg.hasArrow || sourceLeg.hasArrow);
        }

        // Also require either an arrow OR at least one dogleg (vertical bend) on drain/source so a simple T-cross isn't matched
        auto drainBox = drainLeg.stroke->getBoundingBox();
        auto sourceBox = sourceLeg.stroke->getBoundingBox();
        bool hasDogleg = (drainBox.height >= 16.0 || sourceBox.height >= 16.0);
        if (!hasArrow && !hasDogleg) continue;

        MosfetTransistorMatch match;
        match.channelBar = sBar;
        match.gateStroke = gateLegs.front().stroke;
        match.drainStroke = drainLeg.stroke;
        match.sourceStroke = sourceLeg.stroke;
        match.arrowStroke = separateArrow;
        match.channelCenter = barMid;
        match.channelHalfLen = std::clamp(barLen * 0.5, 14.0, 32.0);
        match.gatePin = gateLegs.front().farEndPt;
        match.drainPin = drainLeg.farEndPt;
        match.sourcePin = sourceLeg.farEndPt;
        match.isVertical = true;

        consumed.insert(sBar);
        consumed.insert(match.gateStroke);
        consumed.insert(match.drainStroke);
        consumed.insert(match.sourceStroke);
        if (match.arrowStroke) consumed.insert(match.arrowStroke);
        matches.push_back(match);
    }

    return matches;
}

auto CircuitFeatureClassifier::detectParallelCapacitors(const std::vector<Stroke*>& candidates,
                                                        const std::set<Stroke*>& excludedStrokes)
        -> std::vector<ParallelCapacitorMatch> {
    std::vector<ParallelCapacitorMatch> matches;
    if (candidates.size() < 2) {
        return matches;
    }

    std::set<Stroke*> consumed = excludedStrokes;

    for (size_t i = 0; i < candidates.size(); ++i) {
        Stroke* s1 = candidates[i];
        if (!s1 || s1->getPointCount() < 2 || consumed.count(s1)) continue;

        const auto& pts1 = s1->getPointVector();
        double len1 = pts1.front().lineLengthTo(pts1.back());
        if (len1 < 12.0 || len1 > 75.0) continue;

        auto feat1 = extractFeatures(s1);
        if (feat1.sinuosity > 1.35 || feat1.alternatingExtremaCount > 0) continue;

        Point dir1((pts1.back().x - pts1.front().x) / len1, (pts1.back().y - pts1.front().y) / len1);
        Point mid1((pts1.front().x + pts1.back().x) * 0.5, (pts1.front().y + pts1.back().y) * 0.5);

        for (size_t j = i + 1; j < candidates.size(); ++j) {
            Stroke* s2 = candidates[j];
            if (!s2 || s2->getPointCount() < 2 || consumed.count(s2)) continue;

            const auto& pts2 = s2->getPointVector();
            double len2 = pts2.front().lineLengthTo(pts2.back());
            if (len2 < 12.0 || len2 > 75.0) continue;

            // Plates must have comparable lengths
            double lenRatio = std::max(len1, len2) / std::max(1.0, std::min(len1, len2));
            if (lenRatio > 1.65) continue;

            auto feat2 = extractFeatures(s2);
            if (feat2.sinuosity > 1.35 || feat2.alternatingExtremaCount > 0) continue;

            Point dir2((pts2.back().x - pts2.front().x) / len2, (pts2.back().y - pts2.front().y) / len2);
            Point mid2((pts2.front().x + pts2.back().x) * 0.5, (pts2.front().y + pts2.back().y) * 0.5);

            // Parallel alignment
            double dot = std::abs(dir1.x * dir2.x + dir1.y * dir2.y);
            if (dot < 0.90) continue;

            double centerDist = mid1.lineLengthTo(mid2);
            if (centerDist < 4.0 || centerDist > 32.0) continue;

            Point disp(mid2.x - mid1.x, mid2.y - mid1.y);
            double parallelOffset = std::abs(disp.x * dir1.x + disp.y * dir1.y);
            double perpDist = std::hypot(disp.x - parallelOffset * dir1.x, disp.y - parallelOffset * dir1.y);

            double maxPlateLen = std::max(len1, len2);
            if (perpDist < 4.0 || perpDist > std::min(28.0, maxPlateLen * 0.85) ||
                parallelOffset > maxPlateLen * 0.45) {
                continue;
            }

            bool isPlatesVertical = (std::abs(dir1.y) >= std::abs(dir1.x));

            ParallelCapacitorMatch match;
            match.plate1 = s1;
            match.plate2 = s2;
            match.plate1Center = mid1;
            match.plate2Center = mid2;
            match.plateLength = maxPlateLen;
            match.plateGap = std::clamp(perpDist, 6.0, 18.0);
            match.center = Point((mid1.x + mid2.x) * 0.5, (mid1.y + mid2.y) * 0.5);
            match.isHorizontal = isPlatesVertical;

            constexpr double leadLen = 14.0;
            if (match.isHorizontal) {
                Point leftCenter = (mid1.x < mid2.x) ? mid1 : mid2;
                Point rightCenter = (mid1.x < mid2.x) ? mid2 : mid1;
                match.plate1Center = leftCenter;
                match.plate2Center = rightCenter;
                match.terminalA = Point(leftCenter.x - leadLen, match.center.y);
                match.terminalB = Point(rightCenter.x + leadLen, match.center.y);
            } else {
                Point topCenter = (mid1.y < mid2.y) ? mid1 : mid2;
                Point bottomCenter = (mid1.y < mid2.y) ? mid2 : mid1;
                match.plate1Center = topCenter;
                match.plate2Center = bottomCenter;
                match.terminalA = Point(match.center.x, topCenter.y - leadLen);
                match.terminalB = Point(match.center.x, bottomCenter.y + leadLen);
            }

            consumed.insert(s1);
            consumed.insert(s2);
            matches.push_back(match);
            break;
        }
    }

    return matches;
}

auto CircuitFeatureClassifier::detectNodeMarkers(
        const std::vector<Stroke*>& candidates,
        const std::set<Stroke*>& textClusterStrokes) -> std::vector<CircuitNodeMarker> {
    std::vector<CircuitNodeMarker> markers;
    if (candidates.empty()) {
        return markers;
    }

    std::vector<Stroke*> circuitStrokes;
    for (Stroke* s: candidates) {
        if (!s || textClusterStrokes.count(s)) continue;
        circuitStrokes.push_back(s);
    }

    for (Stroke* s: circuitStrokes) {
        if (!s || s->getPointCount() < 1) continue;

        // Clean 2-point straight lines (ground bars, capacitor plates, short wires) are NEVER node markers!
        if (s->getPointCount() == 2) {
            double len = s->getPoint(0).lineLengthTo(s->getPoint(1));
            if (len > 4.5) continue;
        }

        auto bbox = s->getBoundingBox();
        double maxDim = std::max(bbox.width, bbox.height);
        double minDim = std::min(bbox.width, bbox.height);
        double diag = std::hypot(bbox.width, bbox.height);
        double aspect = (minDim > 0.5) ? (maxDim / minDim) : 20.0;

        if (diag > 36.0 || maxDim > 32.0) {
            continue;
        }

        // Elongated strokes (short wires, capacitor plates, ground bars, arrow wings) have high aspect ratio
        // or low sinuosity: NEVER classify them as node markers!
        auto feat = extractFeatures(s);
        if (maxDim > 6.0 && (aspect > 2.0 || (feat.sinuosity < 1.35 && s->getPointCount() >= 4))) {
            const auto& ptsCheck = s->getPointVector();
            bool closedLoop = (ptsCheck.front().lineLengthTo(ptsCheck.back()) <= maxDim * 0.55);
            if (!closedLoop) {
                continue;
            }
        }

        const auto& pts = s->getPointVector();
        Point center(0.0, 0.0);
        for (const auto& p: pts) {
            center.x += p.x;
            center.y += p.y;
        }
        center.x /= static_cast<double>(pts.size());
        center.y /= static_cast<double>(pts.size());

        // Proximity check: Must be near larger circuit strokes
        bool nearCircuit = false;
        constexpr double MAX_CIRCUIT_PROXIMITY_SQ = 26.0 * 26.0;

        for (Stroke* other: circuitStrokes) {
            if (other == s || other->getPointCount() < 2) continue;
            auto otherBox = other->getBoundingBox();
            double otherMaxDim = std::max(otherBox.width, otherBox.height);
            if (otherMaxDim <= 22.0 && std::hypot(otherBox.width, otherBox.height) <= 25.0) {
                continue;
            }

            const auto& oPts = other->getPointVector();
            double dStartSq = (center.x - oPts.front().x) * (center.x - oPts.front().x) +
                              (center.y - oPts.front().y) * (center.y - oPts.front().y);
            double dEndSq = (center.x - oPts.back().x) * (center.x - oPts.back().x) +
                            (center.y - oPts.back().y) * (center.y - oPts.back().y);

            if (dStartSq <= MAX_CIRCUIT_PROXIMITY_SQ || dEndSq <= MAX_CIRCUIT_PROXIMITY_SQ) {
                nearCircuit = true;
                break;
            }

            for (size_t i = 0; i + 1 < oPts.size(); ++i) {
                double d = pointToSegmentDist(center, oPts[i], oPts[i + 1]);
                if (d <= 12.0) {
                    nearCircuit = true;
                    break;
                }
            }
            if (nearCircuit) break;
        }

        if (!nearCircuit && circuitStrokes.size() > 1) {
            continue;
        }

        // Classify OPEN_TERMINAL vs SOLDER_JUNCTION
        double endGap = pts.front().lineLengthTo(pts.back());
        bool isClosed = (pts.size() >= 4 && endGap <= maxDim * 0.55);

        double meanR = 0.0;
        for (const auto& p: pts) {
            meanR += p.lineLengthTo(center);
        }
        meanR /= static_cast<double>(pts.size());

        double varR = 0.0;
        for (const auto& p: pts) {
            double diff = p.lineLengthTo(center) - meanR;
            varR += diff * diff;
        }
        varR /= static_cast<double>(pts.size());
        double stdR = std::sqrt(varR);

        CircuitNodeMarker marker;
        marker.originalStroke = s;
        marker.center = center;

        if (isClosed && aspect <= 1.65 && maxDim >= 7.5 && meanR >= 3.2 && (stdR / meanR < 0.36)) {
            marker.type = CircuitNodeMarkerType::OPEN_TERMINAL;
            marker.radius = std::clamp(meanR, 3.8, 6.2);
            markers.push_back(marker);
        } else if (maxDim <= std::max(14.0, 5.0 * s->getWidth()) && aspect <= 1.85) {
            // If it is a closed circular ring with radius >= 3.2, classify as OPEN_TERMINAL instead of SOLDER_JUNCTION!
            if (isClosed && meanR >= 3.2) {
                marker.type = CircuitNodeMarkerType::OPEN_TERMINAL;
                marker.radius = std::clamp(meanR, 3.8, 6.2);
            } else {
                marker.type = CircuitNodeMarkerType::SOLDER_JUNCTION;
                marker.radius = 2.8;
            }
            markers.push_back(marker);
        } else if (isClosed && aspect <= 1.75 && maxDim <= 20.0 && meanR >= 2.5) {
            marker.type = CircuitNodeMarkerType::OPEN_TERMINAL;
            marker.radius = std::clamp(meanR, 3.8, 6.2);
            markers.push_back(marker);
        }
    }

    // Collinear alignment ONLY when markers are already within 6px (same rail / vertical column)
    for (size_t i = 0; i < markers.size(); ++i) {
        std::vector<size_t> group = {i};
        for (size_t j = i + 1; j < markers.size(); ++j) {
            if (std::abs(markers[i].center.x - markers[j].center.x) <= 6.0) {
                group.push_back(j);
            }
        }
        if (group.size() >= 2) {
            double sumX = 0.0;
            for (size_t idx: group) sumX += markers[idx].center.x;
            double avgX = sumX / static_cast<double>(group.size());
            for (size_t idx: group) {
                markers[idx].center.x = avgX;
                markers[idx].isCollinearAligned = true;
            }
        }
    }

    for (size_t i = 0; i < markers.size(); ++i) {
        std::vector<size_t> group = {i};
        for (size_t j = i + 1; j < markers.size(); ++j) {
            if (std::abs(markers[i].center.y - markers[j].center.y) <= 6.0) {
                group.push_back(j);
            }
        }
        if (group.size() >= 2) {
            double sumY = 0.0;
            for (size_t idx: group) sumY += markers[idx].center.y;
            double avgY = sumY / static_cast<double>(group.size());
            for (size_t idx: group) {
                markers[idx].center.y = avgY;
                markers[idx].isCollinearAligned = true;
            }
        }
    }

    return markers;
}

}  // namespace xoj::circuit
