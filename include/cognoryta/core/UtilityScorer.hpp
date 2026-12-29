#pragma once
// 유틸리티 AI 응답 곡선 및 의사결정 스코어러 (Core 모듈, v0.3.0).
// 다중 고려사항(Consideration)의 정규화 입력을 응답 곡선으로 변환하고, 보정 곱셈으로 최적 행동을 선택한다.

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

/// 유틸리티 AI 응답 곡선 종류.
enum class ResponseCurveType : u8 {
    Linear = 0,
    Quadratic,
    Logistic,
    Step,
};

/// [0, 1] 정규화 입력을 [0, 1] 효용 점수로 변환하는 응답 곡선.
struct ResponseCurve {
    ResponseCurveType type = ResponseCurveType::Linear;
    f64 slope = 1.0;
    f64 exponent = 2.0;
    f64 midpoint = 0.5;
    bool invert = false;

    [[nodiscard]] f64 evaluate(f64 normalizedInput) const noexcept {
        const f64 x = std::clamp(normalizedInput, 0.0, 1.0);
        f64 y = x;
        switch (type) {
            case ResponseCurveType::Linear:
                y = slope * (x - midpoint) + 0.5;
                break;
            case ResponseCurveType::Quadratic:
                y = std::pow(x, exponent);
                break;
            case ResponseCurveType::Logistic: {
                const f64 k = slope > 0.0 ? slope : 10.0;
                y = 1.0 / (1.0 + std::exp(-k * (x - midpoint)));
                break;
            }
            case ResponseCurveType::Step:
                y = (x >= midpoint) ? 1.0 : 0.0;
                break;
        }
        y = std::clamp(y, 0.0, 1.0);
        return invert ? (1.0 - y) : y;
    }
};

/// 유틸리티 AI 후보 행동 및 개별 고려사항 점수 목록.
struct UtilityCandidate {
    std::string actionName;
    f64 weight = 1.0;
    std::vector<f64> considerationScores;
};

/// 효용 점수 평가 결과.
struct UtilityDecision {
    std::string actionName;
    f64 score = 0.0;
    usize candidateIndex = 0;
};

/// 보정 계수(Compensation Factor)를 적용한 다중 고려사항 유틸리티 AI 스코어러.
class UtilityScorer {
public:
    /// 단일 후보의 최종 효용 점수를 계산한다 (Dave Mark 보정 곱셈 공식).
    [[nodiscard]] static f64 scoreCandidate(const UtilityCandidate& candidate) noexcept {
        if (candidate.considerationScores.empty() || candidate.weight <= 0.0) {
            return 0.0;
        }
        f64 combined = 1.0;
        for (f64 raw : candidate.considerationScores) {
            const f64 s = std::clamp(raw, 0.0, 1.0);
            if (s <= 0.0) {
                return 0.0;
            }
            combined *= s;
        }
        const f64 n = static_cast<f64>(candidate.considerationScores.size());
        const f64 modFactor = 1.0 - (1.0 / n);
        const f64 makeUpValue = (1.0 - combined) * modFactor;
        const f64 compensated = combined + (makeUpValue * combined);
        return compensated * candidate.weight;
    }

    /// 후보 목록 중 가장 높은 효용 점수를 가진 행동을 선택한다 (결정론적 동점 규칙: 앞선 인덱스 우선).
    [[nodiscard]] static std::optional<UtilityDecision> selectBest(const std::vector<UtilityCandidate>& candidates) {
        if (candidates.empty()) {
            return std::nullopt;
        }
        UtilityDecision best{candidates[0].actionName, scoreCandidate(candidates[0]), 0};
        for (usize i = 1; i < candidates.size(); ++i) {
            const f64 s = scoreCandidate(candidates[i]);
            if (s > best.score) {
                best.actionName = candidates[i].actionName;
                best.score = s;
                best.candidateIndex = i;
            }
        }
        return best;
    }
};

} // namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE
