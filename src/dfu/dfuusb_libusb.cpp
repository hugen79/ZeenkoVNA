// Linux / *BSD transport for the STM32 DFU bootloader, on top of libusb-1.0.
//
// The Windows build talks to the bootloader through whichever driver is bound (WinUSB, libusb-win32,
// STTub30) via SetupAPI; on Linux the kernel's usbfs plus libusb is the equivalent, and it needs a
// udev rule for the DFU device (0483:df11) so a normal user may open it.
//
// The design follows dfu-buddy (github.com/sourcebox/dfu-buddy, Rust + rusb): enumerate USB devices,
// pick the interface with class APPLICATION (0xFE) / subclass DFU (0x01), claim it and run plain
// control transfers with a 5 s timeout. The DfuSe protocol itself (erase/write/verify, SET_ADDRESS
// 0x21, ERASE_PAGE 0x41) lives in dfuse.cpp and is shared with the Windows path.
#include "dfuusb.h"

#ifndef Q_OS_WIN

#include <QStringList>
#include <libusb.h>

namespace {

// STMicroelectronics DFU bootloader in the ROM of the STM32 parts used by the nanoVNA and LiteVNA.
constexpr quint16 kDfuVid = 0x0483;
constexpr quint16 kDfuPid = 0xDF11;
constexpr int kTimeoutMs = 5000;   // same as the Windows pipe timeout (and dfu-buddy)

// bmRequestType of a class request to the DFU interface (USB 2.0 9.3): direction | class | interface.
constexpr quint8 kOutRequest = quint8(LIBUSB_ENDPOINT_OUT) | quint8(LIBUSB_REQUEST_TYPE_CLASS)
                               | quint8(LIBUSB_RECIPIENT_INTERFACE);
constexpr quint8 kInRequest = quint8(LIBUSB_ENDPOINT_IN) | quint8(LIBUSB_REQUEST_TYPE_CLASS)
                              | quint8(LIBUSB_RECIPIENT_INTERFACE);

QString usbError(int rc)
{
    return QString::fromLatin1(libusb_error_name(rc));
}

// Stable identifier that survives a replug: bus number + port path ("usb1-2.3"), falling back to
// the device address when the hub chain is not available (root hubs on old kernels).
QString deviceId(libusb_device *dev)
{
    uint8_t ports[8] = {};
    const int n = libusb_get_port_numbers(dev, ports, int(sizeof(ports)));
    QString id = QStringLiteral("usb%1-").arg(libusb_get_bus_number(dev));
    if (n > 0) {
        QStringList path;
        for (int i = 0; i < n; ++i)
            path << QString::number(ports[i]);
        id += path.join(QLatin1Char('.'));
    } else {
        id += QStringLiteral("dev%1").arg(libusb_get_device_address(dev));
    }
    return id;
}

// Interface number and iInterface string index of the DFU interface, if this device has one.
bool dfuInterface(libusb_device *dev, int *interfaceNumber, int *interfaceString)
{
    libusb_config_descriptor *cfg = nullptr;
    if (libusb_get_active_config_descriptor(dev, &cfg) != 0 || !cfg)
        return false;
    bool found = false;
    for (int i = 0; i < int(cfg->bNumInterfaces) && !found; ++i) {
        for (int a = 0; a < int(cfg->interface[i].num_altsetting); ++a) {
            const libusb_interface_descriptor &d = cfg->interface[i].altsetting[a];
            if (d.bInterfaceClass == LIBUSB_CLASS_APPLICATION && d.bInterfaceSubClass == 0x01) {
                *interfaceNumber = d.bInterfaceNumber;
                *interfaceString = d.iInterface;
                found = true;
                break;
            }
        }
    }
    libusb_free_config_descriptor(cfg);
    return found;
}

// The DfuSe memory layout is the DFU interface's string descriptor ("@Internal Flash /0x08000000/...").
QString interfaceLayout(libusb_device_handle *handle, int interfaceString)
{
    if (!handle || interfaceString <= 0)
        return {};
    char buf[256] = {};
    const int n = libusb_get_string_descriptor_ascii(handle, quint8(interfaceString),
                                                     reinterpret_cast<unsigned char *>(buf), int(sizeof(buf)));
    return n > 0 ? QString::fromLatin1(buf) : QString();
}

QString productName(libusb_device_handle *handle, int productString)
{
    if (!handle || productString <= 0)
        return {};
    char buf[256] = {};
    const int n = libusb_get_string_descriptor_ascii(handle, quint8(productString),
                                                     reinterpret_cast<unsigned char *>(buf), int(sizeof(buf)));
    return n > 0 ? QString::fromLatin1(buf).trimmed() : QString();
}

class LibusbTransport : public DfuTransport {
public:
    LibusbTransport(libusb_context *context, libusb_device_handle *handle, int interfaceNumber,
                    const QString &layout)
        : m_context(context), m_handle(handle), m_interface(interfaceNumber), m_layout(layout) {}
    ~LibusbTransport() override
    {
        // The handle belongs to this context: close it before destroying the context, otherwise
        // every later control transfer runs on a freed context and crashes (seen on Linux as a
        // segfault in libusb_control_transfer right after the first GETSTATUS).
        if (m_handle) {
            libusb_release_interface(m_handle, m_interface);
            libusb_close(m_handle);
        }
        if (m_context)
            libusb_exit(m_context);
    }

    bool out(quint8 request, quint16 value, const QByteArray &data) override
    {
        const int rc = libusb_control_transfer(m_handle, kOutRequest, request, value, quint16(m_interface),
                                              reinterpret_cast<unsigned char *>(const_cast<char *>(data.constData())),
                                              quint16(data.size()), kTimeoutMs);
        stall = (rc == LIBUSB_ERROR_PIPE);
        if (rc < 0) {
            error = QStringLiteral("control transfer %1 failed: %2").arg(request).arg(usbError(rc));
            return false;
        }
        return true;
    }

    bool in(quint8 request, quint16 value, int length, QByteArray *data) override
    {
        data->resize(length);
        const int rc = libusb_control_transfer(m_handle, kInRequest, request, value, quint16(m_interface),
                                              reinterpret_cast<unsigned char *>(data->data()),
                                              quint16(length), kTimeoutMs);
        stall = (rc == LIBUSB_ERROR_PIPE);
        if (rc < 0) {
            data->clear();
            error = QStringLiteral("control transfer %1 failed: %2").arg(request).arg(usbError(rc));
            return false;
        }
        data->resize(rc);
        return true;
    }

    QString layout() override { return m_layout; }

private:
    libusb_context *m_context = nullptr;
    libusb_device_handle *m_handle = nullptr;
    int m_interface = 0;
    QString m_layout;
};

} // namespace

QList<DfuDevice> findDfuDevices()
{
    QList<DfuDevice> out;
    libusb_context *ctx = nullptr;
    if (libusb_init(&ctx) != 0)
        return out;

    libusb_device **list = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device *dev = list[i];
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(dev, &dd) != 0)
            continue;
        if (dd.idVendor != kDfuVid || dd.idProduct != kDfuPid)
            continue;
        int iface = 0, istr = 0;
        if (!dfuInterface(dev, &iface, &istr))
            continue;

        DfuDevice d;
        d.instanceId = deviceId(dev);
        d.service = QStringLiteral("libusb");
        // Reading the product string needs a handle, which needs the udev rule; without it the
        // device still has to show up in the list so the dialog can explain the missing permission.
        QString product;
        libusb_device_handle *handle = nullptr;
        if (libusb_open(dev, &handle) == 0) {
            product = productName(handle, dd.iProduct);
            libusb_close(handle);
        }
        d.description = product.isEmpty() ? QStringLiteral("STM32 BOOTLOADER") : product;
        out << d;
    }
    libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    return out;
}

bool dfuDevicePresent(const DfuDevice &d)
{
    libusb_context *ctx = nullptr;
    if (libusb_init(&ctx) != 0)
        return false;
    libusb_device **list = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &list);
    bool present = false;
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device *dev = list[i];
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(dev, &dd) != 0)
            continue;
        if (dd.idVendor != kDfuVid || dd.idProduct != kDfuPid)
            continue;
        if (deviceId(dev) == d.instanceId) {
            present = true;
            break;
        }
    }
    if (count >= 0)
        libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    return present;
}

std::unique_ptr<DfuTransport> openDfu(const DfuDevice &d, QString *error)
{
    QString ignored;
    QString *err = error ? error : &ignored;

    libusb_context *ctx = nullptr;
    if (libusb_init(&ctx) != 0) {
        *err = QStringLiteral("libusb could not be initialised");
        return nullptr;
    }

    libusb_device **list = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &list);
    if (count < 0) {
        *err = QStringLiteral("cannot enumerate USB devices: %1").arg(usbError(int(count)));
        libusb_exit(ctx);
        return nullptr;
    }
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device *dev = list[i];
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(dev, &dd) != 0)
            continue;
        if (dd.idVendor != kDfuVid || dd.idProduct != kDfuPid)
            continue;
        if (deviceId(dev) != d.instanceId)
            continue;

        int iface = 0, istr = 0;
        if (!dfuInterface(dev, &iface, &istr)) {
            *err = QStringLiteral("the device has no DFU interface");
            break;
        }

        libusb_device_handle *handle = nullptr;
        const int openRc = libusb_open(dev, &handle);
        if (openRc != 0) {
            *err = openRc == LIBUSB_ERROR_ACCESS
                       ? QStringLiteral("permission denied opening the DFU device - install the udev "
                                        "rule for 0483:df11 (see docs/LINUX.md) or run as root")
                       : QStringLiteral("cannot open the DFU device: %1").arg(usbError(openRc));
            break;
        }
        // The bootloader usually has no kernel driver attached; detach one if a distro bound
        // something to it, and ignore the error when there is nothing to detach.
        libusb_set_auto_detach_kernel_driver(handle, 1);
        const int claimRc = libusb_claim_interface(handle, iface);
        if (claimRc != 0) {
            *err = QStringLiteral("cannot claim the DFU interface: %1").arg(usbError(claimRc));
            libusb_close(handle);
            break;
        }

        // The transport owns the context from here on (and exits it after closing the handle).
        auto transport = std::unique_ptr<DfuTransport>(
            new LibusbTransport(ctx, handle, iface, interfaceLayout(handle, istr)));
        libusb_free_device_list(list, 1);
        return transport;
    }
    libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    if (err->isEmpty())
        *err = QStringLiteral("the DFU device is no longer connected");
    return nullptr;
}

#endif // !Q_OS_WIN
