// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "rackservice.h"

#include "rackwindow.h"
#include "utils/confighandler.h"

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImageReader>
#include <QMimeData>
#include <QPair>
#include <QSet>
#include <QSettings>
#include <QTimer>

#ifdef Q_OS_MACOS
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include <QStandardPaths>

RackService* RackService::m_instance = nullptr;

namespace {

// Entries live under <app data>/rack/{screenshots,clipboard}/ as one
// <id>.png or <id>.txt plus a <id>.meta sidecar per entry.
QDir rackStorageDir(const QString& name)
{
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
             QStringLiteral("/rack/") + name);
    dir.mkpath(QStringLiteral("."));
    // Stored entries can contain sensitive content; keep them owner-only.
    QFile::setPermissions(dir.absolutePath(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                            QFileDevice::ExeOwner);
    return dir;
}

// One-time migration of rack storage from the legacy flameshot branding:
// AppDataLocation moved from <org=flameshot>/<app=flameshot> to
// snaprack/snaprack; copy the old tree if the new one is empty.
void migrateLegacyRackStorage()
{
    QDir current(
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    // The new data directory may not exist yet on first launch, so resolve the
    // two parent levels lexically instead of using QDir::cdUp() (which can
    // fail before the directory has been created).
    const QString dataRoot =
      QDir::cleanPath(current.absoluteFilePath(QStringLiteral("../..")));
    const QDir legacyRack(dataRoot +
                          QStringLiteral("/flameshot/flameshot/rack"));
    const QDir currentRack(current.filePath(QStringLiteral("rack")));
    bool currentHasEntries = false;
    for (const QString& sub :
         { QStringLiteral("screenshots"), QStringLiteral("clipboard") }) {
        const QDir dst(currentRack.filePath(sub));
        if (!dst.entryList(QDir::Files | QDir::NoDotAndDotDot).isEmpty()) {
            currentHasEntries = true;
            break;
        }
    }
    if (!legacyRack.exists() || currentHasEntries) {
        return;
    }
    for (const QString& sub :
         { QStringLiteral("screenshots"), QStringLiteral("clipboard") }) {
        const QDir src(legacyRack.filePath(sub));
        if (!src.exists()) {
            continue;
        }
        const QString dstPath = currentRack.filePath(sub);
        currentRack.mkpath(sub);
        for (const QString& file : src.entryList(QDir::Files)) {
            QFile::copy(src.filePath(file), QDir(dstPath).filePath(file));
        }
    }
}

void persistModel(RackContentModel& model,
                  const QString& name,
                  const QSet<QString>& staleIds)
{
    QDir dir = rackStorageDir(name);
    QSet<QString> live;
    for (const auto& entry : model.entries()) {
        live.insert(entry.id);
    }
    for (const QString& file : dir.entryList({ QStringLiteral("*.png"),
                                               QStringLiteral("*.txt"),
                                               QStringLiteral("*.meta") },
                                             QDir::Files)) {
        // A preview is named <id>.thumb.png; strip the whole suffix so it is
        // still attributed to its entry.
        const QString id =
          file.endsWith(QStringLiteral(".thumb.png"))
            ? file.left(file.size() - QStringLiteral(".thumb.png").size())
            : file.left(file.lastIndexOf(u'.'));
        if (!live.contains(id)) {
            dir.remove(file);
        }
    }
    const auto ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
    // Entries whose payload is on disk after this pass; their decoded full
    // image is dropped afterwards (restored entries were never decoded in
    // full in the first place).
    QVector<QPair<QString, QString>> persisted;
    for (const auto& entry : model.entries()) {
        const bool imageEntry = entry.isImage();
        const QString payloadPath =
          dir.filePath(entry.id + (imageEntry ? QStringLiteral(".png")
                                              : QStringLiteral(".txt")));
        bool payloadOk = QFile::exists(payloadPath);
        if (!payloadOk) {
            if (imageEntry) {
                // Only entries added since the last save carry the full image
                // still decoded; the PNG on disk is what everything else reads.
                payloadOk = !entry.fullImage.isNull() &&
                            entry.fullImage.save(payloadPath, "PNG");
            } else {
                QFile file(payloadPath);
                const QByteArray utf8 = entry.text.toUtf8();
                payloadOk = file.open(QIODevice::WriteOnly) &&
                            file.write(utf8) == utf8.size();
            }
            if (payloadOk) {
                QFile::setPermissions(payloadPath, ownerOnly);
            } else {
                // A failed or truncated payload must not leave a partial
                // file that would block retries or load incomplete data.
                QFile::remove(payloadPath);
            }
        }
        if (!payloadOk) {
            continue;
        }
        persisted.append({ entry.id, imageEntry ? payloadPath : QString() });
        // Store the small preview next to the payload: restoring the history
        // then decodes thumbnails only instead of every full screenshot.
        if (imageEntry && !entry.preview.isNull()) {
            const QString thumbPath =
              dir.filePath(entry.id + QStringLiteral(".thumb.png"));
            if ((staleIds.contains(entry.id) || !QFile::exists(thumbPath)) &&
                entry.preview.save(thumbPath, "PNG")) {
                QFile::setPermissions(thumbPath, ownerOnly);
            }
        }
        const QString metaPath =
          dir.filePath(entry.id + QStringLiteral(".meta"));
        // Only entries added since the last persist need their sidecar
        // written: a re-added entry keeps its id but gets a fresh createdUtc,
        // which must reach disk for restore ordering. Rewriting the meta of
        // every entry stalled the daemon for most of a second each time the
        // history was full. The staleness is consumed before the write,
        // though, so an entry whose sidecar never landed (a failed write, a
        // crash mid-persist) would never be written at all: fall back to the
        // file's absence, which costs one stat per entry.
        if (!staleIds.contains(entry.id) && QFile::exists(metaPath)) {
            continue;
        }
        QSettings meta(metaPath, QSettings::IniFormat);
        meta.setValue(QStringLiteral("createdUtc"),
                      entry.createdUtc.toString(Qt::ISODateWithMs));
        meta.setValue(QStringLiteral("digest"),
                      QString::fromLatin1(entry.digest.toHex()));
        if (imageEntry && entry.imageSize.isValid()) {
            meta.setValue(QStringLiteral("imageWidth"),
                          entry.imageSize.width());
            meta.setValue(QStringLiteral("imageHeight"),
                          entry.imageSize.height());
        }
        meta.sync();
        QFile::setPermissions(metaPath, ownerOnly);
    }
    for (const auto& done : persisted) {
        model.markPersisted(done.first, done.second);
    }
}

QVector<RackEntry> loadEntries(const QString& name)
{
    QDir dir = rackStorageDir(name);
    QVector<RackEntry> loaded;
    for (const QString& metaName :
         dir.entryList({ QStringLiteral("*.meta") }, QDir::Files)) {
        const QString id =
          metaName.left(metaName.size() - QStringLiteral(".meta").size());
        QSettings meta(dir.filePath(metaName), QSettings::IniFormat);
        RackEntry entry;
        entry.id = id;
        entry.createdUtc =
          QDateTime::fromString(
            meta.value(QStringLiteral("createdUtc")).toString(),
            Qt::ISODateWithMs)
            .toUTC();
        entry.digest = QByteArray::fromHex(
          meta.value(QStringLiteral("digest")).toString().toLatin1());
        const QString pngPath = dir.filePath(id + QStringLiteral(".png"));
        const QString txtPath = dir.filePath(id + QStringLiteral(".txt"));
        if (QFile::exists(pngPath)) {
            // Restoring must not decode every full-resolution screenshot:
            // prefer the stored preview (and the original size from the
            // sidecar) and fall back to decoding the original once, which
            // also writes a preview for the next start.
            QSize dims;
            if (meta.contains(QStringLiteral("imageWidth")) &&
                meta.contains(QStringLiteral("imageHeight"))) {
                dims = QSize(meta.value(QStringLiteral("imageWidth")).toInt(),
                             meta.value(QStringLiteral("imageHeight")).toInt());
            }
            const QString thumbPath =
              dir.filePath(id + QStringLiteral(".thumb.png"));
            if (QFile::exists(thumbPath)) {
                entry.preview = QPixmap(thumbPath);
            }
            if (entry.preview.isNull()) {
                const QImage full(pngPath);
                if (full.isNull()) {
                    // Unreadable payload: fall through so the entry is dropped.
                } else {
                    if (!dims.isValid()) {
                        dims = full.size();
                    }
                    entry.preview =
                      QPixmap::fromImage(full.scaled(RackPreviewWidth,
                                                     RackPreviewHeight,
                                                     Qt::KeepAspectRatio,
                                                     Qt::SmoothTransformation));
                    if (!entry.preview.isNull()) {
                        const auto ownerOnly =
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner;
                        if (entry.preview.save(thumbPath, "PNG")) {
                            QFile::setPermissions(thumbPath, ownerOnly);
                        }
                    }
                }
            }
            if (!entry.preview.isNull()) {
                if (!dims.isValid()) {
                    QImageReader reader(pngPath);
                    dims = reader.size();
                }
                entry.imageSize = dims;
                entry.imagePath = pngPath;
                if (!meta.contains(QStringLiteral("imageWidth")) &&
                    dims.isValid()) {
                    meta.setValue(QStringLiteral("imageWidth"), dims.width());
                    meta.setValue(QStringLiteral("imageHeight"), dims.height());
                    meta.sync();
                }
            }
        } else if (QFile::exists(txtPath)) {
            QFile file(txtPath);
            if (file.open(QIODevice::ReadOnly)) {
                entry.text = QString::fromUtf8(file.readAll());
            }
        }
        if (entry.createdUtc.isValid() &&
            (entry.isImage() || !entry.text.isEmpty())) {
            loaded.append(entry);
        } else {
            // Meta without a readable payload is unrecoverable; drop it so
            // it does not pin the entry id or confuse later persists.
            dir.remove(metaName);
        }
    }
    std::sort(
      loaded.begin(), loaded.end(), [](const RackEntry& a, const RackEntry& b) {
          return a.createdUtc > b.createdUtc;
      });
    return loaded;
}

void wipeStorage(const QString& name)
{
    rackStorageDir(name).removeRecursively();
}

#ifdef Q_OS_MACOS
long macPasteboardChangeCount()
{
    static id pasteboard = nullptr;
    if (!pasteboard) {
        pasteboard = reinterpret_cast<id (*)(Class, SEL)>(objc_msgSend)(
          objc_getClass("NSPasteboard"), sel_registerName("generalPasteboard"));
    }
    if (!pasteboard) {
        return 0;
    }
    return reinterpret_cast<long (*)(id, SEL)>(objc_msgSend)(
      pasteboard, sel_registerName("changeCount"));
}
#endif

} // namespace

RackService::RackService(QObject* parent)
  : QObject(parent)
  , m_window(nullptr)
  , m_enabled(false)
  , m_clipboardBlocked(false)
  , m_storageLoaded(false)
{
    connect(QGuiApplication::clipboard(),
            &QClipboard::dataChanged,
            this,
            &RackService::onClipboardChanged);

#ifdef Q_OS_MACOS
    // Qt on macOS re-reads the system pasteboard mainly on application
    // activation, which a background accessory app rarely receives, so
    // QClipboard::dataChanged is unreliable here. Poll the NSPasteboard
    // change count instead and forward changes manually.
    auto* clipboardPoll = new QTimer(this);
    clipboardPoll->setInterval(500);
    connect(clipboardPoll, &QTimer::timeout, this, [this] {
        const long count = macPasteboardChangeCount();
        if (m_lastPasteboardChangeCount < 0) {
            m_lastPasteboardChangeCount = count;
            return;
        }
        if (count != m_lastPasteboardChangeCount) {
            m_lastPasteboardChangeCount = count;
            onClipboardChanged();
        }
    });
    clipboardPoll->start();
#endif
}

RackService* RackService::instance()
{
    if (!m_instance) {
        m_instance = new RackService();
    }
    return m_instance;
}

void RackService::ensureStarted()
{
    if (!m_window) {
        m_window = new RackWindow(m_model, m_clipboardModel);
        m_window->setClipboardHistoryEnabled(
          ConfigHandler().rackClipboardHistory());
        connect(m_window,
                &RackWindow::copyRequested,
                this,
                &RackService::copyToClipboard);
        connect(m_window, &RackWindow::settingsRequested, this, [this] {
            emit settingsRequested();
        });
    }
    if (!m_storageLoaded) {
        m_storageLoaded = true;
        migrateLegacyRackStorage();
        m_model.restore(loadEntries(QStringLiteral("screenshots")));
        if (ConfigHandler().rackClipboardHistory()) {
            m_clipboardModel.restore(loadEntries(QStringLiteral("clipboard")));
        }
        connect(&m_model, &RackContentModel::changed, this, [this] {
            persistModel(
              m_model, QStringLiteral("screenshots"), m_model.takeStaleIds());
        });
        connect(&m_clipboardModel, &RackContentModel::changed, this, [this] {
            persistModel(m_clipboardModel,
                         QStringLiteral("clipboard"),
                         m_clipboardModel.takeStaleIds());
        });
    }
    setEnabled(ConfigHandler().rackEnabled());
    m_window->setDisplayMode(ConfigHandler().rackDisplayMode());
    m_window->setPosition(ConfigHandler().rackPosition());
}

void RackService::addScreenshot(const QImage& image)
{
    if (image.isNull()) {
        return;
    }
    ensureStarted();
    m_model.add(QString(), image);
    if (m_enabled) {
        m_window->updateVisibility();
    }
}

void RackService::setEnabled(bool enabled)
{
    m_enabled = enabled;
    if (!m_window) {
        return;
    }
    m_window->setServiceEnabled(enabled);
    m_window->updateVisibility();
}

bool RackService::enabled() const
{
    return m_enabled;
}

void RackService::setClipboardHistoryEnabled(bool enabled)
{
    if (m_window) {
        m_window->setClipboardHistoryEnabled(enabled);
    }
    const bool wasEnabled = m_clipboardHistoryEnabled.value_or(true);
    m_clipboardHistoryEnabled = enabled;
    if (enabled || !wasEnabled) {
        // The daemon reapplies the setting on every configuration change;
        // only the switch to "off" may wipe, once.
        return;
    }
    // Turning the feature off also drops anything already collected, in
    // memory and on disk. A daemon starting with the feature off passes here
    // too, clearing whatever an earlier run may have left behind.
    m_clipboardModel.clear();
    wipeStorage(QStringLiteral("clipboard"));
}

RackWindow* RackService::window() const
{
    return m_window;
}

RackContentModel* RackService::screenshotsModel()
{
    return &m_model;
}

RackContentModel* RackService::clipboardModel()
{
    return &m_clipboardModel;
}

QWidget* RackService::hostWidget() const
{
    return m_window;
}

void RackService::copyToClipboard(const RackEntry& entry)
{
    QClipboard* clipboard = QGuiApplication::clipboard();
    setClipboardBlocked(true);
    auto* mime = new QMimeData;
    if (!entry.isImage()) {
        mime->setText(entry.text);
    } else {
        mime->setImageData(entry.loadFullImage());
    }
    clipboard->setMimeData(mime);
    // dataChanged is delivered asynchronously on Windows and macOS: lifting
    // the block right here would race the signal, and this very copy would
    // be filed as a new clipboard change, bumping the entry to the top of
    // the history. Stay blocked until the signal for this write has been
    // consumed; the timer covers the signal never arriving (a clipboard
    // manager swallowing it), and a foreign copy landing in the window is
    // the acceptable cost.
    ++m_clipboardPendingSelfWrites;
    QTimer::singleShot(2000, this, [this] {
        // Last-resort reset: if some write never produced a signal the
        // history must not stay deaf forever. Resetting early only revives
        // the re-bump in that corner, which is the benign failure.
        m_clipboardPendingSelfWrites = 0;
        m_clipboardBlocked = false;
    });
#ifdef Q_OS_MACOS
    // The pasteboard poller does not see the blocked flag: on its next tick
    // it would report this very write as a new clipboard change and file the
    // copied entry again (bumping it to the top of the history). Adopt the
    // new change count as the baseline instead.
    m_lastPasteboardChangeCount = macPasteboardChangeCount();
#endif
}

void RackService::setClipboardBlocked(bool blocked)
{
    m_clipboardBlocked = blocked;
    if (!blocked) {
        m_clipboardPendingSelfWrites = 0;
    }
}

void RackService::onClipboardChanged()
{
    if (m_clipboardBlocked) {
        // The change announcing our own copy: consume it and lift the block.
        if (m_clipboardPendingSelfWrites > 0) {
            --m_clipboardPendingSelfWrites;
            if (m_clipboardPendingSelfWrites == 0) {
                m_clipboardBlocked = false;
            }
        }
        return;
    }
    if (!ConfigHandler().rackClipboardHistory()) {
        return;
    }
    const QMimeData* data = QGuiApplication::clipboard()->mimeData();
    if (!data || clipboardExcludedFromHistory(*data)) {
        return;
    }
    if (data->hasImage()) {
        const QImage image = data->imageData().value<QImage>();
        if (!image.isNull()) {
            m_clipboardModel.add(QString(), image);
            return;
        }
    }
    if (data->hasText()) {
        m_clipboardModel.add(data->text());
    }
}
