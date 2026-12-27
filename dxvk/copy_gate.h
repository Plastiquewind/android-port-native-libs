#pragma once
/* A recorded copy whose result may turn out to be unused. The thread that records asks for it to be left out as soon
 * as it knows that something replaces the result unread; the thread that carries the commands out may wait a moment
 * for that word. Whoever comes first decides, so a copy that is needed is never lost: a wait only costs time. */
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace dxvk {

  class CopyGate {
  public:
    // On the thread that carries out the commands: whether to make the copy.
    bool run(bool wait, std::chrono::microseconds limit) {
      std::unique_lock<std::mutex> lock(m_mutex);
      if (wait && m_word == Word::None)
        m_late = !m_signal.wait_for(lock, limit, [this] { return m_word != Word::None; });
      if (m_word == Word::None)
        m_word = Word::Needed;
      return m_word == Word::Needed;
    }

    void need() { say(Word::Needed); }

    // True when the copy is left out, false when it was made already.
    bool drop() { return say(Word::Unused) == Word::Unused; }

    bool late() { std::lock_guard<std::mutex> lock(m_mutex); return m_late; }

  private:
    enum class Word { None, Needed, Unused };

    Word say(Word word) {
      Word now;
      { std::lock_guard<std::mutex> lock(m_mutex);
        if (m_word == Word::None)
          m_word = word;
        now = m_word; }
      m_signal.notify_all();
      return now;
    }

    std::mutex              m_mutex;
    std::condition_variable m_signal;
    Word                    m_word = Word::None;
    bool                    m_late = false;
  };

}
