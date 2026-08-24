#include "DeviceManager.h"
#include "AppInfo.h"
#include "DeviceIcons.h"
#include "ThemeManager.h"
#include "UsbIds.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QEasingCurve>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSet>
#include <QShortcut>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbt.h>
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")
#endif

namespace
{
constexpr int kRoleIsGroup      = Qt::UserRole;
constexpr int kRoleDeviceIndex  = Qt::UserRole + 1;
constexpr int kRoleContextLine  = Qt::UserRole + 2;
constexpr int kRoleIsSystem     = Qt::UserRole + 3;

QString haystackFor(const DeviceInfo& d)
{
    return (d.displayName + QLatin1Char(' ') + d.classDescription + QLatin1Char(' ') +
            d.className + QLatin1Char(' ') + d.instanceId + QLatin1Char(' ') +
            d.manufacturer + QLatin1Char(' ') + d.usbVendor + QLatin1Char(' ') +
            d.usbProduct).toLower();
}

QString groupingLabel(int mode)
{
    switch (mode)
    {
        case 0:  return QObject::tr("By Type");
        case 1:  return QObject::tr("By Class");
        default: return QObject::tr("Flat List");
    }
}

enum class Glyph { Moon, Gear, Help, Dash, Square, Restore, X };

QPixmap renderGlyph(Glyph glyph, const ThemePalette& palette, const QColor& color)
{
    QPixmap canvas(64, 64);
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);

    QPen pen(color, 5.0);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    switch (glyph)
    {
        case Glyph::Moon:
        {
            QPainterPath crescent;
            crescent.addEllipse(QPointF(30, 34), 20, 20);
            QPainterPath cutter;
            cutter.addEllipse(QPointF(40, 26), 17, 17);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawPath(crescent.subtracted(cutter));
            break;
        }
        case Glyph::Gear:
        {
            QPainterPath gear;
            gear.addEllipse(QPointF(32, 32), 15.5, 15.5);
            for (int i = 0; i < 8; ++i)
            {
                QTransform t;
                t.translate(32, 32);
                t.rotate(i * 45.0);
                QPainterPath tooth;
                tooth.addRoundedRect(QRectF(-3.6, -24.0, 7.2, 11.0), 2.4, 2.4);
                gear = gear.united(t.map(tooth));
            }
            QPainterPath hole;
            hole.addEllipse(QPointF(32, 32), 6.8, 6.8);
            gear = gear.subtracted(hole);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawPath(gear);
            break;
        }
        case Glyph::Help:
        {
            QFont font = painter.font();
            font.setPixelSize(38);
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(QRect(0, 0, 64, 64), Qt::AlignCenter,
                             QStringLiteral("?"));
            break;
        }
        case Glyph::Dash:
            painter.drawLine(QPointF(18, 32), QPointF(46, 32));
            break;
        case Glyph::Square:
            painter.drawRoundedRect(QRectF(16, 16, 32, 32), 4, 4);
            break;
        case Glyph::Restore:
        {
            QPainterPath back;
            back.moveTo(22, 22);
            back.lineTo(22, 14);
            back.lineTo(50, 14);
            back.lineTo(50, 42);
            back.lineTo(42, 42);
            painter.drawPath(back);
            painter.setBrush(palette.window);
            painter.drawRoundedRect(QRectF(14, 22, 28, 28), 3, 3);
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(14, 22, 28, 28), 3, 3);
            break;
        }
        case Glyph::X:
            painter.drawLine(QPointF(19, 19), QPointF(45, 45));
            painter.drawLine(QPointF(45, 19), QPointF(19, 45));
            break;
    }
    painter.end();
    canvas.setDevicePixelRatio(2.0);
    return canvas;
}

QIcon chromeIcon(Glyph glyph, const ThemePalette& palette, bool activeWhite = false)
{
    const QColor normalColor = palette.textDim;
    const QColor activeColor = activeWhite ? QColor(Qt::white) : palette.text;
    QIcon icon;
    icon.addPixmap(renderGlyph(glyph, palette, normalColor), QIcon::Normal);
    icon.addPixmap(renderGlyph(glyph, palette, activeColor), QIcon::Active);
    icon.addPixmap(renderGlyph(glyph, palette, activeColor), QIcon::Selected);
    return icon;
}

QMap<const void*, qint64> g_popupClosedAt;

bool processIsElevated()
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

QString opFailureText(int code)
{
    switch (code)
    {
        case 0: return {};
        case 1: return QObject::tr("Device instance could not be located.");
        case 3: return QObject::tr("Unsupported operation.");
        default: break;
    }
    if (code < 10)
        return QObject::tr("Helper exited abnormally (code %1).").arg(code);
    switch (code - 10)
    {
        case 0x05: return QObject::tr("Invalid device instance.");
        case 0x0D: return QObject::tr("Device is not present anymore.");
        case 0x13: return QObject::tr("Configuration manager failure.");
        case 0x17: return QObject::tr("Removal vetoed - a driver or app is using the device. Close it and retry.");
        case 0x26: return QObject::tr("This devnode cannot be disabled that way.");
        case 0x33: return QObject::tr("Access denied - administrator rights required.");
        default: break;
    }
    return QObject::tr("Configuration manager error 0x%1.")
        .arg(code - 10, 2, 16, QLatin1Char('0'));
}

void stampPopupClosed(const QWidget* anchor)
{
    g_popupClosedAt.insert(anchor, QDateTime::currentMSecsSinceEpoch());
}

bool popupJustToggled(const QWidget* anchor)
{
    const auto it = g_popupClosedAt.constFind(anchor);
    if (it == g_popupClosedAt.constEnd())
        return false;
    return QDateTime::currentMSecsSinceEpoch() - it.value() < 350;
}

// --- autostart (HKCU Run key; per-user, no admin) ---
constexpr wchar_t kRunKeyPath[] =
    L"HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool autoStartEnabled()
{
    QSettings runKey(QString::fromWCharArray(kRunKeyPath), QSettings::NativeFormat);
    return runKey.contains(QLatin1String(AppInfo::kAppName));
}

void setAutoStart(bool enabled)
{
    QSettings runKey(QString::fromWCharArray(kRunKeyPath), QSettings::NativeFormat);
    if (enabled)
        runKey.setValue(QLatin1String(AppInfo::kAppName),
                        QStringLiteral("\"%1\"").arg(QCoreApplication::applicationFilePath()));
    else
        runKey.remove(QLatin1String(AppInfo::kAppName));
}

// --- app icon: painted logo, no asset files needed ---
QIcon makeAppIcon(const ThemePalette& palette)
{
    QPixmap pixmap(64, 64);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);

    painter.setPen(Qt::NoPen);
    painter.setBrush(palette.surface);
    painter.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
    QPen borderPen(palette.border, 3);
    painter.setPen(borderPen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(3.5, 3.5, 57, 57), 13, 13);

    painter.setPen(palette.accent);
    QFont font = painter.font();
    font.setPixelSize(38);
    font.setBold(true);
    painter.setFont(font);
    painter.drawText(QRect(0, 0, 64, 64), Qt::AlignCenter, QStringLiteral("\u25C8"));
    painter.end();

    return QIcon(pixmap);
}

// --- theme-from-image: dominant color extraction ---
struct RgbCluster { int r = 0, g = 0, b = 0, count = 0; };

QColor blendColors(const QColor& base, const QColor& over, double amount)
{
    return QColor(int(base.red()   * (1 - amount) + over.red()   * amount),
                  int(base.green() * (1 - amount) + over.green() * amount),
                  int(base.blue()  * (1 - amount) + over.blue()  * amount));
}

QColor hslColor(int hue, double saturation, double lightness)
{
    return QColor::fromHsl(((hue % 360) + 360) % 360,
                           int(std::clamp(saturation, 0.0, 1.0) * 255),
                           int(std::clamp(lightness, 0.0, 1.0) * 255));
}

ThemePalette derivePaletteFromImage(const QImage& image, bool darkBase)
{
    // Downscale hard: we only need statistical colors, not detail.
    QImage sample = image.convertToFormat(QImage::Format_RGB32)
                        .scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (sample.isNull())
        return darkBase ? ThemePalette::dark() : ThemePalette::light();

    std::vector<QRgb> pixels;
    pixels.reserve(sample.width() * sample.height());
    for (int y = 0; y < sample.height(); ++y)
        for (int x = 0; x < sample.width(); ++x)
            pixels.push_back(sample.pixel(x, y));

    // K-means (k=6) in RGB space.
    constexpr int kClusters = 6, kIterations = 8;
    std::vector<QColor> centers;
    for (int i = 0; i < kClusters; ++i)
        centers.push_back(QRgb(pixels[pixels.size() * i / kClusters]));

    std::vector<RgbCluster> clusters(kClusters);
    for (int iter = 0; iter < kIterations; ++iter)
    {
        for (auto& c : clusters) c = {};
        std::vector<int> assignment(pixels.size(), 0);

        for (size_t i = 0; i < pixels.size(); ++i)
        {
            const QColor pixel(pixels[i]);
            int best = 0, bestDist = INT_MAX;
            for (int c = 0; c < kClusters; ++c)
            {
                const int dr = pixel.red()   - centers[c].red();
                const int dg = pixel.green() - centers[c].green();
                const int db = pixel.blue()  - centers[c].blue();
                const int dist = dr * dr + dg * dg + db * db;
                if (dist < bestDist) { bestDist = dist; best = c; }
            }
            assignment[i] = best;
            auto& cl = clusters[best];
            cl.r += pixel.red(); cl.g += pixel.green(); cl.b += pixel.blue(); ++cl.count;
        }
        for (int c = 0; c < kClusters; ++c)
        {
            if (clusters[c].count > 0)
                centers[c] = QColor(clusters[c].r / clusters[c].count,
                                    clusters[c].g / clusters[c].count,
                                    clusters[c].b / clusters[c].count);
        }
        if (iter == kIterations - 2) break; // final assignment kept in `clusters`
    }

    // Re-run one assignment pass so `clusters` matches the final centers.
    for (auto& c : clusters) c = {};
    for (const QRgb raw : pixels)
    {
        const QColor pixel(raw);
        int best = 0, bestDist = INT_MAX;
        for (int c = 0; c < kClusters; ++c)
        {
            const int dr = pixel.red()   - centers[c].red();
            const int dg = pixel.green() - centers[c].green();
            const int db = pixel.blue()  - centers[c].blue();
            const int dist = dr * dr + dg * dg + db * db;
            if (dist < bestDist) { bestDist = dist; best = c; }
        }
        auto& cl = clusters[best];
        cl.r += pixel.red(); cl.g += pixel.green(); cl.b += pixel.blue(); ++cl.count;
    }

    // Accent: biggest cluster weighted by saturation (vibrancy).
    int bestCluster = -1;
    double bestScore = -1.0;
    for (const auto& c : clusters)
    {
        if (c.count == 0) continue;
        const QColor color(c.r / c.count, c.g / c.count, c.b / c.count);
        const double score = double(c.count) * color.saturationF();
        if (score > bestScore) { bestScore = score; bestCluster = int(&c - clusters.data()); }
    }

    int accentHue = 215;
    double accentSat = 0.55;
    if (bestCluster >= 0)
    {
        const QColor accentRaw(centers[bestCluster]);
        accentHue = accentRaw.hue() >= 0 ? accentRaw.hue() : accentHue;
        accentSat = std::clamp(double(accentRaw.saturationF()) * 1.35, 0.45, 0.85);
    }
    else
    {
        accentSat = 0.55;
    }

    // Assemble the palette around that hue.
    ThemePalette p;
    p.isDark = darkBase;
    if (darkBase)
    {
        p.window     = hslColor(accentHue, 0.14, 0.095);
        p.surface    = hslColor(accentHue, 0.15, 0.135);
        p.surfaceAlt = hslColor(accentHue, 0.16, 0.180);
        p.border     = hslColor(accentHue, 0.17, 0.225);
        p.text       = hslColor(accentHue, 0.08, 0.930);
        p.textDim    = hslColor(accentHue, 0.12, 0.600);
        p.accent     = hslColor(accentHue, accentSat, 0.640);
        p.danger     = hslColor(355, accentSat, 0.650);
        p.warning    = hslColor(38,  accentSat, 0.620);
        p.success    = hslColor(145, accentSat, 0.580);
        p.accentSoft = blendColors(p.window, p.accent, 0.24);
    }
    else
    {
        p.window     = hslColor(accentHue, 0.10, 0.970);
        p.surface    = QColor(255, 255, 255);
        p.surfaceAlt = hslColor(accentHue, 0.12, 0.930);
        p.border     = hslColor(accentHue, 0.13, 0.880);
        p.text       = hslColor(accentHue, 0.18, 0.170);
        p.textDim    = hslColor(accentHue, 0.10, 0.470);
        p.accent     = hslColor(accentHue, accentSat, 0.420);
        p.danger     = hslColor(355, accentSat, 0.480);
        p.warning    = hslColor(32,  accentSat, 0.470);
        p.success    = hslColor(145, accentSat, 0.400);
        p.accentSoft = blendColors(p.surface, p.accent, 0.16);
    }
    return p;
}
} // namespace

// ---------------------------------------------------------------------------
// Animated menu popup: fade + slide instead of Windows' abrupt appear.
// ---------------------------------------------------------------------------
void popupAnimated(QMenu* menu, const QPoint& globalPos, const QWidget* anchor)
{
    menu->setAttribute(Qt::WA_DeleteOnClose);
    if (anchor)
        QObject::connect(menu, &QMenu::aboutToHide, menu,
                         [anchor] { stampPopupClosed(anchor); });

    auto* fade = new QGraphicsOpacityEffect(menu);
    fade->setOpacity(0.0);
    menu->setGraphicsEffect(fade);

    auto* opacityAnim = new QPropertyAnimation(fade, QByteArray("opacity"), menu);
    opacityAnim->setDuration(120);
    opacityAnim->setStartValue(0.0);
    opacityAnim->setEndValue(1.0);
    opacityAnim->setEasingCurve(QEasingCurve::OutCubic);

    auto* slideAnim = new QPropertyAnimation(menu, QByteArray("pos"), menu);
    slideAnim->setDuration(140);
    slideAnim->setStartValue(globalPos + QPoint(0, -6));
    slideAnim->setEndValue(globalPos);
    slideAnim->setEasingCurve(QEasingCurve::OutCubic);

    menu->move(globalPos + QPoint(0, -6));
    menu->show();
    opacityAnim->start(QAbstractAnimation::DeleteWhenStopped);
    slideAnim->start(QAbstractAnimation::DeleteWhenStopped);
}

// ---------------------------------------------------------------------------
// ChromeButton: title-bar button with a smooth hover color transition.
// ---------------------------------------------------------------------------
class ChromeButton : public QPushButton
{
public:
    ChromeButton(bool closeStyle, QWidget* parent)
        : QPushButton(parent), m_closeStyle(closeStyle)
    {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void enterEvent(QEnterEvent* event) override
    {
        QPushButton::enterEvent(event);
        animateTo(1.0);
    }

    void leaveEvent(QEvent* event) override
    {
        QPushButton::leaveEvent(event);
        animateTo(0.0);
    }

private:
    void animateTo(double target)
    {
        if (!m_anim)
        {
            m_anim = new QVariantAnimation(this);
            m_anim->setDuration(120);
            connect(m_anim, &QVariantAnimation::valueChanged, this,
                    [this](const QVariant& value) { applyTint(value.toDouble()); });
        }
        m_anim->stop();
        m_anim->setStartValue(m_tint);
        m_anim->setEndValue(target);
        m_anim->start();
    }

    void applyTint(double t)
    {
        m_tint = t;
        const ThemePalette& palette = ThemeManager::current();
        const QColor background = blendColors(
            palette.window, m_closeStyle ? palette.danger : palette.surfaceAlt, t);
        const QColor foreground = blendColors(
            palette.textDim, m_closeStyle ? QColor(Qt::white) : palette.text, t);
        setStyleSheet(QStringLiteral(
                          "QPushButton { background:%1; border:none; border-radius:6px;"
                          "padding:4px; min-width:30px; min-height:24px;"
                          "color:%2; font-size:10pt; }")
                          .arg(background.name(QColor::HexRgb),
                               foreground.name(QColor::HexRgb)));
    }

    QVariantAnimation* m_anim       = nullptr;
    double             m_tint       = 0.0;
    bool               m_closeStyle = false;
};

// ---------------------------------------------------------------------------
// Grip: invisible strips along the window edges that make the frameless
// window resizable via native system resize.
// ---------------------------------------------------------------------------
class Grip : public QWidget
{
public:
    Grip(QWidget* window, Qt::Edges edges)
        : QWidget(window), m_window(window), m_edges(edges)
    {
        setCursor(cursorFor(edges));
    }

    static constexpr int thickness() { return 6; }
    static constexpr int cornerSize() { return 14; }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && m_window->windowHandle())
            m_window->windowHandle()->startSystemResize(m_edges);
    }

private:
    static Qt::CursorShape cursorFor(Qt::Edges edges)
    {
        const bool horizontal = edges & (Qt::LeftEdge | Qt::RightEdge);
        const bool vertical   = edges & (Qt::TopEdge  | Qt::BottomEdge);
        if (horizontal && vertical)
            return (edges == (Qt::LeftEdge | Qt::TopEdge) ||
                    edges == (Qt::RightEdge | Qt::BottomEdge))
                       ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor;
        return horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor;
    }

    QWidget*  m_window;
    Qt::Edges m_edges;
};

// ---------------------------------------------------------------------------
// TitleBar: custom chrome for the frameless window - drag, double-click to
// maximize, theme picker, GitHub link and window controls.
// ---------------------------------------------------------------------------
class TitleBar : public QFrame
{
public:
    explicit TitleBar(DeviceManager* window)
        : QFrame(window), m_window(window)
    {
        setObjectName(QStringLiteral("titleBar"));
        setFixedHeight(42);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(16, 0, 8, 0);
        layout->setSpacing(6);

        auto* logo = new QLabel(this);
        logo->setText(QStringLiteral("\u25C8")); // ◈
        logo->setObjectName(QStringLiteral("appLogo"));

        auto* title = new QLabel(QLatin1String(AppInfo::kAppName), this);
        title->setObjectName(QStringLiteral("appTitle"));

        layout->addWidget(logo);
        layout->addWidget(title);
        layout->addStretch();

        m_themeButton = makeButton(Glyph::Moon, false);
        m_themeButton->setToolTip(tr("Themes"));
        connect(m_themeButton, &QPushButton::clicked, this, [this] {
            if (!popupJustToggled(m_themeButton))
                showThemeMenu();
        });

        m_settingsButton = makeButton(Glyph::Gear, false);
        m_settingsButton->setToolTip(tr("Settings"));
        connect(m_settingsButton, &QPushButton::clicked, this, [this] {
            if (!popupJustToggled(m_settingsButton))
                showSettingsMenu();
        });

        auto* helpButton = makeButton(Glyph::Help, false);
        m_helpButton = helpButton;
        helpButton->setToolTip(tr("GitHub"));
        connect(helpButton, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(QUrl(QLatin1String(AppInfo::kRepoUrl)));
        });

        auto* minButton = makeButton(Glyph::Dash, false);
        m_minButton = minButton;
        minButton->setToolTip(tr("Minimize"));
        connect(minButton, &QPushButton::clicked, this, [this] { m_window->showMinimized(); });

        m_maximizeButton = makeButton(Glyph::Square, false);
        m_maximizeButton->setToolTip(tr("Maximize"));
        connect(m_maximizeButton, &QPushButton::clicked, this, [this] { toggleMaximize(); });

        auto* closeButton = makeButton(Glyph::X, true);
        m_closeButton = closeButton;
        closeButton->setToolTip(tr("Close"));
        connect(closeButton, &QPushButton::clicked, this, [this] { m_window->close(); });

        const std::initializer_list<QPushButton*> buttons = {
            m_themeButton, m_settingsButton, helpButton,
            minButton, m_maximizeButton, closeButton };
        for (QPushButton* button : buttons)
            layout->addWidget(button);

        refreshIcons();
    }

    void syncMaximizeGlyph()
    {
        const bool maximized = m_window->isMaximized();
        if (m_maximizeGlyph == maximized)
            return;
        m_maximizeGlyph = maximized;
        refreshIcons();
    }

    void refreshIcons()
    {
        const ThemePalette& palette = ThemeManager::current();
        m_themeButton->setIcon(chromeIcon(Glyph::Moon, palette));
        m_settingsButton->setIcon(chromeIcon(Glyph::Gear, palette));
        m_helpButton->setIcon(chromeIcon(Glyph::Help, palette));
        m_minButton->setIcon(chromeIcon(Glyph::Dash, palette));
        m_maximizeButton->setIcon(
            chromeIcon(m_window->isMaximized() ? Glyph::Restore : Glyph::Square, palette));
        m_closeButton->setIcon(chromeIcon(Glyph::X, palette, true));
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && !m_window->isMaximized())
        {
            if (auto* handle = m_window->windowHandle())
                handle->startSystemMove();
        }
        QFrame::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        toggleMaximize();
        QFrame::mouseDoubleClickEvent(event);
    }

private:
    ChromeButton* makeButton(Glyph glyph, bool closeStyle)
    {
        auto* button = new ChromeButton(closeStyle, this);
        button->setProperty("chromeButton", true);
        button->setIcon(chromeIcon(glyph, ThemeManager::current(), closeStyle));
        button->setIconSize(QSize(16, 16));
        return button;
    }

    void buildThemeMenu(QMenu& menu)
    {
        auto* group = new QActionGroup(&menu);
        group->setExclusive(true);

        const QString currentName = ThemeManager::current().name;
        auto addEntries = [this, &menu, &group, &currentName](const QVector<ThemePalette>& themes) {
            for (const ThemePalette& theme : themes)
            {
                QAction* action = menu.addAction(theme.name.isEmpty()
                                                     ? tr("(unnamed)") : theme.name);
                action->setCheckable(true);
                action->setChecked(theme.name == currentName);
                group->addAction(action);
                connect(action, &QAction::triggered, this,
                        [this, theme] { ThemeManager::applyTheme(theme); });
            }
        };

        addEntries(ThemeManager::builtinThemes());
        if (!ThemeManager::userThemes().isEmpty())
        {
            menu.addSeparator();
            addEntries(ThemeManager::userThemes());
        }

        menu.addSeparator();
        menu.addAction(tr("Save Current As\u2026"), this, [this] { m_window->saveCurrentThemeAs(); });
        menu.addAction(tr("New Theme from Image\u2026"), this, [this] { m_window->createThemeFromImage(); });
        menu.addAction(tr("Open Themes Folder"), this, [this] { m_window->openThemesFolder(); });
    }

    void showThemeMenu()
    {
        auto* menu = new QMenu(this);
        buildThemeMenu(*menu);
        popupAnimated(menu, m_themeButton->mapToGlobal(QPoint(0, height() + 4)),
                      m_themeButton);
    }

    void showSettingsMenu()
    {
        auto* menu = new QMenu(this);

        QAction* autostartAction = menu->addAction(tr("Start with Windows"));
        autostartAction->setCheckable(true);
        autostartAction->setChecked(autoStartEnabled());
        connect(autostartAction, &QAction::toggled, this,
                [](bool on) { setAutoStart(on); });

        QAction* hiddenAction = menu->addAction(tr("Start minimized to tray"));
        hiddenAction->setCheckable(true);
        QSettings settings;
        hiddenAction->setChecked(settings.value("ui/startMinimized", false).toBool());
        connect(hiddenAction, &QAction::toggled, this, [](bool on) {
            QSettings s;
            s.setValue("ui/startMinimized", on);
        });

        QAction* adminAction = menu->addAction(tr("Start as administrator"));
        adminAction->setCheckable(true);
        adminAction->setChecked(settings.value("ui/startAsAdmin", false).toBool());
        connect(adminAction, &QAction::toggled, this, [this](bool on) {
            QSettings s;
            s.setValue(QStringLiteral("ui/startAsAdmin"), on);
            if (m_window)
                m_window->relaunchWithElevation(on);
        });

        if (!processIsElevated())
        {
            menu->addSeparator();
            QAction* runAdminAction = menu->addAction(tr("Run as administrator"));
            connect(runAdminAction, &QAction::triggered, this, [this] {
                if (m_window)
                    m_window->relaunchWithElevation(true);
            });
        }

        menu->addSeparator();

        QAction* contextLineAction = menu->addAction(tr("Show context line in device list"));
        contextLineAction->setCheckable(true);
        contextLineAction->setChecked(settings.value("ui/showContextLine", false).toBool());
        connect(contextLineAction, &QAction::toggled, this, [this](bool on) {
            QSettings s;
            s.setValue("ui/showContextLine", on);
            m_window->refreshDevices();
        });

        QAction* showHiddenAction = menu->addAction(tr("Show hidden (disconnected) devices"));
        showHiddenAction->setCheckable(true);
        showHiddenAction->setChecked(settings.value("ui/showHidden", false).toBool());
        connect(showHiddenAction, &QAction::toggled, this, [this](bool on) {
            QSettings s;
            s.setValue("ui/showHidden", on);
            m_window->refreshDevices();
        });

        QAction* usbIdsAction = menu->addAction(tr("Use usb.ids device names"));
        usbIdsAction->setCheckable(true);
        usbIdsAction->setChecked(settings.value("ui/useUsbIds", true).toBool());
        connect(usbIdsAction, &QAction::toggled, this, [this](bool on) {
            QSettings s;
            s.setValue("ui/useUsbIds", on);
            UsbIds::setEnabled(on);
            m_window->refreshDevices();
        });

        menu->addSeparator();

        connect(menu->addAction(tr("About Dvc Manager")), &QAction::triggered, this, [this] {
            QMessageBox::about(
                this, tr("About"),
                tr("<b>%1</b> %2<br>A simple Device Manager, cause windows one is kinda mid.<br>"
                   "<a href=\"%3\">%3</a>")
                    .arg(QLatin1String(AppInfo::kAppName),
                         QLatin1String(AppInfo::kVersion),
                         QLatin1String(AppInfo::kRepoUrl)));
        });

        popupAnimated(menu, m_settingsButton->mapToGlobal(QPoint(0, height() + 4)),
                      m_settingsButton);
    }

    void toggleMaximize()
    {
        if (m_window->isMaximized())
            m_window->showNormal();
        else
            m_window->showMaximized();
        syncMaximizeGlyph();
    }

    DeviceManager* m_window         = nullptr;
    QPushButton*   m_themeButton    = nullptr;
    QPushButton*   m_settingsButton = nullptr;
    QPushButton*   m_helpButton     = nullptr;
    QPushButton*   m_minButton      = nullptr;
    QPushButton*   m_maximizeButton = nullptr;
    QPushButton*   m_closeButton    = nullptr;
    bool           m_maximizeGlyph  = false;
};

class DeviceRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override
    {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        if (!index.data(kRoleContextLine).toString().isEmpty())
            size.rheight() += option.fontMetrics.height() + 1;
        return size;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        const QString context = index.data(kRoleContextLine).toString();
        if (context.isEmpty())
        {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem stripped(option);
        initStyleOption(&stripped, index);
        const QString primary = stripped.text;
        stripped.text.clear();
        QStyledItemDelegate::paint(painter, stripped, index);

        const ThemePalette& palette = ThemeManager::current();
        QStyle* style = stripped.widget ? stripped.widget->style()
                                        : QApplication::style();
        QRect textRect =
            style->subElementRect(QStyle::SE_ItemViewItemText, &stripped,
                                  stripped.widget);

        QFont primaryFont = option.font;
        painter->setFont(primaryFont);
        const int primaryHeight = option.fontMetrics.height();
        QRect primaryRect = textRect.adjusted(0, 0, 0, -primaryHeight - 1);
        painter->setPen(palette.text);
        painter->drawText(primaryRect, Qt::AlignVCenter | Qt::AlignLeft, primary);

        QFont dimFont = option.font;
        dimFont.setPointSizeF(qMax(7.0, dimFont.pointSizeF() - 1.2));
        painter->setFont(dimFont);
        painter->setPen(palette.textDim);
        painter->drawText(textRect.adjusted(0, primaryHeight + 1, 0, 0),
                          Qt::AlignVCenter | Qt::AlignLeft, context);
    }
};

// ---------------------------------------------------------------------------
// DeviceManager
// ---------------------------------------------------------------------------
DeviceManager::DeviceManager(QWidget* parent)
    : QMainWindow(parent)
{
    setWindowTitle(QLatin1String(AppInfo::kAppName));
    resize(1080, 700);
    setMinimumSize(760, 480);

#ifdef _WIN32
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
#endif

    buildUi();
    buildTrayIcon();

    // Debounced refresh when devices arrive/leave.
    m_debounceTimer = new QTimer(this);
    m_debounceTimer->setSingleShot(true);
    m_debounceTimer->setInterval(400);
    connect(m_debounceTimer, &QTimer::timeout, this, &DeviceManager::refreshDevices);

    // Remember whether the user keeps the System bucket unfolded.
    connect(m_tree, &QTreeWidget::itemExpanded, this, [](QTreeWidgetItem* it) {
        if (it && it->data(0, kRoleIsSystem).toBool())
            QSettings().setValue(QStringLiteral("ui/systemExpanded"), true);
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [](QTreeWidgetItem* it) {
        if (it && it->data(0, kRoleIsSystem).toBool())
            QSettings().setValue(QStringLiteral("ui/systemExpanded"), false);
    });

    auto* findShortcut = new QShortcut(QKeySequence::Find, this);
    connect(findShortcut, &QShortcut::activated, this, [this] {
        m_search->setFocus(Qt::ShortcutFocusReason);
        m_search->selectAll();
    });
    auto* refreshShortcut = new QShortcut(QKeySequence(Qt::Key_F5), this);
    connect(refreshShortcut, &QShortcut::activated, this, &DeviceManager::refreshDevices);

    rebuildAssets();
    refreshDevices();
    m_uiReady = true;
}

DeviceManager::~DeviceManager() = default;

void DeviceManager::buildUi()
{
    auto* central = new QWidget(this);
    central->setObjectName(QStringLiteral("central"));
    auto* rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // --- custom title bar ---
    m_titleBar = new TitleBar(this);
    rootLayout->addWidget(m_titleBar);

    // --- toolbar row: search + refresh ---
    auto* toolbarRow = new QWidget(central);
    toolbarRow->setObjectName(QStringLiteral("toolbarRow"));
    auto* toolbarLayout = new QHBoxLayout(toolbarRow);
    toolbarLayout->setContentsMargins(16, 10, 16, 6);
    toolbarLayout->setSpacing(8);

    auto* searchFrame = new QFrame(toolbarRow);
    searchFrame->setObjectName(QStringLiteral("searchFrame"));
    searchFrame->setFixedHeight(32);
    auto* searchLayout = new QHBoxLayout(searchFrame);
    searchLayout->setContentsMargins(10, 0, 8, 0);
    searchLayout->setSpacing(6);

    auto* searchIcon = new QLabel(QStringLiteral("\u2315"), searchFrame); // ⌕
    searchIcon->setObjectName(QStringLiteral("searchIcon"));

    m_search = new QLineEdit(searchFrame);
    m_search->setPlaceholderText(tr("Search devices\u2026"));
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, &DeviceManager::applyFilter);

    searchLayout->addWidget(searchIcon);
    searchLayout->addWidget(m_search, /*stretch*/ 1);

    auto* refreshButton = new QPushButton(tr("\u27F3  Refresh"), toolbarRow);
    refreshButton->setProperty("toolButton", true);
    refreshButton->setCursor(Qt::PointingHandCursor);
    refreshButton->setFocusPolicy(Qt::NoFocus);
    connect(refreshButton, &QPushButton::clicked, this, &DeviceManager::refreshDevices);

    m_groupButton = new QPushButton(toolbarRow);
    m_groupButton->setProperty("toolButton", true);
    m_groupButton->setCursor(Qt::PointingHandCursor);
    m_groupButton->setFocusPolicy(Qt::NoFocus);
    m_groupButton->setToolTip(tr("Group devices"));
    connect(m_groupButton, &QPushButton::clicked, this, [this] { showGroupingMenu(); });

    m_groupingMode =
        std::clamp(QSettings().value("ui/grouping", 0).toInt(), 0, 2);
    syncGroupLabel();

    toolbarLayout->addWidget(searchFrame, /*stretch*/ 1);
    toolbarLayout->addWidget(m_groupButton);
    toolbarLayout->addWidget(refreshButton);
    rootLayout->addWidget(toolbarRow);

    // --- content: device tree + details card ---
    auto* splitter = new QSplitter(Qt::Horizontal, central);
    splitter->setChildrenCollapsible(false);

    m_tree = new QTreeWidget(splitter);
    m_tree->setColumnCount(1);
    m_tree->header()->hide();
    m_tree->setRootIsDecorated(false);
    m_tree->setIndentation(16);
    m_tree->setUniformRowHeights(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setIconSize(QSize(18, 18));
    m_tree->setItemDelegate(new DeviceRowDelegate(m_tree));
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested,
            this, &DeviceManager::showDeviceContextMenu);
    m_tree->setExpandsOnDoubleClick(true);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        showDetails(m_tree->currentItem());
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (item && item->data(0, kRoleIsGroup).toBool())
            item->setExpanded(!item->isExpanded());
    });

    auto* detailsCard = new QFrame(splitter);
    detailsCard->setObjectName(QStringLiteral("detailsCard"));
    detailsCard->setFixedWidth(320);
    auto* cardLayout = new QVBoxLayout(detailsCard);
    cardLayout->setContentsMargins(18, 18, 18, 18);
    cardLayout->setSpacing(10);

    m_detailName = new QLabel(detailsCard);
    m_detailName->setObjectName(QStringLiteral("detailsHeader"));
    m_detailName->setWordWrap(true);

    m_detailSubtitle = new QLabel(detailsCard);
    m_detailSubtitle->setObjectName(QStringLiteral("detailsSubtitle"));
    m_detailSubtitle->setWordWrap(true);
    m_detailSubtitle->setVisible(false);

    m_detailStatus = new QLabel(detailsCard);
    m_detailStatus->setTextFormat(Qt::RichText);
    m_detailStatus->setWordWrap(true);

    cardLayout->addWidget(m_detailName);
    cardLayout->addWidget(m_detailSubtitle);
    cardLayout->addWidget(m_detailStatus);
    cardLayout->addSpacing(8);

    struct Row { QLabel** value; const char* keyText; };
    const Row rows[] = {
        { &m_detailClass,        QT_TR_NOOP("Class") },
        { &m_detailPhysical,     QT_TR_NOOP("Physical Device") },
        { &m_detailManufacturer, QT_TR_NOOP("Manufacturer") },
        { &m_detailDriver,       QT_TR_NOOP("Driver") },
        { &m_detailDriverDate,   QT_TR_NOOP("Released") },
        { &m_detailLocation,     QT_TR_NOOP("Location") },
        { &m_detailParent,       QT_TR_NOOP("Attached To") },
        { &m_detailHardwareId,   QT_TR_NOOP("Hardware ID") },
        { &m_detailInstanceId,   QT_TR_NOOP("Instance ID") },
    };
    for (const Row& row : rows)
    {
        auto* key = new QLabel(tr(row.keyText), detailsCard);
        key->setProperty("detailKey", true);
        auto* value = new QLabel(detailsCard);
        value->setProperty("detailValue", true);
        value->setWordWrap(true);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        *row.value = value;

        cardLayout->addWidget(key);
        cardLayout->addWidget(value);
        cardLayout->addSpacing(2);
    }
    cardLayout->addStretch();

    splitter->addWidget(m_tree);
    splitter->addWidget(detailsCard);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    rootLayout->addWidget(splitter, /*stretch*/ 1);

    // --- status strip ---
    auto* statusStrip = new QFrame(central);
    statusStrip->setObjectName(QStringLiteral("statusStrip"));
    statusStrip->setFixedHeight(28);
    auto* statusLayout = new QHBoxLayout(statusStrip);
    statusLayout->setContentsMargins(16, 0, 16, 0);

    m_statusText = new QLabel(statusStrip);
    m_statusText->setObjectName(QStringLiteral("statusText"));
    m_statusText->setTextFormat(Qt::RichText);
    statusLayout->addWidget(m_statusText);

    rootLayout->addWidget(statusStrip);
    setCentralWidget(central);

    // --- frameless resize grips (edges first so corners sit on top) ---
    const std::vector<Qt::Edges> edgeSet = {
        Qt::TopEdge, Qt::BottomEdge, Qt::LeftEdge, Qt::RightEdge,
        Qt::TopEdge | Qt::LeftEdge,
        Qt::TopEdge | Qt::RightEdge,
        Qt::BottomEdge | Qt::LeftEdge,
        Qt::BottomEdge | Qt::RightEdge,
    };
    for (Qt::Edges edges : edgeSet)
    {
        m_grips.push_back(new Grip(this, edges));
        m_grips.back()->raise();
    }
}

void DeviceManager::buildTrayIcon()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;

    // Branding comes from the embedded .ico resource; the painted logo is
    // only a fallback if resource extraction ever fails.
    QIcon appIcon = DeviceIcons::applicationIcon();
    if (appIcon.isNull())
        appIcon = makeAppIcon(ThemeManager::current());

    m_trayIcon = new QSystemTrayIcon(appIcon, this);
    m_trayIcon->setToolTip(QLatin1String(AppInfo::kAppName));

    m_trayMenu = new QMenu(this);

    QAction* openAction = m_trayMenu->addAction(tr("Open"));
    connect(openAction, &QAction::triggered, this, &DeviceManager::bringToFront);

    QAction* refreshAction = m_trayMenu->addAction(tr("Refresh"));
    connect(refreshAction, &QAction::triggered, this, &DeviceManager::refreshDevices);

    m_trayMenu->addSeparator();

    QAction* autoStartAction = m_trayMenu->addAction(tr("Start with Windows"));
    autoStartAction->setCheckable(true);
    autoStartAction->setChecked(autoStartEnabled());
    connect(autoStartAction, &QAction::toggled, this, [](bool on) { setAutoStart(on); });

    QAction* startHiddenAction = m_trayMenu->addAction(tr("Start minimized to tray"));
    startHiddenAction->setCheckable(true);
    QSettings settings;
    startHiddenAction->setChecked(settings.value("ui/startMinimized", false).toBool());
    connect(startHiddenAction, &QAction::toggled, this, [](bool on) {
        QSettings s;
        s.setValue("ui/startMinimized", on);
    });

    QAction* trayHiddenAction = m_trayMenu->addAction(tr("Show hidden (disconnected) devices"));
    trayHiddenAction->setCheckable(true);
    trayHiddenAction->setChecked(settings.value("ui/showHidden", false).toBool());
    connect(trayHiddenAction, &QAction::toggled, this, [this](bool on) {
        QSettings s;
        s.setValue("ui/showHidden", on);
        refreshDevices();
    });

    QAction* adminAction = m_trayMenu->addAction(tr("Start as administrator"));
    adminAction->setCheckable(true);
    adminAction->setChecked(settings.value("ui/startAsAdmin", false).toBool());
    connect(adminAction, &QAction::toggled, this, [this](bool on) {
        QSettings s;
        s.setValue(QStringLiteral("ui/startAsAdmin"), on);
        relaunchWithElevation(on);
    });

    if (!processIsElevated())
    {
        QAction* runAdminAction = m_trayMenu->addAction(tr("Run as administrator"));
        connect(runAdminAction, &QAction::triggered, this, [this] {
            relaunchWithElevation(true);
        });
    }

    m_trayMenu->addSeparator();

    QAction* quitAction = m_trayMenu->addAction(tr("Quit"));
    connect(quitAction, &QAction::triggered, this, [this] {
        m_forceQuit = true;
        QApplication::quit();
    });

    m_trayIcon->setContextMenu(m_trayMenu);
    connect(m_trayIcon, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger ||
                    reason == QSystemTrayIcon::DoubleClick)
                    bringToFront();
            });

    m_trayIcon->show();
    setWindowIcon(appIcon);
}

void DeviceManager::bringToFront()
{
    if (isMinimized())
        showNormal();
    show();
    raise();
    activateWindow();
}

void DeviceManager::saveCurrentThemeAs()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save Theme As"),
                                               tr("Theme name:"), QLineEdit::Normal,
                                               ThemeManager::current().name, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;

    ThemePalette palette = ThemeManager::current();
    palette.name = name;

    QString error;
    if (!ThemeManager::saveUserTheme(palette, &error))
    {
        QMessageBox::warning(this, tr("Save Theme"), error);
        return;
    }
    ThemeManager::applyTheme(palette);
    flashStatus(tr("Saved theme \u201C%1\u201D.").arg(name.toHtmlEscaped()));
}

void DeviceManager::createThemeFromImage()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose an image to build a theme from"), QString(),
        tr("Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp)"));
    if (path.isEmpty())
        return;

    const QImage image(path);
    if (image.isNull())
    {
        flashStatus(tr("<span style=\"color:%1;\">Could not read image.</span>")
                        .arg(ThemeManager::current().danger.name(QColor::HexRgb)));
        return;
    }

    QMessageBox choice(this);
    choice.setWindowTitle(tr("New Theme from Image"));
    choice.setText(tr("Generate a dark or light palette from this image?"));
    QPushButton* darkButton  = choice.addButton(tr("Dark base"), QMessageBox::AcceptRole);
    QPushButton* lightButton = choice.addButton(tr("Light base"), QMessageBox::AcceptRole);
    choice.addButton(QMessageBox::Cancel);
    choice.exec();

    if (choice.clickedButton() != darkButton && choice.clickedButton() != lightButton)
        return;

    ThemePalette palette =
        derivePaletteFromImage(image, choice.clickedButton() == darkButton);
    palette.name = QFileInfo(path).completeBaseName();

    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save Theme As"),
                                               tr("Theme name:"), QLineEdit::Normal,
                                               palette.name, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    palette.name = name;

    QString error;
    if (!ThemeManager::saveUserTheme(palette, &error))
    {
        QMessageBox::warning(this, tr("Save Theme"), error);
        return;
    }
    ThemeManager::applyTheme(palette);
    flashStatus(tr("Generated theme \u201C%1\u201D from image.").arg(name.toHtmlEscaped()));
}

void DeviceManager::openThemesFolder()
{
    QDir().mkpath(ThemeManager::themesDir());
    QDesktopServices::openUrl(QUrl::fromLocalFile(ThemeManager::themesDir()));
}

void DeviceManager::refreshDevices()
{
    std::function<QString(QTreeWidgetItem*, int, const QString&)> collectExpanded;
    collectExpanded = [&collectExpanded](QTreeWidgetItem* item, int row,
                                         const QString& prefix) -> QString {
        if (!item)
            return {};
        const QString key = prefix + item->text(0) + QLatin1Char('#') + QString::number(row);
        if (item->childCount() > 0 && !item->isExpanded())
            return key;
        QString childKeys;
        for (int c = 0; c < item->childCount(); ++c)
        {
            const QString childKey = collectExpanded(item->child(c), c, key + '/');
            if (!childKey.isEmpty())
                childKeys += childKey + QLatin1Char('\n');
        }
        return childKeys;
    };

    QString expandedKeys;
    if (m_tree->topLevelItemCount() > 0)
    {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
            expandedKeys += collectExpanded(m_tree->topLevelItem(i), i, QString()) +
                            QLatin1Char('\n');
    }

    const int selectedDevice =
        m_tree->currentItem() ? m_tree->currentItem()->data(0, kRoleDeviceIndex).toInt() : -1;

    const bool useUsbIds = QSettings().value("ui/useUsbIds", true).toBool();
    UsbIds::setEnabled(useUsbIds);
        m_devices = DeviceEnumerator::enumeratePresent(
            useUsbIds, QSettings().value("ui/showHidden", false).toBool());
    populateTree();

    std::function<void(QTreeWidget*, QTreeWidgetItem*, int, const QString&)>
        restoreExpanded;
    restoreExpanded = [this, &expandedKeys, &restoreExpanded](
                          QTreeWidget*, QTreeWidgetItem* item, int row,
                          const QString& prefix) {
        if (!item)
            return;
        const QString key = prefix + item->text(0) + QLatin1Char('#') + QString::number(row);
        const bool collapsedBefore =
            item->childCount() > 0 && expandedKeys.contains(key + QLatin1Char('\n'));
        for (int c = 0; c < item->childCount(); ++c)
            restoreExpanded(nullptr, item->child(c), c, key + '/');
        if (collapsedBefore)
            item->setExpanded(false);
    };

    m_tree->expandAll();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        restoreExpanded(nullptr, m_tree->topLevelItem(i), i, QString());

    if (selectedDevice >= 0)
    {
        if (QTreeWidgetItem* item = findDeviceItem(selectedDevice))
        {
            item->setSelected(true);
            m_tree->setCurrentItem(item);
        }
    }
    updateStatusStrip();
    showDetails(m_tree->currentItem());
}

void DeviceManager::syncGroupLabel()
{
    m_groupButton->setText(
        QStringLiteral("%1 \u25BE").arg(groupingLabel(m_groupingMode)));
}

void DeviceManager::setGroupingMode(int mode)
{
    const int clamped = std::clamp(mode, 0, 2);
    if (clamped == m_groupingMode)
        return;
    m_groupingMode = clamped;
    QSettings().setValue("ui/grouping", m_groupingMode);
    syncGroupLabel();
    populateTree();
}

void DeviceManager::showGroupingMenu()
{
    auto* menu = new QMenu(m_groupButton);
    auto* group = new QActionGroup(menu);
    group->setExclusive(true);

    for (int mode = 0; mode < 3; ++mode)
    {
        QAction* action = menu->addAction(groupingLabel(mode));
        action->setCheckable(true);
        action->setChecked(mode == m_groupingMode);
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode] { setGroupingMode(mode); });
    }

    popupAnimated(menu,
                  m_groupButton->mapToGlobal(QPoint(0, m_groupButton->height() + 4)),
                  m_groupButton);
}

void DeviceManager::populateTree()
{
    m_tree->clear();

    struct GroupDef { QString label; QVector<int> indices; int category = -1; };
    std::vector<GroupDef> groups;

    if (m_groupingMode == 2)
    {
        GroupDef flat;
        for (int i = 0; i < m_devices.size(); ++i)
            flat.indices.append(i);
        groups.push_back(std::move(flat));
    }
    else if (m_groupingMode == 1)
    {
        // By Class: official Windows class labels ("Display adapters").
        std::map<QString, QVector<int>> byClass;
        for (int i = 0; i < m_devices.size(); ++i)
        {
            const QString label =
                !m_devices[i].classDescription.isEmpty()
                    ? m_devices[i].classDescription
                    : (!m_devices[i].className.isEmpty() ? m_devices[i].className
                                                         : tr("Other"));
            byClass[label.toLower()].append(i);
        }
        for (auto& [key, indices] : byClass)
        {
            QString label = key;
            label[0] = label.at(0).toUpper();
            groups.push_back({ label, indices });
        }
    }
    else
    {
        // By Type: functional buckets, ordered Keyboard -> ... -> Other.
        std::map<int, QVector<int>> byCategory;
        for (int i = 0; i < m_devices.size(); ++i)
            byCategory[m_devices[i].category].append(i);
        for (auto& [category, indices] : byCategory)
            groups.push_back({ deviceCategoryName(DeviceCategory(category)),
                               indices, category });
    }

    const QColor dimColor = ThemeManager::current().textDim;
    const bool showContext = QSettings().value("ui/showContextLine", false).toBool();

    QHash<int, QString> effectiveTitle;
    {
        std::map<QString, QVector<int>> titleGroups;
        for (int i = 0; i < m_devices.size(); ++i)
        {
            const DeviceInfo& device = m_devices[i];
            QString title = device.displayName;
            if (!device.physicalName.isEmpty() &&
                !DeviceEnumerator::looksGenericName(device.physicalName) &&
                DeviceEnumerator::looksGenericName(device.displayName))
                title = device.physicalName;
            effectiveTitle.insert(i, title);
            titleGroups[title.toLower()].append(i);
        }

        for (auto& [titleKey, indices] : titleGroups)
        {
            if (indices.size() < 2)
                continue;
            QSet<QString> vidPids;
            for (int idx : indices)
            {
                if (!m_devices[idx].usbVid.isEmpty())
                    vidPids.insert(m_devices[idx].usbVid + QLatin1Char(':') +
                                   m_devices[idx].usbPid);
            }
            if (vidPids.size() < 2)
                continue;
            for (int idx : indices)
            {
                const DeviceInfo& device = m_devices[idx];
                if (device.usbVid.isEmpty())
                    continue;
                effectiveTitle[idx] += QStringLiteral(" (%1:%2)")
                                           .arg(device.usbVid, device.usbPid);
            }
        }
    }

    auto contextForDevice = [showContext](const DeviceInfo& device) -> QString {
        if (!showContext || device.physicalName.isEmpty())
            return {};
        if (device.physicalName.compare(device.displayName, Qt::CaseInsensitive) == 0)
            return {};
        return device.physicalName;
    };

    auto iconForDevice = [this](const DeviceInfo& device) -> QIcon {
        if (device.classGuid.isEmpty())
            return statusIcon(device);

        const int kind = device.isDisabled() ? 2 : (device.hasProblem() ? 1 : 0);
        const QString key = device.classGuid + QLatin1Char('|') + QString::number(kind);
        const auto it = m_classIcons.find(key);
        if (it != m_classIcons.end())
            return it.value();

        QIcon icon = DeviceIcons::forDevice(device.classGuid,
                                            device.hasProblem(), device.isDisabled());
        if (icon.isNull())
            icon = statusIcon(device);
        m_classIcons.insert(key, icon);
        return icon;
    };

    auto createDeviceItem = [&](const DeviceInfo& device,
                                QTreeWidgetItem* groupParent) -> QTreeWidgetItem* {
        QTreeWidgetItem* item =
            groupParent ? new QTreeWidgetItem(groupParent)
                        : new QTreeWidgetItem(m_tree);
        const int deviceIndex = int(&device - m_devices.constData());
        item->setText(0, effectiveTitle.value(deviceIndex, device.displayName));
        item->setIcon(0, iconForDevice(device));
        item->setData(0, kRoleDeviceIndex, deviceIndex);
        if (device.phantom)
        {
            // Non-present devices read as "ghosts" so they are not
            // confused with hardware that is actually plugged in.
            const QColor dim = ThemeManager::current().textDim;
            item->setForeground(0, dim);
            QFont ghostFont = item->font(0);
            ghostFont.setItalic(true);
            item->setFont(0, ghostFont);
        }

        const QString context = contextForDevice(device);
        if (!context.isEmpty() &&
            context.compare(item->text(0), Qt::CaseInsensitive) != 0)
            item->setData(0, kRoleContextLine, context);

        QString tooltip = device.instanceId;
        if (!context.isEmpty())
            tooltip += QLatin1Char('\n') + context;
        if (!device.manufacturer.isEmpty())
            tooltip += QLatin1Char('\n') + device.manufacturer;
        else if (!device.usbVendor.isEmpty())
            tooltip += QLatin1Char('\n') + device.usbVendor;
        if (device.hasProblem())
            tooltip += QLatin1String("<br><b>") +
                       DeviceEnumerator::problemText(device) + QLatin1String("</b>");
        item->setToolTip(0, tooltip.toHtmlEscaped());
        return item;
    };

    const bool grouped = m_groupingMode != 2;

    QHash<QString, int> byInstance;
    for (int i = 0; i < m_devices.size(); ++i)
        byInstance.insert(m_devices[i].instanceId, i);

    QTreeWidgetItem* systemItem = nullptr;

    for (const GroupDef& groupDef : groups)
    {
        QVector<int> sorted(groupDef.indices);
        std::sort(sorted.begin(), sorted.end(), [this, &effectiveTitle](int a, int b) {
            return effectiveTitle.value(a).compare(effectiveTitle.value(b),
                                                   Qt::CaseInsensitive) < 0;
        });

        QTreeWidgetItem* parentItem = nullptr;
        if (grouped)
        {
            parentItem = new QTreeWidgetItem(m_tree);
            parentItem->setText(0, QStringLiteral("%1   \u00B7   %2")
                                       .arg(groupDef.label).arg(sorted.size()));
            parentItem->setForeground(0, dimColor);
            parentItem->setData(0, kRoleIsGroup, true);
            if (groupDef.category == int(DeviceCategory::System))
            {
                systemItem = parentItem;
                parentItem->setData(0, kRoleIsSystem, true);
            }
        }

        // Bucket-local hierarchy: devnodes whose own parent devnode lives
        // in the same bucket render as an expandable subtree under it, so
        // composite parents stop looking like mystery duplicates.
        QHash<int, QVector<int>> kidsInBucket;
        const QSet<int> inBucket(sorted.cbegin(), sorted.cend());
        QVector<int> roots;
        for (int idx : sorted)
        {
            const auto pit = byInstance.constFind(m_devices[idx].parentId);
            if (pit != byInstance.constEnd() && pit.value() != idx &&
                inBucket.contains(pit.value()))
                kidsInBucket[pit.value()].append(idx);
            else
                roots.append(idx);
        }

        std::function<void(QTreeWidgetItem*, const QVector<int>&)> renderLevel =
            [&](QTreeWidgetItem* attachTo, const QVector<int>& entries)
        {
            int i = 0;
            while (i < entries.size())
            {
                const DeviceInfo& first = m_devices[entries[i]];

                const bool mergeable = !kidsInBucket.contains(entries[i]);
                int j = i + 1;
                while (mergeable && j < entries.size())
                {
                    const DeviceInfo& next = m_devices[entries[j]];
                    if (!kidsInBucket.contains(entries[j]) &&
                        next.displayName == first.displayName &&
                        next.parentId == first.parentId)
                        ++j;
                    else
                        break;
                }

                const int runLength = j - i;
                if (!grouped || runLength == 1)
                {
                    for (int k = i; k < j; ++k)
                    {
                        const int idx = entries[k];
                        QTreeWidgetItem* item =
                            createDeviceItem(m_devices[idx], attachTo);
                        const auto kids = kidsInBucket.constFind(idx);
                        if (kids != kidsInBucket.constEnd())
                            renderLevel(item, kids.value());
                    }
                }
                else
                {
                    const QString title = effectiveTitle.value(entries[i],
                                                               first.displayName);
                    auto* subGroup = new QTreeWidgetItem(attachTo);
                    subGroup->setText(0, QStringLiteral("%1 \u00D7%2")
                                             .arg(title).arg(runLength));
                    subGroup->setForeground(0, dimColor);
                    subGroup->setData(0, kRoleIsGroup, true);
                    for (int k = i; k < j; ++k)
                        createDeviceItem(m_devices[entries[k]], subGroup);
                }
                i = j;
            }
        };
        renderLevel(parentItem, roots);

    }

    m_tree->expandAll();

    // The System bucket is plumbing: keep it folded unless the user chose
    // to unfold it (persisted across sessions and refreshes).
    if (systemItem)
        systemItem->setExpanded(
            QSettings().value(QStringLiteral("ui/systemExpanded"), false).toBool());

    // Rebuilt rows start fully visible; reapply the live search so
    // refreshes triggered by device changes cannot resurrect
    // filtered-out rows.
    applyFilter(m_search->text());
}

void DeviceManager::applyFilter(const QString& text)
{
    const QString needle = text.trimmed().toLower();
    const bool filtering = !needle.isEmpty();

    // Recursive so nested subgroup items ("Name xN") are handled too;
    // group nodes hide when nothing below matches, device leaves hide
    // on their own haystack.
    std::function<int(QTreeWidgetItem*)> apply =
        [&](QTreeWidgetItem* item) -> int {
        if (!item->data(0, kRoleIsGroup).toBool())
        {
            const DeviceInfo& device =
                m_devices[item->data(0, kRoleDeviceIndex).toInt()];
            const bool matches =
                !filtering || haystackFor(device).contains(needle);
            item->setHidden(!matches);
            return matches ? 1 : 0;
        }
        int visible = 0;
        for (int c = 0; c < item->childCount(); ++c)
            visible += apply(item->child(c));
        item->setHidden(filtering && visible == 0);
        if (filtering)
            item->setExpanded(visible > 0);
        return visible;
    };

    for (int g = 0; g < m_tree->topLevelItemCount(); ++g)
        apply(m_tree->topLevelItem(g));
}

void DeviceManager::showDetails(QTreeWidgetItem* item)
{
    static const QString dash = QStringLiteral("\u2014");

    if (!m_detailName)
        return;

    if (!item || item->data(0, kRoleIsGroup).toBool())
    {
        const QString className = item ? item->text(0) : tr("No selection");
        int total = 0, problems = 0;
        if (item)
        {
            std::function<void(QTreeWidgetItem*)> tally =
                [&](QTreeWidgetItem* node) {
                for (int c = 0; c < node->childCount(); ++c)
                {
                    QTreeWidgetItem* child = node->child(c);
                    if (child->data(0, kRoleIsGroup).toBool())
                        tally(child);
                    else
                    {
                        ++total;
                        problems += m_devices[child->data(0, kRoleDeviceIndex)
                                                  .toInt()].hasProblem();
                    }
                }
            };
            tally(item);
        }
        m_detailName->setText(item ? className : tr("No selection"));
        m_detailSubtitle->setVisible(false);
        m_detailStatus->setText(item
            ? tr("<b>%1</b> devices &nbsp;&middot;&nbsp; <b>%2</b> with problems")
                  .arg(total).arg(problems)
            : tr("Select a device to inspect it."));
        m_detailClass->setText(dash);
        m_detailPhysical->setText(dash);
        m_detailManufacturer->setText(dash);
        m_detailDriver->setText(dash);
        m_detailDriverDate->setText(dash);
        m_detailLocation->setText(dash);
        m_detailParent->setText(dash);
        m_detailHardwareId->setText(dash);
        m_detailInstanceId->setText(dash);
        return;
    }

    const DeviceInfo& device = m_devices[item->data(0, kRoleDeviceIndex).toInt()];
    const ThemePalette& palette = ThemeManager::current();

    QColor statusColor = palette.success;
    QString statusLabel;
    if (device.isDisabled())      { statusColor = palette.textDim; statusLabel = tr("Disabled"); }
    else if (device.hasProblem()) { statusColor = palette.danger;  statusLabel = DeviceEnumerator::problemText(device); }
    else                          { statusLabel = tr("Working properly"); }

    m_detailName->setText(device.displayName);
    const bool showSubtitle =
        !device.busReportedDesc.isEmpty() &&
        device.busReportedDesc.compare(device.displayName, Qt::CaseInsensitive) != 0;
    m_detailSubtitle->setText(showSubtitle ? device.busReportedDesc : QString());
    m_detailSubtitle->setVisible(showSubtitle);
    m_detailStatus->setText(QStringLiteral(
        "<span style=\"color:%1; font-weight:600;\">\u25CF</span>"
        " <span style=\"color:%2;\">%3</span>")
        .arg(statusColor.name(QColor::HexRgb),
             ThemeManager::current().textDim.name(QColor::HexRgb),
             statusLabel.toHtmlEscaped()));

    QString driverText = dash;
    if (!device.driverProvider.isEmpty())
    {
        driverText = device.driverVersion.isEmpty()
                         ? device.driverProvider
                         : device.driverProvider + QStringLiteral("  \u00B7  ") +
                               device.driverVersion;
    }

    m_detailClass->setText(device.classDescription.isEmpty() ? dash
                                                             : device.classDescription);
    const bool physicalDiffers =
        !device.physicalName.isEmpty() &&
        device.physicalName.compare(device.displayName, Qt::CaseInsensitive) != 0;
    m_detailPhysical->setText(physicalDiffers ? device.physicalName : dash);
    m_detailManufacturer->setText(device.manufacturer.isEmpty() ? dash : device.manufacturer);
    m_detailDriver->setText(driverText);
    m_detailDriverDate->setText(device.driverDate.isEmpty() ? dash : device.driverDate);
    m_detailLocation->setText(device.location.isEmpty() ? dash : device.location);
    m_detailParent->setText(device.parentName.isEmpty() ? dash : device.parentName);
    m_detailHardwareId->setText(device.hardwareId.isEmpty() ? dash : device.hardwareId);
    m_detailInstanceId->setText(device.instanceId);
}

void DeviceManager::rebuildAssets()
{
    m_iconCache.clear();
    m_classIcons.clear();
    if (m_titleBar)
        m_titleBar->refreshIcons();
    updateStatusStrip();
    showDetails(m_tree->currentItem());
}

QIcon DeviceManager::statusIcon(const DeviceInfo& device) const
{
    int kind = 0;                                   // ok
    if (device.isDisabled()) kind = 2;              // disabled
    else if (device.hasProblem()) kind = 1;         // problem

    auto it = m_iconCache.find(kind);
    if (it != m_iconCache.end())
        return it.value();

    const QColor color = kind == 0 ? ThemeManager::current().success
                       : kind == 1 ? ThemeManager::current().danger
                                   : ThemeManager::current().textDim;

    QPixmap pixmap(24, 24);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(QRectF(4, 4, 16, 16));
    painter.end();

    QIcon icon(pixmap);
    m_iconCache.insert(kind, icon);
    return icon;
}

void DeviceManager::updateStatusStrip()
{
    if (!m_statusText)
        return;

    int problems = 0;
    for (const DeviceInfo& device : m_devices)
        problems += device.hasProblem();

    const ThemePalette& palette = ThemeManager::current();
    const QString dim = palette.textDim.name(QColor::HexRgb);
    const QString problemColor =
        problems > 0 ? palette.danger.name(QColor::HexRgb) : dim;

    m_statusText->setText(QStringLiteral(
        "<span style=\"color:%1;\">%2</span>"
        "<span style=\"color:%3;\"> devices &nbsp;\u00B7&nbsp; </span>"
        "<span style=\"color:%1;\">%4</span>"
        "<span style=\"color:%3;\"> with problems</span>")
        .arg(problemColor).arg(m_devices.size()).arg(dim).arg(problems));
}

void DeviceManager::flashStatus(const QString& html)
{
    if (!m_statusText)
        return;
    m_statusText->setText(html);
    QTimer::singleShot(4000, this, [this] { updateStatusStrip(); });
}

QTreeWidgetItem* DeviceManager::findDeviceItem(int deviceIndex, QTreeWidgetItem* parent) const
{
    const int topCount = parent ? parent->childCount() : m_tree->topLevelItemCount();
    for (int i = 0; i < topCount; ++i)
    {
        QTreeWidgetItem* item = parent ? parent->child(i) : m_tree->topLevelItem(i);
        if (!item->data(0, kRoleIsGroup).toBool() &&
            item->data(0, kRoleDeviceIndex).toInt() == deviceIndex)
            return item;
        if (item->childCount() > 0)
            if (QTreeWidgetItem* found = findDeviceItem(deviceIndex, item))
                return found;
    }
    return nullptr;
}

void DeviceManager::showDeviceContextMenu(const QPoint& viewportPos)
{
    QTreeWidgetItem* item = m_tree->itemAt(viewportPos);
    if (!item || item->data(0, kRoleIsGroup).toBool())
        return;
    const DeviceInfo& device =
        m_devices[item->data(0, kRoleDeviceIndex).toInt()];
    const QString label =
        device.physicalName.isEmpty() ? device.displayName : device.physicalName;

    QMenu menu(this);

    QAction* toggleAction =
        menu.addAction(device.isDisabled() ? tr("Enable device") : tr("Disable device"));
    connect(toggleAction, &QAction::triggered, this, [this, &device, label] {
        applyDeviceOp(device.isDisabled() ? QStringLiteral("--enable-dev")
                                          : QStringLiteral("--disable-dev"),
                      device.instanceId, label, !device.isDisabled());
    });

    menu.addSeparator();

    QAction* copyIdAction = menu.addAction(tr("Copy instance ID"));
    connect(copyIdAction, &QAction::triggered, this, [id = device.instanceId] {
        QApplication::clipboard()->setText(id);
    });

    menu.exec(m_tree->viewport()->mapToGlobal(viewportPos));
}

bool DeviceManager::applyDeviceOp(const QString& opFlag, const QString& instanceId,
                                  const QString& deviceLabel, bool disabling)
{
    QMessageBox::StandardButton confirmed = QMessageBox::warning(
        this,
        disabling ? tr("Disable device") : tr("Enable device"),
        disabling
            ? tr("Disable \u201C%1\u201D?\n\nIt will stop working until re-enabled.")
                  .arg(deviceLabel.toHtmlEscaped())
            : tr("Re-enable \u201C%1\u201D?").arg(deviceLabel.toHtmlEscaped()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (confirmed != QMessageBox::Yes)
        return false;

    QStringList ids = DeviceEnumerator::subtreeInstanceIds(instanceId);
    if (ids.isEmpty())
        ids.append(instanceId);
    if (disabling)
        std::reverse(ids.begin(), ids.end());

    QStringList quoted;
    for (const QString& id : ids)
        quoted.append(QStringLiteral("\"%1\"").arg(id));
    const QString params =
        QStringLiteral("\"%1\" %2").arg(opFlag, quoted.join(QLatin1Char(' ')));
    const QString exe = QCoreApplication::applicationFilePath();

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = reinterpret_cast<const wchar_t*>(exe.constData());
    const std::wstring wideParams = params.toStdWString();
    sei.lpParameters = wideParams.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei) || !sei.hProcess)
    {
        flashStatus(tr("<span style=\"color:%1;\">Elevation cancelled.</span>")
                        .arg(ThemeManager::current().danger.name(QColor::HexRgb)));
        return false;
    }

    // Pump events while waiting so the window stays responsive; give up
    // after 30 s if the helper somehow hangs.
    const QDeadlineTimer deadline(30000);
    DWORD waitResult = WAIT_TIMEOUT;
    while ((waitResult = WaitForSingleObject(sei.hProcess, 100)) == WAIT_TIMEOUT
           && !deadline.hasExpired())
    {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    DWORD exitCode = 1;
    GetExitCodeProcess(sei.hProcess, &exitCode);
    CloseHandle(sei.hProcess);

    refreshDevices();

    if (exitCode == 0)
    {
        flashStatus(disabling
                        ? tr("Disabled \u201C%1\u201D.").arg(deviceLabel.toHtmlEscaped())
                        : tr("Enabled \u201C%1\u201D.").arg(deviceLabel.toHtmlEscaped()));
        return true;
    }
    flashStatus(tr("<span style=\"color:%1;\">%2</span> <span style=\"color:%3;\">Per-node results: %%TEMP%\\dvc_helper_log.txt</span>")
                    .arg(ThemeManager::current().danger.name(QColor::HexRgb),
                         opFailureText(int(exitCode)).toHtmlEscaped(),
                         ThemeManager::current().textDim.name(QColor::HexRgb)));
    return false;
}

void DeviceManager::relaunchWithElevation(bool elevate)
{
    const QString exe = QCoreApplication::applicationFilePath();
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = elevate ? L"runas" : L"open";
    sei.lpFile = reinterpret_cast<const wchar_t*>(exe.constData());
    const std::wstring params = L"--elevated-restart";
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei))
    {
        flashStatus(tr("<span style=\"color:%1;\">Relaunch cancelled.</span>")
                        .arg(ThemeManager::current().danger.name(QColor::HexRgb)));
        return;
    }
    QApplication::quit();
}

void DeviceManager::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);

    const int t = Grip::thickness();
    const int c = Grip::cornerSize();
    const int w = width(), h = height();

    auto place = [this](size_t index, const QRect& rect) {
        m_grips[index]->setGeometry(rect);
    };

    place(0, QRect(t, 0, w - 2 * t, t));              // top
    place(1, QRect(t, h - t, w - 2 * t, t));          // bottom
    place(2, QRect(0, t, t, h - 2 * t));              // left
    place(3, QRect(w - t, t, t, h - 2 * t));          // right
    place(4, QRect(0, 0, c, c));                      // top-left
    place(5, QRect(w - c, 0, c, c));                  // top-right
    place(6, QRect(0, h - c, c, c));                  // bottom-left
    place(7, QRect(w - c, h - c, c, c));              // bottom-right
}

void DeviceManager::changeEvent(QEvent* event)
{
    QMainWindow::changeEvent(event);

    // Events delivered while the constructor is still wiring up widgets
    // (e.g. the initial StyleChange from the application stylesheet) must
    // not touch half-built members.
    if (!m_uiReady)
        return;

    if (event->type() == QEvent::StyleChange)
        rebuildAssets();
    else if (event->type() == QEvent::WinIdChange)
        ThemeManager::polishTopLevelWindows();
    else if (event->type() == QEvent::WindowStateChange)
        m_titleBar->syncMaximizeGlyph();
}

void DeviceManager::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    ThemeManager::polishTopLevelWindows();
}

void DeviceManager::closeEvent(QCloseEvent* event)
{
    // Closing the window hides to tray; real exit happens via tray Quit.
    if (m_trayIcon && m_trayIcon->isVisible() && !m_forceQuit)
    {
        hide();
        event->ignore();
        if (!m_trayNotified)
        {
            m_trayNotified = true;
            m_trayIcon->showMessage(QLatin1String(AppInfo::kAppName),
                                    tr("Still running in the notification area."),
                                    QSystemTrayIcon::Information, 2500);
        }
        return;
    }
    QMainWindow::closeEvent(event);
}

bool DeviceManager::nativeEvent(const QByteArray& eventType, void* message, qintptr* result)
{
#ifdef _WIN32
    Q_UNUSED(eventType);
    MSG* msg = static_cast<MSG*>(message);

    // Activation ping from a second app instance.
    static const UINT kActivateMsg =
        RegisterWindowMessageW(L"polin-DeviceManager-Activate");
    if (msg->message == kActivateMsg)
    {
        bringToFront();
        return true;
    }

    if (msg->message == WM_DEVICECHANGE && msg->wParam == DBT_DEVNODES_CHANGED)
    {
        // Change notifications arrive in bursts; coalescing them keeps
        // refreshes cheap. When the window is hidden the data matters less,
        // so back off harder.
        m_debounceTimer->setInterval(isVisible() ? 400 : 1500);
        m_debounceTimer->start();
        return false; // let the system finish its own handling
    }
#else
    Q_UNUSED(eventType);
    Q_UNUSED(message);
    Q_UNUSED(result);
#endif
    return QMainWindow::nativeEvent(eventType, message, result);
}
