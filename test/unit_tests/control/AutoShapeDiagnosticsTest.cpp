/*
 * Diagnostic probes for the Auto Shape pipeline using *realistic* hand-drawn strokes
 * (dense sampling + tremor), instead of the perfect synthetic polylines used by the
 * existing tests. Every EXPECT here encodes the CORRECT behaviour; failures = bugs.
 */

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "control/shaperecognizer/ShapeRecognizer.h"
#include "control/shaperecognizer/custom/AutoShapeSelection.h"
#include "control/shaperecognizer/custom/CircuitDecomposer.h"
#include "control/shaperecognizer/custom/CircuitFeatureClassifier.h"
#include "control/shaperecognizer/custom/CircuitRecognizer.h"
#include "control/shaperecognizer/custom/CustomShapeManager.h"
#include "model/Stroke.h"

using namespace xoj::circuit;

namespace {

const char* className(CircuitFeatureClass c) {
    switch (c) {
        case CircuitFeatureClass::Unknown: return "Unknown";
        case CircuitFeatureClass::ResistorIeee: return "ResistorIeee";
        case CircuitFeatureClass::Inductor: return "Inductor";
        case CircuitFeatureClass::Capacitor: return "Capacitor";
        case CircuitFeatureClass::SineWave: return "SineWave";
        case CircuitFeatureClass::Arrow: return "Arrow";
        case CircuitFeatureClass::Ground: return "Ground";
        case CircuitFeatureClass::StraightWire: return "StraightWire";
        default: return "Other";
    }
}

// Sample a parametric curve at ~1.5pt spacing and add hand tremor.
auto handStroke(const std::function<Point(double)>& f, double tremor = 0.6, unsigned seed = 1)
        -> std::unique_ptr<Stroke> {
    std::mt19937 rng(seed);
    std::normal_distribution<double> n(0.0, tremor);
    std::vector<Point> dense;
    for (int i = 0; i <= 4000; ++i) dense.push_back(f(i / 4000.0));
    auto s = std::make_unique<Stroke>();
    s->setWidth(1.4);
    Point last = dense.front();
    s->addPoint(Point(last.x + n(rng), last.y + n(rng)));
    for (const auto& p: dense) {
        if (p.lineLengthTo(last) >= 1.5) {
            s->addPoint(Point(p.x + n(rng), p.y + n(rng)));
            last = p;
        }
    }
    s->addPoint(Point(dense.back().x + n(rng), dense.back().y + n(rng)));
    return s;
}

auto polyline(const std::vector<Point>& ctrl) -> std::function<Point(double)> {
    return [ctrl](double t) {
        double total = 0;
        std::vector<double> len;
        for (size_t i = 0; i + 1 < ctrl.size(); ++i) {
            len.push_back(ctrl[i].lineLengthTo(ctrl[i + 1]));
            total += len.back();
        }
        double d = t * total;
        for (size_t i = 0; i < len.size(); ++i) {
            if (d <= len[i] || i + 1 == len.size()) {
                double r = len[i] > 0 ? std::min(1.0, d / len[i]) : 0;
                return Point(ctrl[i].x + r * (ctrl[i + 1].x - ctrl[i].x), ctrl[i].y + r * (ctrl[i + 1].y - ctrl[i].y));
            }
            d -= len[i];
        }
        return ctrl.back();
    };
}

void report(const char* name, const Stroke* s) {
    auto f = CircuitFeatureClassifier::extractFeatures(s);
    CustomShapeManager mgr;
    auto r = CircuitRecognizer::recognize(s, mgr.getTemplates(), 0.60);
    std::printf("[DIAG] %-34s class=%-13s handwriting=%d extrema=%zu +peaks=%zu -valleys=%zu unipolar=%d "
                "sinuosity=%.2f template=%s\n",
                name, className(CircuitFeatureClassifier::classify(s)),
                (int)CircuitFeatureClassifier::isHandwritingOrAnnotation(s), f.alternatingExtremaCount,
                f.positivePeakCount, f.negativeValleyCount, (int)f.isUnipolar, f.sinuosity,
                r.matched && r.matchedTemplate ? r.matchedTemplate->getId().c_str() : "-");
}

}  // namespace

// 1. "Mostly a line with some curve" must stay a wire (both in classifier AND in CircuitRecognizer).
TEST(AutoShapeDiagnostics, WobblyWireIsNotAComponent) {
    // 150pt wire with slow, low-amplitude (3pt) hand waviness
    auto s = handStroke([](double t) { return Point(t * 150.0, 100.0 + 3.0 * std::sin(t * 2 * M_PI * 2.5)); });
    report("wobbly horizontal wire", s.get());
    auto c = CircuitFeatureClassifier::classify(s.get());
    EXPECT_NE(c, CircuitFeatureClass::Inductor);
    EXPECT_NE(c, CircuitFeatureClass::ResistorIeee);

    // Also verify CircuitRecognizer::recognize does NOT match inductor/resistor via point-cloud fallback!
    CustomShapeManager mgr;
    auto r = CircuitRecognizer::recognize(s.get(), mgr.getTemplates(), 0.60);
    EXPECT_FALSE(r.matched);

    // Also verify a single gentle arch (Row 1 in user screenshot: 180pt line arching up by 5pt)
    auto archWire = handStroke([](double t) { return Point(t * 180.0, 100.0 - 5.0 * std::sin(t * M_PI)); });
    report("gentle arch wire (Row 1)", archWire.get());
    auto rArch = CircuitRecognizer::recognize(archWire.get(), mgr.getTemplates(), 0.60);
    EXPECT_FALSE(rArch.matched);
}

TEST(AutoShapeDiagnostics, RoundedCornerWireIsNotAComponent) {
    // Vertical then horizontal with a rounded corner and slight waviness on the horizontal leg
    auto s = handStroke([](double t) {
        if (t < 0.4) return Point(0.0, 120.0 - t / 0.4 * 110.0);
        if (t < 0.5) {
            double a = (t - 0.4) / 0.1 * M_PI / 2;
            return Point(10.0 - 10.0 * std::cos(a), 10.0 - 10.0 * std::sin(a));
        }
        double u = (t - 0.5) / 0.5;
        return Point(10.0 + u * 150.0, 0.0 + 2.0 * std::sin(u * 2 * M_PI * 3));
    });
    report("rounded L corner wire", s.get());
    auto c = CircuitFeatureClassifier::classify(s.get());
    EXPECT_NE(c, CircuitFeatureClass::Inductor);
    EXPECT_NE(c, CircuitFeatureClass::ResistorIeee);
}

// 2. A handwritten inductor (loops that cross back, as in the screenshot) must be an inductor.
TEST(AutoShapeDiagnostics, LoopedHandwrittenInductor) {
    auto s = handStroke([](double t) {
        // lead (0..0.2), 4 prolate-cycloid loops (0.2..0.8), lead (0.8..1)
        if (t < 0.2) return Point(t / 0.2 * 30.0, 0.0);
        if (t > 0.8) return Point(30.0 + 4 * 2 * M_PI * 3.0 + (t - 0.8) / 0.2 * 30.0, 0.0);
        double th = (t - 0.2) / 0.6 * 4 * 2 * M_PI;
        return Point(30.0 + 3.0 * th - 7.0 * std::sin(th), -(9.0 - 9.0 * std::cos(th)));
    });
    report("looped handwritten inductor", s.get());
    EXPECT_EQ(CircuitFeatureClassifier::classify(s.get()), CircuitFeatureClass::Inductor);
}

TEST(AutoShapeDiagnostics, LoopedInductorDippingBelowLeads) {
    // Same loops, but each loop bottom overshoots the lead line by ~4pt (very common when writing fast)
    auto s = handStroke([](double t) {
        if (t < 0.2) return Point(t / 0.2 * 30.0, 0.0);
        if (t > 0.8) return Point(30.0 + 4 * 2 * M_PI * 3.0 + (t - 0.8) / 0.2 * 30.0, 0.0);
        double th = (t - 0.2) / 0.6 * 4 * 2 * M_PI;
        return Point(30.0 + 3.0 * th - 7.0 * std::sin(th), -(13.0 - 17.0 * std::cos(th)) * 0.75 + 0.0);
    });
    report("looped inductor dipping below", s.get());
    EXPECT_EQ(CircuitFeatureClassifier::classify(s.get()), CircuitFeatureClass::Inductor);
}

TEST(AutoShapeDiagnostics, ArchInductorNoLoops) {
    // Arches that return to baseline ("∩∩∩∩") with tremor
    auto s = handStroke([](double t) {
        if (t < 0.2) return Point(t / 0.2 * 30.0, 0.0);
        if (t > 0.8) return Point(110.0 + (t - 0.8) / 0.2 * 30.0, 0.0);
        double u = (t - 0.2) / 0.6 * 4;  // 4 arches 20pt wide, 12pt tall
        double fr = u - std::floor(u);
        return Point(30.0 + u * 20.0, -12.0 * std::sin(fr * M_PI));
    });
    report("arch inductor (no loops)", s.get());
    EXPECT_EQ(CircuitFeatureClassifier::classify(s.get()), CircuitFeatureClass::Inductor);
}

TEST(AutoShapeDiagnostics, HandwrittenZigzagResistor) {
    auto s = handStroke(polyline({{0, 0}, {30, 0}, {37, -10}, {47, 10}, {57, -10}, {67, 10}, {77, -10}, {87, 10},
                                  {94, 0}, {124, 0}}));
    report("zigzag resistor", s.get());
    EXPECT_EQ(CircuitFeatureClassifier::classify(s.get()), CircuitFeatureClass::ResistorIeee);
}

// 3. Plain circuit wiring must NOT be detected as a BJT transistor.
TEST(AutoShapeDiagnostics, ShortWireBetweenTwoWiresIsNotABjt) {
    // A "U" bend drawn as 3 strokes: top wire -> short vertical drop (30pt) -> bottom wire
    auto top = handStroke(polyline({{0, 0}, {100, 0}}), 0.5, 2);
    auto drop = handStroke(polyline({{100, 0}, {100, 30}}), 0.5, 3);
    auto bottom = handStroke(polyline({{100, 30}, {200, 30}}), 0.5, 4);
    std::vector<Stroke*> c = {drop.get(), top.get(), bottom.get()};
    auto bjts = CircuitFeatureClassifier::detectBjtTransistors(c);
    std::printf("[DIAG] wire U-bend -> BJT matches: %zu\n", bjts.size());
    EXPECT_TRUE(bjts.empty());
}

// 4. Capacitor plates / ground bars must not be eaten as text or as junction dots.
TEST(AutoShapeDiagnostics, CapacitorPlatesAreNotTextOrJunctionDots) {
    auto wireL = handStroke(polyline({{0, 50}, {96, 50}}), 0.5, 5);
    auto plate1 = handStroke(polyline({{96, 35}, {96, 65}}), 0.5, 6);
    auto plate2 = handStroke(polyline({{104, 35}, {104, 65}}), 0.5, 7);
    auto wireR = handStroke(polyline({{104, 50}, {200, 50}}), 0.5, 8);
    std::vector<Stroke*> c = {wireL.get(), plate1.get(), plate2.get(), wireR.get()};

    auto text = CircuitDecomposer::clusterTextBlocks(c);
    auto markers = CircuitFeatureClassifier::detectNodeMarkers(c, text);
    auto caps = CircuitFeatureClassifier::detectParallelCapacitors(c);
    std::printf("[DIAG] capacitor: protected-as-text=%zu  node-markers=%zu  capacitor-matches=%zu  bjt=%zu\n",
                text.size(), markers.size(), caps.size(), CircuitFeatureClassifier::detectBjtTransistors(c).size());
    EXPECT_EQ(text.count(plate1.get()) + text.count(plate2.get()), 0u);
    EXPECT_TRUE(markers.empty());
    EXPECT_EQ(caps.size(), 1u);
    EXPECT_TRUE(CircuitFeatureClassifier::detectBjtTransistors(c).empty());
}

TEST(AutoShapeDiagnostics, SmallGroundIsNotText) {
    auto wire = handStroke(polyline({{50, 0}, {50, 40}}), 0.4, 9);
    auto b1 = handStroke(polyline({{40, 40}, {60, 40}}), 0.4, 10);
    auto b2 = handStroke(polyline({{44, 45}, {56, 45}}), 0.4, 11);
    auto b3 = handStroke(polyline({{47, 50}, {53, 50}}), 0.4, 12);
    std::vector<Stroke*> c = {wire.get(), b1.get(), b2.get(), b3.get()};
    auto text = CircuitDecomposer::clusterTextBlocks(c);
    auto markers = CircuitFeatureClassifier::detectNodeMarkers(c, text);
    std::printf("[DIAG] ground: protected-as-text=%zu node-markers=%zu\n", text.size(), markers.size());
    EXPECT_EQ(text.size(), 0u);
    EXPECT_TRUE(markers.empty());
}

// 5. AutoShapeSelection::computePlan uses isolated ShapeRecognizer per stroke so 4 loop wires stay 4 wires
TEST(AutoShapeDiagnostics, SharedShapeRecognizerFusesSeparateWires) {
    // Four separate wires that form the outer loop of a circuit
    auto w1 = handStroke(polyline({{0, 0}, {200, 0}}), 0.4, 13);
    auto w2 = handStroke(polyline({{200, 0}, {200, 120}}), 0.4, 14);
    auto w3 = handStroke(polyline({{200, 120}, {0, 120}}), 0.4, 15);
    auto w4 = handStroke(polyline({{0, 120}, {0, 0}}), 0.4, 16);
    CustomShapeManager mgr;
    auto plan = AutoShapeSelection::computePlan({w1.get(), w2.get(), w3.get(), w4.get()}, &mgr);
    ASSERT_EQ(plan.shapedEntries.size(), 4u);
    size_t lastCount = plan.shapedEntries.back().stroke->getPointCount();
    std::printf("[DIAG] 4th wire through AutoShapeSelection::computePlan -> %zu points (2 = line, 5 = closed rectangle)\n",
                lastCount);
    EXPECT_EQ(lastCount, 2u);
}

// 6. Handwritten text must be protected.
TEST(AutoShapeDiagnostics, CursiveTextIsHandwriting) {
    // cursive "mmm" ~ 54 x 14
    auto m = handStroke([](double t) {
        double u = t * 6;  // 6 humps
        double fr = u - std::floor(u);
        return Point(u * 9.0, -14.0 * std::sin(fr * M_PI));
    });
    report("cursive 'mmm'", m.get());
    EXPECT_TRUE(CircuitFeatureClassifier::isHandwritingOrAnnotation(m.get()));

    auto w = handStroke(polyline({{0, 0}, {4, 14}, {8, 4}, {12, 14}, {16, 0}}));
    report("letter 'w'", w.get());
    EXPECT_TRUE(CircuitFeatureClassifier::isHandwritingOrAnnotation(w.get()));
}

// 7. Idempotence: an already-clean (machine) resistor/wire must not change class / be re-snapped differently.
TEST(AutoShapeDiagnostics, CleanLineIsLeftAlone) {
    auto clean = std::make_unique<Stroke>();
    clean->addPoint(Point(0, 0));
    clean->addPoint(Point(30, 0));
    auto clean2 = std::make_unique<Stroke>();
    clean2->addPoint(Point(30, 0));
    clean2->addPoint(Point(30, 30));
    std::vector<Stroke*> c = {clean.get(), clean2.get()};
    auto text = CircuitDecomposer::clusterTextBlocks(c);
    std::printf("[DIAG] two clean 30pt wires -> protected-as-text=%zu\n", text.size());
    EXPECT_EQ(text.size(), 0u);

    CustomShapeManager mgr;
    auto plan = AutoShapeSelection::computePlan(c, &mgr);
    EXPECT_TRUE(plan.strokesToRemove.empty());
    EXPECT_TRUE(plan.shapedEntries.empty());
    EXPECT_EQ(plan.untouchedStrokes.size(), 2u);
}

// 8. Whole-Circuit Integration Test: RLC loop (Inductor top + right L-wire + Capacitor bottom + left L-wire)
TEST(AutoShapeDiagnostics, WholeCircuitRlcLoopAndIdempotence) {
    // Top inductor from (50, 50) to (190, 50)
    auto topInductor = handStroke([](double t) {
        if (t < 0.2) return Point(50.0 + t / 0.2 * 30.0, 50.0);
        if (t > 0.8) return Point(160.0 + (t - 0.8) / 0.2 * 30.0, 50.0);
        double u = (t - 0.2) / 0.6 * 4;
        double fr = u - std::floor(u);
        return Point(80.0 + u * 20.0, 50.0 - 12.0 * std::sin(fr * M_PI));
    }, 0.5, 20);

    // Left L-wire: from (50, 50) down to (50, 140) then right to (115, 140)
    auto leftWire = handStroke(polyline({{50, 50}, {50, 140}, {115, 140}}), 0.5, 21);

    // Bottom parallel-plate capacitor at x=115 and x=125, y=125..155
    auto plate1 = handStroke(polyline({{115, 125}, {115, 155}}), 0.4, 22);
    auto plate2 = handStroke(polyline({{125, 125}, {125, 155}}), 0.4, 23);

    // Right L-wire: from (190, 50) down to (190, 140) then left to (125, 140)
    auto rightWire = handStroke(polyline({{190, 50}, {190, 140}, {125, 140}}), 0.5, 24);

    CustomShapeManager mgr;
    std::vector<Stroke*> circuit = {topInductor.get(), leftWire.get(), plate1.get(), plate2.get(), rightWire.get()};
    auto plan = AutoShapeSelection::computePlan(circuit, &mgr);

    // All 5 strokes should be replaced (1 inductor + 2 capacitor plates + 2 L-wires = 5 shaped strokes), 0 text
    EXPECT_EQ(plan.strokesToRemove.size(), 5u);
    EXPECT_EQ(plan.shapedEntries.size(), 5u);

    // Verify L-wires docked cleanly to capacitor terminals (115, 140) and (125, 140) and inductor ends (50, 50) & (190, 50)
    for (const auto& entry: plan.shapedEntries) {
        if (entry.role == ShapedElementRole::CornerWire) {
            EXPECT_EQ(entry.stroke->getPointCount(), 3u);
        }
    }
}

// 9. Whole-Circuit MOSFET Stage Recognition
TEST(AutoShapeDiagnostics, WholeCircuitMosfetDetection) {
    auto gateLead = handStroke(polyline({{40, 100}, {80, 100}}), 0.4, 30);
    auto channelBar = handStroke(polyline({{80, 75}, {80, 125}}), 0.4, 31);
    auto drainDogleg = handStroke(polyline({{80, 82}, {105, 82}, {105, 50}}), 0.4, 32);
    auto sourceDogleg = handStroke(polyline({{80, 118}, {105, 118}, {105, 155}}), 0.4, 33);
    auto sourceArrow = handStroke(polyline({{98, 114}, {105, 118}, {98, 122}}), 0.3, 34);

    std::vector<Stroke*> mosfetStrokes = {gateLead.get(), channelBar.get(), drainDogleg.get(),
                                          sourceDogleg.get(), sourceArrow.get()};
    auto mosMatches = CircuitFeatureClassifier::detectMosfetTransistors(mosfetStrokes);
    ASSERT_EQ(mosMatches.size(), 1u);

    CustomShapeManager mgr;
    auto plan = AutoShapeSelection::computePlan(mosfetStrokes, &mgr);
    EXPECT_EQ(plan.strokesToRemove.size(), 5u);
    EXPECT_EQ(plan.shapedEntries.size(), 5u);
}

// 10. Whole-Circuit BJT Stage with Terminal Rings & Multi-Stroke Ground (matches user screenshot)
TEST(AutoShapeDiagnostics, WholeCircuitBjtWithTerminalRingsAndGround) {
    // Base ring at (40, 100), radius ~4.5
    auto baseRing = handStroke([](double t) {
        double a = t * 2.0 * M_PI;
        return Point(40.0 + 4.5 * std::cos(a), 100.0 + 4.5 * std::sin(a));
    }, 0.25, 40);

    // Base lead from (45, 100) to (75, 100)
    auto baseLead = handStroke(polyline({{45, 100}, {75, 100}}), 0.35, 41);

    // Vertical base bar from (75, 80) to (75, 120)
    auto baseBar = handStroke(polyline({{75, 80}, {75, 120}}), 0.35, 42);

    // Collector dogleg: slanted from (75, 92) to (98, 78) then vertical up to (98, 55)
    auto collector = handStroke(polyline({{75, 92}, {98, 78}, {98, 55}}), 0.35, 43);

    // Collector terminal ring at (98, 50)
    auto colRing = handStroke([](double t) {
        double a = t * 2.0 * M_PI;
        return Point(98.0 + 4.5 * std::cos(a), 50.0 + 4.5 * std::sin(a));
    }, 0.25, 44);

    // Emitter dogleg with arrow: slanted from (75, 108) to (98, 122), then vertical down to (98, 160)
    auto emitter = handStroke(polyline({{75, 108}, {98, 122}, {98, 160}}), 0.35, 45);
    auto emitterArrow = handStroke(polyline({{91, 122}, {98, 122}, {95, 115}}), 0.25, 46);

    // Multi-stroke ground at bottom of emitter (98, 160)
    auto gndBar1 = handStroke(polyline({{86, 162}, {110, 162}}), 0.3, 47);
    auto gndBar2 = handStroke(polyline({{90, 167}, {106, 167}}), 0.3, 48);
    auto gndBar3 = handStroke(polyline({{94, 172}, {102, 172}}), 0.3, 49);

    std::vector<Stroke*> scene = {
        baseRing.get(), baseLead.get(), baseBar.get(), collector.get(), colRing.get(),
        emitter.get(), emitterArrow.get(), gndBar1.get(), gndBar2.get(), gndBar3.get()
    };

    CustomShapeManager mgr;
    auto plan = AutoShapeSelection::computePlan(scene, &mgr);

    // All 10 hand-drawn strokes must be recognized and replaced (0 mistaken for text!)
    EXPECT_EQ(plan.untouchedStrokes.size(), 0u);
    EXPECT_EQ(plan.strokesToRemove.size(), 10u);
    // 2 node markers + 5 BJT strokes + 4 Ground strokes = 11 shaped strokes
    EXPECT_EQ(plan.shapedEntries.size(), 11u);
}

// 11. Compound L-wire + Top Resistor / Inductor (Row 3 & Row 5 in user screenshot:
//     vertical wire from bottom-left up to top-left corner, then right into a resistor/inductor in 1 continuous stroke)
TEST(AutoShapeDiagnostics, CompoundVerticalWireIntoHorizontalComponent) {
    // Continuous stroke: from (50, 150) up to (50, 50), then right into a zig-zag resistor to (190, 50)
    auto lWirePlusResistor = handStroke(polyline({
        {50, 150}, {50, 50}, {80, 50},
        {88, 36}, {98, 64}, {108, 36}, {118, 64}, {128, 36}, {138, 64},
        {146, 50}, {190, 50}
    }), 0.4, 60);

    CustomShapeManager mgr;
    auto plan = AutoShapeSelection::computePlan({lWirePlusResistor.get()}, &mgr);
    // Must split into 2 shaped entries: 1 vertical wire segment (50,150)->(50,50) + 1 horizontal resistor (50,50)->(190,50)
    ASSERT_EQ(plan.shapedEntries.size(), 2u);
    EXPECT_EQ(plan.shapedEntries[0].role, ShapedElementRole::WireSegment);
    EXPECT_EQ(plan.shapedEntries[1].role, ShapedElementRole::ComponentSymbol);
    // Verify the left vertical wire was NOT deleted or collapsed into a diagonal!
    EXPECT_NEAR(plan.shapedEntries[0].stroke->getPoint(0).x, 50.0, 3.0);
    EXPECT_NEAR(plan.shapedEntries[0].stroke->getPoint(0).y, 150.0, 3.0);
    EXPECT_NEAR(plan.shapedEntries[0].stroke->getPoint(1).x, 50.0, 3.0);
    EXPECT_NEAR(plan.shapedEntries[0].stroke->getPoint(1).y, 50.0, 3.0);

    // Also test Row 5: continuous stroke from (50, 150) up to (50, 50), then right into a 4-arch inductor to (190, 50)
    auto lWirePlusInductor = handStroke([](double t) {
        if (t < 0.35) {
            double u = t / 0.35;
            return Point(50.0, 150.0 - 100.0 * u);
        }
        double u = (t - 0.35) / 0.65;
        double x = 50.0 + 140.0 * u;
        double y = 50.0;
        if (u >= 0.15 && u <= 0.80) {
            double phase = (u - 0.15) / 0.65 * 4.0 * M_PI;
            y = 50.0 - 15.0 * std::abs(std::sin(phase));
        }
        return Point(x, y);
    }, 0.35, 61);

    std::vector<Stroke*> indCandidates = {lWirePlusInductor.get()};
    auto planInd = AutoShapeSelection::computePlan(indCandidates, &mgr);
    ASSERT_EQ(planInd.shapedEntries.size(), 2u);
    EXPECT_EQ(planInd.shapedEntries[0].role, ShapedElementRole::WireSegment);
    EXPECT_EQ(planInd.shapedEntries[1].role, ShapedElementRole::ComponentSymbol);
    // An inductor has > 20 points (smooth semicircular arches), whereas a resistor has ~10 points
    EXPECT_GT(planInd.shapedEntries[1].stroke->getPointCount(), 20u);
}

// 12. Circuit Loop with 4 Small Corner Solder Dots (Row 4 in user screenshot)
TEST(AutoShapeDiagnostics, CircuitLoopWithFourCornerDots) {
    auto makeCornerDot = [](double cx, double cy, unsigned seed) {
        return handStroke([cx, cy](double t) {
            double a = t * 2.5 * M_PI;
            return Point(cx + 2.5 * std::cos(a), cy + 2.5 * std::sin(a));
        }, 0.2, seed);
    };

    auto dotTL = makeCornerDot(50, 50, 70);
    auto dotTR = makeCornerDot(190, 50, 71);
    auto dotBL = makeCornerDot(50, 150, 72);
    auto dotBR = makeCornerDot(190, 150, 73);

    auto topResistor = handStroke(polyline({
        {50, 50}, {85, 50}, {93, 36}, {103, 64}, {113, 36}, {123, 64}, {133, 36}, {143, 64}, {151, 50}, {190, 50}
    }), 0.35, 74);
    auto botResistor = handStroke(polyline({
        {50, 150}, {85, 150}, {93, 136}, {103, 164}, {113, 136}, {123, 164}, {133, 136}, {143, 164}, {151, 150}, {190, 150}
    }), 0.35, 75);
    auto leftWire = handStroke(polyline({{50, 50}, {50, 150}}), 0.35, 76);
    auto rightWire = handStroke(polyline({{190, 50}, {190, 150}}), 0.35, 77);

    std::vector<Stroke*> scene = {
        dotTL.get(), dotTR.get(), dotBL.get(), dotBR.get(),
        topResistor.get(), botResistor.get(), leftWire.get(), rightWire.get()
    };

    CustomShapeManager mgr;
    auto plan = AutoShapeSelection::computePlan(scene, &mgr);
    EXPECT_EQ(plan.untouchedStrokes.size(), 0u);
    EXPECT_EQ(plan.strokesToRemove.size(), 8u);
    EXPECT_EQ(plan.shapedEntries.size(), 8u);

    // All 4 corner dots must be small filled SOLDER_JUNCTION dots (bounding box <= 8px), NOT huge open rings!
    size_t markerCount = 0;
    for (const auto& entry: plan.shapedEntries) {
        if (entry.role == ShapedElementRole::NodeMarker) {
            markerCount++;
            EXPECT_LE(entry.stroke->getBoundingBox().width, 8.0);
        }
    }
    EXPECT_EQ(markerCount, 4u);
}
