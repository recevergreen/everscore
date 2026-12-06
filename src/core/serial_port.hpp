#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace es::core {

// What everscore needs from a serial port and nothing more: list ports, find
// the Prolific PL2303 USB adapter the scoreboard console hangs off, open it
// 8N1 at a given baud, and read with a timeout so the reader thread can
// notice shutdown.
//
// macOS/Linux: termios + poll; ports from IOKit / sysfs.
// Windows: Win32 COM handles; ports from SetupAPI.

struct SerialPortInfo {
    std::string device;        // "/dev/cu.usbserial-1410", "COM3"
    std::string description;   // USB product string / Windows friendly name
    std::string manufacturer;  // USB vendor string / Windows driver vendor
    std::uint16_t vendor_id = 0;
    std::uint16_t product_id = 0;
};

std::vector<SerialPortInfo> list_serial_ports();

// Prolific's USB vendor ID. Matched in addition to the name checks the
// original app used, because the vendor string varies by driver.
constexpr std::uint16_t kProlificVendorId = 0x067B;

bool is_prolific(const SerialPortInfo& port);

// First Prolific adapter, or empty.
std::string find_prolific_port();

class SerialPort {
public:
    SerialPort() = default;
    ~SerialPort();
    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    // 8 data bits, no parity, 1 stop bit, no flow control.
    bool open(const std::string& device, int baud, std::string* error = nullptr);
    void close();
    bool is_open() const;

    // Waits up to `timeout_ms` for data and reads what is available, up to
    // `cap` bytes. Returns the byte count (0 on timeout) or -1 when the port
    // has failed -- typically the adapter was unplugged.
    long read(std::uint8_t* buf, std::size_t cap, int timeout_ms);

private:
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

}  // namespace es::core
