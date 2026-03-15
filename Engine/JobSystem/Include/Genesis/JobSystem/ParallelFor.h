#pragma once

/// @file ParallelFor.h
/// @brief Parallel iteration utility for the Genesis job system.
/// @details Splits a range [0, count) into batches and distributes them across
///          worker threads via the job system. Each batch executes a user-provided
///          callback with a sub-range. Batch data is stored inline in the Job
///          padding (24 bytes) — no external allocation required.

#include <Genesis/Core/Types.h>

namespace Genesis::Jobs
{

// Forward declarations
class JobSystem;
class JobCounter;

/// @brief Function signature for parallel-for body.
/// @param begin Start index of the range (inclusive).
/// @param end End index of the range (exclusive).
/// @param userData User-provided data pointer.
using ParallelForFunction = void(*)(u32 begin, u32 end, void* userData);

/// @brief Splits a range [0, count) into batches and submits them as jobs.
///
/// Blocks until all batches complete (work-steals while waiting).
/// Batch size controls granularity: smaller batches = better load balancing,
/// larger batches = less overhead. Use 0 for automatic batch sizing.
///
/// @param jobSystem The job system to submit to.
/// @param count Total number of elements to process.
/// @param batchSize Number of elements per batch (0 = auto-sized).
/// @param function Callback invoked per batch with [begin, end) range.
/// @param userData Opaque data pointer passed to each invocation.
void ParallelFor(
    JobSystem& jobSystem,
    u32 count,
    u32 batchSize,
    ParallelForFunction function,
    void* userData
);

/// @brief Splits a range [0, count) into batches and submits them as jobs.
///
/// Non-blocking variant: submits all batches and returns immediately.
/// The caller must wait on the provided counter before accessing results.
///
/// @param jobSystem The job system to submit to.
/// @param count Total number of elements to process.
/// @param batchSize Number of elements per batch (0 = auto-sized).
/// @param function Callback invoked per batch with [begin, end) range.
/// @param userData Opaque data pointer passed to each invocation.
/// @param counter Counter set to batch count before submission. Caller waits on this.
void ParallelForAsync(
    JobSystem& jobSystem,
    u32 count,
    u32 batchSize,
    ParallelForFunction function,
    void* userData,
    JobCounter& counter
);

} // namespace Genesis::Jobs
