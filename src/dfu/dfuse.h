#pragma once
// DfuSe (ST's DFU extension, used by the STM32 ROM bootloader of nanoVNA-H/H4 and LiteVNA)
// over an abstract USB transport, so every Windows driver the bootloader may be
// bound to (WinUSB, libusb-win32, libusbK, STTub30) shares the protocol code.
#include "dfufile.h"
#include <functional>

// Class requests to the DFU interface (interface 0).
class DfuTransport {
public:
    virtual ~DfuTransport() = default;
    virtual bool out(quint8 request, quint16 value, const QByteArray &data) = 0;
    virtual bool in(quint8 request, quint16 value, int length, QByteArray *data) = 0;
    virtual QString layout() = 0;  // interface string = DfuSe memory layout, "" if unknown
    // Legacy STTub30 can return a transient appIDLE (0) when GETSTATUS is polled again
    // immediately after dfuDNBUSY. The DfuSe loops retry that state for these transports; F303
    // (256 KB) additionally paces busy polls by the reported bwPollTimeout like tinySA-app.
    // Other transports keep dfu-util's fast polling.
    virtual bool pacedStatusPolling() const { return false; }
    QString error;
    QString transportInfo;  // which Windows handle/path opened the bootloader (diagnostic log)
    // True when the last transfer failed with a protocol STALL (Linux: LIBUSB_ERROR_PIPE, WinUSB:
    // ERROR_GEN_FAILURE). Some bootloaders stall the status request while they are busy; the
    // DfuSe poll loop retries a few times in that case, like dfu-util does.
    bool stall = false;
};

class DfuSe {
public:
    using Progress = std::function<void(int percent, const QString &step)>;
    DfuSe(DfuTransport &t, Progress progress = {});

    FlashLayout flash() const { return m_flash; }
    bool readFlash(QByteArray *data);  // the whole flash
    // Erases only the pages the image covers (the unit keeps its stored config). With `restart` the
    // device is told to manifest and run the new firmware as soon as the image is written (and
    // verified): without that zero-length download the bootloader waits in DFU mode until someone
    // power-cycles the device.
    bool write(const FirmwareImage &img, bool verify, bool restart = true);
    bool leave(quint32 address = 0x08000000);  // start the firmware
    // True once the device stopped answering after the manifest download - i.e. it really rebooted
    // into the new firmware (a bootloader that keeps answering did not restart).
    bool restarted() const { return m_restarted; }
    QString error() const { return m_error; }

    static constexpr int kTransfer = 2048;  // wTransferSize of the STM32 ROM bootloader

private:
    struct Status { int status = 0, state = 0, pollMs = 0; };
    bool status(Status *s);
    bool idle();                              // back to dfuIDLE from any state
    bool command(const QByteArray &payload);  // DfuSe command in download block 0
    bool setAddress(quint32 a);
    bool download(quint16 block, const QByteArray &data);
    bool upload(quint32 address, int length, QByteArray *data);
    bool fail(const QString &what);

    DfuTransport &m_t;
    Progress m_progress;
    FlashLayout m_flash;
    QString m_error;
    bool m_restarted = false;
    bool m_paced = false;
};
