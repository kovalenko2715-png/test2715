// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "spline/SplineJson.h"

#include <vector>

namespace SplineJsonTest_cpp {

using namespace jasperengine;
using namespace jasperengine::spline;

namespace {

    void expectSameKnots(const SplineData& a, const SplineData& b){
        ASSERT_EQ(a.knotCount(), b.knotCount());
        for (size_t i = 0; i < a.knotCount(); i++){
            const SplineKnot& x = a.knot(i);
            const SplineKnot& y = b.knot(i);
            EXPECT_EQ(x.position, y.position) << "knot " << i;
            EXPECT_EQ(x.tangentIn, y.tangentIn) << "knot " << i;
            EXPECT_EQ(x.tangentOut, y.tangentOut) << "knot " << i;
            EXPECT_EQ(x.radius, y.radius) << "knot " << i;
            EXPECT_EQ(x.rollDeg, y.rollDeg) << "knot " << i;
            EXPECT_EQ(x.mode, y.mode) << "knot " << i;
        }
    }

}

TEST(SplineJson, RoundTrip){
    SplineData spline;
    spline.setType(SplineType::CubicBezier);
    spline.setClosed(true);
    spline.setUpAxis(Vector3(0.0f, 0.0f, 1.0f));
    std::vector<SplineKnot> knots(3);
    knots[0].position = Vector3(0.1f, 1.25f, -2.0f);
    knots[1].position = Vector3(1.0f, 0.0f, 0.5f);
    knots[1].tangentIn = Vector3(-0.3f, 0.0f, 0.0f);
    knots[1].tangentOut = Vector3(0.3f, 0.1f, 0.0f);
    knots[1].radius = 0.75f;
    knots[1].rollDeg = 15.0f;
    knots[1].mode = TangentMode::Broken;
    knots[2].position = Vector3(2.0f, 0.5f, 0.0f);
    knots[2].mode = TangentMode::Aligned;
    spline.setKnots(knots);

    const Json json = splineToJson(spline);
    // a knot with only a position takes the short form; the others say what differs
    ASSERT_TRUE(json["knots"][0].is_array());
    ASSERT_TRUE(json["knots"][1].is_object());
    EXPECT_EQ(json["knots"][2], Json::parse(R"({"position": [2, 0.5, 0], "mode": "aligned"})"));
    EXPECT_EQ(json["type"], "cubicBezier");
    EXPECT_EQ(json["closed"], true);
    EXPECT_EQ(json["knots"][0][0].get<double>(), 0.1);

    SplineData back;
    std::vector<curvejson::Issue> issues;
    ASSERT_TRUE(splineFromJson(json, back, issues));
    EXPECT_TRUE(issues.empty());
    EXPECT_EQ(back.type(), SplineType::CubicBezier);
    EXPECT_TRUE(back.closed());
    EXPECT_EQ(back.upAxis(), Vector3(0.0f, 0.0f, 1.0f));
    expectSameKnots(spline, back);
    EXPECT_EQ(splineToJson(back).dump(), json.dump());

    // defaults stay out of the text: an open Catmull-Rom spline along +Y up
    SplineData plain;
    plain.setKnots(std::vector<SplineKnot>(2));
    EXPECT_EQ(splineToJson(plain).dump(), R"({"knots":[[0.0,0.0,0.0],[0.0,0.0,0.0]],"type":"catmullRom"})");
}

TEST(SplineJson, ReportsErrorsAndUnknownMembers){
    SplineData spline;
    std::vector<curvejson::Issue> issues;
    EXPECT_FALSE(splineFromJson(Json::parse(R"({"knots": [[0, 0], [1, 2, 3]], "type": "bezier"})"), spline, issues));
    ASSERT_EQ(issues.size(), 2u);
    EXPECT_EQ(issues[0].path, ".knots[0]");
    EXPECT_EQ(issues[1].path, ".type");

    issues.clear();
    EXPECT_TRUE(splineFromJson(Json::parse(R"({"knots": [{"position": [0, 1, 0], "radus": 1}, [1, 1, 0]], "closd": true})"), spline, issues));
    ASSERT_EQ(issues.size(), 2u);
    EXPECT_FALSE(issues[0].error);
    EXPECT_TRUE(issues[0].unknownKey);
    EXPECT_EQ(issues[0].path, ".knots[0].radus");
    EXPECT_NE(issues[0].message.find("radius"), std::string::npos);
    EXPECT_EQ(issues[1].path, ".closd");
    EXPECT_EQ(spline.knotCount(), 2u);
}

}
