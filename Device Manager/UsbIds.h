#pragma once

#include <QString>

// Lookup into the bundled http://www.linux-usb.org/usb.ids database so
// undrugged USB devices get real vendor/product names even before their
// driver loads. Parsing happens lazily on first successful lookup.
namespace UsbIds
{
void setEnabled(bool enabled);
bool enabled();

// Returns true when the VID/PID pair exists in the database.
bool lookup(const QString& vendorIdHex, const QString& productIdHex,
            QString* vendorName, QString* productName);
}
