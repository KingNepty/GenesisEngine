#pragma once

/// @file Job.h
/// @brief Fixed-size job definition for the Genesis job system.
/// @details A Job is exactly 64 bytes (one cache line) and contains a function
///          pointer, data pointer, completion counter, parent pointer, and 32
///          bytes of inline storage for small payloads. No heap allocation
///          required to create or execute a job.

#include <Genesis/Core/Types.h>

namespace Genesis::Jobs
{

// Forward declarations
class JobCounter;

/// @brief Job priority levels for scheduling hints.
enum class JobPriority : u8
{
    High   = 0,   ///< Execute as soon as possible.
    Normal = 1,   ///< Default priority.
    Low    = 2,   ///< Background work, execute when idle.
};

/// @brief Function signature for job execution.
/// @param data Pointer to job-specific data (may point into Job::padding).
using JobFunction = void(*)(void* data);

/// @brief Fixed-size job struct, exactly 64 bytes (one cache line).
///
/// Jobs are fire-and-forget: submit, then optionally wait on the counter.
/// The padding array provides 32 bytes of inline storage for small payloads,
/// avoiding external allocations. For larger data, set data to point to
/// externally managed memory.
///
/// @note Jobs are allocated from a pre-allocated pool inside JobSystem.
///       No heap allocation during job creation or execution.
struct alignas(64) Job
{
    JobFunction     function;       ///< Function to execute.               (8 bytes)
    void*           data;           ///< Payload pointer (or &padding[0]).  (8 bytes)
    JobCounter*     counter;        ///< Completion counter (decremented).  (8 bytes)
    Job*            parent;         ///< Parent job (for hierarchical deps).(8 bytes)
    u8              padding[32];    ///< Inline data storage for small payloads. (32 bytes)
};

static_assert(sizeof(Job) == 64, "Job must be exactly 64 bytes (one cache line)");
static_assert(alignof(Job) == 64, "Job must be 64-byte aligned (cache line)");

/// @brief Maximum number of bytes that can be stored inline in a Job.
constexpr usize kJobInlineDataSize = sizeof(Job::padding);

/// @brief Default job pool capacity per worker thread.
constexpr u32 kDefaultJobPoolCapacity = 4096;

/// @brief Default work-stealing queue capacity per worker.
constexpr u32 kDefaultQueueCapacity = 4096;

} // namespace Genesis::Jobs
