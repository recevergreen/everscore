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

    // Multicast, for reaching everscores on other subnets: broadcast stops
    // at the router, but a campus network that routes multicast carries a
    // group across. `interface_ip` picks the network card (the one with the
    // default route, from local_ipv4_address()); empty lets the OS choose.
    // Joining again with a new interface (the laptop moved networks) is fine.
    bool join_group(const std::string& group, const std::string& interface_ip, std::string* error = nullptr);
    // Outgoing multicast: interface and hop limit. Loopback stays on so two
    // everscores on one machine still hear each other.
    bool set_multicast_sending(const std::string& interface_ip, int ttl, std::string* error = nullptr);

    // Waits up to `timeout_ms`. Returns the datagram size (0 on timeout) or
    // -1 once the socket is closed or broken. `from_ip` is dotted IPv4.
    long receive(char* buf, std::size_t cap, std::string* from_ip, int timeout_ms);

private:
    std::string joined_group_, joined_iface_;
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

// This computer's name ("GYM-PC"), without any domain suffix; empty if
// unavailable.
std::string host_name();

// The multicast group everscore sends to and listens on, alongside the
// subnet broadcast. Organization-local scope (239.255/16).
inline constexpr const char* kEverscoreGroup = "239.255.54.54";

}  // namespace es::core
