#pragma once
// 공통 타입 (Core 모듈). API.md "Core".
//
// - 정수 별칭 · Result/Error 는 Axiontela Base 의 것을 그대로 쓴다 (중복 구현하지 않는다).
// - 시간은 정수 나노초 (Duration = std::chrono::nanoseconds). 시뮬레이션 시각도 "월드 시작부터의 Duration" 이다.
//   부동소수점 누적 오차가 없어 결정론 모드에서 같은 입력 → 같은 결과가 된다.
// - 실패할 수 있는 공개 함수는 Result<T> 를 돌려준다. 예외를 밖으로 던지지 않는다.
//
// 스레드 안전: 값 타입만 있다.

#include <chrono>

#include <axiontela/base/Error.hpp>
#include <axiontela/base/Types.hpp>
#include <cognoryta/core/Version.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

using axiontela::f32;
using axiontela::f64;
using axiontela::i16;
using axiontela::i32;
using axiontela::i64;
using axiontela::i8;
using axiontela::u16;
using axiontela::u32;
using axiontela::u64;
using axiontela::u8;
using axiontela::usize;

using axiontela::Error;
using axiontela::ErrorCode;
using axiontela::makeError;
using axiontela::Result;

// 성공 / 실패만 알리는 결과
using VoidResult = Result<void>;

// 정수 나노초. 시뮬레이션 시각 (월드 시작 기준) 과 간격 모두 이 타입.
using Duration = std::chrono::nanoseconds;
using namespace std::chrono_literals;

[[nodiscard]] constexpr Duration seconds(f64 s) noexcept {
    return Duration(static_cast<i64>(s * 1'000'000'000.0));
}
[[nodiscard]] constexpr f64 toSeconds(Duration d) noexcept {
    return static_cast<f64>(d.count()) / 1'000'000'000.0;
}

// 모든 실행 단위 (Behavior · Node · State Machine) 가 공유하는 실행 결과.
enum class Status : u8 {
    Idle = 0,  // 아직 실행하지 않음 / 초기화됨
    Running,   // 다음 tick 에 계속
    Success,
    Failure,
    Suspended, // 일시 정지 (외부에서 재개해야 함)
    Aborted,   // 외부에서 중단됨 (취소 · 상위 노드의 halt)
};

[[nodiscard]] const char* statusName(Status s) noexcept;
[[nodiscard]] constexpr bool isTerminal(Status s) noexcept {
    return s == Status::Success || s == Status::Failure || s == Status::Aborted;
}

} // namespace cognoryta
