#include "flameshotdaemon.h"
#include "core/flameshot.h"
#include "rack/rackplatform.h"
#include "rack/rackservice.h"
#include "rack/rackwindow.h"
#include "tools/pin/pinwidget.h"
#include "utils/abstractlogger.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/screenshotsaver.h"
#include "widgets/capture/capturewidget.h"
#include "widgets/trayicon.h"

#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QIODevice>
#include <QPixmap>
#include <QRect>
#include <QThread>

#ifdef Q_OS_MACOS
#include <objc/message.h>
#include <objc/runtime.h>
#endif

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#endif

#if !defined(DISABLE_UPDATE_CHECKER)
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <QUrl>
#endif

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
#include <QBuffer>
#include <kdsingleapplication.h>
#endif

#ifdef Q_OS_WIN
#include "core/globalshortcutfilter.h"
#endif

#ifdef Q_OS_MACOS
#include "core/globalshortcutmac.h"
#endif

namespace {
/**
 * @brief Read a pin message written by FlameshotDaemon::createPin.
 *
 * A QPixmap loses its device pixel ratio when it goes through a QDataStream,
 * so it travels next to the pixmap and is restored here. Without it the pin is
 * laid out in device pixels and comes out too big on a scaled screen. Messages
 * from an older flameshot don't carry it, in which case the pixmap keeps the
 * ratio it was created with.
 */
void readPin(QDataStream& stream, QPixmap& pixmap, QRect& geometry)
{
    qreal devicePixelRatio = 0;
    stream >> pixmap >> geometry >> devicePixelRatio;
    if (stream.status() == QDataStream::Ok && devicePixelRatio > 0) {
        pixmap.setDevicePixelRatio(devicePixelRatio);
    }
}
}

/**
 * @brief A way of accessing the flameshot daemon both from the daemon itself,
 * and from subcommands.
 *
 * The daemon is necessary in order to:
 * - Host the system tray,
 * - Listen for hotkey events that will trigger captures,
 * - Host pinned screenshot widgets,
 * - Host the clipboard on X11, where the clipboard gets lost once flameshot
 *   quits.
 *
 * If the `autoCloseIdleDaemon` option is true, the daemon will close as soon as
 * it is not needed to host pinned screenshots and the clipboard.
 *
 * Both the daemon and non-daemon flameshot processes use the same public API,
 * which is implemented as static methods. In the daemon process, this class is
 * also instantiated as a singleton, so it can listen to D-Bus calls via the
 * sigslot mechanism. The instantiation is done by calling `start` (this must be
 * done only in the daemon process). Any instance (as opposed to static) members
 * can only be used if the current process is a daemon.
 *
 * @note The daemon will be automatically launched where necessary, via D-Bus.
 * This applies only to Linux.
 */
FlameshotDaemon::FlameshotDaemon()
  : m_persist(false)
  , m_hostingClipboard(false)
  , m_clipboardSignalBlocked(false)
  , m_trayIcon(nullptr)
  , m_rack(nullptr)
#if !defined(DISABLE_UPDATE_CHECKER)
  , m_appLatestVersion(QStringLiteral(APP_VERSION).replace("v", ""))
  , m_showManualCheckAppUpdateStatus(false)
  , m_networkCheckUpdates(nullptr)
#endif
{
    connect(
      QApplication::clipboard(), &QClipboard::dataChanged, this, [this]() {
          if (!m_hostingClipboard || m_clipboardSignalBlocked) {
              m_clipboardSignalBlocked = false;
              return;
          }
          m_hostingClipboard = false;
          quitIfIdle();
      });

    m_persist = !ConfigHandler().autoCloseIdleDaemon();

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    // A settings window in another process keeps the rack hidden through an
    // entry keyed by that process's unique bus name. Drop the entry when the
    // process goes away, even abruptly, so the rack can never stay hidden
    // because a settings window was killed instead of closed.
    QDBusConnection::sessionBus().connect(
      QStringLiteral("org.freedesktop.DBus"),
      QStringLiteral("/org/freedesktop/DBus"),
      QStringLiteral("org.freedesktop.DBus"),
      QStringLiteral("NameOwnerChanged"),
      QStringLiteral("sss"),
      this,
      SLOT(handleNameOwnerChanged(QString, QString, QString)));
#endif

    connect(ConfigHandler::getInstance(),
            &ConfigHandler::fileChanged,
            this,
            [this]() {
                ConfigHandler config;
                enableTrayIcon(!config.disabledTrayIcon());
                m_persist = !config.autoCloseIdleDaemon();
                updateRackService();
                if (m_rack && m_rack->window()) {
                    m_rack->window()->setDisplayMode(config.rackDisplayMode());
                    m_rack->window()->setPosition(config.rackPosition());
                }
            });

#if !defined(DISABLE_UPDATE_CHECKER)
    // Do not build the network stack (QNetworkAccessManager plus the TLS
    // libraries behind it) at startup: this process may spend its whole life
    // as a tray icon and clipboard monitor. The first automatic check runs a
    // bit later, when the daemon is already warm.
    QTimer::singleShot(1000 * 60, this, [this] {
        if (ConfigHandler().checkForUpdates()) {
            getLatestAvailableVersion();
        }
    });
#endif
}

#ifdef Q_OS_MACOS
// A background accessory application is a prime App Nap candidate, and once
// napped its timers (the rack hover polling among them) stop firing. Opt out
// for the lifetime of the process while still allowing idle system sleep.
static void disableAppNap()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    id processInfo = reinterpret_cast<id (*)(Class, SEL)>(objc_msgSend)(
      objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
    if (!processInfo) {
        return;
    }
    id reason = reinterpret_cast<id (*)(Class, SEL, const char*)>(objc_msgSend)(
      objc_getClass("NSString"),
      sel_registerName("stringWithUTF8String:"),
      "Rack hover polling must keep running");
    // NSActivityUserInitiatedAllowingIdleSystemSleep = 0x00FFFFFFULL
    reinterpret_cast<id (*)(id, SEL, unsigned long long, id)>(objc_msgSend)(
      processInfo,
      sel_registerName("beginActivityWithOptions:reason:"),
      0x00FFFFFFULL,
      reason);
}
#endif

void FlameshotDaemon::start()
{
    if (!m_instance) {
#ifdef Q_OS_MACOS
        disableAppNap();
#endif
        m_instance = new FlameshotDaemon();
        // Tray icon needs FlameshotDaemon::instance() to be non-null
        m_instance->initTrayIcon();
        qApp->setQuitOnLastWindowClosed(false);
        m_instance->updateRackService();
    }
}

void FlameshotDaemon::createPin(const QPixmap& capture, QRect geometry)
{
    if (instance()) {
        instance()->attachPin(capture, geometry);
        return;
    }

    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

    // A QPixmap loses its device pixel ratio when streamed, so send it along.
#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.snaprack.SnapRack"));
    stream << QStringLiteral("attachPin") << capture << geometry
           << capture.devicePixelRatio();
    kdsa.sendMessage(data);
#else
    stream << capture << geometry << capture.devicePixelRatio();
    QDBusMessage m = createMethodCall(QStringLiteral("attachPin"));
    m << data;
    call(m);
#endif
}

void FlameshotDaemon::hangOnRack(const QPixmap& capture)
{
    if (!ConfigHandler().rackEnabled() || !rackplatform::rackSupported()) {
        return;
    }
    if (instance()) {
        instance()->attachRack(capture);
        return;
    }

    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.snaprack.SnapRack"));
    stream << QStringLiteral("attachRack") << capture
           << capture.devicePixelRatio();
    kdsa.sendMessage(data);
#else
    stream << capture << capture.devicePixelRatio();
    QDBusMessage m = createMethodCall(QStringLiteral("hangScreenshot"));
    m << data;
    call(m);
#endif
}

void FlameshotDaemon::copyToClipboard(const QPixmap& capture)
{
    if (instance()) {
        instance()->attachScreenshotToClipboard(capture);
        return;
    }

    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.snaprack.SnapRack"));
    stream << QStringLiteral("attachScreenshotToClipboard") << capture;
    kdsa.sendMessage(data);
#else
    stream << capture;
    QDBusMessage m =
      createMethodCall(QStringLiteral("attachScreenshotToClipboard"));

    m << data;
    call(m);
#endif
}

void FlameshotDaemon::copyToClipboard(const QString& text,
                                      const QString& notification)
{
    if (instance()) {
        instance()->attachTextToClipboard(text, notification);
        return;
    }

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    auto kdsa = KDSingleApplication(QStringLiteral("org.snaprack.SnapRack"));
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream << QStringLiteral("attachTextToClipboard") << text << notification;
    kdsa.sendMessage(data);
#else
    auto m = createMethodCall(QStringLiteral("attachTextToClipboard"));
    m << text << notification;
    call(m);
#endif
}

/**
 * @brief Is this instance of flameshot hosting any windows as a daemon?
 */
bool FlameshotDaemon::isThisInstanceHostingWidgets()
{
    return instance() && !instance()->m_widgets.isEmpty();
}

void FlameshotDaemon::sendTrayNotification(const QString& text,
                                           const QString& title,
                                           const int timeout)
{
    if (m_trayIcon) {
        m_trayIcon->showMessage(
          title, text, QIcon(GlobalValues::iconPath()), timeout);
    }
}

#if !defined(DISABLE_UPDATE_CHECKER)
void FlameshotDaemon::showUpdateNotificationIfAvailable(CaptureWidget* widget)
{
    if (!m_appLatestUrl.isEmpty() &&
        ConfigHandler().ignoreUpdateToVersion().compare(m_appLatestVersion) <
          0) {
        widget->showAppUpdateNotification(m_appLatestVersion, m_appLatestUrl);
    }
}

void FlameshotDaemon::getLatestAvailableVersion()
{
    // This features is required for MacOS and Windows user and for Linux users
    // who installed Flameshot not from the repository.
    QNetworkRequest requestCheckUpdates(QUrl(FLAMESHOT_APP_VERSION_URL));
    if (nullptr == m_networkCheckUpdates) {
        m_networkCheckUpdates = new QNetworkAccessManager(this);
        connect(m_networkCheckUpdates,
                &QNetworkAccessManager::finished,
                this,
                &FlameshotDaemon::handleReplyCheckUpdates);
    }
    m_networkCheckUpdates->get(requestCheckUpdates);

    // check for updates each 24 hours
    QTimer::singleShot(1000 * 60 * 60 * 24, [this]() {
        if (ConfigHandler().checkForUpdates()) {
            this->getLatestAvailableVersion();
        }
    });
}

void FlameshotDaemon::checkForUpdates()
{
    bool autoCheckEnabled = ConfigHandler().checkForUpdates();

    if (autoCheckEnabled) {
        if (!m_appLatestUrl.isEmpty()) {
            QDesktopServices::openUrl(QUrl(m_appLatestUrl));
        }
    } else {
        m_showManualCheckAppUpdateStatus = true;

        if (m_appLatestUrl.isEmpty()) {
            getLatestAvailableVersion();
        } else {
            QVersionNumber appLatestVersion =
              QVersionNumber::fromString(m_appLatestVersion);
            if (Flameshot::instance()->getVersion() < appLatestVersion) {
                QDesktopServices::openUrl(QUrl(m_appLatestUrl));
            } else {
                sendTrayNotification(tr("You have the latest version"),
                                     "SnapRack");
            }
        }
    }
}
#endif

/**
 * @brief Return the daemon instance.
 *
 * If this instance of flameshot is the daemon, a singleton instance of
 * `FlameshotDaemon` is returned. As a side effect`start` will called if it
 * wasn't called earlier. If this instance of flameshot is not the daemon,
 * `nullptr` is returned.
 *
 * This strategy is used because the daemon needs to receive signals from D-Bus,
 * for which an instance of a `QObject` is required. The singleton serves as
 * that object.
 */
FlameshotDaemon* FlameshotDaemon::instance()
{
    // Because we don't use DBus on MacOS, each instance of flameshot is its own
    // mini-daemon, responsible for hosting its own persistent widgets (e.g.
    // pins).
#if defined(Q_OS_MACOS)
    start();
#endif
    return m_instance;
}

/**
 * @brief Quit the daemon if it has nothing to do and the 'persist' flag is not
 * set.
 */
void FlameshotDaemon::quitIfIdle()
{
    if (m_persist) {
        return;
    }
    // A settings window is still on screen (possibly owned by another
    // process): the daemon must outlive it, or the window would close under
    // the user and later module toggles would never be applied.
    if (m_settingsLocalOpen || !m_settingsRemoteCallers.isEmpty()) {
        return;
    }
    if (!m_hostingClipboard && m_widgets.isEmpty()) {
        qApp->exit(E_OK);
    }
}

// SERVICE METHODS

void FlameshotDaemon::attachPin(const QPixmap& pixmap, QRect geometry)
{
    auto* pinWidget = new PinWidget(pixmap, geometry);
    m_widgets.append(pinWidget);
    connect(pinWidget, &QObject::destroyed, this, [=, this]() {
        m_widgets.removeOne(pinWidget);
        quitIfIdle();
    });

    pinWidget->show();
    pinWidget->activateWindow();
}

void FlameshotDaemon::attachRackService()
{
    m_rack = RackService::instance();
    m_rack->ensureStarted();
    connect(m_rack, &RackService::settingsRequested, this, [] {
        Flameshot::instance()->config();
    });
    if (QWidget* host = m_rack->hostWidget()) {
        m_widgets.append(host);
        connect(host, &QObject::destroyed, this, [this]() {
            m_widgets.removeOne(m_rack ? m_rack->hostWidget() : nullptr);
            m_rack = nullptr;
            quitIfIdle();
        });
    }
    // The rack may have just been created while a settings window is open.
    m_rackSettingsSourceApplied = false;
    updateRackSettingsHidden();
}

void FlameshotDaemon::attachRack(const QPixmap& pixmap)
{
    if (!rackplatform::rackSupported()) {
        return;
    }
    if (!m_rack) {
        attachRackService();
    }
    m_rack->addScreenshot(pixmap.toImage());
}

// The rack service hosts both the rack window and clipboard history
// recording; it must run when either feature is on, even if the rack
// window itself is disabled.
void FlameshotDaemon::updateRackService()
{
    ConfigHandler config;
    const bool wantService =
      config.rackEnabled() || config.rackClipboardHistory();
    if (!wantService || !rackplatform::rackSupported()) {
        if (!m_rack) {
            return;
        }
        if (QWidget* host = m_rack->hostWidget()) {
            m_widgets.removeOne(host);
        }
        m_rack->setEnabled(false);
        m_rack->setClipboardHistoryEnabled(config.rackClipboardHistory());
        quitIfIdle();
        return;
    }
    if (!m_rack) {
        attachRackService();
    }
    // The service records clipboard history even when the rack window is
    // hidden, so its host must keep the daemon alive in both cases.
    if (QWidget* host = m_rack->hostWidget();
        host && !m_widgets.contains(host)) {
        m_widgets.append(host);
    }
    m_rack->setClipboardHistoryEnabled(config.rackClipboardHistory());
    m_rack->setEnabled(config.rackEnabled());
}

void FlameshotDaemon::setRackCaptureActive(bool active)
{
    if (instance()) {
        instance()->applyRackCaptureActive(active);
#ifdef Q_OS_MACOS
        if (active) {
            // QWidget::hide() only queues the window server transaction;
            // the compositor still shows the rack for a frame or two, so a
            // screen grab issued immediately afterwards would capture the
            // rack pixels. Give the window server a beat before grabbing.
            qApp->processEvents();
            QThread::msleep(100);
        }
#endif
        return;
    }

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    if (!ConfigHandler().rackEnabled() || !rackplatform::rackSupported()) {
        return;
    }
    // No rack to hide unless the daemon is already running; a blocking
    // call here would otherwise activate it just for this.
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface()->isServiceRegistered(
                                QStringLiteral("org.snaprack.SnapRack"))) {
        return;
    }
    QDBusMessage m = createMethodCall(QStringLiteral("rackCaptureActive"));
    m << active;
    // Blocking call: the daemon replies once the rack is hidden/shown, so
    // the caller can safely grab pixels right after this returns.
    call(m);
#endif
}

void FlameshotDaemon::setRackSettingsActive(bool active)
{
#if defined(Q_OS_MACOS) && defined(USE_KDSINGLEAPPLICATION)
    // Forward unconditionally: instance() starts a mini-daemon in every
    // macOS process that asks for it, so the local-instance check below can
    // never distinguish the rack-hosting primary from a secondary process
    // and the forward would never run. The primary applies the hold itself
    // when the message loops back, so in-process settings windows (tray
    // menu) keep working through the same path.
    {
        QByteArray data;
        QDataStream stream(&data, QIODevice::WriteOnly);
        stream << QStringLiteral("rackSettingsActive") << active;
        auto kdsa =
          KDSingleApplication(QStringLiteral("org.snaprack.SnapRack"));
        kdsa.sendMessage(data);
    }
    return;
#else
    if (instance()) {
        instance()->applyRackSettingsActive(active);
        return;
    }
#endif

#if defined(USE_KDSINGLEAPPLICATION) && defined(Q_OS_WIN)
    // No local daemon: the settings window lives in a secondary process
    // (`snaprack-cli.exe config` spawns one). Forward the hold to the
    // primary instance like every other cross-process request.
    // Fire-and-forget: the rack hides a beat after the window appears rather
    // than before it, which beats wedging a closing window on a dead daemon.
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream << QStringLiteral("rackSettingsActive") << active;
    auto kdsa = KDSingleApplication(QStringLiteral("org.snaprack.SnapRack"));
    kdsa.sendMessage(data);
#elif !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
    // No rack to hide unless the daemon is already running; opening settings
    // must not start one just for this.
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface()->isServiceRegistered(
                                QStringLiteral("org.snaprack.SnapRack"))) {
        return;
    }
    QDBusMessage m = createMethodCall(QStringLiteral("rackSettingsActive"));
    // The caller's unique bus name lets the daemon release the rack if this
    // process dies without closing its settings window cleanly.
    m << active << bus.baseService();
    checkDBusConnection(bus);
    // Blocking on acquire: the daemon hides the rack before replying, so the
    // settings window does not come up with the rack still on top of it. The
    // release must not block: it fires while the window is being torn down,
    // and nothing the caller does afterwards depends on the rack being back.
    bus.call(m, active ? QDBus::Block : QDBus::NoBlock);
#endif
}

void FlameshotDaemon::applyRackCaptureActive(bool active)
{
    if (!m_rack || !m_rack->window()) {
        return;
    }
    if (m_rack->window()->setCaptureActive(QStringLiteral("capture"), active)) {
        // The rack was on screen and is hidden now, but a compositing window
        // manager keeps it in every grab until its next frame. Settle here,
        // on the side that knows whether anything was hidden: in-process
        // captures grab right after this returns, and the D-Bus reply that
        // CLI callers wait for is only sent once this slot is over.
        rackplatform::settleAfterHide();
    }
}

void FlameshotDaemon::applyRackSettingsActive(bool active,
                                              const QString& caller)
{
    if (caller.isEmpty()) {
        m_settingsLocalOpen = active;
    } else if (active) {
        m_settingsRemoteCallers.insert(caller);
    } else {
        m_settingsRemoteCallers.remove(caller);
    }
    updateRackSettingsHidden();
}

void FlameshotDaemon::applyRackSettingsActiveSecondary(bool active)
{
    // KDSingleApplication messages carry no caller identity, so secondary
    // settings windows share one refcount. A secondary dying without its
    // release cannot be detected on these platforms; the closeEvent release
    // covers every real close path.
    m_settingsSecondaryCount =
      std::max(0, m_settingsSecondaryCount + (active ? 1 : -1));
    updateRackSettingsHidden();
}

void FlameshotDaemon::updateRackSettingsHidden()
{
    const bool hidden = m_settingsLocalOpen ||
                        !m_settingsRemoteCallers.isEmpty() ||
                        m_settingsSecondaryCount > 0;
    if (!m_rack || !m_rack->window()) {
        // Applied by attachRackService() if the rack is started later.
        return;
    }
    if (hidden == m_rackSettingsSourceApplied) {
        return;
    }
    m_rackSettingsSourceApplied = hidden;
    m_rack->window()->setCaptureActive(QStringLiteral("settings"), hidden);
}

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
void FlameshotDaemon::handleNameOwnerChanged(const QString& name,
                                             const QString& oldOwner,
                                             const QString& newOwner)
{
    Q_UNUSED(oldOwner);
    if (!newOwner.isEmpty() || !m_settingsRemoteCallers.remove(name)) {
        return;
    }
    updateRackSettingsHidden();
}
#endif

void FlameshotDaemon::attachScreenshotToClipboard(const QPixmap& pixmap)
{
    m_hostingClipboard = true;
    QClipboard* clipboard = QApplication::clipboard();
    clipboard->blockSignals(true);
    // This variable is necessary because the signal doesn't get blocked on
    // windows for some reason
    m_clipboardSignalBlocked = true;
    saveToClipboard(pixmap);
    clipboard->blockSignals(false);
}

// D-BUS / KDSingleApplication METHODS

void FlameshotDaemon::attachPin(const QByteArray& data)
{
    QDataStream stream(data);
    QPixmap pixmap;
    QRect geometry;

    readPin(stream, pixmap, geometry);

    attachPin(pixmap, geometry);
}

void FlameshotDaemon::attachRack(const QByteArray& data)
{
    QDataStream stream(data);
    QPixmap pixmap;
    qreal devicePixelRatio = 0;
    stream >> pixmap >> devicePixelRatio;
    if (stream.status() == QDataStream::Ok && devicePixelRatio > 0) {
        pixmap.setDevicePixelRatio(devicePixelRatio);
    }

    attachRack(pixmap);
}

void FlameshotDaemon::attachScreenshotToClipboard(const QByteArray& screenshot)
{
    QDataStream stream(screenshot);
    QPixmap p;
    stream >> p;

    attachScreenshotToClipboard(p);
}

void FlameshotDaemon::attachTextToClipboard(const QString& text,
                                            const QString& notification)
{
    // Must send notification before clipboard modification on linux
    if (!notification.isEmpty()) {
        AbstractLogger::info() << notification;
    }

    m_hostingClipboard = true;
    QClipboard* clipboard = QApplication::clipboard();

    clipboard->blockSignals(true);
    // This variable is necessary because the signal doesn't get blocked on
    // windows for some reason
    m_clipboardSignalBlocked = true;
    clipboard->setText(text);
    clipboard->blockSignals(false);
}

void FlameshotDaemon::initTrayIcon()
{
    if (!ConfigHandler().disabledTrayIcon()) {
        enableTrayIcon(true);
    }
#if defined(Q_OS_WIN)
    GlobalShortcutFilter* nativeFilter = new GlobalShortcutFilter(this);
    qApp->installNativeEventFilter(nativeFilter);
#endif
#if defined(Q_OS_MACOS)
    // The manager owns its Carbon registrations and reacts to configuration
    // changes by itself; the daemon only needs to keep it alive.
    new MacGlobalShortcutManager(this);
#endif
}

void FlameshotDaemon::enableTrayIcon(bool enable)
{
    if (enable) {
        if (m_trayIcon == nullptr) {
            m_trayIcon = new TrayIcon();
        } else {
            m_trayIcon->show();
            return;
        }
    } else if (m_trayIcon) {
        m_trayIcon->hide();
    }
}

#if !defined(DISABLE_UPDATE_CHECKER)
void FlameshotDaemon::handleReplyCheckUpdates(QNetworkReply* reply)
{
    // Only this one request used the network stack; free it again (a fresh
    // manager is built for the next scheduled check).
    reply->deleteLater();
    if (m_networkCheckUpdates) {
        m_networkCheckUpdates->deleteLater();
        m_networkCheckUpdates = nullptr;
    }
    if (!ConfigHandler().checkForUpdates() &&
        !m_showManualCheckAppUpdateStatus) {
        return;
    }

    if (reply->error() == QNetworkReply::NoError) {
        QJsonDocument response = QJsonDocument::fromJson(reply->readAll());
        QJsonObject json = response.object();
        m_appLatestVersion = json["tag_name"].toString().replace("v", "");

        QVersionNumber appLatestVersion =
          QVersionNumber::fromString(m_appLatestVersion);
        if (Flameshot::instance()->getVersion() < appLatestVersion) {
            emit newVersionAvailable(appLatestVersion);
            m_appLatestUrl = json["html_url"].toString();
            if (m_showManualCheckAppUpdateStatus) {
                QDesktopServices::openUrl(QUrl(m_appLatestUrl));
            }
        } else if (m_showManualCheckAppUpdateStatus) {
            sendTrayNotification(tr("You have the latest version"), "SnapRack");
        }
    } else {
        qWarning() << "Failed to get information about the latest version. "
                   << reply->errorString();
        if (m_showManualCheckAppUpdateStatus) {
            if (FlameshotDaemon::instance()) {
                FlameshotDaemon::instance()->sendTrayNotification(
                  tr("Failed to get information about the latest version."),
                  "SnapRack");
            }
        }
    }
    m_showManualCheckAppUpdateStatus = false;
}
#endif

#if !(defined(Q_OS_MACOS) || defined(Q_OS_WIN))
QDBusMessage FlameshotDaemon::createMethodCall(const QString& method)
{
    QDBusMessage m =
      QDBusMessage::createMethodCall(QStringLiteral("org.snaprack.SnapRack"),
                                     QStringLiteral("/"),
                                     QLatin1String(""),
                                     method);
    return m;
}

void FlameshotDaemon::checkDBusConnection(const QDBusConnection& connection)
{
    if (!connection.isConnected()) {
        AbstractLogger::error() << tr("Unable to connect via DBus");
        qApp->exit(E_DBUSCONN);
    }
}

void FlameshotDaemon::call(const QDBusMessage& m)
{
    QDBusConnection sessionBus = QDBusConnection::sessionBus();
    checkDBusConnection(sessionBus);
    sessionBus.call(m);
}
#endif

#if defined(USE_KDSINGLEAPPLICATION) &&                                        \
  (defined(Q_OS_MACOS) || defined(Q_OS_WIN))
void FlameshotDaemon::messageReceivedFromSecondaryInstance(
  const QByteArray& message)
{
    // qDebug() << "Received message from second instance:" << message;

    QByteArray messageCopy = message;
    QBuffer buffer(&messageCopy);
    buffer.open(QIODevice::ReadOnly);
    QDataStream stream(&buffer);
    QString methodCall;
    stream >> methodCall;
    // qDebug() << "Method:" << methodCall;

    if (methodCall == QStringLiteral("attachPin")) {
        QPixmap capture;
        QRect geometry;
        readPin(stream, capture, geometry);
        // qDebug() << "Pixmap:" << capture;
        // qDebug() << "Geometry:" << geometry;
        if (!capture.isNull()) {
            FlameshotDaemon::instance()->attachPin(capture, geometry);
        } else {
            qWarning() << "Received \"attachPin\" from second instance, but "
                          "pixmap is empty!";
        }
    } else if (methodCall == QStringLiteral("attachRack")) {
        QPixmap capture;
        qreal devicePixelRatio = 0;
        stream >> capture >> devicePixelRatio;
        if (devicePixelRatio > 0) {
            capture.setDevicePixelRatio(devicePixelRatio);
        }
        if (!capture.isNull()) {
            FlameshotDaemon::instance()->attachRack(capture);
        } else {
            qWarning() << "Received \"attachRack\" from second instance, but "
                          "pixmap is empty!";
        }
    } else if (methodCall == QStringLiteral("attachScreenshotToClipboard")) {
        QPixmap capture;
        stream >> capture;
        // qDebug() << "Pixmap:" << capture;
        if (!capture.isNull()) {
            FlameshotDaemon::instance()->attachScreenshotToClipboard(capture);
        } else {
            qWarning() << "Received \"attachScreenshotToClipboard\" from "
                          "second instance, but pixmap is empty!";
        }
    } else if (methodCall == (QStringLiteral("attachTextToClipboard"))) {
        QString text;
        QString notification;
        stream >> text >> notification;
        // qDebug() << "Text:" << text;
        // qDebug() << "Notification:" << notification;
        if (!text.isEmpty()) {
            FlameshotDaemon::instance()->attachTextToClipboard(text,
                                                               notification);
        } else {
            qWarning() << "Received \"attachTextToClipboard\" from second "
                          "instance, but text is empty!";
        }
    } else if (methodCall == QStringLiteral("rackSettingsActive")) {
        bool active = false;
        stream >> active;
        FlameshotDaemon::instance()->applyRackSettingsActiveSecondary(active);
    } else {
        qWarning() << "Received unknown message from second instance:"
                   << message;
    }
}
#endif

// STATIC ATTRIBUTES
FlameshotDaemon* FlameshotDaemon::m_instance = nullptr;
