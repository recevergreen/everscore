// everscore_probe -- check a scoreboard console connection without the app.
//
//   everscore_probe                      list serial ports (Prolific marked *)
//   everscore_probe auto                 open the first Prolific adapter
//   everscore_probe /dev/cu.X            open a specific port
//   everscore_probe auto --record f.bin  also save the raw bytes to f.bin
//   everscore_probe --replay f.bin       parse a recording instead of a port
//
// Prints the parsed basketball state as the same JSON everscore would send,
// once per change.

#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "core/daktronics.hpp"
#include "core/game_packet.hpp"
#include "core/serial_port.hpp"

using namespace es::core;

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

struct Consumer {
    FrameAssembler frames;
    BasketballState state;
    std::string last_printed;
    long messages = 0;
    long rejected = 0;

    void feed(const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            if (!frames.feed(p[i])) continue;
            ++messages;
            auto msg = parse_rtd(frames.message());
            if (!msg) {
                ++rejected;
                continue;
            }
            apply_basketball(*msg, state);
            std::string j = serial_state_json(state).dump();
            if (j != last_printed) {
                std::printf("%s\n", j.c_str());
                std::fflush(stdout);
                last_printed = std::move(j);
            }
        }
    }
};

int list_ports() {
    const auto ports = list_serial_ports();
    if (ports.empty()) std::printf("no serial ports\n");
    for (const auto& p : ports)
        std::printf("%c %-36s %04x:%04x  %s / %s\n", is_prolific(p) ? '*' : ' ', p.device.c_str(),
                    p.vendor_id, p.product_id, p.manufacturer.c_str(), p.description.c_str());
    return 0;
}

int replay(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Consumer c;
    c.feed(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    std::fprintf(stderr, "%ld messages, %ld rejected\n", c.messages, c.rejected);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return list_ports();
    if (std::strcmp(argv[1], "--replay") == 0) {
        if (argc < 3) return 2;
        return replay(argv[2]);
    }

    std::string device = argv[1];
    if (device == "auto") {
        device = find_prolific_port();
        if (device.empty()) {
            std::fprintf(stderr, "no Prolific adapter found\n");
            return 1;
        }
    }
    std::ofstream record;
    if (argc >= 4 && std::strcmp(argv[2], "--record") == 0) {
        record.open(argv[3], std::ios::binary);
        if (!record) {
            std::fprintf(stderr, "cannot write %s\n", argv[3]);
            return 1;
        }
    }

    SerialPort port;
    std::string err;
    if (!port.open(device, 19200, &err)) {
        std::fprintf(stderr, "%s: %s\n", device.c_str(), err.c_str());
        return 1;
    }
    std::fprintf(stderr, "reading %s at 19200 8N1 (Ctrl-C to stop)\n", device.c_str());
    std::signal(SIGINT, on_signal);

    Consumer c;
    std::uint8_t buf[512];
    while (!g_stop) {
        const long n = port.read(buf, sizeof buf, 250);
        if (n < 0) {
            std::fprintf(stderr, "port closed or unplugged\n");
            break;
        }
        if (n == 0) continue;
        if (record) record.write(reinterpret_cast<const char*>(buf), n);
        c.feed(buf, static_cast<std::size_t>(n));
    }
    std::fprintf(stderr, "%ld messages, %ld rejected\n", c.messages, c.rejected);
    return 0;
}
