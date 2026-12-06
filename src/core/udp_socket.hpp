#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace es::core {

// One IPv4 UDP socket for both directions, as the Python app used: bound to
// 0.0.0.0:<port> with SO_REUSEADDR and SO_BROADCAST, sending to a broadcast
// or unicast destination on the same port.
class UdpSocket {
public:
    UdpSocket();
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    bool bind(std::uint16_t port, std::string* error = nullptr);
    void close();
    bool is_open() const;

    // `host` is a dotted IPv4 address or "255.255.255.255" for broadcast.
    bool send_to(const std::string& host, std::uint16_t port, const std::string& payload);

    // Waits up to `timeout_ms`. Returns the datagram size (0 on timeout) or
    // -1 once the socket is closed or broken. `from_ip` is dotted IPv4.
    long receive(char* buf, std::size_t cap, std::string* from_ip, int timeout_ms);

private:
#ifdef _WIN32
    std::uintptr_t sock_;
#else
    int sock_;
#endif
};

// The address other machines would reach this one on: the source address the
// OS picks for a route off the local machine, or 127.0.0.1 with no network.
// Nothing is sent.
std::string local_ipv4_address();

}  // namespace es::core
