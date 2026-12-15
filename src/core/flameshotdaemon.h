#pragma once

#include <QByteArray>
#include <QObject>
#include <QSet>

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include <QtDBus/QDBusAbstractAdaptor>
#endif

class QPixmap;
class QRect;
class QDBusMessage;
class QDBusConnection;
class TrayIcon;
class CaptureWidget;
class RackService;

#if !defined(DISABLE_UPDATE_CHECKER)
class QNetworkAccessManager;
class QNetworkReply;
class QVersionNumber;
#endif

class FlameshotDaemon : public QObject
{
    Q_OBJECT
public:
    static void start();
    static FlameshotDaemon* instance();
    static void createPin(const QPixmap& capture, QRect geometry);
    static void hangOnRack(const QPixmap& capture);
    static void setRackCaptureActive(bool active);
    // Keeps the rack off screen while a settings window is open.
    static void setRackSettingsActive(bool active);
    static void copyToClipboard(const QPixmap& capture);
    static void copyToClipboard(const QString& text,
                                const QString& notification = "");
    static bool isThisInstanceHostingWidgets();

    void sendTrayNotification(
      const QString& text,
      const QString& title = QStringLiteral("SnapRack Info"),
      const int timeout = 5000);

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
public slots:
    void messageReceivedFromSecondaryInstance(const QByteArray& message);
#endif

#if !defined(DISABLE_UPDATE_CHECKER)
public:
    void showUpdateNotificationIfAvailable(CaptureWidget* widget);

public slots:
    void checkForUpdates();
    void getLatestAvailableVersion();

private slots:
    void handleReplyCheckUpdates(QNetworkReply* reply);

signals:
    void newVersionAvailable(QVersionNumber version);
#endif

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
private slots:
    void handleNameOwnerChanged(const QString& name,
                                const QString& oldOwner,
                                const QString& newOwner);
#endif

private:
    FlameshotDaemon();
    void quitIfIdle();
    void attachPin(const QPixmap& pixmap, QRect geometry);
    void attachRack(const QPixmap& pixmap);
    void attachRackService();
    void updateRackService();
    void applyRackCaptureActive(bool active);
    // `caller` is the D-Bus unique name of the process that owns the settings
    // window; empty for the daemon's own window.
    void applyRackSettingsActive(bool active, const QString& caller = {});
    // Refcounted variant for secondary instances on macOS/Windows, whose
    // KDSingleApplication messages carry no caller identity.
    void applyRackSettingsActiveSecondary(bool active);
    void updateRackSettingsHidden();
    void attachScreenshotToClipboard(const QPixmap& pixmap);

    void attachPin(const QByteArray& data);
    void attachRack(const QByteArray& data);
    void attachScreenshotToClipboard(const QByteArray& screenshot);
    void attachTextToClipboard(const QString& text,
                               const QString& notification);

    void initTrayIcon();
    void enableTrayIcon(bool enable);

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    static QDBusMessage createMethodCall(const QString& method);
    static void checkDBusConnection(const QDBusConnection& connection);
    static void call(const QDBusMessage& m);
#endif

    bool m_persist;
    bool m_hostingClipboard;
    bool m_clipboardSignalBlocked;
    QList<QWidget*> m_widgets;
    TrayIcon* m_trayIcon;
    RackService* m_rack;
    // Settings windows currently open: the daemon's own one, and those owned
    // by other processes (keyed by their unique D-Bus name). While any is
    // open the rack stays hidden.
    bool m_settingsLocalOpen = false;
    QSet<QString> m_settingsRemoteCallers;
    int m_settingsSecondaryCount = 0;
    // Whether the "settings" source is currently set on the rack window.
    bool m_rackSettingsSourceApplied = false;

#if !defined(DISABLE_UPDATE_CHECKER)
    QString m_appLatestUrl;
    QString m_appLatestVersion;
    bool m_showManualCheckAppUpdateStatus;
    QNetworkAccessManager* m_networkCheckUpdates;
#endif

    static FlameshotDaemon* m_instance;

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    friend class FlameshotDBusAdapter;
#endif
};
