#include "services/still_hook.h"

#include <atomic>
#include <mutex>

namespace service::camera_backend {
namespace {
std::mutex processor_mutex;
StillProcessor processor;
std::atomic<float> ev{0.0f};
std::atomic<bool> exposed{false};
std::atomic<bool> night{false};
}  // namespace

void set_still_processor(StillProcessor p) {
  std::lock_guard<std::mutex> lock(processor_mutex);
  processor = std::move(p);
}

bool run_still_processor(const StillFrame& frame, bool* handled) {
  StillProcessor p;
  {
    std::lock_guard<std::mutex> lock(processor_mutex);
    p = processor;
  }
  if (handled) *handled = static_cast<bool>(p);
  return p ? p(frame) : false;
}

void set_night_mode(bool on) { night.store(on); }
bool night_mode() { return night.load(); }

void mark_still_exposed() { exposed.store(true); }
bool consume_still_exposed() { return exposed.exchange(false); }

void set_exposure_value(float value) { ev.store(value); }
float exposure_value() { return ev.load(); }

}  // namespace service::camera_backend
