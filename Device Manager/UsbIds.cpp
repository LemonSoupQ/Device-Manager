#include "UsbIds.h"

#include <QFile>
#include <QHash>
#include <QTextStream>

namespace
{
bool g_enabled = true;
bool g_parsed  = false;

QHash<QString, QString> g_vendors;                 // vid -> vendor name
QHash<QString, QHash<QString, QString>> g_products; // vid -> (pid -> product name)

void ensureParsed()
{
    if (g_parsed)
        return;
    g_parsed = true;

    QFile db(QStringLiteral(":/db/usb.ids"));
    if (!db.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    QTextStream stream(&db);
    QString currentVid;
    while (!stream.atEnd())
    {
        const QString line = stream.readLine();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;

        const bool indented = line.startsWith(QLatin1Char(' ')) ||
                              line.startsWith(QLatin1Char('\t'));
        if (!indented)
        {
            // Vendor entry: "046d  Logitech, Inc."
            const int sep = line.indexOf(QLatin1String("  "));
            if (sep != 4 || line.length() <= sep + 2)
                continue;
            const QString hex = line.left(4);
            bool valid = false;
            hex.toUShort(&valid, 16);
            if (!valid)
                continue;
            currentVid = hex.toLower();
            g_vendors.insert(currentVid, line.mid(sep + 2).trimmed());
        }
        else if (!currentVid.isEmpty() &&
                 line.startsWith(QLatin1Char('\t')) &&
                 !line.startsWith(QLatin1String("\t\t")))
        {
            // Product entry inside the current vendor block.
            const QString trimmed = line.trimmed();
            const int sep = trimmed.indexOf(QLatin1String("  "));
            if (sep != 4 || trimmed.length() <= sep + 2)
                continue;
            const QString hex = trimmed.left(4);
            bool valid = false;
            hex.toUShort(&valid, 16);
            if (!valid)
                continue;
            g_products[currentVid].insert(hex.toLower(),
                                          trimmed.mid(sep + 2).trimmed());
        }
    }
}
} // namespace

void UsbIds::setEnabled(bool enabled)
{
    g_enabled = enabled;
}

bool UsbIds::enabled()
{
    return g_enabled;
}

bool UsbIds::lookup(const QString& vendorIdHex, const QString& productIdHex,
                    QString* vendorName, QString* productName)
{
    if (!g_enabled)
        return false;
    ensureParsed();

    const QString vid = vendorIdHex.toLower();
    const QString pid = productIdHex.toLower();

    const QString vendor = g_vendors.value(vid);
    const QString product = g_products.value(vid).value(pid);

    if (vendorName) *vendorName = vendor;
    if (productName) *productName = product;
    return !vendor.isEmpty() || !product.isEmpty();
}
