#pragma once

#include <QIcon>
#include <QString>

// Device row icons: the official Windows per-class icons from the same
// image list the built-in Device Manager uses, with a small status badge
// painted into the corner.
namespace DeviceIcons
{
// classGuid may be empty -> returns a plain status-dot icon.
QIcon forDevice(const QString& classGuid, bool hasProblem, bool isDisabled);

// The icon embedded in the executable resource (.ico), used for the
// window/taskbar/tray branding. Empty icon when extraction fails.
QIcon applicationIcon();
}
