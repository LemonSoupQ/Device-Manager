#pragma once

#include <QtWidgets/QMainWindow>
#include <QIcon>
#include <QMap>

#include <vector>

#include "DeviceEnumerator.h"

class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class QSystemTrayIcon;
class TitleBar;
class Grip;

class DeviceManager : public QMainWindow
{
    Q_OBJECT

public:
    DeviceManager(QWidget* parent = nullptr);
    ~DeviceManager() override;

    void bringToFront();          // used by the single-instance guard
    void refreshDevices();        // also used by the settings menu (usb.ids toggle)

    // Theme menu actions (also reachable from the tray-independent UI).
    void saveCurrentThemeAs();
    void createThemeFromImage();
    void openThemesFolder();

    // Restart the app elevated (UAC prompt) or unelevated; used by the
    // "Start as administrator" toggles.
    void relaunchWithElevation(bool elevate);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;

private:
    void buildUi();
    void buildTrayIcon();
    void populateTree();
    void applyFilter(const QString& text);
    void showDetails(QTreeWidgetItem* item);
    void rebuildAssets();     // status icons/colors after a theme switch
    void updateStatusStrip();
    void flashStatus(const QString& html);
    QIcon statusIcon(const DeviceInfo& device) const;   // plain dot fallback
    void setGroupingMode(int mode);
    void showGroupingMenu();
    void syncGroupLabel();
    void showDeviceContextMenu(const QPoint& viewportPos);
    bool applyDeviceOp(const QString& opFlag, const QString& instanceId,
                       const QString& deviceLabel, bool disabling);
    QTreeWidgetItem* findDeviceItem(int deviceIndex, QTreeWidgetItem* parent = nullptr) const;

    QTreeWidget* m_tree            = nullptr;
    QLineEdit*   m_search          = nullptr;
    QPushButton* m_groupButton     = nullptr;
    QLabel*      m_statusText      = nullptr;
    TitleBar*    m_titleBar        = nullptr;
    QTimer*      m_debounceTimer   = nullptr;
    int          m_groupingMode    = 0;   // 0 ByType, 1 ByClass, 2 Flat

    // Details panel
    QLabel* m_detailName         = nullptr;
    QLabel* m_detailSubtitle     = nullptr;
    QLabel* m_detailStatus       = nullptr;
    QLabel* m_detailClass        = nullptr;
    QLabel* m_detailPhysical     = nullptr;
    QLabel* m_detailManufacturer = nullptr;
    QLabel* m_detailDriver       = nullptr;
    QLabel* m_detailDriverDate   = nullptr;
    QLabel* m_detailLocation     = nullptr;
    QLabel* m_detailHardwareId   = nullptr;
    QLabel* m_detailParent       = nullptr;
    QLabel* m_detailInstanceId   = nullptr;

    // Tray integration
    QSystemTrayIcon* m_trayIcon   = nullptr;
    QMenu*           m_trayMenu   = nullptr;
    bool             m_forceQuit  = false;
    bool             m_trayNotified = false;

    QVector<DeviceInfo>  m_devices;
    std::vector<Grip*>   m_grips;      // invisible frameless-window resize handles
    mutable QMap<int, QIcon> m_iconCache; // status dot icons per state kind
    mutable QMap<QString, QIcon> m_classIcons; // class icon + badge per guid/kind
    bool                 m_uiReady = false; // true once the ctor finished building UI
};
