#pragma once
// nav_alerts: which traffic alert shows now during a drive. The rules are Apple's, in Rust (core-app/navcam/src/alerts.rs, same field order as
// Alert); this is only the C++ handle. Used by nav_session.cpp on the trip thread. Checked by `cargo test` and tools/nav_session_check.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

extern "C" {
struct NavAlert { std::uint64_t key; double show, hide, seconds, minSeconds, pause; std::uint32_t priority; };   // metres left to the end; seconds
void* alerts_new();
void alerts_set(void*, const NavAlert*, std::size_t count);
std::uint64_t alerts_update(void*, double now, double left, double speed);
void alerts_close(void*, double now);
void alerts_free(void*);
}

namespace iosmaps::core::nav {
class AlertQueue {
public:
    void set(const std::vector<NavAlert>& list) { alerts_set(queue_.get(), list.data(), list.size()); }
    std::uint64_t update(double nowS, double left, double speed) { return alerts_update(queue_.get(), nowS, left, speed); }   // key, 0 = none
    void close(double nowS) { alerts_close(queue_.get(), nowS); }
private:
    struct Free { void operator()(void* p) const { alerts_free(p); } };
    std::unique_ptr<void, Free> queue_{alerts_new()};
};
}  // namespace iosmaps::core::nav
