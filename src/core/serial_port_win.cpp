// Win32 serial I/O and SetupAPI port enumeration.

#include "core/serial_port.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <devguid.h>
#include <setupapi.h>

#include <cstdlib>
#include <cstring>

namespace es::core {

namespace {

std::string narrow(const wchar_t* w) {
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string device_property(HDEVINFO set, SP_DEVINFO_DATA* dev, DWORD prop) {
    wchar_t buf[512] = {};
    if (!SetupDiGetDeviceRegistryPropertyW(set, dev, prop, nullptr,
                                           reinterpret_cast<BYTE*>(buf), sizeof buf - sizeof(wchar_t),
                                           nullptr))
        return {};
    return narrow(buf);
}

// Parses "USB\VID_067B&PID_2303\..." from the hardware ID.
void parse_ids(const std::string& hwid, SerialPortInfo& info) {
    auto hex_after = [&](const char* tag) -> std::uint16_t {
        const std::size_t p = hwid.find(tag);
        if (p == std::string::npos) return 0;
        return static_cast<std::uint16_t>(std::strtoul(hwid.c_str() + p + std::strlen(tag), nullptr, 16));
    };
    info.vendor_id = hex_after("VID_");
    info.product_id = hex_after("PID_");
}

}  // namespace

std::vector<SerialPortInfo> list_serial_ports() {
    std::vector<SerialPortInfo> out;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return out;

    SP_DEVINFO_DATA dev{};
    dev.cbSize = sizeof dev;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
        HKEY key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        wchar_t port[64] = {};
        DWORD size = sizeof port - sizeof(wchar_t);
        DWORD type = 0;
        const LONG rc = RegQueryValueExW(key, L"PortName", nullptr, &type,
                                         reinterpret_cast<BYTE*>(port), &size);
        RegCloseKey(key);
        if (rc != ERROR_SUCCESS || type != REG_SZ) continue;
        const std::string name = narrow(port);
        if (name.rfind("COM", 0) != 0) continue;  // skip LPT

        SerialPortInfo info;
        info.device = name;
        info.description = device_property(set, &dev, SPDRP_FRIENDLYNAME);
        if (info.description.empty()) info.description = device_property(set, &dev, SPDRP_DEVICEDESC);
        info.manufacturer = device_property(set, &dev, SPDRP_MFG);
        parse_ids(device_property(set, &dev, SPDRP_HARDWAREID), info);
        out.push_back(std::move(info));
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

SerialPort::~SerialPort() { close(); }

bool SerialPort::is_open() const { return handle_ != nullptr; }

bool SerialPort::open(const std::string& device, int baud, std::string* error) {
    close();
    auto fail = [&](const char* what) {
        if (error) *error = std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")";
        close();
        return false;
    };

    // \\.\ prefix is required for COM10 and above.
    const std::string path = "\\\\.\\" + device;
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return fail("CreateFile");
    handle_ = h;

    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    if (!GetCommState(h, &dcb)) return fail("GetCommState");
    dcb.BaudRate = static_cast<DWORD>(baud);
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!SetCommState(h, &dcb)) return fail("SetCommState");
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return true;
}

void SerialPort::close() {
    if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
}

long SerialPort::read(std::uint8_t* buf, std::size_t cap, int timeout_ms) {
    if (!handle_) return -1;
    HANDLE h = static_cast<HANDLE>(handle_);
    // Return as soon as any byte arrives, or after timeout_ms with none:
    // MAXDWORD interval + MAXDWORD multiplier + constant is the documented
    // combination for that.
    COMMTIMEOUTS t{};
    t.ReadIntervalTimeout = MAXDWORD;
    t.ReadTotalTimeoutMultiplier = MAXDWORD;
    t.ReadTotalTimeoutConstant = static_cast<DWORD>(timeout_ms > 0 ? timeout_ms : 1);
    if (!SetCommTimeouts(h, &t)) return -1;
    DWORD got = 0;
    if (!ReadFile(h, buf, static_cast<DWORD>(cap), &got, nullptr)) return -1;
    return static_cast<long>(got);
}

}  // namespace es::core
