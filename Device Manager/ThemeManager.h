#pragma once

#include <QByteArray>
#include <QColor>
#include <QString>
#include <QVector>

// A theme is just a name + 11 colors. Everything visual in the app is
// generated from this struct, so adding a theme = filling in one struct.
struct ThemePalette
{
    QString name;
    bool isDark = true;

    QColor window;      // app background
    QColor surface;     // cards, inputs, title bar buttons rest state
    QColor surfaceAlt;  // hover states, scrollbar handles
    QColor border;
    QColor text;
    QColor textDim;
    QColor accent;
    QColor accentSoft;  // selection background (accent tinted over window)
    QColor danger;
    QColor warning;
    QColor success;

    // Built-in presets. User themes with the same name win over these.
    static ThemePalette dark();
    static ThemePalette violet();
    static ThemePalette nord();
    static ThemePalette black();
    static ThemePalette light();
    static ThemePalette rose();
};

// Owns the active theme, the user themes folder
//   %APPDATA%/<org>/<app>/themes/*.json   (hot-reloaded)
// and the optional raw stylesheet override  <exe dir>/theme.qss.
class ThemeManager
{
public:
    static void apply();                            // startup: resolve saved theme, start watchers
    static void applyTheme(const ThemePalette& p);  // switch + persist selection by name

    static const ThemePalette& current()            { return s_current; }

    static QVector<ThemePalette> builtinThemes();
    static const QVector<ThemePalette>& userThemes() { return s_userThemes; }

    static QString themesDir();
    static bool saveUserTheme(const ThemePalette& palette, QString* errorMessage = nullptr);

    static ThemePalette fromJson(const QByteArray& data, bool* ok = nullptr);
    static QByteArray toJson(const ThemePalette& palette);

    static void polishTopLevelWindows();            // DWM dark chrome + rounded corners

private:
    static void rescanUserThemes();
    static void installStyleSheet();

    static inline ThemePalette          s_current    = ThemePalette::dark();
    static inline QVector<ThemePalette> s_userThemes;
};
