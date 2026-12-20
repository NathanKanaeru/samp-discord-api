#include "PawnDispatcher.hpp"
#include "sdk.hpp"

#include <chrono>
#include <exception>
#include <iterator>
#include <utility>

extern logprintf_t logprintf;

// Out-of-line definitions for the C++14 static constexpr limits
// (odr-used e.g. by std::chrono::milliseconds(kMaxMillisPerTick)).
constexpr std::size_t PawnDispatcher::kMaxQueuedItems;
constexpr std::size_t PawnDispatcher::kMaxItemsPerTick;
constexpr long long PawnDispatcher::kMaxMillisPerTick;

namespace
{
	void LogSampled(unsigned long long count, const char *what)
	{
		// First few occurrences always, then 1 in 256, so a flood of
		// drops/exceptions cannot flood the server log either.
		if (logprintf == nullptr)
			return;
		if (count <= 4 || (count % 256) == 0)
			logprintf(" >> discord-connector: %s (total %llu)", what, count);
	}
}

bool PawnDispatcher::Dispatch(Function_t &&func)
{
	if (!func)
		return false;
	if (!m_Accepting.load(std::memory_order_acquire))
	{
		LogSampled(m_DroppedCount.fetch_add(1, std::memory_order_relaxed) + 1,
			"dispatcher stopped, dropping queued work");
		return false;
	}

	std::lock_guard<std::mutex> lock(m_QueueMtx);
	// Re-check under the lock so Stop() cannot race an item in after
	// it has cleared the queue.
	if (!m_Accepting.load(std::memory_order_relaxed))
	{
		LogSampled(m_DroppedCount.fetch_add(1, std::memory_order_relaxed) + 1,
			"dispatcher stopped, dropping queued work");
		return false;
	}
	if (m_Queue.size() >= kMaxQueuedItems)
	{
		LogSampled(m_DroppedCount.fetch_add(1, std::memory_order_relaxed) + 1,
			"dispatcher queue full, dropping work");
		return false;
	}
	m_Queue.push_back(std::move(func));
	return true;
}

void PawnDispatcher::Process()
{
	bool expected = false;
	if (!m_Processing.compare_exchange_strong(expected, true,
			std::memory_order_acq_rel))
		return; // already draining (re-entrant call from a callback)
	m_ProcessingThread.store(std::this_thread::get_id(),
		std::memory_order_release);
	struct ProcessingGuard
	{
		PawnDispatcher &self;
		~ProcessingGuard()
		{
			self.m_ProcessingThread.store(std::thread::id(),
				std::memory_order_release);
			self.m_Processing.store(false, std::memory_order_release);
		}
	} guard{ *this };

	std::deque<Function_t> batch;
	{
		std::lock_guard<std::mutex> lock(m_QueueMtx);
		batch.swap(m_Queue);
	}
	if (batch.empty())
		return;

	auto const deadline = std::chrono::steady_clock::now()
		+ std::chrono::milliseconds(kMaxMillisPerTick);
	std::size_t done = 0;
	while (!batch.empty())
	{
		// Stop() raced us (teardown on another thread is waiting):
		// finish only the item already running, drop the rest.
		if (done != 0 && !m_Accepting.load(std::memory_order_acquire))
			break;
		Function_t item = std::move(batch.front());
		batch.pop_front();
		try
		{
			item();
		}
		catch (std::exception const &e)
		{
			unsigned long long const count =
				m_ExceptionCount.fetch_add(1, std::memory_order_relaxed) + 1;
			if (logprintf != nullptr && (count <= 4 || (count % 256) == 0))
				logprintf(" >> discord-connector: exception in dispatched "
					"callback (total %llu): %s", count, e.what());
		}
		catch (...)
		{
			LogSampled(m_ExceptionCount.fetch_add(1, std::memory_order_relaxed) + 1,
				"unknown exception in dispatched callback");
		}
		++done;

		if (done >= kMaxItemsPerTick)
			break;
		// Check the clock only periodically; steady_clock::now() per
		// item would dominate for tiny callbacks. The first item
		// always runs, so progress is guaranteed even if it alone
		// exceeds the time budget.
		if ((done % 32) == 0 && std::chrono::steady_clock::now() >= deadline)
			break;
	}

	if (!batch.empty())
	{
		// Budget exhausted: put the leftovers back at the FRONT so
		// FIFO order is preserved relative to anything dispatched
		// while this batch was running. Unless Stop() raced us, in
		// which case the leftovers are dropped like everything else.
		std::lock_guard<std::mutex> lock(m_QueueMtx);
		if (m_Accepting.load(std::memory_order_relaxed))
		{
			m_Queue.insert(m_Queue.begin(),
				std::make_move_iterator(batch.begin()),
				std::make_move_iterator(batch.end()));
		}
		else
		{
			m_DroppedCount.fetch_add(batch.size(), std::memory_order_relaxed);
		}
	}
}

std::size_t PawnDispatcher::Clear()
{
	std::deque<Function_t> dropped;
	{
		std::lock_guard<std::mutex> lock(m_QueueMtx);
		dropped.swap(m_Queue);
	}
	std::size_t const count = dropped.size();
	// Destroy the lambdas (and whatever they captured) outside the
	// lock, so a capture destructor can never deadlock Dispatch().
	dropped.clear();
	return count;
}

void PawnDispatcher::Stop()
{
	m_Accepting.store(false, std::memory_order_release);
	// Wait for an in-flight Process() on another thread: it stops
	// after its current item (see the m_Accepting check there), so
	// this only waits for one callback, and teardown can then
	// destroy the dispatcher/managers safely. Never wait on
	// ourselves (Stop() called from inside a dispatched item).
	if (m_ProcessingThread.load(std::memory_order_acquire)
		!= std::this_thread::get_id())
	{
		while (m_Processing.load(std::memory_order_acquire))
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	Clear();
}

std::size_t PawnDispatcher::QueueSize()
{
	std::lock_guard<std::mutex> lock(m_QueueMtx);
	return m_Queue.size();
}
