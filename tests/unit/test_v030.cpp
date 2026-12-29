// Cognoryta v0.3.0 단위 테스트: UtilityScorer 및 ResponseCurve 검증
#include <doctest/doctest.h>

#include <cognoryta/core/UtilityScorer.hpp>
#include <cognoryta/core/Version.hpp>

TEST_CASE("Cognoryta v0.3.0: version check") {
    CHECK(COGNORYTA_VERSION_MAJOR == 0);
    CHECK(COGNORYTA_VERSION_MINOR == 3);
    CHECK(COGNORYTA_VERSION_PATCH == 0);
}

TEST_CASE("Cognoryta v0.3.0: ResponseCurve evaluation") {
    cognoryta::ResponseCurve quad{cognoryta::ResponseCurveType::Quadratic, 1.0, 2.0, 0.5, false};
    CHECK(quad.evaluate(0.5) == doctest::Approx(0.25));

    cognoryta::ResponseCurve invStep{cognoryta::ResponseCurveType::Step, 1.0, 1.0, 0.3, true};
    CHECK(invStep.evaluate(0.2) == doctest::Approx(1.0));
    CHECK(invStep.evaluate(0.5) == doctest::Approx(0.0));
}

TEST_CASE("Cognoryta v0.3.0: UtilityScorer selects highest compensated utility action") {
    cognoryta::ResponseCurve lowHpCurve{cognoryta::ResponseCurveType::Linear, 1.0, 1.0, 0.5, true};
    const double hpRatio = 0.2; // 체력이 낮음 -> 회복 욕구 0.8

    std::vector<cognoryta::UtilityCandidate> candidates{
        {"Attack", 1.0, {0.6, 0.5}},
        {"Heal", 1.2, {lowHpCurve.evaluate(hpRatio), 0.9}},
        {"Flee", 1.0, {0.0, 0.9}}, // 0 고려사항은 즉시 0점
    };

    CHECK(cognoryta::UtilityScorer::scoreCandidate(candidates[2]) == doctest::Approx(0.0));

    auto best = cognoryta::UtilityScorer::selectBest(candidates);
    REQUIRE(best.has_value());
    CHECK(best->actionName == "Heal");
    CHECK(best->candidateIndex == 1);
    CHECK(best->score > 0.8);
}
