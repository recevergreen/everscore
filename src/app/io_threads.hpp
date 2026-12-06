#pragma once

#include <SDL3/SDL.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "core/daktronics.hpp"
#include "core/udp_socket.hpp"

namespace es::app {

struct SerialUpdate {
    core::BasketballState state;
};
struct UdpPacket {
    std::string payload;
    std::string from_ip;
};
using IoEvent = std::variant<SerialUpdate, UdpPacket>;

// The two always-on readers. The serial thread looks for the Prolific adapter
// every 2 s, reads the console while it is there, and goes back to looking
// when it disappears. The UDP thread reads the shared socket. Both queue what
// they get and wake the SDL event loop; nothing here touches app state.
class IoThreads {
public:
    // `udp` must outlive this object. `wake_event` is an SDL event type
    // pushed whenever events are queued.
    IoThreads(core::UdpSocket* udp, Uint32 wake_event);
    ~IoThreads();

    std::vector<IoEvent> drain();

    // The serial port currently open, or empty.
    std::string serial_device() const;

private:
    void push(IoEvent e);
    void serial_loop();
    void udp_loop();
    bool wait_or_stop(int ms);

    core::UdpSocket* udp_;
    Uint32 wake_event_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable stop_cv_;
    std::vector<IoEvent> queue_;
    bool wake_pending_ = false;
    std::string serial_device_;
    std::thread serial_;
    std::thread udp_thread_;
};

}  // namespace es::app
