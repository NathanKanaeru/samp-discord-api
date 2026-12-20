#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

// Thread-safe lazy singleton with a safe Destroy().
//
// The previous implementation did `delete m_Instance.exchange(nullptr)`
// while holding the mutex only for the exchange itself in effect: a
// concurrent Get() during the (potentially long, thread-joining)
// destructor saw nullptr and created a second instance, so two copies
// of e.g. Network/Http/WebSocket could be alive at once.
//
// Semantics now:
//  - Get() never creates a new instance while a Destroy() of the same
//    type is in progress on another thread; it waits for the
//    destructor to finish, then creates a fresh instance.
//  - Get() from the thread that is running the destructor (a
//    destructor that touches its own singleton, directly or via a
//    helper) returns the dying instance instead of deadlocking or
//    resurrecting a replacement mid-destruction.
//  - Destroy() is idempotent and waits for a concurrent Destroy() on
//    another thread instead of racing it.
//  - Peek() returns the current instance (or nullptr) without ever
//    creating one, for shutdown paths that must not resurrect a
//    singleton just to look at / destroy it.
//
// Remaining inherent limitation: a caller that already holds the raw
// pointer returned by Get() can still be left dangling by a Destroy()
// on another thread. Callers must not Destroy() a singleton while
// other threads may be using it; main.cpp now stops the network
// threads before destroying the managers for exactly this reason.
template<class T>
class Singleton
{
protected:
	static std::mutex m_Mutex;
	static std::condition_variable m_DestroyedCv;
	static std::atomic<T*> m_Instance;
	static bool m_Destroying;
	static T* m_DyingInstance;
	static std::thread::id m_DestroyingThread;

public:
	Singleton()
	{ }
	virtual ~Singleton()
	{ }

	inline static T *Get()
	{
		T *instance = m_Instance.load(std::memory_order_acquire);
		if (instance != nullptr)
			return instance;

		std::unique_lock<std::mutex> lock(m_Mutex);
		while (m_Destroying)
		{
			if (m_DestroyingThread == std::this_thread::get_id())
				return m_DyingInstance; // own destructor: do not resurrect
			m_DestroyedCv.wait(lock);
		}
		instance = m_Instance.load(std::memory_order_relaxed);
		if (instance == nullptr)
		{
			instance = new T;
			m_Instance.store(instance, std::memory_order_release);
		}
		return instance;
	}

	// Current instance without creating one; nullptr while destroying
	// or after Destroy().
	inline static T *Peek()
	{
		return m_Instance.load(std::memory_order_acquire);
	}

	inline static void Destroy()
	{
		T *dying = nullptr;
		{
			std::unique_lock<std::mutex> lock(m_Mutex);
			while (m_Destroying)
			{
				if (m_DestroyingThread == std::this_thread::get_id())
					return; // recursive Destroy() from own destructor
				m_DestroyedCv.wait(lock);
			}
			dying = m_Instance.exchange(nullptr, std::memory_order_acq_rel);
			if (dying == nullptr)
				return;
			m_Destroying = true;
			m_DyingInstance = dying;
			m_DestroyingThread = std::this_thread::get_id();
		}
		// Delete WITHOUT holding m_Mutex: destructors join threads and
		// log via other singletons, and Get() callers for this type
		// block on m_DestroyedCv instead of creating a replacement.
		delete dying;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Destroying = false;
			m_DyingInstance = nullptr;
			m_DestroyingThread = std::thread::id();
		}
		m_DestroyedCv.notify_all();
	}
};

template <class T>
std::mutex Singleton<T>::m_Mutex;
template <class T>
std::condition_variable Singleton<T>::m_DestroyedCv;
template <class T>
std::atomic<T*> Singleton<T>::m_Instance{ nullptr };
template <class T>
bool Singleton<T>::m_Destroying = false;
template <class T>
T* Singleton<T>::m_DyingInstance = nullptr;
template <class T>
std::thread::id Singleton<T>::m_DestroyingThread;
