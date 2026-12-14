#pragma once
#include <cstdint>
#include <optional>

namespace process_observation {
enum class Relation { child, stale_parent_pid, unknown };

// A Toolhelp parent PID belongs to this parent only during this process's
// creation/exit epoch. A candidate opened after a PID was recycled since the
// snapshot began cannot establish the identity of the snapshot entry. Using
// its start (not completion) also detects recycling during snapshot capture.
constexpr Relation relation(std::uint64_t parent_created,
    std::optional<std::uint64_t> parent_exited, std::uint64_t candidate_created,
    std::uint64_t snapshot_started) {
    if (!parent_created || !candidate_created || snapshot_started < parent_created ||
        (parent_exited && *parent_exited < parent_created)) return Relation::unknown;
    if (candidate_created > snapshot_started) return Relation::unknown;
    if (candidate_created < parent_created ||
        (parent_exited && candidate_created > *parent_exited)) return Relation::stale_parent_pid;
    return Relation::child;
}
} // namespace process_observation
