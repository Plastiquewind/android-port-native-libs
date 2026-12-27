#pragma once
/* Converts texture uploads to ETC2 on a few threads that live as long as the process. start() copies the source and
 * returns, so the thread that uploads goes on; whoever needs the result calls finish(), which helps with what is left.
 * convert() does both. */
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#if defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#endif
#include "etc2_convert.h"

class Etc2Pool {
public:
  struct Job {
    std::unique_ptr<uint8_t[]> copy;
    uint8_t* dst; const uint8_t* src;
    uint32_t w, rows; size_t pitch; bool bc1;
    std::atomic<uint32_t> next, left;   // the first row nobody has taken; the rows that are not done
  };

  /* w, h and d count blocks; pitch and slice are the source's. The destination is packed. */
  static void convert(void* dst, const void* src, uint32_t w, uint32_t h, uint32_t d, size_t pitch, size_t slice, bool bc1) {
    const size_t size = size_t(w) * h * (bc1 ? 8 : 16);
    for (uint32_t z = 0; z < d; z++) {
      auto* to = static_cast<uint8_t*>(dst) + z * size;
      auto* from = static_cast<const uint8_t*>(src) + z * slice;
      if (size_t(w) * h < 1024) {
        Etc2::image(to, from, w, h, 1, pitch, 0, bc1);
      } else {
        auto job = make(to, from, w, h, pitch, bc1);
        get().add(job);
        finish(*job);
      }
    }
  }

  /* The destination must stay valid until finish() returns, the source only during the call. Gives nothing when the
   * conversion is done already: small ones, and all of them while a lot is waiting, so that copies cannot pile up. */
  static std::shared_ptr<Job> start(void* dst, const void* src, uint32_t w, uint32_t h, uint32_t d, size_t pitch, size_t slice, bool bc1) {
    const size_t row = size_t(w) * (bc1 ? 8 : 16), size = row * h * d;
    if (size_t(w) * h * d < 64 || waiting().load(std::memory_order_relaxed) + size > MostWaiting) {
      convert(dst, src, w, h, d, pitch, slice, bc1);
      return nullptr;
    }
    std::unique_ptr<uint8_t[]> copy(new uint8_t[size]);
    for (uint32_t z = 0; z < d; z++) for (uint32_t y = 0; y < h; y++)
      std::memcpy(&copy[row * (size_t(z) * h + y)], static_cast<const uint8_t*>(src) + z * slice + y * pitch, row);
    auto job = make(static_cast<uint8_t*>(dst), copy.get(), w, h * d, row, bc1);
    job->copy = std::move(copy);
    waiting() += size;
    get().add(job);
    return job;
  }

  static void finish(Job& job) {
    while (get().work(job)) { }
    std::unique_lock<std::mutex> lock(get().m_mutex);
    get().m_done.wait(lock, [&] { return !job.left.load(std::memory_order_acquire); });
  }

private:
  static constexpr int Workers = 4;
  static constexpr size_t MostWaiting = 32 << 20;
  static Etc2Pool& get() { static Etc2Pool* pool = new Etc2Pool; return *pool; }
  static std::atomic<size_t>& waiting() { static std::atomic<size_t> bytes = { 0 }; return bytes; }

  Etc2Pool() { for (int i = 0; i < Workers; i++) std::thread([this] { loop(); }).detach(); }

  static std::shared_ptr<Job> make(uint8_t* dst, const uint8_t* src, uint32_t w, uint32_t rows, size_t pitch, bool bc1) {
    auto job = std::make_shared<Job>();
    job->dst = dst; job->src = src; job->w = w; job->rows = rows; job->pitch = pitch; job->bc1 = bc1;
    job->next = 0; job->left = rows;
    return job;
  }

  void add(const std::shared_ptr<Job>& job) {
    { std::lock_guard<std::mutex> lock(m_mutex); m_jobs.push_back(job); }
    m_wake.notify_all();
  }

  bool work(Job& job) {   // 8 rows of blocks at a time; false when all rows are taken
    if (job.next.load(std::memory_order_relaxed) >= job.rows) return false;
    const uint32_t y = job.next.fetch_add(8);
    if (y >= job.rows) return false;
    const uint32_t n = std::min(8u, job.rows - y);
    Etc2::image(job.dst + size_t(y) * job.w * (job.bc1 ? 8 : 16), job.src + y * job.pitch, job.w, n, 1, job.pitch, 0, job.bc1);
    if (job.left.fetch_sub(n, std::memory_order_acq_rel) == n) {
      if (job.copy) { job.copy.reset(); waiting() -= size_t(job.w) * job.rows * (job.bc1 ? 8 : 16); }
      { std::lock_guard<std::mutex> lock(m_mutex); }
      m_done.notify_all();
    }
    return true;
  }

  void loop() {
#if defined(__linux__)
    // A thread inherits its creator's cores and priority. This work fits any core, and must not displace the game's.
    cpu_set_t all; CPU_ZERO(&all);
    for (int i = 0; i < CPU_SETSIZE; i++) CPU_SET(i, &all);
    sched_setaffinity(0, sizeof(all), &all);
    setpriority(PRIO_PROCESS, 0, 0);
#endif
    std::unique_lock<std::mutex> lock(m_mutex);
    while (true) {
      m_wake.wait(lock, [this] { return !m_jobs.empty(); });
      std::shared_ptr<Job> job = m_jobs.front();
      lock.unlock();
      while (work(*job)) { }
      lock.lock();
      if (!m_jobs.empty() && m_jobs.front() == job) m_jobs.pop_front();
    }
  }

  std::mutex m_mutex;
  std::condition_variable m_wake, m_done;
  std::deque<std::shared_ptr<Job>> m_jobs;
};
