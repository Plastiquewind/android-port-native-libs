#pragma once
/* Converts a texture upload to ETC2. Large ones are split over a few threads that live as long as the process. */
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include "etc2_convert.h"

class Etc2Pool {
public:
  /* w, h and d count blocks; pitch and slice are the source's. The destination is packed. */
  static void convert(void* dst, const void* src, uint32_t w, uint32_t h, uint32_t d, size_t pitch, size_t slice, bool bc1) {
    static std::mutex one;
    const size_t size = size_t(w) * h * (bc1 ? 8 : 16);
    for (uint32_t z = 0; z < d; z++) {
      auto* to = static_cast<uint8_t*>(dst) + z * size;
      auto* from = static_cast<const uint8_t*>(src) + z * slice;
      if (size_t(w) * h < 1024) {
        Etc2::image(to, from, w, h, 1, pitch, 0, bc1);
      } else {
        std::lock_guard<std::mutex> only(one);   // one large upload at a time
        get().run(to, from, w, h, pitch, bc1);
      }
    }
  }

private:
  static constexpr int Workers = 4;
  static Etc2Pool& get() { static Etc2Pool* pool = new Etc2Pool; return *pool; }

  Etc2Pool() { for (int i = 0; i < Workers; i++) std::thread([this] { loop(); }).detach(); }

  void run(uint8_t* to, const uint8_t* from, uint32_t w, uint32_t h, size_t pitch, bool bc1) {
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_dst = to; m_src = from; m_w = w; m_h = h; m_pitch = pitch; m_bc1 = bc1;
      m_next = 0; m_running = Workers; m_job++;
    }
    m_wake.notify_all();
    work();
    std::unique_lock<std::mutex> lock(m_mutex);
    m_done.wait(lock, [this] { return !m_running; });
  }

  void work() {   // 8 rows of blocks at a time
    for (uint32_t y; (y = m_next.fetch_add(8)) < m_h; )
      Etc2::image(m_dst + size_t(y) * m_w * (m_bc1 ? 8 : 16), m_src + y * m_pitch, m_w, std::min(8u, m_h - y), 1, m_pitch, 0, m_bc1);
  }

  void loop() {
    uint64_t seen = 0;
    std::unique_lock<std::mutex> lock(m_mutex);
    while (true) {
      m_wake.wait(lock, [&] { return m_job != seen; });
      seen = m_job;
      lock.unlock(); work(); lock.lock();
      if (!--m_running) m_done.notify_one();
    }
  }

  std::mutex m_mutex;
  std::condition_variable m_wake, m_done;
  uint64_t m_job = 0;
  int m_running = 0;
  std::atomic<uint32_t> m_next = { 0 };
  uint8_t* m_dst = nullptr;
  const uint8_t* m_src = nullptr;
  uint32_t m_w = 0, m_h = 0;
  size_t m_pitch = 0;
  bool m_bc1 = false;
};
