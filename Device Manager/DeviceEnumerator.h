#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

// Forward declarations from cfgmgr32.h (included in the .cpp) so the
// header stays free of Windows headers.
constexpr unsigned long kDevNodeHasProblem = 0x00000400; // DN_HAS_PROBLEM
constexpr unsigned long kProbDisabled      = 0x00000016; // CM_PROB_DISABLED (22)

// Functional buckets used by the "By Type" grouping mode.
enum class DeviceCategory
{
    Keyboard = 0,
    MousePointer,
    GameController,
    Audio,
    Display,
    Storage,
    Network,
    Printer,
    Camera,
    OtherInput,
    Uncategorized,   // "Other Devices"
    System,          // ACPI/UEFI/ROOT/SWD plumbing: "System"
};

QString deviceCategoryName(DeviceCategory category);

struct DeviceInfo
{
    QString instanceId;
    QString displayName;      // friendlyName -> description -> usb.ids -> instanceId
    QString friendlyName;
    QString description;
    QString className;        // e.g. "Display", "USB", "Net"
    QString classDescription; // pretty label e.g. "Display adapters"
    QString classGuid;
    QString busReportedDesc;
    QString manufacturer;
    QString location;
    QStringList hardwareIds;  // first entry also mirrored in hardwareId
    QString hardwareId;
    QString driverProvider;
    QString driverVersion;
    QString driverDate;       // localized date string
    QString parentId;
    QString parentName;       // resolved display name of the parent devnode
    QString containerId;
    QString physicalName;
    QString usbVendor;        // from the bundled usb.ids database (optional)
    QString usbProduct;
    QString usbVid;           // parsed from hardware IDs ("048D"), may be empty
    QString usbPid;
    int category = int(DeviceCategory::Uncategorized);
    bool phantom = false;     // non-present ("hidden") devnode, kept in registry

    unsigned long statusBits = 0;
    unsigned long problemCode = 0;

    bool hasProblem() const  { return (statusBits & kDevNodeHasProblem) != 0; }
    bool isDisabled() const  { return hasProblem() && problemCode == kProbDisabled; }
    bool isOk() const        { return !hasProblem(); }
};

// Enumerates present devices via CfgMgr32 (the API the built-in Windows
// Device Manager uses). Lighter than SetupAPI for properties: direct
// devnode access plus a single SetupAPI pass over HID interfaces only,
// used to detect keyboards/mice/gamepads hiding under HIDClass.
class DeviceEnumerator
{
public:
    static QVector<DeviceInfo> enumeratePresent(bool useUsbIdsDatabase,
                                                bool includeHidden = false);
    static QString problemText(const DeviceInfo& device);
    static bool looksGenericName(const QString& name);
    static QString scanTraceText();
    static QStringList subtreeInstanceIds(const QString& instanceId);

private:
    DeviceEnumerator() = default;
};
