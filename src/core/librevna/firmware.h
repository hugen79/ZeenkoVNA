#pragma once

#include <QByteArray>
#include <QString>
#include <functional>

namespace LibreVnaFirmware {

constexpr qsizetype MaxImageSize = 1024 * 1024;

// Validate a combined .vnafw image for the hardware and revision in DeviceInfo.
//
// `trustDeviceMagic` skips the hardware/magic pairing check. While a device runs a protocol this
// build does not drive its hardware fields cannot be trusted, so the device itself validates the
// image and answers with a Nack when it does not fit (`flashFirmware` passes true in that mode).
bool validateImage(const QByteArray &image, quint8 hardware, quint8 revision, QString *error,
                   bool trustDeviceMagic = false);

// Run the staged upload after validation and identification. An in-flight command is
// allowed to reach its ACK/timeout boundary before cancellation is observed. An aborted
// staging operation never sends the final apply/restart command.
using FirmwareCommand = std::function<bool(quint8 packetType, const QByteArray &payload,
                                          int timeoutMs, const QString &step, QString *error)>;
bool transferStagedImage(const QByteArray &image, const FirmwareCommand &command,
                         const std::function<bool()> &cancelled,
                         const std::function<void(double)> &progress, QString *error);

}
