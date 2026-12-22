// ---------------------------------------
// Based on: https://github.com/oviano/sokol-multithread
// ---------------------------------------

// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// not using 'semaphore.h' file name to avoid errors when building Android with Mac
#ifndef ThreadUtils_H
#define ThreadUtils_H

// ----------------------------------------------------------------------------------------------------

#include <mutex>
#include <condition_variable>

// ----------------------------------------------------------------------------------------------------

namespace jasperengine {

	class Semaphore {
	public:
		void release() {
			std::scoped_lock<std::mutex> lock(m_mutex);
			m_count++;
			m_cv.notify_one();
		}

		void acquire() {
			std::unique_lock<std::mutex> lock(m_mutex);
			while (!m_count) {
				m_cv.wait(lock);
			}
			m_count--;
		}

		// exactly `count` permits from now on, whatever releases and acquires left
		void reset(uint32_t count) {
			std::scoped_lock<std::mutex> lock(m_mutex);
			m_count = count;
			m_cv.notify_all();
		}

	private:
		friend struct FrameQueueTestAccess;
		uint32_t m_count = 0;
		std::mutex m_mutex;
		std::condition_variable m_cv;
	};

}

#endif // ThreadUtils_H
