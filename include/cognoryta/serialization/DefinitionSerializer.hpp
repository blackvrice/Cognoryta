#pragma once
// 행동 정의 직렬화 (Cognoryta::Serialization, v0.2.0).
//
// FSM · HFSM · Statechart · BehaviorTree 정의와 Blackboard Schema 를
// Versioned Binary 및 JSON 형식으로 결정론적으로 저장하고 불러온다.
//
// 보안 · 안전성 원칙:
//   - Native 함수 포인터와 메모리 주소는 절대 저장하지 않는다.
//   - Action · Custom Condition · Dynamic Subtree 는 안정적인 ID (Name) 로 Runtime Registry 에서 재연결한다.
//   - 형식 버전 · 체크섬 · 입력 크기 상한 · 중첩 깊이 상한 · 스키마 · 순환 관계를 모두 검증한다.

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class DefinitionFormat : u8 {
    Binary = 0, // Versioned Binary (Magic "CGRY" + Format Version + FNV-1a 체크섬)
    Json,       // 사람이 읽고 외부 Visual Editor 가 공유할 수 있는 JSON 형식
};

struct SerializationOptions {
    usize maxInputBytes = 16u * 1024u * 1024u; // 16 MiB 상한
    u32 maxNestingDepth = 64;                  // 중첩 깊이 상한
    std::vector<std::pair<std::string, std::string>> metadata;
};

struct DeserializationContext {
    const ActionRegistry* actions = nullptr;
    const ConditionRegistry* conditions = nullptr;
    const SubtreeRegistry* subtrees = nullptr;
    SerializationOptions options{};
};

// 현재 지원 직렬화 포맷 버전
inline constexpr u16 kSerializationFormatVersion = 2;

// --- StateMachine (FSM · HFSM · Statechart) ---
[[nodiscard]] Result<std::vector<u8>> serializeStateMachineBinary(const StateMachineDefinition& def,
                                                                  const SerializationOptions& options = {});
[[nodiscard]] Result<std::shared_ptr<const StateMachineDefinition>> deserializeStateMachineBinary(
    std::span<const u8> data, const DeserializationContext& ctx = {});

[[nodiscard]] Result<std::string> serializeStateMachineJson(const StateMachineDefinition& def,
                                                            const SerializationOptions& options = {});
[[nodiscard]] Result<std::shared_ptr<const StateMachineDefinition>> deserializeStateMachineJson(
    std::string_view json, const DeserializationContext& ctx = {});

// --- BehaviorTree ---
[[nodiscard]] Result<std::vector<u8>> serializeBehaviorTreeBinary(const BehaviorTreeDefinition& def,
                                                                  const SerializationOptions& options = {});
[[nodiscard]] Result<std::shared_ptr<const BehaviorTreeDefinition>> deserializeBehaviorTreeBinary(
    std::span<const u8> data, const DeserializationContext& ctx = {});

[[nodiscard]] Result<std::string> serializeBehaviorTreeJson(const BehaviorTreeDefinition& def,
                                                            const SerializationOptions& options = {});
[[nodiscard]] Result<std::shared_ptr<const BehaviorTreeDefinition>> deserializeBehaviorTreeJson(
    std::string_view json, const DeserializationContext& ctx = {});

// --- Blackboard Schema ---
[[nodiscard]] Result<std::vector<u8>> serializeSchemaBinary(std::span<const KeySchema> schema);
[[nodiscard]] Result<std::vector<KeySchema>> deserializeSchemaBinary(std::span<const u8> data,
                                                                     const SerializationOptions& options = {});

} // namespace cognoryta
