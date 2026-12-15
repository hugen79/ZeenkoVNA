#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "winusb.h"
#include "log.h"
#include <QElapsedTimer>
#include <limits>
#include <windows.h>
#include <setupapi.h>

// MinGW's winusb.h is skipped by its WINAPI_FAMILY guard, so the few WinUSB entry points are
// declared here and resolved from winusb.dll at run time.
namespace {
using WUSB_IFACE = PVOID;
struct WUSB_DEV_DESC {
    UCHAR bLength, bDescriptorType;
    USHORT bcdUSB;
    UCHAR bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
    USHORT idVendor, idProduct, bcdDevice;
    UCHAR iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
};

using PFN_INIT = BOOL(WINAPI *)(HANDLE, WUSB_IFACE *);
using PFN_FREE = BOOL(WINAPI *)(WUSB_IFACE);
using PFN_IO = BOOL(WINAPI *)(WUSB_IFACE, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED);
using PFN_WAIT = BOOL(WINAPI *)(WUSB_IFACE, LPOVERLAPPED, PULONG, BOOL);
using PFN_SETPOLICY = BOOL(WINAPI *)(WUSB_IFACE, UCHAR, ULONG, ULONG, PVOID);
using PFN_DESC = BOOL(WINAPI *)(WUSB_IFACE, UCHAR, UCHAR, USHORT, PUCHAR, ULONG, PULONG);

struct Api {
    PFN_INIT init = nullptr;
    PFN_FREE release = nullptr;
    PFN_IO write = nullptr;
    PFN_IO read = nullptr;
    PFN_WAIT wait = nullptr;
    PFN_SETPOLICY setPolicy = nullptr;
    PFN_DESC desc = nullptr;
};

const Api &api()
{
    static const Api api = [] {
        Api a;
        const HMODULE dll = LoadLibraryW(L"winusb.dll");
        if (!dll) {
            logLine(LogLevel::Error, QStringLiteral("winusb.dll could not be loaded (error %1)").arg(GetLastError()));
            return a;
        }
        a.init = reinterpret_cast<PFN_INIT>(GetProcAddress(dll, "WinUsb_Initialize"));
        a.release = reinterpret_cast<PFN_FREE>(GetProcAddress(dll, "WinUsb_Free"));
        a.write = reinterpret_cast<PFN_IO>(GetProcAddress(dll, "WinUsb_WritePipe"));
        a.read = reinterpret_cast<PFN_IO>(GetProcAddress(dll, "WinUsb_ReadPipe"));
        a.wait = reinterpret_cast<PFN_WAIT>(GetProcAddress(dll, "WinUsb_GetOverlappedResult"));
        a.setPolicy = reinterpret_cast<PFN_SETPOLICY>(GetProcAddress(dll, "WinUsb_SetPipePolicy"));
        a.desc = reinterpret_cast<PFN_DESC>(GetProcAddress(dll, "WinUsb_GetDescriptor"));
        if (!a.init || !a.release || !a.write || !a.read || !a.wait || !a.setPolicy || !a.desc) {
            logLine(LogLevel::Error, QStringLiteral("winusb.dll is missing required functions."));
            FreeLibrary(dll);
            return Api{};
        }
        return a;
    }();
    return api;
}

const GUID kUsbDeviceGuid = {0xA5DCBF10, 0x6530, 0x11D2, {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};
const GUID kWinusbGuid = {0xDEE824EF, 0x729B, 0x4A0E, {0x9C, 0x14, 0xB7, 0x11, 0x7D, 0x33, 0xA8, 0x17}};

QStringList interfacePaths()
{
    QStringList paths;
    const GUID guids[] = {kWinusbGuid, kUsbDeviceGuid};
    for (const GUID &guid : guids) {
        HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE)
            continue;
        for (DWORD i = 0;; ++i) {
            SP_DEVICE_INTERFACE_DATA did = {};
            did.cbSize = sizeof(did);
            if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did))
                break;
            DWORD need = 0;
            SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
            if (need == 0)
                continue;
            QByteArray buf(int(need), '\0');
            auto *detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buf.data());
            detail->cbSize = sizeof(*detail);
            if (SetupDiGetDeviceInterfaceDetailW(set, &did, detail, need, &need, nullptr)) {
                const QString path = QString::fromWCharArray(detail->DevicePath);
                if (!paths.contains(path, Qt::CaseInsensitive))
                    paths << path;
            }
        }
        SetupDiDestroyDeviceInfoList(set);
    }
    return paths;
}

QString hardwareId(quint16 vid, quint16 pid)
{
    return QStringLiteral("VID_%1&PID_%2")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'));
}

bool hasUsbDeviceNode(const QString &id)
{
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return false;
    bool present = false;
    for (DWORD i = 0; !present; ++i) {
        SP_DEVINFO_DATA info = {};
        info.cbSize = sizeof(info);
        if (!SetupDiEnumDeviceInfo(set, i, &info))
            break;
        wchar_t hw[512] = {};
        if (SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, nullptr,
                                             reinterpret_cast<PBYTE>(hw), sizeof(hw), nullptr)) {
            present = QString::fromWCharArray(hw).contains(id, Qt::CaseInsensitive);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return present;
}

QString readSerialString(WUSB_IFACE iface, UCHAR index)
{
    if (!index)
        return {};
    char16_t buf[128] = {};
    ULONG len = 0;
    if (!api().desc(iface, 3 /*USB_STRING_DESCRIPTOR_TYPE*/, index, 0x0409,
                    reinterpret_cast<PUCHAR>(buf), sizeof(buf), &len) || len < 2 || len > sizeof(buf))
        return {};
    return QString::fromUtf16(buf + 1, (len - 2) / 2);
}

DWORD transfer(HANDLE file, WUSB_IFACE iface, PFN_IO io, UCHAR pipe, PUCHAR buffer,
               ULONG length, int timeoutMs, ULONG *transferred)
{
    const ULONG timeout = ULONG(qMax(1, timeoutMs));
    ULONG pipeTimeout = timeout;
    api().setPolicy(iface, pipe, 0x03 /*PIPE_TRANSFER_TIMEOUT*/, sizeof(pipeTimeout), &pipeTimeout);

    OVERLAPPED overlapped{};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!overlapped.hEvent)
        return GetLastError();

    const BOOL completed = io(iface, pipe, buffer, length, nullptr, &overlapped);
    DWORD error = completed ? ERROR_SUCCESS : GetLastError();
    if (completed) {
        if (!api().wait(iface, &overlapped, transferred, FALSE))
            error = GetLastError();
    } else if (error == ERROR_IO_PENDING) {
        const DWORD wait = WaitForSingleObject(overlapped.hEvent, timeout);
        if (wait == WAIT_OBJECT_0) {
            error = api().wait(iface, &overlapped, transferred, FALSE) ? ERROR_SUCCESS : GetLastError();
        } else {
            const DWORD waitError = wait == WAIT_TIMEOUT ? ERROR_SEM_TIMEOUT : GetLastError();
            CancelIoEx(file, &overlapped);
            // Cancellation is asynchronous. Keep the buffer, event and OVERLAPPED alive until completion.
            if (api().wait(iface, &overlapped, transferred, TRUE)) {
                error = ERROR_SUCCESS;
            } else {
                error = GetLastError();
                if (error == ERROR_OPERATION_ABORTED || wait != WAIT_TIMEOUT)
                    error = waitError;
            }
        }
    }
    CloseHandle(overlapped.hEvent);
    return error;
}
} // namespace

WinUsbDevice::~WinUsbDevice()
{
    close();
}

bool WinUsbDevice::openPath(const QString &path, quint16 vid, quint16 pid, QString *error)
{
    const HANDLE file = CreateFileW(reinterpret_cast<const wchar_t *>(path.utf16()), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error)
            *error = QStringLiteral("CreateFile failed (error %1).").arg(GetLastError());
        return false;
    }
    WUSB_IFACE iface = nullptr;
    if (!api().init(file, &iface)) {
        if (error)
            *error = QStringLiteral("WinUsb_Initialize failed (error %1).").arg(GetLastError());
        CloseHandle(file);
        return false;
    }
    WUSB_DEV_DESC dd = {};
    ULONG len = 0;
    if (!api().desc(iface, 1 /*USB_DEVICE_DESCRIPTOR_TYPE*/, 0, 0,
                    reinterpret_cast<PUCHAR>(&dd), sizeof(dd), &len)
        || len != sizeof(dd) || dd.idVendor != vid || dd.idProduct != pid) {
        if (error)
            *error = QStringLiteral("Could not read a matching WinUSB device descriptor.");
        api().release(iface);
        CloseHandle(file);
        return false;
    }
    m_file = file;
    m_usb = iface;
    m_serial = readSerialString(iface, dd.iSerialNumber);
    return true;
}

QStringList WinUsbDevice::findDevices(quint16 vid, quint16 pid)
{
    QStringList serials;
    if (!api().init)
        return serials;
    const QString id = hardwareId(vid, pid);
    for (const QString &path : interfacePaths()) {
        if (!path.contains(id, Qt::CaseInsensitive))
            continue;
        WinUsbDevice probe;
        if (probe.openPath(path, vid, pid, nullptr) && !serials.contains(probe.serial()))
            serials << probe.serial();
    }
    serials.sort();
    return serials;
}

bool WinUsbDevice::open(quint16 vid, quint16 pid, const QString &serial, QString *error,
                        quint8 outPipe, quint8 inPipe)
{
    close();
    if (!api().init) {
        if (error)
            *error = QStringLiteral("winusb.dll is not available.");
        return false;
    }
    const QString id = hardwareId(vid, pid);
    QString detail;
    bool found = false;
    for (const QString &path : interfacePaths()) {
        if (!path.contains(id, Qt::CaseInsensitive) || !openPath(path, vid, pid, &detail))
            continue;
        found = true;
        if (!serial.isEmpty() && m_serial != serial) {
            close();
            continue;
        }
        m_outPipe = outPipe;
        m_inPipe = inPipe;
        logLine(LogLevel::Info, QStringLiteral("WinUSB device %1 opened (bulk OUT %2 / IN %3)")
                                    .arg(m_serial.isEmpty() ? QStringLiteral("(no serial)") : m_serial)
                                    .arg(m_outPipe, 2, 16, QLatin1Char('0'))
                                    .arg(m_inPipe, 2, 16, QLatin1Char('0')));
        return true;
    }
    if (error) {
        if (found) {
            *error = QStringLiteral("No WinUSB device with serial %1 found (%2).").arg(serial, id);
        } else if (hasUsbDeviceNode(id)) {
            *error = QStringLiteral("Could not open the USB device (%1). Check that it has a WinUSB-compatible driver.").arg(id);
            if (!detail.isEmpty())
                *error += QLatin1Char(' ') + detail;
        } else {
            *error = QStringLiteral("No matching WinUSB device found (%1).").arg(id);
        }
    }
    return false;
}

void WinUsbDevice::close()
{
    if (m_usb) {
        api().release(m_usb);
        m_usb = nullptr;
    }
    if (m_file) {
        CloseHandle(m_file);
        m_file = nullptr;
    }
    m_serial.clear();
}

bool WinUsbDevice::write(const QByteArray &data, QString *error)
{
    if (!m_usb) {
        if (error)
            *error = QStringLiteral("WinUSB device is closed.");
        return false;
    }
    if (quint64(data.size()) > std::numeric_limits<ULONG>::max()) {
        if (error)
            *error = QStringLiteral("WinUSB write exceeds the maximum transfer size.");
        return false;
    }
    ULONG written = 0;
    const auto buffer = reinterpret_cast<PUCHAR>(const_cast<char *>(data.constData()));
    const DWORD code = transfer(m_file, m_usb, api().write, m_outPipe, buffer, ULONG(data.size()), 2000, &written);
    if (code != ERROR_SUCCESS) {
        if (error)
            *error = QStringLiteral("WinUSB write failed (error %1).").arg(code);
        return false;
    }
    if (written != ULONG(data.size())) {
        if (error)
            *error = QStringLiteral("WinUSB wrote %1 of %2 bytes.").arg(written).arg(data.size());
        return false;
    }
    return true;
}

QByteArray WinUsbDevice::readChunk(int timeoutMs, QString *error)
{
    if (!m_usb) {
        if (error)
            *error = QStringLiteral("WinUSB device is closed.");
        return {};
    }
    UCHAR buffer[4096];
    ULONG got = 0;
    const DWORD code = transfer(m_file, m_usb, api().read, m_inPipe, buffer, sizeof(buffer), timeoutMs, &got);
    if (code != ERROR_SUCCESS) {
        if (error && code != ERROR_SEM_TIMEOUT)
            *error = QStringLiteral("WinUSB read failed (error %1).").arg(code);
        return {};
    }
    return QByteArray(reinterpret_cast<const char *>(buffer), got);
}

void WinUsbDevice::drainUntilSilent(int quietMs, int totalMs)
{
    QElapsedTimer total;
    total.start();
    while (total.elapsed() < totalMs) {
        const int left = totalMs - int(total.elapsed());
        if (left <= 0 || readChunk(qMin(quietMs, left)).isEmpty())
            break;
    }
}
#else
#include "winusb.h"
#include "log.h"
#include <QElapsedTimer>
#include <libusb.h>

// Non-Windows bulk transport for the LibreVNA, on top of libusb-1.0. The rest of the driver
// (protocol, register access, sweeps, firmware upload) is shared with the Windows WinUSB build.

namespace {
// Default libusb context, created once. libusb is thread-safe per handle; the device lives on the
// DeviceService worker thread.
libusb_context *libusbContext()
{
    static libusb_context *ctx = [] {
        libusb_context *c = nullptr;
        if (libusb_init(&c) != 0)
            return static_cast<libusb_context *>(nullptr);
        return c;
    }();
    return ctx;
}

QString libusbErrorName(int code)
{
    const char *name = libusb_error_name(code);
    return name ? QStringLiteral("libusb %1 (%2)").arg(code).arg(QLatin1String(name))
                : QStringLiteral("libusb %1").arg(code);
}

QString deviceSerial(libusb_device *dev)
{
    libusb_device_descriptor dd{};
    if (libusb_get_device_descriptor(dev, &dd) != 0 || dd.iSerialNumber == 0)
        return {};
    libusb_device_handle *h = nullptr;
    if (libusb_open(dev, &h) != 0)
        return {};
    unsigned char buf[256];
    const int n = libusb_get_string_descriptor_ascii(h, dd.iSerialNumber, buf, sizeof(buf));
    libusb_close(h);
    if (n <= 0)
        return {};
    return QString::fromLatin1(reinterpret_cast<const char *>(buf), n);
}

QString usbIds(quint16 vid, quint16 pid)
{
    return QStringLiteral("VID_%1&PID_%2")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'));
}
} // namespace

WinUsbDevice::~WinUsbDevice()
{
    close();
}

QStringList WinUsbDevice::findDevices(quint16 vid, quint16 pid)
{
    QStringList serials;
    libusb_context *ctx = libusbContext();
    if (!ctx)
        return serials;
    libusb_device **list = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &list);
    if (count < 0)
        return serials;
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(list[i], &dd) != 0)
            continue;
        if (dd.idVendor != vid || dd.idProduct != pid)
            continue;
        const QString serial = deviceSerial(list[i]);
        if (!serials.contains(serial))
            serials << serial;
    }
    libusb_free_device_list(list, 1);
    serials.sort();
    return serials;
}

bool WinUsbDevice::open(quint16 vid, quint16 pid, const QString &serial, QString *error,
                        quint8 outPipe, quint8 inPipe)
{
    close();
    libusb_context *ctx = libusbContext();
    if (!ctx) {
        if (error)
            *error = QStringLiteral("libusb could not be initialised.");
        return false;
    }
    const QString id = usbIds(vid, pid);
    libusb_device **list = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &list);
    if (count < 0) {
        if (error)
            *error = QStringLiteral("Could not enumerate USB devices: %1").arg(libusbErrorName(int(count)));
        return false;
    }
    bool found = false;
    QString firstError;
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(list[i], &dd) != 0)
            continue;
        if (dd.idVendor != vid || dd.idProduct != pid)
            continue;
        libusb_device_handle *h = nullptr;
        const int rc = libusb_open(list[i], &h);
        if (rc != 0) {
            if (firstError.isEmpty())
                firstError = QStringLiteral("Could not open the USB device (%1): %2").arg(id, libusbErrorName(rc));
            continue;
        }
        found = true;
        QString devSerial;
        if (dd.iSerialNumber) {
            unsigned char buf[256];
            const int n = libusb_get_string_descriptor_ascii(h, dd.iSerialNumber, buf, sizeof(buf));
            if (n > 0)
                devSerial = QString::fromLatin1(reinterpret_cast<const char *>(buf), n);
        }
        if (!serial.isEmpty() && devSerial != serial) {
            libusb_close(h);
            continue;
        }
        // A kernel driver (usbfs aside) may claim the interface; ask libusb to detach it if needed.
        libusb_set_auto_detach_kernel_driver(h, 1);
        const int claimed = libusb_claim_interface(h, 0);
        if (claimed != 0) {
            if (firstError.isEmpty())
                firstError = QStringLiteral("Could not claim the USB interface (%1): %2").arg(id, libusbErrorName(claimed));
            libusb_close(h);
            continue;
        }
        m_usb = h;
        m_serial = devSerial;
        m_outPipe = outPipe;
        m_inPipe = inPipe;
        libusb_free_device_list(list, 1);
        logLine(LogLevel::Info, QStringLiteral("USB device %1 opened (bulk OUT %2 / IN %3)")
                                    .arg(m_serial.isEmpty() ? QStringLiteral("(no serial)") : m_serial)
                                    .arg(m_outPipe, 2, 16, QLatin1Char('0'))
                                    .arg(m_inPipe, 2, 16, QLatin1Char('0')));
        return true;
    }
    libusb_free_device_list(list, 1);
    if (error) {
        if (found && !serial.isEmpty())
            *error = QStringLiteral("No USB device with serial %1 found (%2).").arg(serial, id);
        else if (!firstError.isEmpty())
            *error = firstError;
        else
            *error = QStringLiteral("No matching USB device found (%1).").arg(id);
    }
    return false;
}

void WinUsbDevice::close()
{
    if (m_usb) {
        auto *h = static_cast<libusb_device_handle *>(m_usb);
        libusb_release_interface(h, 0);
        libusb_close(h);
        m_usb = nullptr;
    }
    m_serial.clear();
}

bool WinUsbDevice::write(const QByteArray &data, QString *error)
{
    if (!m_usb) {
        if (error)
            *error = QStringLiteral("The USB device is closed.");
        return false;
    }
    if (data.isEmpty())
        return true;
    int transferred = 0;
    const int rc = libusb_bulk_transfer(static_cast<libusb_device_handle *>(m_usb), m_outPipe,
                                        reinterpret_cast<unsigned char *>(const_cast<char *>(data.constData())),
                                        data.size(), &transferred, 2000);
    if (rc == LIBUSB_ERROR_PIPE)
        libusb_clear_halt(static_cast<libusb_device_handle *>(m_usb), m_outPipe);
    if (rc != 0) {
        if (error)
            *error = QStringLiteral("USB bulk write failed: %1").arg(libusbErrorName(rc));
        return false;
    }
    if (transferred != data.size()) {
        if (error)
            *error = QStringLiteral("USB bulk write wrote %1 of %2 bytes.").arg(transferred).arg(data.size());
        return false;
    }
    return true;
}

QByteArray WinUsbDevice::readChunk(int timeoutMs, QString *error)
{
    if (!m_usb) {
        if (error)
            *error = QStringLiteral("The USB device is closed.");
        return {};
    }
    unsigned char buffer[4096];
    int got = 0;
    // libusb treats 0 as "wait forever"; the Windows code also turns 0 into 1 ms.
    const int rc = libusb_bulk_transfer(static_cast<libusb_device_handle *>(m_usb), m_inPipe, buffer,
                                        sizeof(buffer), &got, qMax(1, timeoutMs));
    if (rc == LIBUSB_ERROR_PIPE)
        libusb_clear_halt(static_cast<libusb_device_handle *>(m_usb), m_inPipe);
    if (rc == LIBUSB_ERROR_TIMEOUT)
        return {};
    if (rc != 0) {
        if (error)
            *error = QStringLiteral("USB bulk read failed: %1").arg(libusbErrorName(rc));
        return {};
    }
    return QByteArray(reinterpret_cast<const char *>(buffer), got);
}

void WinUsbDevice::drainUntilSilent(int quietMs, int totalMs)
{
    QElapsedTimer total;
    total.start();
    while (total.elapsed() < totalMs) {
        const int left = totalMs - int(total.elapsed());
        if (left <= 0 || readChunk(qMin(quietMs, left)).isEmpty())
            break;
    }
}
#endif
