#include "DeviceIcons.h"

#include "ThemeManager.h"

#include <QPainter>
#include <QCoreApplication>
#include <QPixmap>
#include <QUuid>

#include <cstring>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <shellapi.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comctl32.lib")

namespace
{
constexpr int kCanvasPhys = 44;      // physical pixels; rendered at dpr 2 -> 22 logical
constexpr int kIconSide = 34;        // physical size of the class-icon area
constexpr int kBadgeCenterOffset = 11;
constexpr qreal kBadgeRadius = 7.6;

// --- HICON -> QPixmap with mask fallback for entries without alpha ---
QPixmap pixmapFromHicon(HICON icon)
{
    ICONINFO ii = {};
    if (!icon || !GetIconInfo(icon, &ii))
        return {};

    if (!ii.hbmColor)
    {
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        return {};
    }

    BITMAP bmp = {};
    GetObject(ii.hbmColor, sizeof(bmp), &bmp);
    const int w = bmp.bmWidth;
    const int h = qAbs(bmp.bmHeight);

    BITMAPINFO info = {};
    info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth       = w;
    info.bmiHeader.biHeight      = -h;   // top-down
    info.bmiHeader.biPlanes      = 1;
    info.bmiHeader.biBitCount    = 32;
    info.bmiHeader.biCompression = BI_RGB;

    QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
    HDC dc = GetDC(nullptr);
    BOOL ok = GetDIBits(dc, ii.hbmColor, 0, h, image.bits(), &info, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);

    // Mask bits are only needed when the color bitmap has no alpha channel.
    bool hasAlpha = false;
    for (int y = 0; y < h && !hasAlpha; ++y)
    {
        const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (qAlpha(line[x]) != 0) { hasAlpha = true; break; }
    }

    std::vector<BYTE> maskBits;
    if (!hasAlpha && ii.hbmMask)
    {
        BITMAP mb = {};
        GetObject(ii.hbmMask, sizeof(mb), &mb);
        const DWORD stride = ((w + 31) / 32) * 4;          // 1bpp rows, word aligned
        maskBits.resize(size_t(stride) * h * 2);           // XOR + AND planes
        BITMAPINFO minfo = {};
        minfo.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        minfo.bmiHeader.biWidth       = w;
        minfo.bmiHeader.biHeight      = -h * 2;
        minfo.bmiHeader.biPlanes      = 1;
        minfo.bmiHeader.biBitCount    = 1;
        minfo.bmiHeader.biCompression = BI_RGB;
        GetDIBits(dc, ii.hbmMask, 0, h * 2, maskBits.data(), &minfo, DIB_RGB_COLORS);

        // AND plane starts after the (unused here) XOR plane copy.
        const BYTE* andPlane = maskBits.data() + size_t(stride) * h;
        for (int y = 0; y < h; ++y)
        {
            QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < w; ++x)
            {
                const bool masked = (andPlane[size_t(y) * stride + x / 8] >> (7 - (x % 8))) & 1;
                line[x] = masked ? 0x00000000 : 0xFF000000 | line[x];
            }
        }
    }

    DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (!ok) return {};
    return QPixmap::fromImage(image);
}

struct ClassImageList
{
    SP_CLASSIMAGELIST_DATA data = {};

    ClassImageList()
    {
        data.cbSize = sizeof(data);
        SetupDiGetClassImageList(&data);
    }
    ~ClassImageList()
    {
        if (data.ImageList)
            SetupDiDestroyClassImageList(&data);
    }
};

GUID guidFromString(const QString& text)
{
    const QUuid uuid(text);
    GUID guid = {};
    guid.Data1 = uuid.data1;
    guid.Data2 = uuid.data2;
    guid.Data3 = uuid.data3;
    memcpy(guid.Data4, &uuid.data4[0], 8);
    return guid;
}

QPixmap extractedClassPixmap(const QString& classGuid)
{
    static ClassImageList images;
    if (!images.data.ImageList || classGuid.isEmpty())
        return {};

    GUID guid = guidFromString(classGuid);
    int index = -1;
    if (!SetupDiGetClassImageIndex(&images.data, &guid, &index) || index < 0)
        return {};

    HICON icon = ImageList_GetIcon(images.data.ImageList, index, ILD_TRANSPARENT);
    if (!icon)
        return {};

    QPixmap extracted = pixmapFromHicon(icon);
    DestroyIcon(icon);
    return extracted;
}
} // namespace

QIcon DeviceIcons::forDevice(const QString& classGuid, bool hasProblem, bool isDisabled)
{
    const ThemePalette& palette = ThemeManager::current();

    int kind = 0;                                   // ok
    if (isDisabled) kind = 2;
    else if (hasProblem) kind = 1;

    const QColor badgeColor = kind == 0 ? palette.success
                            : kind == 1 ? palette.danger
                                        : palette.textDim;

    QPixmap canvas(kCanvasPhys, kCanvasPhys);
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    const QPixmap base = extractedClassPixmap(classGuid);
    if (!base.isNull())
    {
        painter.drawPixmap(QRect(0, 0, kIconSide, kIconSide),
                           base,
                           QRect(0, 0, base.width(), base.height()));
    }
    else
    {
        painter.setPen(Qt::NoPen);
        painter.setBrush(badgeColor);
        painter.drawEllipse(QRectF(6, 6, kCanvasPhys - 12, kCanvasPhys - 12));
    }

    if (!base.isNull())
    {
        const QPointF center(kCanvasPhys - kBadgeCenterOffset,
                             kCanvasPhys - kBadgeCenterOffset);

        QPen ring(palette.window, 2.8);
        painter.setPen(ring);
        painter.setBrush(badgeColor);
        painter.drawEllipse(center, kBadgeRadius + 1.8, kBadgeRadius + 1.8);
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(center, kBadgeRadius, kBadgeRadius);
    }
    painter.end();

    canvas.setDevicePixelRatio(2.0);
    return QIcon(canvas);
}

QIcon DeviceIcons::applicationIcon()
{
    // Extract from the executable's own .ico resource. The API wants a
    // file path - a module handle will silently yield nothing.
    const std::wstring exePath =
        QCoreApplication::applicationFilePath().toStdWString();
    HICON large = nullptr;
    HICON small = nullptr;
    ExtractIconExW(exePath.c_str(), 0, &large, &small, 1);

    QIcon result;
    if (large)
    {
        QPixmap pm = pixmapFromHicon(large);
        DestroyIcon(large);
        if (!pm.isNull()) result.addPixmap(pm);
    }
    if (small)
    {
        QPixmap pm = pixmapFromHicon(small);
        DestroyIcon(small);
        if (!pm.isNull()) result.addPixmap(pm);
    }
    return result;
}
