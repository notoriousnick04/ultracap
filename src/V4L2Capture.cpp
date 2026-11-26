#include "V4L2Capture.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <poll.h>
#include <set>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace ultracap {
namespace {

constexpr int ioctlFailed(int result) { return result < 0; }

uint64_t timestampToNs(const timeval& value) {
    return static_cast<uint64_t>(value.tv_sec) * 1'000'000'000ull +
           static_cast<uint64_t>(value.tv_usec) * 1'000ull;
}

uint64_t nowNs() {
    return static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
}

int openDevice(const std::string& path) {
    return ::open(path.c_str(), O_RDWR | O_NONBLOCK);
}

std::string cardName(int, const v4l2_capability& caps) {
    const char* card = reinterpret_cast<const char*>(caps.card);
    if (card[0] != '\0') {
        return std::string(card);
    }
    return "Capture device";
}

std::string driverName(const v4l2_capability& caps) {
    const char* driver = reinterpret_cast<const char*>(caps.driver);
    return driver[0] != '\0' ? std::string(driver) : std::string();
}

std::string busInfo(const v4l2_capability& caps) {
    const char* bus = reinterpret_cast<const char*>(caps.bus_info);
    return bus[0] != '\0' ? std::string(bus) : std::string();
}

std::string sanitizeKey(const std::string& value) {
    std::string result;
    for (const char c : value) {
        const bool valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                           c == '.' || c == ':';
        if (valid) result.push_back(c);
    }
    return result;
}

std::string readSysfs(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::exists(path, error)) return {};
    std::ifstream file(path);
    std::string value;
    if (!std::getline(file, value)) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return last == std::string::npos ? std::string() : value.substr(0, last + 1);
}

std::string usbIdentity(const std::string& path) {
    const auto slash = path.rfind('/');
    const std::string node = slash == std::string::npos ? path : path.substr(slash + 1);
    std::error_code error;
    const auto device = std::filesystem::weakly_canonical(
        std::filesystem::path("/sys/class/video4linux") / node / "device", error);
    if (error || device.empty()) return {};

    auto current = device;
    for (int depth = 0; depth < 10; ++depth) {
        const std::string vendor = readSysfs(current / "idVendor");
        const std::string product = readSysfs(current / "idProduct");
        if (!vendor.empty() && !product.empty()) {
            std::string key = "usb:" + vendor + ":" + product;
            const std::string serial = readSysfs(current / "serial");
            if (!serial.empty()) {
                key += ":" + serial;
            } else {
                key += ":" + current.filename().string();
            }
            return sanitizeKey(key);
        }
        if (current == current.parent_path()) break;
        current = current.parent_path();
    }
    return {};
}

std::string deviceIdentity(const std::string& path, const v4l2_capability& caps) {
    const std::string usb = usbIdentity(path);
    if (!usb.empty()) return usb;
    const std::string bus = busInfo(caps);
    if (!bus.empty()) {
        return std::string(bus.rfind("usb", 0) == 0 ? "usb-bus:" : "bus:") + sanitizeKey(bus);
    }
    return "name:" + sanitizeKey(cardName(0, caps));
}

} // namespace

std::string fourccToString(uint32_t fourcc) {
    char value[5] = {
        static_cast<char>(fourcc & 0xff),
        static_cast<char>((fourcc >> 8) & 0xff),
        static_cast<char>((fourcc >> 16) & 0xff),
        static_cast<char>((fourcc >> 24) & 0xff),
        '\0',
    };
    return std::string(value);
}

bool isNativeFormat(uint32_t fourcc) {
    return fourcc == V4L2_PIX_FMT_NV12 || fourcc == V4L2_PIX_FMT_YUYV ||
           fourcc == V4L2_PIX_FMT_YUV420;
}

uint32_t shaderFormatCode(uint32_t fourcc) {
    if (fourcc == V4L2_PIX_FMT_NV12) return 0;
    if (fourcc == V4L2_PIX_FMT_YUYV) return 1;
    if (fourcc == V4L2_PIX_FMT_YUV420) return 2;
    return 3; // MJPEG decoded to RGB24 on the CPU.
}

std::string VideoModeInfo::label() const {
    return std::to_string(width) + "x" + std::to_string(height) + "  " +
           std::to_string(fps.empty() ? 0 : fps.front()) + " fps";
}

std::vector<DeviceInfo> V4L2Capture::listDevices() {
    std::vector<DeviceInfo> devices;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/dev", error)) {
        const auto path = entry.path().string();
        if (path.rfind("/dev/video", 0) != 0) {
            continue;
        }
        const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            continue;
        }
        v4l2_capability caps{};
        if (::ioctl(fd, VIDIOC_QUERYCAP, &caps) == 0) {
            const uint32_t captureCaps = caps.device_caps != 0 ? caps.device_caps
                                                                : caps.capabilities;
            if (!(captureCaps & V4L2_CAP_VIDEO_CAPTURE)) {
                ::close(fd);
                continue;
            }
            devices.push_back({path,
                               cardName(fd, caps),
                               deviceIdentity(path, caps),
                               driverName(caps),
                               busInfo(caps)});
        }
        ::close(fd);
    }
    return devices;
}

std::vector<VideoModeInfo> V4L2Capture::enumerateModes(const std::string& device,
                                                       std::string* error) {
    std::vector<VideoModeInfo> modes;
    const int fd = ::open(device.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        if (error) *error = "Cannot open " + device + ": " + std::strerror(errno);
        return modes;
    }

    for (uint32_t f = 0;; ++f) {
        v4l2_fmtdesc format{};
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        format.index = f;
        if (ioctlFailed(::ioctl(fd, VIDIOC_ENUM_FMT, &format))) {
            break;
        }
        const bool compressed = (format.flags & V4L2_FMT_FLAG_COMPRESSED) != 0;
        if (compressed && format.pixelformat != V4L2_PIX_FMT_MJPEG) {
            continue;
        }

        for (uint32_t s = 0;; ++s) {
            v4l2_frmsizeenum size{};
            size.pixel_format = format.pixelformat;
            size.index = s;
            if (ioctlFailed(::ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size))) {
                break;
            }

            std::vector<std::pair<uint32_t, uint32_t>> sizes;
            if (size.type == V4L2_FRMSIZE_TYPE_DISCRETE) {
                sizes.push_back({size.discrete.width, size.discrete.height});
            } else if (size.type == V4L2_FRMSIZE_TYPE_STEPWISE) {
                sizes.push_back({size.stepwise.min_width, size.stepwise.min_height});
                sizes.push_back({size.stepwise.max_width, size.stepwise.max_height});
                const uint32_t midW = size.stepwise.min_width +
                    ((size.stepwise.max_width - size.stepwise.min_width) / 2);
                const uint32_t midH = size.stepwise.min_height +
                    ((size.stepwise.max_height - size.stepwise.min_height) / 2);
                sizes.push_back({midW, midH});
            }

            for (const auto& [width, height] : sizes) {
                std::set<uint32_t> rates;
                for (uint32_t i = 0;; ++i) {
                    v4l2_frmivalenum interval{};
                    interval.pixel_format = format.pixelformat;
                    interval.width = width;
                    interval.height = height;
                    interval.index = i;
                    if (ioctlFailed(::ioctl(fd, VIDIOC_ENUM_FRAMEINTERVALS, &interval))) {
                        break;
                    }
                    if (interval.type == V4L2_FRMIVAL_TYPE_DISCRETE) {
                        if (interval.discrete.numerator > 0) {
                            rates.insert(interval.discrete.denominator / interval.discrete.numerator);
                        }
                    } else if (interval.type == V4L2_FRMIVAL_TYPE_STEPWISE) {
                        const auto& step = interval.stepwise;
                        if (step.min.denominator > 0)
                            rates.insert(step.min.denominator / step.min.numerator);
                        if (step.max.denominator > 0)
                            rates.insert(step.max.denominator / step.max.numerator);
                    }
                }

                for (uint32_t fps : rates) {
                    if (fps > 0 && width > 0 && height > 0) {
                        modes.push_back({format.pixelformat, width, height, {fps}});
                    }
                }
            }
        }
    }

    ::close(fd);
    std::sort(modes.begin(), modes.end(), [](const VideoModeInfo& a, const VideoModeInfo& b) {
        const uint64_t areaA = static_cast<uint64_t>(a.width) * a.height;
        const uint64_t areaB = static_cast<uint64_t>(b.width) * b.height;
        if (areaA != areaB) return areaA > areaB;
        if (a.fourcc != b.fourcc) return isNativeFormat(a.fourcc) && !isNativeFormat(b.fourcc);
        return a.fps.front() > b.fps.front();
    });
    modes.erase(std::unique(modes.begin(), modes.end(), [](const auto& a, const auto& b) {
                    return a.fourcc == b.fourcc && a.width == b.width &&
                           a.height == b.height && a.fps == b.fps;
                }),
                modes.end());
    return modes;
}

V4L2Capture::~V4L2Capture() {
    stop();
}

std::string V4L2Capture::error() const {
    std::lock_guard<std::mutex> lock(m_errorMutex);
    return m_error;
}

void V4L2Capture::setError(const std::string& message) {
    std::lock_guard<std::mutex> lock(m_errorMutex);
    if (m_error != message) {
        m_error = message;
    }
}

bool V4L2Capture::start(const Config& config, FramePool& pool, Stats& stats,
                        std::string* error) {
    stop();
    m_error.clear();
    m_pool = &pool;
    m_stats = &stats;
    m_expectedSequence = 0;

    m_fd = openDevice(config.videoDevice);
    if (m_fd < 0) {
        setError("Cannot open " + config.videoDevice + ": " + std::strerror(errno));
        if (error) *error = this->error();
        return false;
    }

    v4l2_capability caps{};
    if (ioctlFailed(::ioctl(m_fd, VIDIOC_QUERYCAP, &caps))) {
        setError("VIDIOC_QUERYCAP failed: " + std::string(std::strerror(errno)));
        if (error) *error = this->error();
        stop();
        return false;
    }
    const uint32_t captureCaps = caps.device_caps != 0 ? caps.device_caps : caps.capabilities;
    if (!(captureCaps & V4L2_CAP_VIDEO_CAPTURE) ||
        !(captureCaps & V4L2_CAP_STREAMING)) {
        setError("Device does not support streaming video capture");
        if (error) *error = this->error();
        stop();
        return false;
    }

    uint32_t fourcc = config.fourcc;
    uint32_t width = static_cast<uint32_t>(config.width);
    uint32_t height = static_cast<uint32_t>(config.height);
    uint32_t fps = static_cast<uint32_t>(config.fps);

    if (fourcc == 0) {
        std::string ignored;
        const auto modes = enumerateModes(config.videoDevice, &ignored);
        int bestScore = std::numeric_limits<int>::max();
        for (const auto& mode : modes) {
            if (!isNativeFormat(mode.fourcc)) continue;
            int formatScore = mode.fourcc == V4L2_PIX_FMT_NV12 ? 0 :
                              mode.fourcc == V4L2_PIX_FMT_YUYV ? 10 : 20;
            const int score = formatScore +
                std::abs(static_cast<int>(mode.width) - config.width) +
                std::abs(static_cast<int>(mode.height) - config.height) +
                std::abs(static_cast<int>(mode.fps.front()) - config.fps) * 30;
            if (score < bestScore) {
                bestScore = score;
                fourcc = mode.fourcc;
                width = mode.width;
                height = mode.height;
                fps = mode.fps.front();
            }
        }
        if (fourcc == 0 && !modes.empty()) {
            fourcc = modes.front().fourcc;
            width = modes.front().width;
            height = modes.front().height;
            fps = modes.front().fps.front();
        }
    }

    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    format.fmt.pix.width = width;
    format.fmt.pix.height = height;
    format.fmt.pix.pixelformat = fourcc;
    format.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctlFailed(::ioctl(m_fd, VIDIOC_S_FMT, &format))) {
        setError("VIDIOC_S_FMT failed: " + std::string(std::strerror(errno)));
        if (error) *error = this->error();
        stop();
        return false;
    }

    m_fourcc = format.fmt.pix.pixelformat;
    m_width = format.fmt.pix.width;
    m_height = format.fmt.pix.height;
    m_formatCode = shaderFormatCode(m_fourcc);

    v4l2_streamparm parameters{};
    parameters.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parameters.parm.capture.timeperframe.numerator = 1;
    parameters.parm.capture.timeperframe.denominator = fps;
    if (::ioctl(m_fd, VIDIOC_S_PARM, &parameters) >= 0 &&
        parameters.parm.capture.timeperframe.numerator > 0) {
        fps = parameters.parm.capture.timeperframe.denominator /
              parameters.parm.capture.timeperframe.numerator;
    }
    m_fps = fps;

    const uint64_t pixels = static_cast<uint64_t>(m_width) * m_height;
    if (m_fourcc == V4L2_PIX_FMT_YUYV) {
        m_expectedBytes = static_cast<uint32_t>(pixels * 2);
    } else if (m_fourcc == V4L2_PIX_FMT_NV12 || m_fourcc == V4L2_PIX_FMT_YUV420) {
        m_expectedBytes = static_cast<uint32_t>(pixels * 3 / 2);
    } else {
        m_expectedBytes = static_cast<uint32_t>(pixels * 3);
    }
    if (m_expectedBytes == 0) {
        setError("Driver returned an invalid frame size");
        if (error) *error = this->error();
        stop();
        return false;
    }

#ifdef ULTRACAP_WITH_MJPEG
    if (m_fourcc == V4L2_PIX_FMT_MJPEG && !m_jpeg) {
        m_jpeg = tjInitDecompress();
        if (!m_jpeg) {
            setError("Could not initialize libjpeg-turbo");
            if (error) *error = this->error();
            stop();
            return false;
        }
    }
#else
    if (m_fourcc == V4L2_PIX_FMT_MJPEG) {
        setError("MJPEG support was not built in; choose a native format");
        if (error) *error = this->error();
        stop();
        return false;
    }
#endif

    v4l2_requestbuffers request{};
    request.count = static_cast<uint32_t>(std::clamp(config.buffers, 2, 4));
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    if (ioctlFailed(::ioctl(m_fd, VIDIOC_REQBUFS, &request))) {
        setError("VIDIOC_REQBUFS failed: " + std::string(std::strerror(errno)));
        if (error) *error = this->error();
        stop();
        return false;
    }
    if (request.count < 2) {
        setError("Driver allocated fewer than two capture buffers");
        if (error) *error = this->error();
        stop();
        return false;
    }

    m_buffers.resize(request.count);
    for (uint32_t i = 0; i < request.count; ++i) {
        v4l2_buffer buffer{};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if (ioctlFailed(::ioctl(m_fd, VIDIOC_QUERYBUF, &buffer))) {
            setError("VIDIOC_QUERYBUF failed: " + std::string(std::strerror(errno)));
            if (error) *error = this->error();
            stop();
            return false;
        }
        void* data = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE,
                            MAP_SHARED, m_fd, buffer.m.offset);
        if (data == MAP_FAILED) {
            setError("mmap failed: " + std::string(std::strerror(errno)));
            if (error) *error = this->error();
            stop();
            return false;
        }
        m_buffers[i] = {data, buffer.length, i};
        if (!queueBuffer(i)) {
            stop();
            return false;
        }
    }

    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctlFailed(::ioctl(m_fd, VIDIOC_STREAMON, &type))) {
        setError("VIDIOC_STREAMON failed: " + std::string(std::strerror(errno)));
        if (error) *error = this->error();
        stop();
        return false;
    }

    m_stopping = false;
    m_running = true;
    m_thread = std::thread(&V4L2Capture::captureLoop, this);
    return true;
}

void V4L2Capture::stop() {
    if (m_thread.joinable()) {
        m_stopping = true;
        m_thread.join();
    }
    m_running = false;

    if (m_fd >= 0) {
        v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ::ioctl(m_fd, VIDIOC_STREAMOFF, &type);
    }
    for (auto& buffer : m_buffers) {
        if (buffer.data && buffer.data != MAP_FAILED) {
            ::munmap(buffer.data, buffer.length);
        }
    }
    m_buffers.clear();

#ifdef ULTRACAP_WITH_MJPEG
    if (m_jpeg) {
        tjDestroy(m_jpeg);
        m_jpeg = nullptr;
    }
#endif
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
}

bool V4L2Capture::queueBuffer(uint32_t index) {
    v4l2_buffer buffer{};
    buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.index = index;
    if (ioctlFailed(::ioctl(m_fd, VIDIOC_QBUF, &buffer))) {
        setError("VIDIOC_QBUF failed: " + std::string(std::strerror(errno)));
        return false;
    }
    return true;
}

void V4L2Capture::captureLoop() {
    while (!m_stopping.load(std::memory_order_acquire)) {
        pollfd descriptor{};
        descriptor.fd = m_fd;
        descriptor.events = POLLIN | POLLERR | POLLHUP;
        const int ready = ::poll(&descriptor, 1, 250);
        if (ready < 0) {
            if (errno == EINTR) continue;
            setError("poll failed: " + std::string(std::strerror(errno)));
            break;
        }
        if (ready == 0) {
            continue;
        }
        if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            setError("Capture device disconnected or errored");
            break;
        }
        if (!(descriptor.revents & POLLIN)) {
            continue;
        }

        v4l2_buffer buffer{};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (ioctlFailed(::ioctl(m_fd, VIDIOC_DQBUF, &buffer))) {
            if (errno == EAGAIN) continue;
            setError("VIDIOC_DQBUF failed: " + std::string(std::strerror(errno)));
            break;
        }

        const uint32_t index = buffer.index;
        const bool badFrame = (buffer.flags & V4L2_BUF_FLAG_ERROR) != 0 ||
                              buffer.bytesused == 0 || index >= m_buffers.size();

        if (!badFrame) {
            if (m_expectedSequence != 0 && buffer.sequence > m_expectedSequence) {
                m_stats->addDeviceDrops(buffer.sequence - m_expectedSequence);
            }
            m_expectedSequence = static_cast<uint64_t>(buffer.sequence) + 1;

            const uint32_t slot = m_pool->claim();
            if (slot == FramePool::kInvalid) {
                m_stats->addStaleDrops(1);
            } else {
                std::byte* destination = m_pool->slotPtr(slot);
                const auto* source = static_cast<const std::byte*>(m_buffers[index].data);
                bool decoded = true;

#ifdef ULTRACAP_WITH_MJPEG
                if (m_fourcc == V4L2_PIX_FMT_MJPEG) {
                    const int result = tjDecompress2(
                        m_jpeg,
                        reinterpret_cast<const unsigned char*>(source),
                        buffer.bytesused,
                        reinterpret_cast<unsigned char*>(destination),
                        m_width,
                        static_cast<int>(m_width * 3),
                        m_height,
                        TJPF_RGB,
                        TJFLAG_FASTDCT | TJFLAG_FASTUPSAMPLE);
                    if (result < 0) {
                        decoded = false;
                        setError(std::string("MJPEG decode: ") + tjGetErrorStr2(m_jpeg));
                    }
                } else
#endif
                {
                    const size_t bytes = std::min<size_t>(buffer.bytesused, m_expectedBytes);
                    std::memcpy(destination, source, bytes);
                    if (bytes < m_expectedBytes) {
                        std::memset(destination + bytes, 0, m_expectedBytes - bytes);
                    }
                }

                if (decoded) {
                    FrameMeta meta;
                    meta.timestampNs = timestampToNs(buffer.timestamp);
                    if (meta.timestampNs == 0) meta.timestampNs = nowNs();
                    meta.copyStartNs = nowNs();
                    meta.copyEndNs = nowNs();
                    meta.sequence = buffer.sequence;
                    meta.bytesUsed = buffer.bytesused;
                    meta.formatCode = m_formatCode;
                    meta.width = m_width;
                    meta.height = m_height;
                    m_pool->publish(slot, meta);
                } else {
                    m_pool->release(slot);
                    m_stats->addStaleDrops(1);
                }
            }
        }

        queueBuffer(index);
    }
    m_running = false;
}

} // namespace ultracap
