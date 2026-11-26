#include "DeviceMonitor.h"

#include "V4L2Capture.h"

#include <chrono>
#include <cstring>

#include <poll.h>

namespace ultracap {

DeviceMonitor::~DeviceMonitor() {
    stop();
}

bool DeviceMonitor::start(Uint32 eventType, std::string* error) {
    stop();
    m_eventType = eventType;
    m_stopping = false;

#ifdef ULTRACAP_HAVE_UDEV
    m_udev = udev_new();
    if (!m_udev) {
        if (error) *error = "udev_new failed";
        return false;
    }
    m_monitor = udev_monitor_new_from_netlink(m_udev, "udev");
    if (!m_monitor) {
        if (error) *error = "udev_monitor_new_from_netlink failed";
        stop();
        return false;
    }
    if (udev_monitor_filter_add_match_subsystem_devtype(m_monitor, "video4linux", nullptr) < 0 ||
        udev_monitor_enable_receiving(m_monitor) < 0) {
        if (error) *error = "Could not enable udev video4linux monitor";
        stop();
        return false;
    }
    m_fd = udev_monitor_get_fd(m_monitor);
    if (m_fd < 0) {
        if (error) *error = "udev_monitor_get_fd failed";
        stop();
        return false;
    }
#endif

    m_started = true;
    m_thread = std::thread(&DeviceMonitor::run, this);
    return true;
}

void DeviceMonitor::stop() {
    m_stopping = true;
    if (m_thread.joinable()) {
        m_thread.join();
    }
#ifdef ULTRACAP_HAVE_UDEV
    if (m_monitor) {
        udev_monitor_unref(m_monitor);
        m_monitor = nullptr;
    }
    if (m_udev) {
        udev_unref(m_udev);
        m_udev = nullptr;
    }
    m_fd = -1;
#else
    m_known.clear();
#endif
    m_started = false;
}

void DeviceMonitor::run() {
#ifdef ULTRACAP_HAVE_UDEV
    runUdev();
#else
    runPolling();
#endif
}

void DeviceMonitor::emit(const std::string& path, bool added) {
    SDL_Event event{};
    event.type = m_eventType;
    event.user.code = added ? 1 : 2;
    event.user.data1 = new std::string(path);
    if (!SDL_PushEvent(&event)) {
        delete static_cast<std::string*>(event.user.data1);
    }
}

#ifdef ULTRACAP_HAVE_UDEV

void DeviceMonitor::runUdev() {
    while (!m_stopping.load(std::memory_order_acquire)) {
        pollfd descriptor{};
        descriptor.fd = m_fd;
        descriptor.events = POLLIN;
        const int ready = ::poll(&descriptor, 1, 250);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0 || !(descriptor.revents & POLLIN)) continue;

        udev_device* device = udev_monitor_receive_device(m_monitor);
        if (!device) continue;
        const char* action = udev_device_get_action(device);
        const char* node = udev_device_get_devnode(device);
        if (action && node && std::strncmp(node, "/dev/video", 10) == 0) {
            if (std::strcmp(action, "add") == 0) {
                emit(node, true);
            } else if (std::strcmp(action, "remove") == 0) {
                emit(node, false);
            }
        }
        udev_device_unref(device);
    }
}

#else

void DeviceMonitor::runPolling() {
    auto snapshot = []() {
        std::set<std::string> paths;
        for (const auto& device : V4L2Capture::listDevices()) {
            paths.insert(device.path);
        }
        return paths;
    };

    m_known = snapshot();
    while (!m_stopping.load(std::memory_order_acquire)) {
        for (int i = 0; i < 5 && !m_stopping.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        const auto current = snapshot();
        for (const auto& path : current) {
            if (!m_known.count(path)) emit(path, true);
        }
        for (const auto& path : m_known) {
            if (!current.count(path)) emit(path, false);
        }
        m_known = current;
    }
}

#endif

} // namespace ultracap
