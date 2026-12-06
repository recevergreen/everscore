// termios serial I/O for macOS and Linux, plus port enumeration (IOKit on
// macOS, sysfs on Linux).

#include "core/serial_port.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>
#include <IOKit/usb/USBSpec.h>
#else
#include <dirent.h>
#include <fstream>
#endif

namespace es::core {

// ---------------------------------------------------------------------------
// Enumeration
// ---------------------------------------------------------------------------

#ifdef __APPLE__

namespace {

std::string cf_string(CFTypeRef ref) {
    if (!ref || CFGetTypeID(ref) != CFStringGetTypeID()) return {};
    auto s = static_cast<CFStringRef>(ref);
    if (const char* fast = CFStringGetCStringPtr(s, kCFStringEncodingUTF8)) return fast;
    char buf[512];
    if (CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8)) return buf;
    return {};
}

int cf_int(CFTypeRef ref) {
    int v = 0;
    if (ref && CFGetTypeID(ref) == CFNumberGetTypeID())
        CFNumberGetValue(static_cast<CFNumberRef>(ref), kCFNumberIntType, &v);
    return v;
}

// Searches the service and its ancestors (the USB device sits a few levels
// above the serial nub) for a property.
CFTypeRef search_parents(io_registry_entry_t service, CFStringRef key) {
    return IORegistryEntrySearchCFProperty(
        service, kIOServicePlane, key, kCFAllocatorDefault,
        kIORegistryIterateRecursively | kIORegistryIterateParents);
}

}  // namespace

std::vector<SerialPortInfo> list_serial_ports() {
    std::vector<SerialPortInfo> out;
    CFMutableDictionaryRef match = IOServiceMatching(kIOSerialBSDServiceValue);
    if (!match) return out;
    CFDictionarySetValue(match, CFSTR(kIOSerialBSDTypeKey), CFSTR(kIOSerialBSDAllTypes));

    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, match, &it) != KERN_SUCCESS)
        return out;

    while (io_object_t svc = IOIteratorNext(it)) {
        SerialPortInfo info;
        if (CFTypeRef dev = IORegistryEntryCreateCFProperty(
                svc, CFSTR(kIOCalloutDeviceKey), kCFAllocatorDefault, 0)) {
            info.device = cf_string(dev);
            CFRelease(dev);
        }
        const struct { CFStringRef key; std::string* dst; } strings[] = {
            {CFSTR(kUSBProductString), &info.description},
            {CFSTR(kUSBVendorString), &info.manufacturer},
        };
        for (const auto& s : strings) {
            if (CFTypeRef v = search_parents(svc, s.key)) {
                *s.dst = cf_string(v);
                CFRelease(v);
            }
        }
        if (CFTypeRef v = search_parents(svc, CFSTR(kUSBVendorID))) {
            info.vendor_id = static_cast<std::uint16_t>(cf_int(v));
            CFRelease(v);
        }
        if (CFTypeRef v = search_parents(svc, CFSTR(kUSBProductID))) {
            info.product_id = static_cast<std::uint16_t>(cf_int(v));
            CFRelease(v);
        }
        IOObjectRelease(svc);
        if (!info.device.empty()) out.push_back(std::move(info));
    }
    IOObjectRelease(it);
    return out;
}

#else  // Linux

namespace {

std::string read_line(const std::string& path) {
    std::ifstream f(path);
    std::string s;
    std::getline(f, s);
    return s;
}

}  // namespace

std::vector<SerialPortInfo> list_serial_ports() {
    std::vector<SerialPortInfo> out;
    DIR* d = opendir("/sys/class/tty");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name.rfind("ttyUSB", 0) != 0 && name.rfind("ttyACM", 0) != 0) continue;
        SerialPortInfo info;
        info.device = "/dev/" + name;
        // device -> the USB interface; its parent is the USB device.
        const std::string usb = "/sys/class/tty/" + name + "/device/../";
        info.description = read_line(usb + "product");
        info.manufacturer = read_line(usb + "manufacturer");
        info.vendor_id = static_cast<std::uint16_t>(
            std::strtoul(read_line(usb + "idVendor").c_str(), nullptr, 16));
        info.product_id = static_cast<std::uint16_t>(
            std::strtoul(read_line(usb + "idProduct").c_str(), nullptr, 16));
        out.push_back(std::move(info));
    }
    closedir(d);
    return out;
}

#endif

// ---------------------------------------------------------------------------
// I/O
// ---------------------------------------------------------------------------

namespace {

bool baud_constant(int baud, speed_t* out) {
    switch (baud) {
        case 9600: *out = B9600; return true;
        case 19200: *out = B19200; return true;
        case 38400: *out = B38400; return true;
        case 57600: *out = B57600; return true;
        case 115200: *out = B115200; return true;
        default: return false;
    }
}

}  // namespace

SerialPort::~SerialPort() { close(); }

bool SerialPort::is_open() const { return fd_ >= 0; }

bool SerialPort::open(const std::string& device, int baud, std::string* error) {
    close();
    auto fail = [&](const char* what) {
        if (error) *error = std::string(what) + ": " + std::strerror(errno);
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
        return false;
    };

    speed_t speed;
    if (!baud_constant(baud, &speed)) {
        errno = EINVAL;
        return fail("unsupported baud rate");
    }

    // O_NONBLOCK so open() does not wait for carrier detect; reads go
    // through poll() anyway.
    fd_ = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) return fail("open");

    termios tio{};
    if (tcgetattr(fd_, &tio) != 0) return fail("tcgetattr");
    cfmakeraw(&tio);
    tio.c_cflag &= ~static_cast<tcflag_t>(PARENB | CSTOPB | CSIZE | CRTSCTS);
    tio.c_cflag |= CS8 | CLOCAL | CREAD;
    tio.c_iflag &= ~static_cast<tcflag_t>(IXON | IXOFF | IXANY);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    cfsetispeed(&tio, speed);
    cfsetospeed(&tio, speed);
    if (tcsetattr(fd_, TCSANOW, &tio) != 0) return fail("tcsetattr");
    tcflush(fd_, TCIOFLUSH);
    return true;
}

void SerialPort::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

long SerialPort::read(std::uint8_t* buf, std::size_t cap, int timeout_ms) {
    if (fd_ < 0) return -1;
    pollfd p{fd_, POLLIN, 0};
    const int r = ::poll(&p, 1, timeout_ms);
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (r == 0) return 0;
    if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
    const ssize_t n = ::read(fd_, buf, cap);
    if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
    // Readable but zero bytes means the device went away.
    if (n == 0) return -1;
    return static_cast<long>(n);
}

}  // namespace es::core
