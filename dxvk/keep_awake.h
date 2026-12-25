#pragma once
/* Keeps the CPU core that takes the GPU's interrupts from sleeping while frames are shown. On a Mali GPU without its
 * own firmware scheduler there are about a hundred of them per frame, and a core that has to wake up for each one
 * leaves the GPU without work in between. The thread runs at the lowest priority, so any other thread takes the core
 * from it, and it rests 250 ms after the last frame: a paused game costs nothing. */
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#if defined(__ANDROID__)
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace dxvk {

  class KeepAwake {
  public:
    ~KeepAwake() {
      { std::lock_guard<std::mutex> lock(m_mutex); m_stop = true; }
      m_wake.notify_one();
      if (m_thread.joinable()) m_thread.join();
    }

    /* Once per frame, always under the device lock. */
    void frame() {
      m_last.store(now(), std::memory_order_relaxed);
      if (!m_thread.joinable()) {
        m_thread = std::thread([this] { run(); });
      } else if (m_resting.load()) {
        { std::lock_guard<std::mutex> lock(m_mutex); m_resting = false; }
        m_wake.notify_one();
      }
    }

    /* What the thread did, once; empty before and after. */
    std::string message() {
      if (!m_hasMessage.exchange(false)) return std::string();
      std::lock_guard<std::mutex> lock(m_mutex);
      return std::move(m_message);
    }

    /* The core with the most interrupts on lines that name the GPU in /proc/interrupts, -1 if there is none. */
    static int busiestCore(std::istream& in) {
      std::string line, word;
      std::vector<int> cores;
      if (!std::getline(in, line)) return -1;
      for (std::istringstream s(line); s >> word; )
        if (word.rfind("CPU", 0) == 0) cores.push_back(std::atoi(word.c_str() + 3));
      std::vector<uint64_t> sum(cores.size());
      while (std::getline(in, line)) {
        std::string low = line;
        std::transform(low.begin(), low.end(), low.begin(), [] (unsigned char c) { return char(std::tolower(c)); });
        if (low.find("mali") == std::string::npos && low.find("gpu") == std::string::npos) continue;
        std::istringstream s(line);
        s >> word;   // the interrupt's number
        uint64_t n;
        for (size_t i = 0; i < sum.size() && s >> n; i++) sum[i] += n;
      }
      auto top = std::max_element(sum.begin(), sum.end());
      return top == sum.end() || !*top ? -1 : cores[top - sum.begin()];
    }

  private:
    static int64_t now() {
      return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void run() {
      std::ifstream file("/proc/interrupts");
      const int found = busiestCore(file);
      const int core = found < 0 ? 0 : found;   // the kernel's usual choice is the first core
      bool ready = false;
#if defined(__ANDROID__)
      cpu_set_t set; CPU_ZERO(&set); CPU_SET(core, &set);
      ready = !sched_setaffinity(0, sizeof(set), &set) && !setpriority(PRIO_PROCESS, gettid(), 19);
#endif
      std::unique_lock<std::mutex> lock(m_mutex);
      m_message = "core " + std::to_string(core)
                + (found < 0 ? " (the usual one; /proc/interrupts does not tell)" : " (takes the GPU's interrupts)")
                + (ready ? "" : ", refused by the system: not used");
      m_hasMessage = true;
      while (ready && !m_stop) {
        if (now() - m_last.load(std::memory_order_relaxed) > 250) {
          m_resting = true;
          m_wake.wait(lock, [this] { return m_stop || !m_resting; });
          continue;
        }
        lock.unlock();
#if defined(__aarch64__)
        for (int i = 0; i < 20000; i++) __asm__ volatile("yield");
#endif
        lock.lock();
      }
    }

    std::mutex              m_mutex;
    std::condition_variable m_wake;
    std::thread             m_thread;
    std::atomic<int64_t>    m_last       = { 0 };
    std::atomic<bool>       m_resting    = { false };
    std::atomic<bool>       m_hasMessage = { false };
    bool                    m_stop       = false;
    std::string             m_message;
  };

}
