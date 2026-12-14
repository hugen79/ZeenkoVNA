#pragma once

#include <QByteArray>
#include <QString>

namespace LibreVnaFirmware {

constexpr qsizetype MaxImageSize = 1024 * 1024;

// Validate a combined .vnafw image for the hardware and revision in DeviceInfo.
//
// `trustDeviceMagic` skips the hardware/magic pairing check. While a device runs a protocol this
// build does not drive its hardware fields cannot be trusted, so the device itself validates the
// image and answers with a Nack when it does not fit (`flashFirmware` passes true in that mode).
bool validateImage(const QByteArray &image, quint8 hardware, quint8 revision, QString *error,
                   bool trustDeviceMagic = false);

}
