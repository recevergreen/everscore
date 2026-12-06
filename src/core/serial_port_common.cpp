#include <algorithm>
#include <cctype>

#include "core/serial_port.hpp"

namespace es::core {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

}  // namespace

bool is_prolific(const SerialPortInfo& port) {
    if (port.vendor_id == kProlificVendorId) return true;
    const std::string desc = lower(port.description);
    const std::string manf = lower(port.manufacturer);
    return desc.find("pl2303") != std::string::npos ||
           desc.find("prolific") != std::string::npos ||
           manf.find("prolific") != std::string::npos;
}

std::string find_prolific_port() {
    for (const SerialPortInfo& p : list_serial_ports())
        if (is_prolific(p)) return p.device;
    return {};
}

}  // namespace es::core
