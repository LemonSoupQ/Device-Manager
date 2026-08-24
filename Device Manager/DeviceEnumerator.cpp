#include "DeviceEnumerator.h"
#include "UsbIds.h"

#include <QObject>
#include <QDateTime>
#include <QFile>
#include <QLocale>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>
#include <QUuid>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>

// Instantiate the DEVPKEY_* GUIDs in this translation unit.
#include <initguid.h>
#include <devpkey.h>

#include <map>
#include <functional>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

namespace
{
QString pickHumanName(const DeviceInfo& info, bool allowGeneric, int* tierOut = nullptr)
{
    const bool hasProduct = !info.usbProduct.isEmpty();
    const QString fullCombo =
        !hasProduct ? QString()
                    : (info.usbVendor.isEmpty()
                           ? info.usbProduct
                           : info.usbVendor + QLatin1Char(' ') + info.usbProduct);
    const QString vendorOnly =
        (hasProduct || info.usbVendor.isEmpty()) ? QString() : info.usbVendor;

    if (!info.busReportedDesc.isEmpty() &&
        (allowGeneric || !DeviceEnumerator::looksGenericName(info.busReportedDesc)))
    {
        if (tierOut) *tierOut = 4;
        return info.busReportedDesc;
    }
    if (!info.friendlyName.isEmpty() &&
        (allowGeneric || !DeviceEnumerator::looksGenericName(info.friendlyName)))
    {
        if (tierOut) *tierOut = 3;
        return info.friendlyName;
    }
    if (!fullCombo.isEmpty())
    {
        if (tierOut) *tierOut = 2;
        return fullCombo;
    }
    if (!info.description.isEmpty() &&
        (allowGeneric || !DeviceEnumerator::looksGenericName(info.description)))
    {
        if (tierOut) *tierOut = 1;
        return info.description;
    }
    if (!vendorOnly.isEmpty())
    {
        if (tierOut) *tierOut = 0;
        return vendorOnly;
    }

    if (!info.busReportedDesc.isEmpty()) { if (tierOut) *tierOut = 4; return info.busReportedDesc; }
    if (!info.friendlyName.isEmpty())    { if (tierOut) *tierOut = 3; return info.friendlyName; }
    if (!fullCombo.isEmpty())            { if (tierOut) *tierOut = 2; return fullCombo; }
    if (!vendorOnly.isEmpty())           { if (tierOut) *tierOut = 0; return vendorOnly; }
    if (!info.description.isEmpty())     { if (tierOut) *tierOut = 1; return info.description; }
    if (tierOut) *tierOut = -1;
    return {};
}

// Temporary diagnostics: what the container scan chose per container GUID.
static std::map<QString, QString> g_scanTrace;

QString readStringProperty(DEVINST devInst, const DEVPROPKEY& key)
{
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG size = 0;

    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, nullptr, &size, 0);
    if (cr != CR_SUCCESS && cr != CR_BUFFER_SMALL)
        return {};
    if (type != DEVPROP_TYPE_STRING || size == 0)
        return {};

    std::wstring buffer(size / sizeof(wchar_t), L'\0');
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type,
                                 reinterpret_cast<PBYTE>(buffer.data()),
                                 &size, 0) != CR_SUCCESS)
        return {};

    while (!buffer.empty() && buffer.back() == L'\0')
        buffer.pop_back();
    return QString::fromStdWString(buffer);
}

// Legacy registry property fallback (CM_DRP_*) for devnodes that don't
// expose the modern DEVPKEY.
QString readRegistryString(DEVINST devInst, ULONG property)
{
    wchar_t buffer[1024] = {};
    ULONG size = sizeof(buffer);
    if (CM_Get_DevNode_Registry_PropertyW(devInst, property, nullptr,
                                          buffer, &size, 0) != CR_SUCCESS ||
        size < sizeof(wchar_t))
        return {};
    return QString::fromWCharArray(buffer);   // stops at the first NUL (multi-sz safe)
}

bool readGuidProperty(DEVINST devInst, const DEVPROPKEY& key, GUID* out)
{
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG size = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, nullptr, &size, 0);
    if (cr != CR_SUCCESS && cr != CR_BUFFER_SMALL)
        return false;
    if (type != DEVPROP_TYPE_GUID || size != sizeof(GUID))
        return false;
    return CM_Get_DevNode_PropertyW(devInst, &key, &type,
                                    reinterpret_cast<PBYTE>(out), &size, 0) == CR_SUCCESS;
}

QStringList readStringListProperty(DEVINST devInst, const DEVPROPKEY& key)
{
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG size = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, nullptr, &size, 0);
    if (cr != CR_SUCCESS && cr != CR_BUFFER_SMALL)
        return {};
    if (type != DEVPROP_TYPE_STRING_LIST || size < sizeof(wchar_t))
        return {};
    if (type != DEVPROP_TYPE_STRING_LIST || size < sizeof(wchar_t))
        return {};

    std::wstring buffer(size / sizeof(wchar_t), L'\0');
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type,
                                 reinterpret_cast<PBYTE>(buffer.data()),
                                 &size, 0) != CR_SUCCESS)
        return {};

    QStringList result;
    const wchar_t* cursor = buffer.data();
    while (*cursor != L'\0')
    {
        result.append(QString::fromWCharArray(cursor));
        cursor += wcslen(cursor) + 1;
    }
    return result;
}

QString readFileTimeProperty(DEVINST devInst, const DEVPROPKEY& key)
{
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    ULONG size = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, nullptr, &size, 0);
    if (cr != CR_SUCCESS && cr != CR_BUFFER_SMALL)
        return {};
    if (type != DEVPROP_TYPE_FILETIME || size < sizeof(FILETIME))
        return {};

    FILETIME fileTime = {};
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type,
                                 reinterpret_cast<PBYTE>(&fileTime), &size, 0) != CR_SUCCESS)
        return {};

    const ULONGLONG windowsEpoch =
        static_cast<ULONGLONG>(fileTime.dwHighDateTime) << 32 | fileTime.dwLowDateTime;
    const qint64 msecs = static_cast<qint64>((windowsEpoch - 116444736000000000ULL) / 10000);
    if (msecs <= 0)
        return {};
    return QLocale().toString(QDateTime::fromMSecsSinceEpoch(msecs).date(),
                              QLocale::ShortFormat);
}

// Pretty class label ("Display adapters") via SetupAPI; cached per GUID.
QString classDescriptionFor(const GUID& guid, const QString& classNameFallback)
{
    struct Cache : std::map<QUuid, QString> {};
    static Cache cache;

    const QUuid uuid(guid.Data1, guid.Data2, guid.Data3,
                     guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
                     guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);

    const auto it = cache.find(uuid);
    if (it != cache.end())
        return it->second;

    wchar_t description[256] = {};
    QString label;
    if (SetupDiGetClassDescriptionW(&guid, description, 256, nullptr))
        label = QString::fromWCharArray(description);
    else
        label = classNameFallback;

    cache.emplace(uuid, label);
    return label;
}

// One SetupAPI pass over present HID interfaces -> instanceId -> usage code
// plus the product string the hardware itself reports (iProduct), which is
// often the only real model name for no-name keyboards/mice/receivers.
struct HidProbe
{
    int usageCode = 0;
    QString product;
};

std::map<QString, HidProbe> collectHidProbes()
{
    // Process-lifetime cache: usage codes and product strings never change
    // for a given interface, so refresh rescans skip the handle round-trips.
    static std::map<QString, HidProbe> cache;
    std::map<QString, HidProbe> result;

    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO info = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (info == INVALID_HANDLE_VALUE)
        return result;

    SP_DEVICE_INTERFACE_DATA ifaceData = {};
    ifaceData.cbSize = sizeof(ifaceData);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(info, nullptr, &hidGuid, i, &ifaceData); ++i)
    {
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(info, &ifaceData, nullptr, 0, &required, nullptr);
        if (required == 0)
            continue;

        std::vector<BYTE> detailBuffer(required, 0);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        SP_DEVINFO_DATA devData = {};
        devData.cbSize = sizeof(devData);
        if (!SetupDiGetDeviceInterfaceDetailW(info, &ifaceData, detail, required, nullptr, &devData))
            continue;

        wchar_t deviceId[MAX_DEVICE_ID_LEN] = {};
        if (CM_Get_Device_IDW(devData.DevInst, deviceId, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
            continue;

        const QString key = QString::fromWCharArray(deviceId);
        const auto cached = cache.find(key);
        if (cached != cache.end())
        {
            if (cached->second.usageCode != 0 || !cached->second.product.isEmpty())
                result.emplace(key, cached->second);
            continue;
        }

        // Access-0 handles work even for system-owned keyboards/mice and are
        // enough to query the preparsed data block.
        HANDLE handle = CreateFileW(detail->DevicePath, 0,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
        {
            handle = CreateFileW(detail->DevicePath, GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
        }
        if (handle == INVALID_HANDLE_VALUE)
            continue;

        HidProbe probe;
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (HidD_GetPreparsedData(handle, &preparsed))
        {
            HIDP_CAPS caps = {};
            if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS)
                probe.usageCode = (int(caps.UsagePage) << 16) | int(caps.Usage);
            HidD_FreePreparsedData(preparsed);
        }

        wchar_t product[128] = {};
        if (HidD_GetProductString(handle, product, sizeof(product)))
        {
            probe.product = QString::fromWCharArray(product)
                                .simplified()
                                .trimmed();
            if (probe.product.size() > 64)
                probe.product.truncate(64);
        }

        cache.emplace(key, probe);
        if (probe.usageCode != 0 || !probe.product.isEmpty())
            result.emplace(key, std::move(probe));
        CloseHandle(handle);
    }

    SetupDiDestroyDeviceInfoList(info);
    return result;
}

std::optional<DeviceCategory> categoryFromHidUsage(int usageCode)
{
    const int page  = usageCode >> 16;
    const int usage = usageCode & 0xFFFF;

    switch (page)
    {
        case 0x01: // Generic Desktop
            switch (usage)
            {
                case 0x01: // pointer
                case 0x02: // mouse
                    return DeviceCategory::MousePointer;
                case 0x06: // keyboard
                case 0x07: // keypad
                    return DeviceCategory::Keyboard;
                case 0x04: // joystick
                case 0x05: // game pad
                case 0x08: // multi-axis controller
                    return DeviceCategory::GameController;
                default:
                    return DeviceCategory::OtherInput;
            }
        case 0x0C: // Consumer page (media keys, headsets...)
            return DeviceCategory::OtherInput;
        case 0x0D: // Digitizer / touch
            return DeviceCategory::MousePointer;
        default:
            return std::nullopt;
    }
}

DeviceCategory categorize(const DeviceInfo& info, int hidUsageCode)
{
    if (hidUsageCode != 0)
    {
        if (auto fromHid = categoryFromHidUsage(hidUsageCode))
            return *fromHid;
    }

    const QString cls = info.className.toLower();
    const QString hwIds = info.hardwareIds.join(QLatin1Char(' ')).toLower();

    if (cls == QLatin1String("keyboard"))              return DeviceCategory::Keyboard;
    if (cls == QLatin1String("mouse"))                 return DeviceCategory::MousePointer;

    // Game controllers: vendor-specific HID pages (e.g. Switch pads) miss
    // usage-based detection, so fall back to class hints and the names the
    // device/driver themselves use.
    const QString nameHints =
        (info.displayName.toLower() + QLatin1Char(' ') +
         info.description.toLower() + QLatin1Char(' ') +
         info.busReportedDesc.toLower() + QLatin1Char(' ') +
         info.physicalName.toLower())
            .trimmed();
    const bool looksGamepad =
        cls.contains(QLatin1String("xusb")) ||
        hwIds.contains(QLatin1String("ig_")) ||
        hwIds.contains(QLatin1String("xinput")) ||
        cls == QLatin1String("hidgame") ||
        nameHints.contains(QLatin1String("game controller")) ||
        nameHints.contains(QLatin1String("gamepad")) ||
        nameHints.contains(QLatin1String("game pad")) ||
        nameHints.contains(QLatin1String("joystick")) ||
        nameHints.endsWith(QLatin1String("wheel"));
    if (looksGamepad)                                  return DeviceCategory::GameController;

    if (cls == QLatin1String("media") ||
        cls == QLatin1String("audioendpoint") ||
        cls == QLatin1String("audio") ||
        cls == QLatin1String("hdaudio") ||
        cls == QLatin1String("usbaudio"))              return DeviceCategory::Audio;

    if (cls == QLatin1String("display") ||
        cls == QLatin1String("monitor"))               return DeviceCategory::Display;

    if (cls == QLatin1String("diskdrive") ||
        cls == QLatin1String("volume") ||
        cls == QLatin1String("usbstor") ||
        cls == QLatin1String("scsiadapter") ||
        cls == QLatin1String("hdc"))                   return DeviceCategory::Storage;

    if (cls == QLatin1String("net") ||
        cls == QLatin1String("bluetooth") ||
        cls == QLatin1String("modem"))                 return DeviceCategory::Network;

    if (cls == QLatin1String("printer") ||
        cls == QLatin1String("printqueue"))            return DeviceCategory::Printer;

    if (cls == QLatin1String("camera") ||
        cls == QLatin1String("image"))                 return DeviceCategory::Camera;

    // Firmware/platform plumbing nobody reconfigures by hand: keep it out
    // of the generic catch-all bucket.
    const QString iid = info.instanceId.toUpper();
    if (iid.startsWith(QLatin1String("ACPI\\")) ||
        iid.startsWith(QLatin1String("UEFI\\")) ||
        iid.startsWith(QLatin1String("ROOT\\")) ||
        iid.startsWith(QLatin1String("SWD\\")) ||
        iid.startsWith(QLatin1String("STORAGE\\")) ||
        iid.startsWith(QLatin1String("HTREE")) ||
        cls == QLatin1String("system"))                return DeviceCategory::System;

    return DeviceCategory::Uncategorized;
}
} // namespace

QStringList DeviceEnumerator::subtreeInstanceIds(const QString& instanceId)
{
    QStringList out;
    std::wstring wideId = instanceId.toStdWString();
    DEVINST root = 0;
    if (CM_Locate_DevNodeW(&root, const_cast<DEVINSTID_W>(wideId.c_str()),
                           CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return out;

    // Depth-first preorder: parent before its descendants. Disable flows
    // reverse this so leaves go first.
    std::function<void(DEVINST)> walk = [&](DEVINST inst) {
        wchar_t id[MAX_DEVICE_ID_LEN] = {};
        if (CM_Get_Device_IDW(inst, id, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS)
            out.append(QString::fromWCharArray(id));
        DEVINST child = 0;
        if (CM_Get_Child(&child, inst, 0) == CR_SUCCESS)
        {
            walk(child);
            DEVINST sibling = child;
            while (CM_Get_Sibling(&sibling, sibling, 0) == CR_SUCCESS)
                walk(sibling);
        }
    };
    walk(root);
    return out;
}

QString DeviceEnumerator::scanTraceText()
{
    QString out;
    QTextStream stream(&out);
    for (const auto& [guid, name] : g_scanTrace)
        stream << guid << " => "
               << (name.isEmpty() ? QStringLiteral("(empty)") : name) << "\n";
    return out;
}

bool DeviceEnumerator::looksGenericName(const QString& name)
{
    static const QStringList generic = {
        QStringLiteral("hid keyboard device"),
        QStringLiteral("hid mouse device"),
        QStringLiteral("hid consumer control"),
        QStringLiteral("hid system control"),
        QStringLiteral("hid-compliant"),
        QStringLiteral("usb input device"),
        QStringLiteral("usb composite device"),
        QStringLiteral("usb printing support"),
        QStringLiteral("standard ps/2 keyboard"),
        QStringLiteral("standard ps/2 mouse"),
        QStringLiteral("microsoft hid"),
        QStringLiteral("hdaudio"),
        QStringLiteral("generic usb hub"),
        QStringLiteral("root hub"),
    };
    const QString lowered = name.trimmed().toLower();
    if (lowered.isEmpty())
        return true;
    for (const QString& g : generic)
        if (lowered.contains(g))
            return true;
    return false;
}

QString deviceCategoryName(DeviceCategory category){
    switch (category)
    {
        case DeviceCategory::Keyboard:       return QObject::tr("Keyboards");
        case DeviceCategory::MousePointer:   return QObject::tr("Mice && Pointing");
        case DeviceCategory::GameController: return QObject::tr("Game Controllers");
        case DeviceCategory::Audio:          return QObject::tr("Audio");
        case DeviceCategory::Display:        return QObject::tr("Displays");
        case DeviceCategory::Storage:        return QObject::tr("Storage");
        case DeviceCategory::Network:        return QObject::tr("Network");
        case DeviceCategory::Printer:        return QObject::tr("Printers");
        case DeviceCategory::Camera:         return QObject::tr("Cameras");
        case DeviceCategory::OtherInput:     return QObject::tr("Other Input");
        case DeviceCategory::Uncategorized:  return QObject::tr("Other Devices");
        case DeviceCategory::System:         return QObject::tr("System");
    }
    return QObject::tr("Other Devices");
}

QVector<DeviceInfo> DeviceEnumerator::enumeratePresent(bool useUsbIdsDatabase,
                                                       bool includeHidden)
{
    QVector<DeviceInfo> result;

    ULONG listSize = 0;
    if (CM_Get_Device_ID_List_SizeW(&listSize, nullptr, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS)
        return result;
    if (listSize < 2)
        return result;

    const std::map<QString, HidProbe> hidProbes = collectHidProbes();

    auto appendDeviceInfo = [&](const QString& idStr, bool allowPhantom) {
        const std::wstring wideId = idStr.toStdWString();

        DeviceInfo info;
        info.instanceId = idStr;

        DEVINST devInst = 0;
        if (CM_Locate_DevNodeW(&devInst, const_cast<DEVINSTID_W>(wideId.c_str()),
                               CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        {
            // Phantoms can only be opened through the phantom flag.
            if (!allowPhantom ||
                CM_Locate_DevNodeW(&devInst, const_cast<DEVINSTID_W>(wideId.c_str()),
                                   CM_LOCATE_DEVNODE_PHANTOM) != CR_SUCCESS)
                return;
            info.phantom = true;
            info.problemCode = 45; // CM_PROB_PHANTOM
        }

        info.friendlyName =
            readStringProperty(devInst, DEVPKEY_Device_FriendlyName);
        if (info.friendlyName.isEmpty())
            info.friendlyName = readRegistryString(devInst, CM_DRP_FRIENDLYNAME);

        info.description = readStringProperty(devInst, DEVPKEY_Device_DeviceDesc);
        if (info.description.isEmpty())
            info.description = readRegistryString(devInst, CM_DRP_DEVICEDESC);

        info.className = readStringProperty(devInst, DEVPKEY_Device_Class);
        if (info.className.isEmpty())
            info.className = readRegistryString(devInst, CM_DRP_CLASS);

        info.manufacturer = readStringProperty(devInst, DEVPKEY_Device_Manufacturer);
        if (info.manufacturer.isEmpty())
            info.manufacturer = readRegistryString(devInst, CM_DRP_MFG);

        info.location       = readStringProperty(devInst, DEVPKEY_Device_LocationInfo);
        info.busReportedDesc = readStringProperty(devInst, DEVPKEY_Device_BusReportedDeviceDesc);
        const auto hidIt = hidProbes.find(info.instanceId);
        if (hidIt != hidProbes.end())
        {
            // The hardware-reported product string doubles as the
            // bus-reported description when Windows doesn't provide one.
            if (info.busReportedDesc.isEmpty())
                info.busReportedDesc = hidIt->second.product;
        }
        info.driverProvider = readStringProperty(devInst, DEVPKEY_Device_DriverProvider);
        info.driverVersion  = readStringProperty(devInst, DEVPKEY_Device_DriverVersion);
        info.driverDate     = readFileTimeProperty(devInst, DEVPKEY_Device_DriverDate);
        info.hardwareIds    = readStringListProperty(devInst, DEVPKEY_Device_HardwareIds);
        if (!info.hardwareIds.isEmpty())
            info.hardwareId = info.hardwareIds.first();

        GUID classGuid = {};
        if (readGuidProperty(devInst, DEVPKEY_Device_ClassGuid, &classGuid))
        {
            info.classGuid = QUuid(classGuid).toString(QUuid::WithoutBraces);
            info.classDescription = classDescriptionFor(classGuid, info.className);
        }
        if (info.classDescription.isEmpty())
            info.classDescription = info.className;

        GUID containerGuid = {};
        if (readGuidProperty(devInst, DEVPKEY_Device_ContainerId, &containerGuid))
        {
            static const GUID kZeroGuid = {};
            const bool isSentinel =
                memcmp(&containerGuid, &kZeroGuid, sizeof(GUID)) == 0 ||
                (containerGuid.Data1 == 0 && containerGuid.Data2 == 0 &&
                 containerGuid.Data3 == 0 && containerGuid.Data4[0] == 0xFF &&
                 containerGuid.Data4[1] == 0xFF);
            if (!isSentinel)
            {
                info.containerId =
                    QUuid(containerGuid).toString(QUuid::WithoutBraces);
            }
        }

        DEVINST parentInst = 0;
        if (CM_Get_Parent(&parentInst, devInst, 0) == CR_SUCCESS)
        {
            wchar_t parentId[MAX_DEVICE_ID_LEN] = {};
            if (CM_Get_Device_IDW(parentInst, parentId, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS)
                info.parentId = QString::fromWCharArray(parentId);
        }

        // Best effort: status/problem may be unavailable for some devnodes.
        CM_Get_DevNode_Status(&info.statusBits, &info.problemCode, devInst, 0);

        // usb.ids enrichment for raw USB hardware IDs.
        static const QRegularExpression vidPidRegex(
            QStringLiteral("VID_([0-9A-Fa-f]{4})&PID_([0-9A-Fa-f]{4})"));
        const auto match = vidPidRegex.match(info.hardwareId.isEmpty()
                                                 ? info.instanceId : info.hardwareId);
        if (match.hasMatch())
        {
            const QString vid = match.captured(1);
            const QString pid = match.captured(2);
            info.usbVid = vid.toUpper();
            info.usbPid = pid.toUpper();
            QString vendorName, productName;
            if (useUsbIdsDatabase && UsbIds::lookup(vid, pid, &vendorName, &productName))
            {
                info.usbVendor  = vendorName;
                info.usbProduct = productName;
            }
        }

        // Display-name chain: what the user should actually read.
        if (!info.friendlyName.isEmpty())
            info.displayName = info.friendlyName;
        else if (!info.description.isEmpty())
            info.displayName = info.description;
        else if (!info.busReportedDesc.isEmpty())
            info.displayName = info.busReportedDesc;
        else if (!info.usbProduct.isEmpty())
            info.displayName = info.usbVendor.isEmpty()
                                   ? info.usbProduct
                                   : info.usbVendor + QLatin1Char(' ') + info.usbProduct;
        else
            info.displayName = info.instanceId;

        if (info.manufacturer.isEmpty() && !info.usbVendor.isEmpty())
            info.manufacturer = info.usbVendor;

        const int hidUsage = hidIt != hidProbes.end() ? hidIt->second.usageCode : 0;
        info.category = int(categorize(info, hidUsage));

        result.append(std::move(info));
    };

    QSet<QString> seen;
    std::vector<wchar_t> idBuffer(listSize);
    if (CM_Get_Device_ID_ListW(nullptr, idBuffer.data(), listSize, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS)
        return result;

    for (const wchar_t* id = idBuffer.data(); *id != L'\0'; id += wcslen(id) + 1)
    {
        const QString idStr = QString::fromWCharArray(id);
        seen.insert(idStr);
        appendDeviceInfo(idStr, false);
    }

    // Hidden mode: merge configured-but-absent devnodes. The authoritative
    // record of every device instance ever seen lives in the registry Enum
    // hive; anything not in the present set is a phantom.
    if (includeHidden)
    {
        HKEY enumRoot = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SYSTEM\\CurrentControlSet\\Enum",
                          0, KEY_READ, &enumRoot) == ERROR_SUCCESS)
        {
            std::function<void(HKEY, const std::wstring&, int)> walk =
                [&](HKEY h, const std::wstring& relPath, int depth) {
                    DWORD index = 0;
                    wchar_t name[256];
                    for (;;)
                    {
                        DWORD len = DWORD(std::size(name));
                        LONG rc = RegEnumKeyExW(h, index++, name, &len,
                                                nullptr, nullptr, nullptr, nullptr);
                        if (rc != ERROR_SUCCESS)
                            break;
                        std::wstring sub = relPath.empty()
                            ? std::wstring(name)
                            : relPath + L"\\" + name;
                        if (depth == 2)
                        {
                            const QString idStr =
                                QString::fromStdWString(sub);
                            if (!seen.contains(idStr))
                                appendDeviceInfo(idStr, true);
                        }
                        else
                        {
                            HKEY subKey = nullptr;
                            if (RegOpenKeyExW(h, name, 0, KEY_READ, &subKey) ==
                                ERROR_SUCCESS)
                            {
                                walk(subKey, sub, depth + 1);
                                RegCloseKey(subKey);
                            }
                        }
                    }
                };
            walk(enumRoot, std::wstring(), 0);
            RegCloseKey(enumRoot);
        }
    }

    // Resolve parent display names now that every device is known.
    std::map<QString, int> byInstanceId;
    for (int i = 0; i < result.size(); ++i)
        byInstanceId.emplace(result[i].instanceId, i);

    for (DeviceInfo& info : result)
    {
        if (info.parentId.isEmpty())
            continue;
        const auto it = byInstanceId.find(info.parentId);
        if (it != byInstanceId.end())
            info.parentName = result[it->second].displayName;
        else
            info.parentName = info.parentId.section(QLatin1Char('\\'), -1);
    }

    // Physical identity: the best human name within each device container,
    // so bare "HID Keyboard Device" collections inherit their gadget's name.
    {
        std::map<QString, std::vector<int>> containers;
        for (int i = 0; i < result.size(); ++i)
            if (!result[i].containerId.isEmpty())
                containers[result[i].containerId].push_back(i);

        for (auto& [guid, members] : containers)
        {
            // Prefer the most authoritative source available in the whole
            // container (bus-reported > friendly > usb combo > description)
            // instead of whichever member happens to enumerate first.
            QString best;
            int bestTier = -1;
            for (int member : members)
            {
                int tier = -1;
                const QString candidate = pickHumanName(result[member], false, &tier);
                if (!candidate.isEmpty() && tier > bestTier)
                {
                    best = candidate;
                    bestTier = tier;
                    if (bestTier >= 4)
                        break;
                }
            }
            if (best.isEmpty())
            {
                for (int member : members)
                {
                    best = pickHumanName(result[member], true);
                    if (!best.isEmpty())
                        break;
                }
            }
            g_scanTrace[guid] = best;
            for (int member : members)
                result[member].physicalName = best;
        }

        for (DeviceInfo& info : result)
        {
            if (!info.physicalName.isEmpty())
                continue;
            const auto it = byInstanceId.find(info.parentId);
            if (it != byInstanceId.end())
                info.physicalName = pickHumanName(result[it->second], false);
            if (info.physicalName.isEmpty())
                info.physicalName = pickHumanName(info, true);
        }

        // Input-bucket arbitration per container: when one gadget exposes
        // several input roles, the role its own name declares (or the
        // majority role as fallback) keeps its bucket and the stray rows
        // are filed under Other Input. Nothing is removed from the tree.
        for (const auto& [guid, members] : containers)
        {
            std::vector<int> kbRows, mouseRows;
            for (int member : members)
            {
                if (result[member].category == int(DeviceCategory::Keyboard))
                    kbRows.push_back(member);
                else if (result[member].category == int(DeviceCategory::MousePointer))
                    mouseRows.push_back(member);
            }
            if (kbRows.empty() || mouseRows.empty())
                continue;

            const QString loweredName =
                result[members.front()].physicalName.toLower();
            const bool nameSaysMouse =
                loweredName.contains(QLatin1String("mouse"));
            const bool nameSaysKeyboard =
                loweredName.contains(QLatin1String("keyboard"));

            std::vector<int>* demote = nullptr;
            if (nameSaysMouse && !nameSaysKeyboard)
                demote = &kbRows;
            else if (nameSaysKeyboard && !nameSaysMouse)
                demote = &mouseRows;
            else if (mouseRows.size() < kbRows.size())
                demote = &mouseRows;
            else if (kbRows.size() < mouseRows.size())
                demote = &kbRows;

            if (!demote)
                continue;
            for (int member : *demote)
                result[member].category = int(DeviceCategory::OtherInput);
        }
    }

    return result;
}

QString DeviceEnumerator::problemText(const DeviceInfo& device)
{
    switch (device.problemCode)
    {
        case 0:  return QObject::tr("This device is working properly.");
        case 1:  return QObject::tr("The device is not configured correctly.");
        case 10: return QObject::tr("The device cannot start.");
        case 12: return QObject::tr("Not enough resources are available.");
        case 14: return QObject::tr("A reboot is required to finish setting up this device.");
        case 18: return QObject::tr("The drivers must be reinstalled.");
        case 21: return QObject::tr("Windows is removing this device.");
        case 22: return QObject::tr("This device is disabled.");
        case 24: return QObject::tr("The device failed to start.");
        case 28: return QObject::tr("No drivers are installed for this device.");
        case 29: return QObject::tr("The device is disabled by firmware.");
        case 31: return QObject::tr("The device is not working properly; its drivers may need updating.");
        case 43: return QObject::tr("Windows has stopped this device because it reported problems.");
        case 45: return QObject::tr("The device is not connected.");
        default:
            return QObject::tr("Device problem (code %1).").arg(device.problemCode);
    }
}
