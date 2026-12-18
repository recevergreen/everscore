#include <SDL3/SDL.h>

#include "app/io_threads.hpp"

#include <chrono>
#include <cstdio>

#include "core/log.hpp"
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
    std::string last_ports;
    while (!stop_) {
        // Log the ports whenever they change, so a log from a machine where
        // the adapter isn't found shows what was there instead.
        std::string device;
        std::string ports;
        for (const core::SerialPortInfo& p : core::list_serial_ports()) {
            char ids[16];
            std::snprintf(ids, sizeof ids, "%04x:%04x", p.vendor_id, p.product_id);
            ports += "\n    " + p.device + "  " + ids + "  " + p.manufacturer + " / " + p.description +
                     (core::is_prolific(p) ? "  <- Prolific" : "");
            if (device.empty() && core::is_prolific(p)) device = p.device;
        }
        if (ports != last_ports) {
            core::log_line("serial ports:%s", ports.empty() ? " none" : ports.c_str());
            if (device.empty()) core::log_line("no Prolific adapter found; checking every 2 s");
            last_ports = ports;
        }
        if (device.empty()) {
            if (wait_or_stop(2000)) break;
            continue;
        }
        core::log_line("opening scoreboard serial port %s\n", device.c_str());
        core::SerialPort port;
        std::string err;
        if (!port.open(device, 19200, &err)) {
            core::log_line("serial port %s failed: %s; retrying in 2 s\n", device.c_str(), err.c_str());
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
        // Whether the console is actually talking: an open port with nothing
        // on it looks the same as a working one from the outside.
        using clock = std::chrono::steady_clock;
        auto last_data = clock::now();
        long messages = 0, rejected = 0;
        bool quiet_logged = false;
        while (!stop_) {
            const long n = port.read(buf, sizeof buf, 250);
            if (n < 0) {
                core::log_line("serial port %s disconnected after %ld messages; retrying in 2 s", device.c_str(),
                               messages);
                break;
            }
            if (n == 0) {
                if (!quiet_logged && clock::now() - last_data > std::chrono::seconds(10)) {
                    core::log_line("no data from the console on %s for 10 s (is it on, and in basketball mode?)",
                                   device.c_str());
                    quiet_logged = true;
                }
                continue;
            }
            last_data = clock::now();
            if (quiet_logged) {
                core::log_line("console data resumed on %s", device.c_str());
                quiet_logged = false;
            }
            for (long i = 0; i < n; ++i) {
                if (!frames.feed(buf[i])) continue;
                if (auto msg = core::parse_rtd(frames.message())) {
                    if (messages++ == 0)
                        core::log_line("receiving console data on %s (first message: %zu bytes at buffer %d)",
                                       device.c_str(), msg->text.size(), msg->start);
                    core::apply_basketball(*msg, state);
                    push(SerialUpdate{state});
                } else if (rejected++ == 0) {
                    core::log_line("console sent a message that doesn't parse (%zu bytes); wrong console mode?",
                                   frames.message().size());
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
            if (!stop_) core::log_line("UDP socket error in receive loop\n");
            return;
        }
        if (n > 0) push(UdpPacket{std::string(buf, static_cast<std::size_t>(n)), from});
    }
}

}  // namespace es::app
