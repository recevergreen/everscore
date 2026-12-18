// everscore_probe -- check a scoreboard console connection without the app.
//
//   everscore_probe                          list serial ports (Prolific marked *)
//   everscore_probe auto [options]           read the first Prolific adapter
//   everscore_probe /dev/cu.X [options]      read a specific port (COM3 on Windows)
//   everscore_probe --replay game.esr [--clock]
//
// Options:
//   --record game.esr   also save what arrives, with timestamps, for replay
//   --clock             instead of state changes, print every clock change with
//                       the time since the previous one, and a summary at the
//                       end (Ctrl-C) -- how evenly the console sends the clock
//
// Without --clock it prints the parsed basketball state, as the JSON everscore
// would send, once per change.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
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

// Recording format: "ESRC1\n", then for each chunk read from the port:
// u64 microseconds since the start, u32 length, the bytes (little-endian).
constexpr char kMagic[] = "ESRC1\n";

void put_u64(std::ofstream& out, std::uint64_t v) {
    unsigned char b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<unsigned char>(v >> (8 * i));
    out.write(reinterpret_cast<const char*>(b), 8);
}
void put_u32(std::ofstream& out, std::uint32_t v) {
    unsigned char b[4];
    for (int i = 0; i < 4; ++i) b[i] = static_cast<unsigned char>(v >> (8 * i));
    out.write(reinterpret_cast<const char*>(b), 4);
}

struct Stats {
    std::vector<double> tenth_gaps;   // between clock changes under a minute (ms)
    std::vector<double> second_gaps;  // between clock changes at a minute or more (ms)
    long skipped_tenths = 0;
    long clock_changes = 0;
};

void summarize(const char* label, const std::vector<double>& g) {
    if (g.empty()) return;
    double sum = 0, sq = 0, lo = g[0], hi = g[0];
    for (double v : g) {
        sum += v;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    const double mean = sum / static_cast<double>(g.size());
    for (double v : g) sq += (v - mean) * (v - mean);
    std::printf("  %-22s %5zu changes  mean %6.1f ms  stdev %6.1f ms  min %5.0f  max %5.0f\n", label, g.size(), mean,
                std::sqrt(sq / static_cast<double>(g.size())), lo, hi);
}

struct Consumer {
    bool clock_mode = false;
    FrameAssembler frames;
    BasketballState state;
    std::string last_printed;
    long messages = 0, rejected = 0, bytes = 0;
    double first_t = -1, last_t = 0;
    // Clock tracking.
    std::string last_clock;
    double last_clock_t = -1;
    Stats stats;

    void feed(const std::uint8_t* p, std::size_t n, double t) {
        bytes += static_cast<long>(n);
        if (first_t < 0) first_t = t;
        last_t = t;
        for (std::size_t i = 0; i < n; ++i) {
            if (!frames.feed(p[i])) continue;
            ++messages;
            auto msg = parse_rtd(frames.message());
            if (!msg) {
                ++rejected;
                continue;
            }
            apply_basketball(*msg, state);
            if (clock_mode) {
                on_clock(t, msg->text.size());
                continue;
            }
            std::string j = serial_state_json(state).dump();
            if (j != last_printed) {
                std::printf("%s\n", j.c_str());
                std::fflush(stdout);
                last_printed = std::move(j);
            }
        }
    }

    void on_clock(double t, std::size_t msg_size) {
        if (state.clock == last_clock) return;
        const double gap = last_clock_t < 0 ? 0 : (t - last_clock_t) * 1000.0;
        std::printf("%9.3f s  %+7.0f ms  clock %-6s (msg %ld, %zu bytes)\n", t - first_t, gap, state.clock.c_str(),
                    messages, msg_size);
        std::fflush(stdout);
        if (last_clock_t >= 0) {
            ++stats.clock_changes;
            const bool tenths = state.clock.find('.') != std::string::npos;
            (tenths ? stats.tenth_gaps : stats.second_gaps).push_back(gap);
            if (tenths && last_clock.find('.') != std::string::npos) {
                const int step = std::abs(parse_clock_tenths(last_clock) - parse_clock_tenths(state.clock));
                if (step > 1) stats.skipped_tenths += step - 1;
            }
        }
        last_clock = state.clock;
        last_clock_t = t;
    }

    void report() const {
        const double secs = last_t - first_t;
        std::fprintf(stderr, "%ld messages, %ld rejected, %ld bytes", messages, rejected, bytes);
        if (secs > 0)
            std::fprintf(stderr, " over %.1f s (%.1f messages/s, %.0f bytes/s)", secs,
                         static_cast<double>(messages) / secs, static_cast<double>(bytes) / secs);
        std::fprintf(stderr, "\n");
        if (!clock_mode) return;
        std::printf("\nclock summary\n");
        summarize("seconds (1:00 and up)", stats.second_gaps);
        summarize("tenths (under 1:00)", stats.tenth_gaps);
        std::printf("  tenths skipped: %ld\n", stats.skipped_tenths);
        if (stats.clock_changes == 0) std::printf("  (no clock changes seen -- was the clock running?)\n");
    }
};

int list_ports() {
    const auto ports = list_serial_ports();
    if (ports.empty()) std::printf("no serial ports\n");
    for (const auto& p : ports)
        std::printf("%c %-36s %04x:%04x  %s / %s\n", is_prolific(p) ? '*' : ' ', p.device.c_str(), p.vendor_id,
                    p.product_id, p.manufacturer.c_str(), p.description.c_str());
    return 0;
}

int replay(const char* path, bool clock_mode) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Consumer c;
    c.clock_mode = clock_mode;
    const std::size_t magic = sizeof kMagic - 1;
    if (data.size() >= magic && std::memcmp(data.data(), kMagic, magic) == 0) {
        std::size_t i = magic;
        while (i + 12 <= data.size()) {
            std::uint64_t us = 0;
            std::uint32_t len = 0;
            for (int k = 0; k < 8; ++k) us |= static_cast<std::uint64_t>(static_cast<unsigned char>(data[i + k])) << (8 * k);
            for (int k = 0; k < 4; ++k) len |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[i + 8 + k])) << (8 * k);
            i += 12;
            if (i + len > data.size()) break;
            c.feed(reinterpret_cast<const std::uint8_t*>(data.data() + i), len, static_cast<double>(us) / 1e6);
            i += len;
        }
    } else {
        // An untimed raw capture: everything at t = 0.
        if (clock_mode) std::fprintf(stderr, "(raw recording without timestamps: clock gaps will read 0)\n");
        c.feed(reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), 0);
    }
    c.report();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return list_ports();

    bool clock_mode = false;
    const char* record_path = nullptr;
    const char* replay_path = nullptr;
    std::string device;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--clock") clock_mode = true;
        else if (a == "--record" && i + 1 < argc) record_path = argv[++i];
        else if (a == "--replay" && i + 1 < argc) replay_path = argv[++i];
        else device = a;
    }
    if (replay_path) return replay(replay_path, clock_mode);

    if (device == "auto") {
        device = find_prolific_port();
        if (device.empty()) {
            std::fprintf(stderr, "no Prolific adapter found\n");
            return 1;
        }
    }
    std::ofstream record;
    if (record_path) {
        record.open(record_path, std::ios::binary);
        if (!record) {
            std::fprintf(stderr, "cannot write %s\n", record_path);
            return 1;
        }
        record.write(kMagic, sizeof kMagic - 1);
    }

    SerialPort port;
    std::string err;
    if (!port.open(device, 19200, &err)) {
        std::fprintf(stderr, "%s: %s\n", device.c_str(), err.c_str());
        return 1;
    }
    std::fprintf(stderr, "reading %s at 19200 8N1%s%s (Ctrl-C to stop)\n", device.c_str(),
                 record_path ? ", recording to " : "", record_path ? record_path : "");
    std::signal(SIGINT, on_signal);

    Consumer c;
    c.clock_mode = clock_mode;
    const auto start = std::chrono::steady_clock::now();
    std::uint8_t buf[512];
    while (!g_stop) {
        const long n = port.read(buf, sizeof buf, 250);
        if (n < 0) {
            std::fprintf(stderr, "port closed or unplugged\n");
            break;
        }
        if (n == 0) continue;
        const double t =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (record) {
            put_u64(record, static_cast<std::uint64_t>(t * 1e6));
            put_u32(record, static_cast<std::uint32_t>(n));
            record.write(reinterpret_cast<const char*>(buf), n);
            record.flush();
        }
        c.feed(buf, static_cast<std::size_t>(n), t);
    }
    c.report();
    return 0;
}
