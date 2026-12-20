#pragma once

#include "Singleton.hpp"

#include <atomic>
#include <cstddef>
#include <deque>
#include <mutex>
#include <thread>
#include <functional>

#include "types.hpp"


// Work queue from the network threads (WebSocket/HTTP) to the main
// SA-MP/open.mp thread, drained by Process() from ProcessTick().
//
// Guarantees:
//  - Dispatch() is safe from any thread and never blocks on callback
//    execution: Process() swaps the queue out under the mutex and
//    runs the items with the mutex released, so a Pawn callback may
//    itself Dispatch() (or call natives that do) without deadlocking,
//    and network threads are only delayed by a pointer swap.
//  - One throwing item cannot kill the tick or poison the queue:
//    every item runs in its own try/catch and is removed before it
//    runs, so it is never retried.
//  - Per-tick budget (kMaxItemsPerTick / kMaxMillisPerTick): a backlog
//    is spread over following ticks in FIFO order instead of
//    stalling one tick. At least one item always runs per Process()
//    call, so the queue always makes progress.
//  - Bounded queue (kMaxQueuedItems): beyond the cap new items are
//    dropped and counted, with sampled logging, instead of growing
//    memory without bound while the server is lagging/restarting.
//  - Stop()/Clear() for shutdown: after Stop(), Dispatch() drops
//    items instead of queueing work that would capture managers/AMXs
//    that are about to be destroyed.
class PawnDispatcher : public Singleton<PawnDispatcher>
{
	friend class Singleton<PawnDispatcher>;
public: //type definitions
	using Function_t = std::function<void()>;

public: //limits
	static constexpr std::size_t kMaxQueuedItems = 16384;
	static constexpr std::size_t kMaxItemsPerTick = 512;
	static constexpr long long kMaxMillisPerTick = 8;

private: //constructor / destructor
	PawnDispatcher() = default;
	~PawnDispatcher() = default;

private: //variables
	std::deque<Function_t> m_Queue;
	std::mutex m_QueueMtx;
	std::atomic<bool> m_Accepting{ true };
	std::atomic<bool> m_Processing{ false };
	std::atomic<std::thread::id> m_ProcessingThread{};
	std::atomic<unsigned long long> m_DroppedCount{ 0 };
	std::atomic<unsigned long long> m_ExceptionCount{ 0 };

public: //functions
	// Queue func for the main thread. Safe from any thread.
	// Returns false if the item was dropped (queue full / stopped /
	// empty function).
	bool Dispatch(Function_t &&func);

	// Run queued items on the calling (main) thread, within budget.
	// Re-entrant or concurrent calls are no-ops: the in-progress call
	// (or the next tick) picks the items up.
	void Process();

	// Drop every queued item without running it. Returns how many.
	std::size_t Clear();

	// Stop accepting new items, wait for an in-flight Process() on
	// another thread to finish its current item (so teardown never
	// destroys managers/dispatcher under a running callback), then
	// drop everything queued.
	void Stop();

	std::size_t QueueSize();
	unsigned long long DroppedCount() const
	{
		return m_DroppedCount.load(std::memory_order_relaxed);
	}
};
