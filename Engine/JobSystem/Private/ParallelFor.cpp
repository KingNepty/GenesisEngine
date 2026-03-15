/// @file ParallelFor.cpp
/// @brief Implementation of parallel iteration over ranges.

#include <Genesis/JobSystem/ParallelFor.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/JobSystem/Job.h>
#include <Genesis/JobSystem/Counter.h>
#include <Genesis/Core/Assert.h>

namespace Genesis::Jobs
{

// ── Batch Data (stored inline in Job::padding) ─────────────────────────────

/// @brief Per-batch payload for ParallelFor. Fits in Job::padding (32 bytes).
struct ParallelForBatchData
{
    ParallelForFunction userFunction;   ///< User callback.         (8 bytes)
    void*               userData;       ///< User data pointer.     (8 bytes)
    u32                 begin;          ///< Range start (inclusive).(4 bytes)
    u32                 end;            ///< Range end (exclusive).  (4 bytes)
};

static_assert(sizeof(ParallelForBatchData) <= kJobInlineDataSize,
    "ParallelForBatchData must fit in Job::padding");

/// @brief Job function that executes one ParallelFor batch.
static void ParallelForBatchJob(void* data)
{
    auto* batch = static_cast<ParallelForBatchData*>(data);
    batch->userFunction(batch->begin, batch->end, batch->userData);
}

// ── Internal helper: submit batches ─────────────────────────────────────────

static void SubmitBatches(
    JobSystem& jobSystem,
    u32 count,
    u32 batchSize,
    u32 batchCount,
    ParallelForFunction function,
    void* userData,
    JobCounter& counter)
{
    for (u32 i = 0; i < batchCount; ++i)
    {
        u32 begin = i * batchSize;
        u32 end = begin + batchSize;
        if (end > count)
        {
            end = count;
        }

        ParallelForBatchData batch{};
        batch.userFunction = function;
        batch.userData = userData;
        batch.begin = begin;
        batch.end = end;

        // SubmitInline copies batch data into the job's inline padding.
        // The job is self-contained — no external lifetime dependency.
        jobSystem.SubmitInline(
            ParallelForBatchJob,
            &batch,
            sizeof(ParallelForBatchData),
            &counter
        );
    }
}

// ── Compute batch parameters ────────────────────────────────────────────────

static u32 ComputeBatchSize(JobSystem& jobSystem, u32 count, u32 requestedBatchSize)
{
    if (requestedBatchSize > 0)
    {
        return requestedBatchSize;
    }

    // Auto-size: divide among (workers + main) * 4 for decent load balancing
    u32 totalThreads = jobSystem.GetWorkerCount() + 1;
    u32 autoSize = (count + totalThreads * 4 - 1) / (totalThreads * 4);
    return (autoSize > 0) ? autoSize : 1;
}

// ── ParallelFor (blocking) ──────────────────────────────────────────────────

void ParallelFor(
    JobSystem& jobSystem,
    u32 count,
    u32 batchSize,
    ParallelForFunction function,
    void* userData)
{
    GEN_ASSERT(function != nullptr, "ParallelFor: function must not be null");

    if (count == 0)
    {
        return;
    }

    batchSize = ComputeBatchSize(jobSystem, count, batchSize);
    u32 batchCount = (count + batchSize - 1) / batchSize;

    // Trivial case: single batch — execute inline, no job overhead
    if (batchCount == 1)
    {
        function(0, count, userData);
        return;
    }

    // Create counter and submit all batches
    JobCounter counter(static_cast<i32>(batchCount));
    SubmitBatches(jobSystem, count, batchSize, batchCount, function, userData, counter);

    // Block until all batches complete (work-steals while waiting)
    jobSystem.WaitForCounter(&counter);
}

// ── ParallelForAsync (non-blocking) ─────────────────────────────────────────

void ParallelForAsync(
    JobSystem& jobSystem,
    u32 count,
    u32 batchSize,
    ParallelForFunction function,
    void* userData,
    JobCounter& counter)
{
    GEN_ASSERT(function != nullptr, "ParallelForAsync: function must not be null");

    if (count == 0)
    {
        return;
    }

    batchSize = ComputeBatchSize(jobSystem, count, batchSize);
    u32 batchCount = (count + batchSize - 1) / batchSize;

    // Set the counter to the batch count
    counter.Store(static_cast<i32>(batchCount));

    // Submit all batches — caller is responsible for waiting
    SubmitBatches(jobSystem, count, batchSize, batchCount, function, userData, counter);
}

} // namespace Genesis::Jobs
