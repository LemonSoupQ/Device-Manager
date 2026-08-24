#include "ThemeManager.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QWindow>
#include <utility>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

namespace
{
QString g_customPath;                 // theme.qss next to the executable, if any
QString g_themesDir;
QFileSystemWatcher* g_watcher = nullptr;

struct ColorField { const char* key; QColor ThemePalette::* ptr; };
constexpr ColorField kColorFields[] = {
    { "window",     &ThemePalette::window     },
    { "surface",    &ThemePalette::surface    },
    { "surfaceAlt", &ThemePalette::surfaceAlt },
    { "border",     &ThemePalette::border     },
    { "text",       &ThemePalette::text       },
    { "textDim",    &ThemePalette::textDim    },
    { "accent",     &ThemePalette::accent     },
    { "accentSoft", &ThemePalette::accentSoft },
    { "danger",     &ThemePalette::danger     },
    { "warning",    &ThemePalette::warning    },
    { "success",    &ThemePalette::success    },
};

void syncNativeChrome()
{
    BOOL darkTitle = ThemeManager::current().isDark ? TRUE : FALSE;
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    const auto windows = QGuiApplication::topLevelWindows();
    for (QWindow* window : windows)
    {
        HWND hwnd = reinterpret_cast<HWND>(window->winId());
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE,
                              &darkTitle, sizeof(darkTitle));
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE,
                              &corner, sizeof(corner));
    }
}

QString builtInStyleSheet(const ThemePalette& p)
{
    QString qss = QStringLiteral(R"(
* {
    font-family: "Segoe UI Variable Text", "Segoe UI";
    font-size: 9pt;
    color: %TEXT%;
    selection-background-color: %ACCENT%;
}
QWidget, QMainWindow {
    background: %WINDOW%;
}
QWidget:disabled { color: %DIM%; }

/* ---------- title bar ---------- */
#titleBar {
    background: %WINDOW%;
    border-bottom: 1px solid %BORDER%;
}
#appLogo { color: %ACCENT%; font-size: 13pt; background: transparent; }
#appTitle {
    font-family: "Segoe UI Variable Display", "Segoe UI";
    font-size: 10pt;
    font-weight: 600;
    background: transparent;
}
QPushButton[chromeButton="true"] {
    background: transparent;
    border: none;
    border-radius: 6px;
    padding: 4px;
    min-width: 30px;
    min-height: 24px;
    color: %DIM%;
    font-size: 10pt;
}
QPushButton[chromeButton="true"]:hover {
    background: %SURFACE_ALT%;
    color: %TEXT%;
}
QPushButton[chromeButton="close"]:hover {
    background: %DANGER%;
    color: #ffffff;
}

/* ---------- toolbar row ---------- */
#toolbarRow { background: %WINDOW%; }
#searchFrame {
    background: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 7px;
}
#searchIcon {
    color: %DIM%;
    background: transparent;
    border: none;
    font-size: 11pt;
}
QLineEdit {
    background: transparent;
    border: none;
    padding: 5px 2px;
}

QPushButton[toolButton="true"] {
    background: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 7px;
    padding: 5px 12px;
    color: %TEXT_DIM%;
}
QPushButton[toolButton="true"]:hover {
    background: %SURFACE_ALT%;
    border-color: %ACCENT%;
    color: %TEXT%;
}
QPushButton[toolButton="true"]:pressed { background: %WINDOW%; }

/* ---------- device tree ---------- */
QTreeWidget {
    background: %WINDOW%;
    border: none;
    outline: none;
}
QTreeWidget::item {
    padding: 4px 2px;
    border-radius: 6px;
    margin: 1px 4px;
}
QTreeWidget::item:hover { background: %SURFACE_ALT%; }
QTreeWidget::item:selected {
    background: %ACCENT_SOFT%;
    color: %TEXT%;
}
QTreeWidget::branch { background: transparent; }

/* ---------- details card ---------- */
#detailsCard {
    background: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 10px;
}
#detailsHeader {
    font-family: "Segoe UI Variable Display", "Segoe UI";
    font-size: 10.5pt;
    font-weight: 600;
    background: transparent;
}
#detailsSubtitle {
    font-size: 8.5pt;
    color: %DIM%;
    background: transparent;
}
QLabel[detailKey="true"]   { color: %DIM%;     background: transparent; }
QLabel[detailValue="true"] { color: %TEXT%;    background: transparent; }

#statusStrip { background: %WINDOW%; border-top: 1px solid %BORDER%; }
#statusText  { background: transparent; color: %DIM%; }

/* ---------- menus ---------- */
QMenu {
    background: %SURFACE%;
    border: 1px solid %BORDER%;
    border-radius: 8px;
    padding: 5px;
}
QMenu::item {
    padding: 5px 22px 5px 10px;
    border-radius: 5px;
    background: transparent;
}
QMenu::item:selected { background: %ACCENT_SOFT%; color: %TEXT%; }
QMenu::separator {
    height: 1px;
    background: %BORDER%;
    margin: 5px 8px;
}

/* ---------- misc ---------- */
QToolTip {
    background: %SURFACE_ALT%;
    color: %TEXT%;
    border: 1px solid %BORDER%;
    padding: 4px 8px;
    border-radius: 4px;
}
QSplitter::handle { background: transparent; }

QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 2px;
}
QScrollBar::handle:vertical {
    background: %SURFACE_ALT%;
    border-radius: 3px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover { background: %BORDER%; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QScrollBar:horizontal {
    background: transparent;
    height: 10px;
    margin: 2px;
}
QScrollBar::handle:horizontal {
    background: %SURFACE_ALT%;
    border-radius: 3px;
    min-width: 24px;
}
)");

    struct Replacement { const char* key; const QColor& value; };
    const Replacement replacements[] = {
        { "%WINDOW%",      p.window     },
        { "%SURFACE%",     p.surface    },
        { "%SURFACE_ALT%", p.surfaceAlt },
        { "%BORDER%",      p.border     },
        { "%TEXT%",        p.text       },
        { "%TEXT_DIM%",    p.textDim    },
        { "%DIM%",         p.textDim    },
        { "%ACCENT%",      p.accent     },
        { "%ACCENT_SOFT%", p.accentSoft },
        { "%DANGER%",      p.danger     },
        { "%WARNING%",     p.warning    },
        { "%SUCCESS%",     p.success    },
    };
    for (const auto& r : replacements)
        qss.replace(QLatin1String(r.key), r.value.name(QColor::HexRgb));
    return qss;
}

// One-time migration: user themes saved under the previous app folder name
// (before the "Dvc Manager" rename) are copied to the new location.
void migrateLegacyThemes()
{
    const QString legacyBase =
        qEnvironmentVariable("LOCALAPPDATA") + "/polin/Device Manager/themes";
    const QDir legacyDir(legacyBase);
    if (!legacyDir.exists())
        return;

    const QString newBase = ThemeManager::themesDir();
    if (QDir(newBase).exists())
        return;   // already migrated or in active use

    QDir().mkpath(newBase);
    const QStringList files =
        legacyDir.entryList({ "*.json" }, QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (const QString& file : files)
        QFile::copy(legacyDir.filePath(file), newBase + "/" + file);
}

QString sanitizedFileName(QString name)
{
    static const QString invalid = QStringLiteral("\\/:*?\"<>|");
    for (const QChar c : invalid)
        name.remove(c, Qt::CaseSensitive);
    return name.trimmed();
}
} // namespace

// ---------------------------------------------------------------------------
// Built-in presets
// ---------------------------------------------------------------------------
ThemePalette ThemePalette::dark()
{
    ThemePalette p;
    p.name = "Dark"; p.isDark = true;
    p.window = "#16171c"; p.surface = "#1f2128"; p.surfaceAlt = "#282b34"; p.border = "#2c2f39";
    p.text = "#e8eaef";   p.textDim = "#8b90a0"; p.accent = "#4da3ff";     p.accentSoft = "#20334a";
    p.danger = "#ff5d68"; p.warning = "#ffb454"; p.success = "#41d98d";
    return p;
}

ThemePalette ThemePalette::violet()
{
    ThemePalette p;
    p.name = "Violet"; p.isDark = true;
    p.window = "#191627"; p.surface = "#211d31"; p.surfaceAlt = "#2b2640"; p.border = "#332d4a";
    p.text = "#ece9f8";   p.textDim = "#9c94b8"; p.accent = "#b388ff";     p.accentSoft = "#32264d";
    p.danger = "#ff6b81"; p.warning = "#ffc46b"; p.success = "#7ce8a8";
    return p;
}

ThemePalette ThemePalette::nord()
{
    ThemePalette p;
    p.name = "Nord"; p.isDark = true;
    p.window = "#242933"; p.surface = "#2e3440"; p.surfaceAlt = "#3b4252"; p.border = "#434c5e";
    p.text = "#eceff4";   p.textDim = "#8f98ab"; p.accent = "#88c0d0";     p.accentSoft = "#3b4757";
    p.danger = "#bf616a"; p.warning = "#ebcb8b"; p.success = "#a3be8c";
    return p;
}

ThemePalette ThemePalette::black()
{
    ThemePalette p;
    p.name = "Black"; p.isDark = true;
    p.window = "#000000"; p.surface = "#0d0d0f"; p.surfaceAlt = "#17171a"; p.border = "#232327";
    p.text = "#f2f2f4";   p.textDim = "#85858d"; p.accent = "#00d4aa";     p.accentSoft = "#0b2b25";
    p.danger = "#ff4d5e"; p.warning = "#ffb020"; p.success = "#2fd571";
    return p;
}

ThemePalette ThemePalette::light()
{
    ThemePalette p;
    p.name = "Light"; p.isDark = false;
    p.window = "#f7f8fa"; p.surface = "#ffffff"; p.surfaceAlt = "#eceef2"; p.border = "#e2e4e9";
    p.text = "#23262e";   p.textDim = "#78808f"; p.accent = "#0a72d0";     p.accentSoft = "#dbeafe";
    p.danger = "#dc2626"; p.warning = "#d97706"; p.success = "#16a34a";
    return p;
}

ThemePalette ThemePalette::rose()
{
    ThemePalette p;
    p.name = "Rose"; p.isDark = false;
    p.window = "#faf5f2"; p.surface = "#ffffff"; p.surfaceAlt = "#f2ebe6"; p.border = "#e8ded7";
    p.text = "#3b3237";   p.textDim = "#96868f"; p.accent = "#d169a5";     p.accentSoft = "#fbe4ee";
    p.danger = "#cf3f4f"; p.warning = "#d98324"; p.success = "#3f9e63";
    return p;
}

QVector<ThemePalette> ThemeManager::builtinThemes()
{
    return { ThemePalette::dark(), ThemePalette::violet(), ThemePalette::nord(),
             ThemePalette::black(), ThemePalette::light(), ThemePalette::rose() };
}

// ---------------------------------------------------------------------------
// JSON serialization
// ---------------------------------------------------------------------------
ThemePalette ThemeManager::fromJson(const QByteArray& data, bool* ok)
{
    if (ok) *ok = false;

    QJsonObject obj = QJsonDocument::fromJson(data).object();
    if (obj.isEmpty())
        return {};

    // Start from the matching baseline so missing keys still look right.
    ThemePalette p = obj.value("dark").toBool(true) ? ThemePalette::dark()
                                                    : ThemePalette::light();
    for (const ColorField& field : kColorFields)
    {
        const QString value = obj.value(QLatin1String(field.key)).toString();
        if (!value.isEmpty())
        {
            const QColor parsed(value);
            if (parsed.isValid())
                p.*field.ptr = parsed;
        }
    }
    p.name = obj.value("name").toString();
    if (ok) *ok = true;
    return p;
}

QByteArray ThemeManager::toJson(const ThemePalette& palette)
{
    QJsonObject obj;
    obj.insert("name", palette.name);
    obj.insert("dark", palette.isDark);
    for (const ColorField& field : kColorFields)
        obj.insert(QLatin1String(field.key), (palette.*field.ptr).name(QColor::HexRgb));
    return QJsonDocument(obj).toJson(QJsonDocument::Indented);
}

// ---------------------------------------------------------------------------
// Storage + application
// ---------------------------------------------------------------------------
QString ThemeManager::themesDir()
{
    if (g_themesDir.isEmpty())
    {
        g_themesDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                      + "/themes";
    }
    return g_themesDir;
}

void ThemeManager::rescanUserThemes()
{
    s_userThemes.clear();
    QDir dir(themesDir());
    dir.mkpath(QStringLiteral("."));

    const QStringList files =
        dir.entryList({ "*.json" }, QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (const QString& file : files)
    {
        QFile f(dir.filePath(file));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        bool ok = false;
        ThemePalette palette = fromJson(f.readAll(), &ok);
        if (!ok || palette.name.isEmpty())
            palette.name = file.chopped(5); // strip ".json"
        s_userThemes.append(palette);
    }
}

bool ThemeManager::saveUserTheme(const ThemePalette& palette, QString* errorMessage)
{
    QDir().mkpath(themesDir());
    const QString fileName = sanitizedFileName(palette.name);
    if (fileName.isEmpty())
    {
        if (errorMessage) *errorMessage = QObject::tr("Theme has no usable name.");
        return false;
    }

    QFile f(themesDir() + "/" + fileName + ".json");
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        if (errorMessage) *errorMessage = f.errorString();
        return false;
    }
    f.write(toJson(palette));
    rescanUserThemes();
    return true;
}

void ThemeManager::installStyleSheet()
{
    QFile custom(g_customPath);
    if (g_customPath.isEmpty() || !custom.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        qApp->setStyleSheet(builtInStyleSheet(s_current));
        return;
    }
    qApp->setStyleSheet(QString::fromUtf8(custom.readAll()));
}

void ThemeManager::applyTheme(const ThemePalette& palette)
{
    s_current = palette;
    QSettings settings;
    settings.setValue("ui/themeName", palette.name);

    installStyleSheet();
    syncNativeChrome();
}

void ThemeManager::polishTopLevelWindows()
{
    syncNativeChrome();
}

void ThemeManager::apply()
{
    g_themesDir.clear();
    g_customPath = QCoreApplication::applicationDirPath() + "/theme.qss";

    migrateLegacyThemes();
    rescanUserThemes();

    // Resolve saved selection: user themes first, then built-ins.
    QSettings settings;
    QString wanted = settings.value("ui/themeName").toString();

    // One-time migration from the old dark/light boolean.
    if (wanted.isEmpty() && settings.contains("ui/dark"))
    {
        wanted = settings.value("ui/dark").toBool() ? "Dark" : "Light";
        settings.remove("ui/dark");
    }
    if (wanted.isEmpty())
        wanted = ThemePalette::dark().name;

    bool found = false;
    for (const ThemePalette& p : std::as_const(s_userThemes))
        if (p.name == wanted) { s_current = p; found = true; break; }
    if (!found)
        for (const ThemePalette& p : builtinThemes())
            if (p.name == wanted) { s_current = p; found = true; break; }
    if (!found)
        s_current = ThemePalette::dark();

    // Watchers: hot-reload user theme edits and the optional raw override.
    if (!g_watcher)
    {
        g_watcher = new QFileSystemWatcher(qApp);
        QObject::connect(g_watcher, &QFileSystemWatcher::directoryChanged,
                         g_watcher, [](const QString&) {
                             rescanUserThemes();
                             installStyleSheet(); // re-render current theme
                         });
        QObject::connect(g_watcher, &QFileSystemWatcher::fileChanged,
                         g_watcher, [](const QString&) { installStyleSheet(); });
    }
    const QString dirPath = themesDir();
    QDir().mkpath(dirPath);
    if (!g_watcher->directories().contains(dirPath))
        g_watcher->addPath(dirPath);
    if (!g_customPath.isEmpty() && QFile::exists(g_customPath)
        && !g_watcher->files().contains(g_customPath))
        g_watcher->addPath(g_customPath);

    installStyleSheet();
    syncNativeChrome();
}
