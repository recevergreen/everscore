#include <SDL3/SDL.h>

#include "app/io_threads.hpp"

#include <chrono>
#include <cstdio>

#include "core/serial_port.hpp"

namespace es::app {

IoThreads::IoThreads(core::UdpSocket* udp, Uint32 wake_event) : udp_(udp), wake_event_(wake_event) {
    serial_ = std::thread([this] { serial_loop(); });
    udp_thread_ = std::thread([this] { udp_loop(); });
}

IoThreads::~IoThreads() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    stop_cv_.notify_all();
    // Both loops wake at least every 250 ms to check stop_.
    if (serial_.joinable()) serial_.join();
    if (udp_thread_.joinable()) udp_thread_.join();
}

void IoThreads::push(IoEvent e) {
    bool wake = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(std::move(e));
        // One wake-up per batch; the main loop drains everything at once.
        if (!wake_pending_) wake = wake_pending_ = true;
    }
    if (wake) {
        SDL_Event ev{};
        ev.type = wake_event_;
        SDL_PushEvent(&ev);
    }
}

std::vector<IoEvent> IoThreads::drain() {
    std::lock_guard<std::mutex> lock(mutex_);
    wake_pending_ = false;
    std::vector<IoEvent> out;
    out.swap(queue_);
    return out;
}

std::string IoThreads::serial_device() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return serial_device_;
}

bool IoThreads::wait_or_stop(int ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    return stop_cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
}

void IoThreads::serial_loop() {
    while (!stop_) {
        const std::string device = core::find_prolific_port();
        if (device.empty()) {
            if (wait_or_stop(2000)) break;
            continue;
        }
        std::printf("opening scoreboard serial port %s\n", device.c_str());
        core::SerialPort port;
        std::string err;
        if (!port.open(device, 19200, &err)) {
            std::printf("serial port %s failed: %s; retrying in 2 s\n", device.c_str(), err.c_str());
            if (wait_or_stop(2000)) break;
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            serial_device_ = device;
        }

        core::FrameAssembler frames;
        core::BasketballState state;
        std::uint8_t buf[512];
        while (!stop_) {
            const long n = port.read(buf, sizeof buf, 250);
            if (n < 0) {
                std::printf("serial port %s disconnected; retrying in 2 s\n", device.c_str());
                break;
            }
            for (long i = 0; i < n; ++i) {
                if (!frames.feed(buf[i])) continue;
                if (auto msg = core::parse_rtd(frames.message())) {
                    core::apply_basketball(*msg, state);
                    push(SerialUpdate{state});
                }
            }
        }
        port.close();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            serial_device_.clear();
        }
        if (stop_ || wait_or_stop(2000)) break;
    }
}

void IoThreads::udp_loop() {
    char buf[8192];
    while (!stop_) {
        std::string from;
        const long n = udp_->receive(buf, sizeof buf, &from, 250);
        if (n < 0) {
            if (!stop_) std::printf("UDP socket error in receive loop\n");
            return;
        }
        if (n > 0) push(UdpPacket{std::string(buf, static_cast<std::size_t>(n)), from});
    }
}

}  // namespace es::app
