#include "DeviceManager.h"
#include "AppInfo.h"
#include "DeviceEnumerator.h"
#include "ThemeManager.h"

#include <QtWidgets/QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <shellapi.h>
#endif

#ifdef _WIN32
namespace
{
// Elevated single-shot helper: applies a device enable/disable and exits.
// Runs before any UI or the single-instance guard. Exit code encodes the
// CfgMgr result (0 success, 1 locate failure, 3 bad op, else 10+CONFIGRET).
int runElevatedDeviceOp(const QStringList& args)
{
    const QString op = args.at(1);
    if (args.size() < 3)
        return 3;
    const bool disabling = op == QLatin1String("--disable-dev");
    if (!disabling && op != QLatin1String("--enable-dev"))
        return 3;

    // Persist across replug/reboot (CONFIGFLAG_DISABLED) and never let the
    // veto UI surface - this process runs hidden, so a blocked dialog would
    // deadlock the operation instead of returning an error code.
    const ULONG kDisableFlags =
        CM_DISABLE_PERSIST | CM_DISABLE_UI_NOT_OK;
    CONFIGRET worst = CR_SUCCESS;

    // Diagnostic trail for disable/enable failures: one line per devnode
    // with its raw CONFIGRET, so the UI side can see exactly which node
    // refused and why.
    const QString logPath =
        QStandardPaths::writableLocation(QStandardPaths::TempLocation) +
        QStringLiteral("/dvc_helper_log.txt");
    QFile logFile(logPath);
    const bool logging = logFile.open(QIODevice::Append | QIODevice::Text);
    if (logging)
    {
        QTextStream ts(&logFile);
        ts << QStringLiteral("=== %1 op=%2 ===\n")
                  .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                       op);
    }

    // Applies every listed devnode in order; the UI sends leaves first
    // when disabling so composite parents are not vetoed by children.
    for (int i = 2; i < args.size(); ++i)
    {
        const std::wstring wideId = args.at(i).toStdWString();
        DEVINST devInst = 0;
        CONFIGRET cr;
        if (CM_Locate_DevNodeW(&devInst, const_cast<DEVINSTID_W>(wideId.c_str()),
                               CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
            continue;
        cr = disabling
            ? CM_Disable_DevNode(devInst, kDisableFlags)
            : CM_Enable_DevNode(devInst, 0);
        if (logging)
        {
            QTextStream ts(&logFile);
            ts << QStringLiteral("cr=0x%1 id=%2\n")
                      .arg(uint(cr), 8, 16, QLatin1Char('0'))
                      .arg(args.at(i));
        }
        if (cr != CR_SUCCESS && worst == CR_SUCCESS)
            worst = cr;
    }
    if (logging)
    {
        QTextStream ts(&logFile);
        ts << QStringLiteral("worst=0x%1\n").arg(uint(worst), 8, 16, QLatin1Char('0'));
        logFile.close();
    }
    return worst == CR_SUCCESS ? 0 : 10 + int(worst);
}

bool isProcessElevated()
{
    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        TOKEN_ELEVATION elevation = {};
        DWORD returned = 0;
        if (GetTokenInformation(token, TokenElevation,
                                &elevation, sizeof(elevation), &returned))
            elevated = elevation.TokenIsElevated;
        CloseHandle(token);
    }
    return elevated != FALSE;
}

int runDeviceDump(bool includeHidden)
{
    const QVector<DeviceInfo> devices =
        DeviceEnumerator::enumeratePresent(true, includeHidden);
    QString out;
    QTextStream stream(&out);
    for (const DeviceInfo& d : devices)
    {
        stream << "=== " << d.instanceId << "\n";
        stream << "  display : " << d.displayName << "\n";
        stream << "  physical: " << d.physicalName << "\n";
        stream << "  friendly: " << d.friendlyName << "\n";
        stream << "  desc    : " << d.description << "\n";
        stream << "  busReptd: " << d.busReportedDesc << "\n";
        stream << "  usb     : " << d.usbVendor << " | " << d.usbProduct
               << "  [" << d.usbVid << ":" << d.usbPid << "]\n";
        stream << "  location: " << d.location << "\n";
        stream << "  category: " << d.category << "\n";
        stream << "  parent  : " << d.parentId << "\n";
        stream << "  container: " << (d.containerId.isEmpty() ? QStringLiteral("(none)") : d.containerId) << "\n";
    }
    stream << "\n### container scan trace\n"
           << DeviceEnumerator::scanTraceText();
    const QString path = QDir::temp().absoluteFilePath(QStringLiteral("dvc_dump.txt"));
    QFile file(path);
    file.open(QIODevice::WriteOnly | QIODevice::Truncate);
    file.write(out.toUtf8());
    return 0;
}
}
#endif

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QLatin1String(AppInfo::kOrgName));
    QApplication::setApplicationName(QLatin1String(AppInfo::kAppName));
    QApplication::setApplicationDisplayName(QString());

#ifdef _WIN32
    {
        const QStringList args = QApplication::arguments();
        if (args.size() >= 3 &&
            (args.at(1) == QLatin1String("--disable-dev") ||
             args.at(1) == QLatin1String("--enable-dev")))
            return runElevatedDeviceOp(args);
    if (args.contains(QLatin1String("--dump-devices")))
        return runDeviceDump(args.contains(QLatin1String("--hidden")));

        // Optional elevated start: relaunch self via UAC when the setting
        // is on and this instance is still unelevated.
        const bool wantAdmin =
            QSettings().value(QStringLiteral("ui/startAsAdmin"), false).toBool();
        if (wantAdmin && !isProcessElevated())
        {
            SHELLEXECUTEINFOW sei = {};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb = L"runas";
            sei.lpFile = reinterpret_cast<const wchar_t*>(
                QCoreApplication::applicationFilePath().constData());
            const std::wstring params = L"--elevated-restart";
            sei.lpParameters = params.c_str();
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei))
                return 0;
            // UAC declined or failed: continue unelevated.
        }

        // Self-relaunch hand-off: give the previous instance time to
        // release its single-instance mutex before claiming it.
        if (args.contains(QLatin1String("--elevated-restart")))
        {
            for (int i = 0; i < 50; ++i)
            {
                HANDLE existing =
                    OpenMutexW(SYNCHRONIZE, FALSE,
                               L"Local\\polin-DeviceManager-Singleton");
                if (!existing)
                {
                    // An elevated owner denies us the open, but the mutex
                    // very much still exists.
                    if (GetLastError() != ERROR_ACCESS_DENIED)
                        break;
                    Sleep(150);
                    continue;
                }
                CloseHandle(existing);
                Sleep(150);
            }
        }
    }

    // Single-instance guard: named mutex + broadcast activation ping.
    HANDLE instanceMutex = CreateMutexW(nullptr, TRUE,
                                        L"Local\\polin-DeviceManager-Singleton");
    const DWORD mutexError = GetLastError();
    // An elevated instance's mutex denies us full access, but it still
    // exists - access denied must count as "already running".
    const bool alreadyRunning =
        (instanceMutex && mutexError == ERROR_ALREADY_EXISTS) ||
        (!instanceMutex && mutexError == ERROR_ACCESS_DENIED);
    if (alreadyRunning)
    {
        const UINT activateMsg =
            RegisterWindowMessageW(L"polin-DeviceManager-Activate");
        PostMessageW(HWND_BROADCAST, activateMsg, 0, 0);
        if (instanceMutex) CloseHandle(instanceMutex);
        return 0;
    }

    {
        QSettings runKey(
            QStringLiteral(
                "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
            QSettings::NativeFormat);
        const QString legacy = QLatin1String(AppInfo::kLegacyAppName);
        const QString current = QLatin1String(AppInfo::kAppName);
        if (runKey.contains(legacy))
        {
            const QString command = runKey.value(legacy).toString();
            runKey.remove(legacy);
            if (!runKey.contains(current))
                runKey.setValue(current, command);
        }
    }
#endif

    ThemeManager::apply();

    DeviceManager window;

    const bool startHidden =
        QSettings().value("ui/startMinimized", false).toBool();

    if (startHidden)
        window.hide();
    else
        window.show();

    const int exitCode = QApplication::exec();

#ifdef _WIN32
    if (instanceMutex) CloseHandle(instanceMutex);
#endif
    return exitCode;
}
