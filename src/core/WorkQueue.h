#pragma once

#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace rcats
{
	// Work handed from any thread to the one that calls Drain, run there in the order it came.
	class WorkQueue
	{
	public:
		void Push(std::function<void()> a_work)
		{
			const std::scoped_lock lock{ _lock };
			_work.push_back(std::move(a_work));
		}

		// Work pushed while this runs (by the work itself, or another thread) waits for the next
		// call. The lock isn't held while work runs, so work may push.
		void Drain()
		{
			std::vector<std::function<void()>> work;
			{
				const std::scoped_lock lock{ _lock };
				work.swap(_work);
			}
			for (const auto& run : work) run();
		}

	private:
		std::mutex _lock;
		std::vector<std::function<void()>> _work;
	};
}
