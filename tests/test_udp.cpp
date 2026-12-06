// Loopback send/receive through the real socket code.

#include <string>

#include "core/udp_socket.hpp"
#include "test_support.hpp"

using namespace es::core;

int main() {
    section("udp loopback");
    UdpSocket rx;
    std::string err;
    // An unusual port so a running everscore on 54545 does not interfere.
    const std::uint16_t port = 54999;
    check(rx.bind(port, &err), "bind: " + err);

    UdpSocket tx;
    // Like the Python app, only SO_REUSEADDR is set, which on BSD/macOS does
    // not let two sockets share 0.0.0.0:port -- so the sender gets its own.
    check(tx.bind(port + 1, &err), "bind sender: " + err);

    char buf[2048];
    std::string from;
    check(rx.receive(buf, sizeof buf, &from, 10) == 0, "timeout with nothing queued");

    const std::string payload = R"({"home_score": 12})";
    check(tx.send_to("127.0.0.1", port, payload), "send");

    const long n = rx.receive(buf, sizeof buf, &from, 1000);
    check(n == static_cast<long>(payload.size()), "received whole datagram");
    check(std::string(buf, n > 0 ? static_cast<std::size_t>(n) : 0) == payload, "payload intact");
    check(from == "127.0.0.1", "sender address: " + from);

    check(!tx.send_to("not an ip", port, payload), "rejects bad host");

    const std::string ip = local_ipv4_address();
    check(!ip.empty() && ip.find('.') != std::string::npos, "local address: " + ip);

    section("multicast loopback");
    std::string why;
    check(rx.join_group(kEverscoreGroup, "", &why), "join group: " + why);
    check(rx.join_group(kEverscoreGroup, "", &why), "joining again is a no-op");
    check(tx.set_multicast_sending("", 1, &why), "multicast send options: " + why);
    const std::string mpayload = R"({"via": "multicast"})";
    if (!tx.send_to(kEverscoreGroup, port, mpayload)) {
        // macOS's Local Network privacy refuses multicast to processes it has
        // not allowed (EHOSTUNREACH); nothing to verify then.
        std::printf("  skip  multicast send refused here (Local Network permission?)\n");
    } else {
        long got = 0;
        std::string payload_in;
        for (int i = 0; i < 10 && got >= 0; ++i) {
            got = rx.receive(buf, sizeof buf, &from, 200);
            if (got > 0) {
                payload_in.assign(buf, static_cast<std::size_t>(got));
                if (payload_in == mpayload) break;
            }
        }
        check(payload_in == mpayload, "multicast datagram looped back");
    }

    rx.close();
    check(rx.receive(buf, sizeof buf, &from, 0) == -1, "closed socket reports -1");
    return finish("udp");
}
