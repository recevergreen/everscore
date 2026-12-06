#include "core/udp_socket.hpp"

#include <cerrno>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace es::core {

namespace {

#ifdef _WIN32
constexpr std::uintptr_t kInvalid = static_cast<std::uintptr_t>(INVALID_SOCKET);

struct WinsockInit {
    WinsockInit() {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
    }
    ~WinsockInit() { WSACleanup(); }
};
void ensure_winsock() { static WinsockInit init; }
std::string last_error() { return "error " + std::to_string(WSAGetLastError()); }
void close_socket(std::uintptr_t s) { closesocket(static_cast<SOCKET>(s)); }
#else
constexpr int kInvalid = -1;
void ensure_winsock() {}
std::string last_error() { return std::strerror(errno); }
void close_socket(int s) { ::close(s); }
#endif

bool make_addr(const std::string& host, std::uint16_t port, sockaddr_in* out) {
    std::memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_port = htons(port);
    return inet_pton(AF_INET, host.c_str(), &out->sin_addr) == 1;
}

}  // namespace

UdpSocket::UdpSocket() : sock_(kInvalid) {}
UdpSocket::~UdpSocket() { close(); }

bool UdpSocket::is_open() const { return sock_ != kInvalid; }

bool UdpSocket::bind(std::uint16_t port, std::string* error) {
    close();
    ensure_winsock();
    auto fail = [&](const char* what) {
        if (error) *error = std::string(what) + ": " + last_error();
        close();
        return false;
    };

#ifdef _WIN32
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return fail("socket");
    sock_ = static_cast<std::uintptr_t>(s);
    const BOOL yes = TRUE;
    const char* opt = reinterpret_cast<const char*>(&yes);
    const int optlen = sizeof yes;
#else
    sock_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_ < 0) return fail("socket");
    fcntl(sock_, F_SETFD, FD_CLOEXEC);
    const int yes = 1;
    const int* opt = &yes;
    const socklen_t optlen = sizeof yes;
#endif
    if (setsockopt(sock_, SOL_SOCKET, SO_REUSEADDR, opt, optlen) != 0) return fail("SO_REUSEADDR");
    if (setsockopt(sock_, SOL_SOCKET, SO_BROADCAST, opt, optlen) != 0) return fail("SO_BROADCAST");

    sockaddr_in addr;
    make_addr("0.0.0.0", port, &addr);
    if (::bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) return fail("bind");
    return true;
}

void UdpSocket::close() {
    if (sock_ != kInvalid) close_socket(sock_);
    sock_ = kInvalid;
    joined_group_.clear();
    joined_iface_.clear();
}

bool UdpSocket::send_to(const std::string& host, std::uint16_t port, const std::string& payload) {
    if (sock_ == kInvalid) return false;
    sockaddr_in addr;
    if (!make_addr(host, port, &addr)) return false;
    const auto n = ::sendto(sock_, payload.data(), static_cast<int>(payload.size()), 0,
                            reinterpret_cast<sockaddr*>(&addr), sizeof addr);
    return n == static_cast<decltype(n)>(payload.size());
}

bool UdpSocket::join_group(const std::string& group, const std::string& interface_ip, std::string* error) {
    if (sock_ == kInvalid) return false;
    if (group == joined_group_ && interface_ip == joined_iface_) return true;
    // Leave the old membership first (different interface after a move).
    if (!joined_group_.empty()) {
        ip_mreq old{};
        inet_pton(AF_INET, joined_group_.c_str(), &old.imr_multiaddr);
        if (joined_iface_.empty() || inet_pton(AF_INET, joined_iface_.c_str(), &old.imr_interface) != 1)
            old.imr_interface.s_addr = htonl(INADDR_ANY);
        setsockopt(sock_, IPPROTO_IP, IP_DROP_MEMBERSHIP, reinterpret_cast<const char*>(&old), sizeof old);
        joined_group_.clear();
        joined_iface_.clear();
    }
    ip_mreq m{};
    if (inet_pton(AF_INET, group.c_str(), &m.imr_multiaddr) != 1) {
        if (error) *error = "bad group address";
        return false;
    }
    if (interface_ip.empty() || inet_pton(AF_INET, interface_ip.c_str(), &m.imr_interface) != 1)
        m.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(sock_, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&m), sizeof m) != 0) {
        if (error) *error = "IP_ADD_MEMBERSHIP: " + last_error();
        return false;
    }
    joined_group_ = group;
    joined_iface_ = interface_ip;
    return true;
}

bool UdpSocket::set_multicast_sending(const std::string& interface_ip, int ttl, std::string* error) {
    if (sock_ == kInvalid) return false;
#ifdef _WIN32
    const DWORD t = static_cast<DWORD>(ttl);
    const DWORD loop = 1;
#else
    const unsigned char t = static_cast<unsigned char>(ttl);
    const unsigned char loop = 1;
#endif
    if (setsockopt(sock_, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&t), sizeof t) != 0 ||
        setsockopt(sock_, IPPROTO_IP, IP_MULTICAST_LOOP, reinterpret_cast<const char*>(&loop), sizeof loop) != 0) {
        if (error) *error = "multicast options: " + last_error();
        return false;
    }
    in_addr iface{};
    if (interface_ip.empty() || inet_pton(AF_INET, interface_ip.c_str(), &iface) != 1) iface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(sock_, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&iface), sizeof iface) != 0) {
        if (error) *error = "IP_MULTICAST_IF: " + last_error();
        return false;
    }
    return true;
}

long UdpSocket::receive(char* buf, std::size_t cap, std::string* from_ip, int timeout_ms) {
    if (sock_ == kInvalid) return -1;
#ifdef _WIN32
    WSAPOLLFD p{static_cast<SOCKET>(sock_), POLLRDNORM, 0};
    const int r = WSAPoll(&p, 1, timeout_ms);
#else
    pollfd p{sock_, POLLIN, 0};
    const int r = ::poll(&p, 1, timeout_ms);
    if (r < 0 && errno == EINTR) return 0;
#endif
    if (r < 0) return -1;
    if (r == 0) return 0;

    sockaddr_in from{};
    socklen_t len = sizeof from;
    const auto n = ::recvfrom(sock_, buf, static_cast<int>(cap), 0,
                              reinterpret_cast<sockaddr*>(&from), &len);
    if (n < 0) {
#ifdef _WIN32
        // A previous send to an unreachable port surfaces here; not fatal.
        const int e = WSAGetLastError();
        if (e == WSAECONNRESET || e == WSAEMSGSIZE) return 0;
#else
        if (errno == EINTR || errno == EAGAIN) return 0;
#endif
        return -1;
    }
    if (from_ip) {
        char text[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &from.sin_addr, text, sizeof text);
        *from_ip = text;
    }
    return static_cast<long>(n);
}

std::string host_name() {
    ensure_winsock();
    char buf[256] = {};
    if (gethostname(buf, sizeof buf - 1) != 0) return {};
    std::string s = buf;
    if (const auto dot = s.find('.'); dot != std::string::npos) s.resize(dot);
    return s;
}

std::string local_ipv4_address() {
    ensure_winsock();
#ifdef _WIN32
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return "127.0.0.1";
#else
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return "127.0.0.1";
#endif
    // connect() on UDP only selects a route; no packet leaves the machine.
    sockaddr_in dst;
    make_addr("10.255.255.255", 1, &dst);
    std::string out = "127.0.0.1";
    if (::connect(s, reinterpret_cast<sockaddr*>(&dst), sizeof dst) == 0) {
        sockaddr_in self{};
        socklen_t len = sizeof self;
        if (getsockname(s, reinterpret_cast<sockaddr*>(&self), &len) == 0) {
            char text[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &self.sin_addr, text, sizeof text)) out = text;
        }
    }
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
    return out;
}

}  // namespace es::core
