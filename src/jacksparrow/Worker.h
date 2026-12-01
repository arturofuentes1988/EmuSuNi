// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// (00.10) Un hilo que se puede esperar con un tiempo límite, para salir bien: el hilo marca que terminó; si no termina
// a tiempo (una red que no contesta), se suelta y la app sale igual.

#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <utility>

namespace jsp
{

class Worker
{
public:
  template <class F>
  void Start(F f)
  {
    if (m_thread.joinable())
      return;
    m_done = std::make_shared<std::atomic<bool>>(false);
    auto done = m_done;
    m_thread = std::thread([f = std::move(f), done]() mutable {
      f();
      done->store(true);
    });
  }
  bool Running() const { return m_thread.joinable(); }
  void Join()
  {
    if (m_thread.joinable())
      m_thread.join();
  }
  // true si terminó dentro de `ms` (y quedó unido); si no, se suelta (detach) y false.
  bool JoinWithin(int ms)
  {
    if (!m_thread.joinable())
      return true;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!m_done->load() && std::chrono::steady_clock::now() < until)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (m_done->load())
    {
      m_thread.join();
      return true;
    }
    m_thread.detach();
    return false;
  }

private:
  std::thread m_thread;
  std::shared_ptr<std::atomic<bool>> m_done;
};
}  // namespace jsp
