#pragma once

#include <SDL3/SDL.h>

#ifdef ULTRACAP_HAVE_UDEV
#include <libudev.h>
#endif

#include <atomic>
#include <set>
#include <string>
#include <thread>

namespace ultracap {

// Emits SDL events of the registered type with:
//   user.code = 1 for add, 2 for remove
//   user.data1 = new std::string(path) owned by the event consumer
class DeviceMonitor {
public:
    ~DeviceMonitor();

    bool start(Uint32 eventType, std::string* error);
    void stop();

private:
    void run();
    void emit(const std::string& path, bool added);

#ifdef ULTRACAP_HAVE_UDEV
    void runUdev();
    udev* m_udev = nullptr;
    udev_monitor* m_monitor = nullptr;
    int m_fd = -1;
#else
    void runPolling();
    std::set<std::string> m_known;
#endif

    Uint32 m_eventType = 0;
    std::atomic<bool> m_stopping{false};
    std::atomic<bool> m_started{false};
    std::thread m_thread;
};

} // namespace ultracap
