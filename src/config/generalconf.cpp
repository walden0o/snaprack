// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "generalconf.h"

#include "config/switchrow.h"
#include "settingstheme.h"
#include "utils/confighandler.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSizePolicy>
#include <QSpinBox>

namespace {
// Spin boxes in a scrollable settings page must not swallow the wheel:
// scrolling the page with the cursor over a focused box otherwise edits
// the value behind the user's back. Arrows and typing still work.
class WheelBlocker : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        if (event->type() == QEvent::Wheel) {
            return true;
        }
        return QObject::eventFilter(obj, event);
    }
};

void tameSpinBox(QSpinBox* box)
{
    box->installEventFilter(new WheelBlocker(box));
    box->setMinimumWidth(72);
    box->setAlignment(Qt::AlignCenter);
}
} // namespace
#include <QStandardPaths>
#include <QStringDecoder>
#include <QVBoxLayout>

GeneralConf::GeneralConf(QWidget* parent)
  : QWidget(parent)
  , m_historyConfirmationToDelete(nullptr)
  , m_undoLimit(nullptr)
  , m_groupLayout(nullptr)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setAlignment(Qt::AlignTop);

    // Scroll area adapts the size of the content on small screens.
    // It must be initialized before the checkboxes.
    initScrollArea();

    beginGroup(tr("Startup && system"));
    initAutostart();
    initAutoCloseIdleDaemon();
    initShowTrayIcon();
    initShowDesktopNotification();
    initShowAbortNotification();
#if !defined(DISABLE_UPDATE_CHECKER)
    initCheckForUpdates();
#endif
    initShowStartupLaunchMessage();
    initShowQuitPrompt();
    initAllowMultipleGuiInstances();

    beginGroup(tr("Capture"));
    initSaveLastRegion();
    initShowHelp();
    initShowSidePanelButton();
#if !defined(Q_OS_MACOS)
    initCaptureActiveMonitor();
#endif
#if defined(Q_OS_MACOS)
    initUseNativeFullscreen();
#endif
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    initUseX11LegacyScreenshot();
#endif
    initShowMagnifier();
    initSquareMagnifier();
    initShowSelectionGeometry();

    beginGroup(tr("Clipboard && saving"));
    initUseJpgForClipboard();
    initCopyOnDoubleClick();
    initSaveAfterCopy();
    initCopyPathAfterSave();

    initRackSettings();
#ifdef ENABLE_IMGUR
    beginGroup(tr("Upload"));
    initCopyAndCloseAfterUpload();
    initUploadWithoutConfirmation();
    initHistoryConfirmationToDelete();
    initUploadHistoryMax();
    initUploadClientSecret();
#endif

    beginGroup(tr("Interface"));
    initPredefinedColorPaletteLarge();
    initAntialiasingPinZoom();
    initUndoLimit();
    initInsecurePixelate();
    initJpegQuality();
    initReverseArrow();
    initDrawCircleCounterOutline();
    m_scrollAreaLayout->addStretch();
    // this has to be at the end
    initConfigButtons();
    updateComponents();
}

void GeneralConf::_updateComponents(bool allowEmptySavePath)
{
    ConfigHandler config;
    m_helpMessage->setChecked(config.showHelp());
    m_sidePanelButton->setChecked(config.showSidePanelButton());
    m_sysNotifications->setChecked(config.showDesktopNotification());
    m_abortNotifications->setChecked(config.showAbortNotification());
    m_autostart->setChecked(config.startupLaunch());
    m_saveAfterCopy->setChecked(config.saveAfterCopy());
    m_copyPathAfterSave->setChecked(config.copyPathAfterSave());
    m_antialiasingPinZoom->setChecked(config.antialiasingPinZoom());
    m_useJpgForClipboard->setChecked(config.useJpgForClipboard());
    m_copyOnDoubleClick->setChecked(config.copyOnDoubleClick());
#ifdef ENABLE_IMGUR
    m_uploadWithoutConfirmation->setChecked(config.uploadWithoutConfirmation());
    m_copyURLAfterUpload->setChecked(config.copyURLAfterUpload());
    m_historyConfirmationToDelete->setChecked(
      config.historyConfirmationToDelete());

    m_uploadHistoryMax->setValue(config.uploadHistoryMax());
#endif
#if !defined(DISABLE_UPDATE_CHECKER)
    m_checkForUpdates->setChecked(config.checkForUpdates());
#endif
    m_allowMultipleGuiInstances->setChecked(config.allowMultipleGuiInstances());
    m_showMagnifier->setChecked(config.showMagnifier());
    m_squareMagnifier->setChecked(config.squareMagnifier());
    m_saveLastRegion->setChecked(config.saveLastRegion());
    m_reverseArrow->setChecked(config.reverseArrow());
    m_drawCircleCounterOutline->setChecked(config.drawCircleCounterOutline());
    m_autoCloseIdleDaemon->setChecked(config.autoCloseIdleDaemon());
    m_predefinedColorPaletteLarge->setChecked(
      config.predefinedColorPaletteLarge());
    m_showStartupLaunchMessage->setChecked(config.showStartupLaunchMessage());
    m_showQuitPrompt->setChecked(config.showQuitPrompt());
    m_screenshotPathFixedCheck->setChecked(config.savePathFixed());
    m_undoLimit->setValue(config.undoLimit());

    if (allowEmptySavePath || !config.savePath().isEmpty()) {
        m_savePath->setText(config.savePath());
    }

    m_showTray->setChecked(!config.disabledTrayIcon());

#if !defined(Q_OS_MACOS)
    m_captureActiveMonitor->setChecked(config.captureActiveMonitor());
#endif
#if defined(Q_OS_MACOS)
    m_useNativeFullscreen->setChecked(config.useNativeFullscreen());
#endif
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    m_useX11LegacyScreenshot->setChecked(config.useX11LegacyScreenshot());
#endif
    m_rackDisplayMode->setCurrentIndex(
      config.rackDisplayMode() == QStringLiteral("always") ? 1 : 0);
    m_rackPosition->setCurrentIndex(
      std::max(0, m_rackPosition->findData(config.rackPosition())));
}

void GeneralConf::updateComponents()
{
    _updateComponents(false);
}

void GeneralConf::saveLastRegion(bool checked)
{
    ConfigHandler().setSaveLastRegion(checked);
}

void GeneralConf::showHelpChanged(bool checked)
{
    ConfigHandler().setShowHelp(checked);
}

void GeneralConf::showSidePanelButtonChanged(bool checked)
{
    ConfigHandler().setShowSidePanelButton(checked);
}

void GeneralConf::showDesktopNotificationChanged(bool checked)
{
    ConfigHandler().setShowDesktopNotification(checked);
}

void GeneralConf::showAbortNotificationChanged(bool checked)
{
    ConfigHandler().setShowAbortNotification(checked);
}

#if !defined(DISABLE_UPDATE_CHECKER)
void GeneralConf::checkForUpdatesChanged(bool checked)
{
    ConfigHandler().setCheckForUpdates(checked);
}
#endif

void GeneralConf::allowMultipleGuiInstancesChanged(bool checked)
{
    ConfigHandler().setAllowMultipleGuiInstances(checked);
}

void GeneralConf::autoCloseIdleDaemonChanged(bool checked)
{
    ConfigHandler().setAutoCloseIdleDaemon(checked);
}

void GeneralConf::autostartChanged(bool checked)
{
    ConfigHandler().setStartupLaunch(checked);
}

void GeneralConf::importConfiguration()
{
    QString fileName = QFileDialog::getOpenFileName(this, tr("Import"));
    if (fileName.isEmpty()) {
        return;
    }
    QFile file(fileName);
    if (!file.open(QFile::ReadOnly)) {
        QMessageBox::about(this, tr("Error"), tr("Unable to read file."));
        return;
    }
    QStringDecoder decoder(QStringDecoder::System);
    QString text = decoder(file.readAll());
    file.close();

    QFile config(ConfigHandler().configFilePath());
    if (!config.open(QFile::WriteOnly)) {
        QMessageBox::about(this, tr("Error"), tr("Unable to write file."));
        return;
    }
    QStringEncoder encoder(QStringEncoder::System);
    config.write(encoder(text));
    config.close();
}

void GeneralConf::exportFileConfiguration()
{
    QString defaultFileName = QSettings().fileName();
    QString fileName =
      QFileDialog::getSaveFileName(this, tr("Save File"), defaultFileName);

    // Cancel button or target same as source
    if (fileName.isNull() || fileName == defaultFileName) {
        return;
    }

    QFile targetFile(fileName);
    if (targetFile.exists()) {
        targetFile.remove();
    }
    bool ok = QFile::copy(ConfigHandler().configFilePath(), fileName);
    if (!ok) {
        QMessageBox::about(this, tr("Error"), tr("Unable to write file."));
    }
}

void GeneralConf::resetConfiguration()
{
    QMessageBox::StandardButton reply;
    reply = QMessageBox::question(
      this,
      tr("Confirm Reset"),
      tr("Are you sure you want to reset the configuration?"),
      QMessageBox::Yes | QMessageBox::No);
    if (reply == QMessageBox::Yes) {
        m_savePath->setText(
          QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
        ConfigHandler().setDefaultSettings();
        _updateComponents(true);
    }
}

void GeneralConf::initScrollArea()
{
    m_scrollArea = new QScrollArea(this);
    m_layout->addWidget(m_scrollArea);

    auto* content = new QWidget(m_scrollArea);
    m_scrollArea->setWidget(content);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Expanding);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    content->setObjectName("content");
    m_scrollArea->setObjectName("scrollArea");
    // Keep the autofill viewport on the themed page color so the margins
    // around #content do not flash a light frame in dark mode.
    QPalette vp = m_scrollArea->viewport()->palette();
    vp.setColor(QPalette::Window,
                QColor(settingstheme::token(QStringLiteral("pageBg"))));
    m_scrollArea->viewport()->setPalette(vp);
    m_scrollArea->setStyleSheet(
      QStringLiteral("#content, #scrollArea { background: %1; border: 0px; }")
        .arg(settingstheme::token(QStringLiteral("pageBg"))));
    m_scrollAreaLayout = new QVBoxLayout(content);
    m_scrollAreaLayout->setContentsMargins(0, 8, 20, 8);
}

void GeneralConf::initShowHelp()
{
    m_helpMessage = new SwitchRow(tr("Show help message"), this);
    m_helpMessage->setToolTip(tr("Show the help message at the beginning "
                                 "in the capture mode"));
    addSetting(m_helpMessage);

    connect(
      m_helpMessage, &QCheckBox::clicked, this, &GeneralConf::showHelpChanged);
}

void GeneralConf::initSaveLastRegion()
{
    m_saveLastRegion = new SwitchRow(tr("Use last region for GUI mode"), this);
    m_saveLastRegion->setToolTip(
      tr("Use the last region as the default selection for the next screenshot "
         "in GUI mode"));
    addSetting(m_saveLastRegion);

    connect(m_saveLastRegion,
            &QCheckBox::clicked,
            this,
            &GeneralConf::saveLastRegion);
}

void GeneralConf::initShowSidePanelButton()
{
    m_sidePanelButton = new SwitchRow(tr("Show the side panel button"), this);
    m_sidePanelButton->setToolTip(
      tr("Show the side panel toggle button in the capture mode"));
    addSetting(m_sidePanelButton);

    connect(m_sidePanelButton,
            &QCheckBox::clicked,
            this,
            &GeneralConf::showSidePanelButtonChanged);
}

void GeneralConf::initShowDesktopNotification()
{
    m_sysNotifications = new SwitchRow(tr("Show desktop notifications"), this);
    m_sysNotifications->setToolTip(tr("Enable desktop notifications"));
    addSetting(m_sysNotifications);

    connect(m_sysNotifications,
            &QCheckBox::clicked,
            this,
            &GeneralConf::showDesktopNotificationChanged);
}

void GeneralConf::initShowAbortNotification()
{
    m_abortNotifications = new SwitchRow(tr("Show abort notifications"), this);
    m_abortNotifications->setToolTip(tr("Enable abort notifications"));
    addSetting(m_abortNotifications);

    connect(m_abortNotifications,
            &QCheckBox::clicked,
            this,
            &GeneralConf::showAbortNotificationChanged);
}

void GeneralConf::initShowTrayIcon()
{
    m_showTray = new SwitchRow(tr("Show tray icon"), this);
    m_showTray->setToolTip(tr("Show icon in the system tray"));
    addSetting(m_showTray);

    connect(m_showTray, &QCheckBox::clicked, this, [](bool checked) {
        ConfigHandler().setDisabledTrayIcon(!checked);
    });
}

void GeneralConf::initHistoryConfirmationToDelete()
{
    m_historyConfirmationToDelete = new SwitchRow(
      tr("Confirmation required to delete screenshot from the latest uploads"),
      this);
    m_historyConfirmationToDelete->setToolTip(
      tr("Ask for confirmation to delete screenshot from the latest uploads"));
    addSetting(m_historyConfirmationToDelete);

    connect(m_historyConfirmationToDelete,
            &QCheckBox::clicked,
            this,
            &GeneralConf::historyConfirmationToDelete);
}

void GeneralConf::initConfigButtons()
{
    auto* buttonLayout = new QHBoxLayout();
    auto* header = new QLabel(tr("Configuration File"));
    header->setObjectName(QStringLiteral("sectionHeader"));
    m_scrollAreaLayout->addWidget(header);
    auto* box = new QFrame();
    box->setObjectName(QStringLiteral("groupCard"));
    box->setFrameShape(QFrame::NoFrame);
    box->setLayout(buttonLayout);
    m_scrollAreaLayout->addWidget(box);

    m_exportButton = new QPushButton(tr("Export"));
    buttonLayout->addWidget(m_exportButton);
    connect(m_exportButton,
            &QPushButton::clicked,
            this,
            &GeneralConf::exportFileConfiguration);

    m_importButton = new QPushButton(tr("Import"));
    buttonLayout->addWidget(m_importButton);
    connect(m_importButton,
            &QPushButton::clicked,
            this,
            &GeneralConf::importConfiguration);

    m_resetButton = new QPushButton(tr("Reset"));
    buttonLayout->addWidget(m_resetButton);
    connect(m_resetButton,
            &QPushButton::clicked,
            this,
            &GeneralConf::resetConfiguration);
}

#if !defined(DISABLE_UPDATE_CHECKER)
void GeneralConf::initCheckForUpdates()
{
    m_checkForUpdates = new SwitchRow(tr("Automatic check for updates"), this);
    m_checkForUpdates->setToolTip(tr("Check for updates automatically"));
    addSetting(m_checkForUpdates);

    connect(m_checkForUpdates,
            &QCheckBox::clicked,
            this,
            &GeneralConf::checkForUpdatesChanged);
}
#endif

void GeneralConf::initAllowMultipleGuiInstances()
{
    m_allowMultipleGuiInstances = new SwitchRow(
      tr("Allow multiple snaprack GUI instances simultaneously"), this);
    m_allowMultipleGuiInstances->setToolTip(
      tr("This allows you to take screenshots of SnapRack itself for example"));
    addSetting(m_allowMultipleGuiInstances);
    connect(m_allowMultipleGuiInstances,
            &QCheckBox::clicked,
            this,
            &GeneralConf::allowMultipleGuiInstancesChanged);
}

void GeneralConf::initAutoCloseIdleDaemon()
{
    m_autoCloseIdleDaemon = new SwitchRow(tr("Close snaprack when idle"), this);
    m_autoCloseIdleDaemon->setToolTip(tr(
      "Automatically close daemon (background process) when it is not needed"));
    addSetting(m_autoCloseIdleDaemon);
    connect(m_autoCloseIdleDaemon,
            &QCheckBox::clicked,
            this,
            &GeneralConf::autoCloseIdleDaemonChanged);
}

void GeneralConf::initAutostart()
{
    m_autostart = new SwitchRow(tr("Launch in background at startup"), this);
    m_autostart->setToolTip(tr(
      "Launch SnapRack daemon (background process) when computer is booted"));
    addSetting(m_autostart);

    connect(
      m_autostart, &QCheckBox::clicked, this, &GeneralConf::autostartChanged);
}

void GeneralConf::initShowStartupLaunchMessage()
{
    m_showStartupLaunchMessage =
      new SwitchRow(tr("Show welcome message on launch"), this);
    ConfigHandler config;
    m_showStartupLaunchMessage->setToolTip(
      tr("Show the welcome message box in the middle of the screen while "
         "taking a screenshot"));
    addSetting(m_showStartupLaunchMessage);

    connect(m_showStartupLaunchMessage, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setShowStartupLaunchMessage(checked);
    });
}

void GeneralConf::initShowQuitPrompt()
{
    m_showQuitPrompt = new SwitchRow(tr("Ask before quit capture"), this);
    ConfigHandler config;
    m_showQuitPrompt->setToolTip(
      tr("Show the confirmation prompt before ESC quit"));
    addSetting(m_showQuitPrompt);

    connect(m_showQuitPrompt, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setShowQuitPrompt(checked);
    });
}

void GeneralConf::initPredefinedColorPaletteLarge()
{
    m_predefinedColorPaletteLarge =
      new SwitchRow(tr("Use large predefined color palette"), this);
    m_predefinedColorPaletteLarge->setToolTip(
      tr("Use a large predefined color palette"));
    addSetting(m_predefinedColorPaletteLarge);

    connect(
      m_predefinedColorPaletteLarge, &QCheckBox::clicked, [](bool checked) {
          ConfigHandler().setPredefinedColorPaletteLarge(checked);
      });
}
void GeneralConf::initCopyOnDoubleClick()
{
    m_copyOnDoubleClick = new SwitchRow(tr("Copy on double click"), this);
    m_copyOnDoubleClick->setToolTip(
      tr("Enable Copy to clipboard on Double Click"));
    addSetting(m_copyOnDoubleClick);

    connect(m_copyOnDoubleClick, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setCopyOnDoubleClick(checked);
    });
}

void GeneralConf::initCopyAndCloseAfterUpload()
{
    m_copyURLAfterUpload = new SwitchRow(tr("Copy URL after upload"), this);
    m_copyURLAfterUpload->setToolTip(
      tr("Copy URL after uploading was successful"));
    addSetting(m_copyURLAfterUpload);

    connect(m_copyURLAfterUpload, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setCopyURLAfterUpload(checked);
    });
}

void GeneralConf::initSaveAfterCopy()
{
    m_saveAfterCopy = new SwitchRow(tr("Save image after copy"), this);
    m_saveAfterCopy->setToolTip(
      tr("After copying the screenshot, save it to a file as well"));
    addSetting(m_saveAfterCopy);
    connect(m_saveAfterCopy,
            &QCheckBox::clicked,
            this,
            &GeneralConf::saveAfterCopyChanged);

    auto* box = createCard(tr("Save Path"));
    m_scrollAreaLayout->addWidget(box);

    auto* vboxLayout = new QVBoxLayout();
    box->setLayout(vboxLayout);

    auto* pathLayout = new QHBoxLayout();

    QString path = ConfigHandler().savePath();
    m_savePath = new QLineEdit(path, this);
    m_savePath->setDisabled(true);
    pathLayout->addWidget(m_savePath);

    m_changeSaveButton = new QPushButton(tr("Change..."), this);
    pathLayout->addWidget(m_changeSaveButton);
    connect(m_changeSaveButton,
            &QPushButton::clicked,
            this,
            &GeneralConf::changeSavePath);

    m_screenshotPathFixedCheck =
      new SwitchRow(tr("Use fixed path for screenshots to save"), this);
    connect(m_screenshotPathFixedCheck,
            &QCheckBox::toggled,
            this,
            &GeneralConf::togglePathFixed);

    vboxLayout->addLayout(pathLayout);
    vboxLayout->addWidget(m_screenshotPathFixedCheck);

    auto* extensionLayout = new QHBoxLayout();

    extensionLayout->addWidget(
      new QLabel(tr("Preferred save file extension:")));
    m_setSaveAsFileExtension = new QComboBox(this);

    QStringList imageFormatList;
    for (const auto& mimeType : QImageWriter::supportedImageFormats())
        imageFormatList.append(mimeType);

    m_setSaveAsFileExtension->addItems(imageFormatList);

    int currentIndex =
      m_setSaveAsFileExtension->findText(ConfigHandler().saveAsFileExtension());
    m_setSaveAsFileExtension->setCurrentIndex(currentIndex);

    connect(m_setSaveAsFileExtension,
            &QComboBox::currentTextChanged,
            this,
            &GeneralConf::setSaveAsFileExtension);

    extensionLayout->addWidget(m_setSaveAsFileExtension);
    vboxLayout->addLayout(extensionLayout);
}

void GeneralConf::historyConfirmationToDelete(bool checked)
{
    ConfigHandler().setHistoryConfirmationToDelete(checked);
}

void GeneralConf::initUploadHistoryMax()
{
    auto* box = createCard(tr("Latest Uploads Max Size"));
    m_scrollAreaLayout->addWidget(box);

    auto* vboxLayout = new QVBoxLayout();
    box->setLayout(vboxLayout);

    m_uploadHistoryMax = new QSpinBox(this);
    m_uploadHistoryMax->setMaximum(50);
    tameSpinBox(m_uploadHistoryMax);
    m_uploadHistoryMax->setMaximumWidth(120);
    connect(m_uploadHistoryMax,
            static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
            this,
            &GeneralConf::uploadHistoryMaxChanged);
    vboxLayout->addWidget(m_uploadHistoryMax);
}

void GeneralConf::initUploadClientSecret()
{
    auto* box = createCard(tr("Imgur Application Client ID"));
    m_scrollAreaLayout->addWidget(box);

    auto* vboxLayout = new QVBoxLayout();
    box->setLayout(vboxLayout);

    m_uploadClientKey = new QLineEdit(this);
    m_uploadClientKey->setText(ConfigHandler().uploadClientSecret());
    connect(m_uploadClientKey,
            &QLineEdit::editingFinished,
            this,
            &GeneralConf::uploadClientKeyEdited);
    vboxLayout->addWidget(m_uploadClientKey);
}

void GeneralConf::uploadClientKeyEdited()
{
    ConfigHandler().setUploadClientSecret(m_uploadClientKey->text());
}

void GeneralConf::uploadHistoryMaxChanged(int max)
{
    ConfigHandler().setUploadHistoryMax(max);
}

void GeneralConf::initUndoLimit()
{
    auto* box = createCard(tr("Undo limit"));
    m_scrollAreaLayout->addWidget(box);

    auto* vboxLayout = new QVBoxLayout();
    box->setLayout(vboxLayout);

    m_undoLimit = new QSpinBox(this);
    m_undoLimit->setMinimum(1);
    m_undoLimit->setMaximum(999);
    tameSpinBox(m_undoLimit);
    m_undoLimit->setMaximumWidth(120);

    connect(m_undoLimit,
            static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
            this,
            &GeneralConf::undoLimit);

    vboxLayout->addWidget(m_undoLimit);
}

void GeneralConf::undoLimit(int limit)
{
    ConfigHandler().setUndoLimit(limit);
}

void GeneralConf::initUseJpgForClipboard()
{
    m_useJpgForClipboard =
      new SwitchRow(tr("Use JPG format for clipboard (PNG default)"), this);

#ifdef Q_OS_WIN
    ConfigHandler().setUseJpgForClipboard(false);
    m_useJpgForClipboard->setVisible(false);
#else
    m_useJpgForClipboard->setToolTip(
      tr("Use lossy JPG format for clipboard (lossless PNG default)"));
    connect(m_useJpgForClipboard,
            &QCheckBox::clicked,
            this,
            &GeneralConf::useJpgForClipboardChanged);
#endif

    addSetting(m_useJpgForClipboard);
}

QFrame* GeneralConf::createCard(const QString& title)
{
    auto* header = new QLabel(
      QString(title).replace(QStringLiteral("&&"), QStringLiteral("&")));
    header->setObjectName(QStringLiteral("sectionHeader"));
    m_scrollAreaLayout->addWidget(header);

    auto* card = new QFrame();
    card->setObjectName(QStringLiteral("groupCard"));
    card->setFrameShape(QFrame::NoFrame);
    return card;
}

void GeneralConf::beginGroup(const QString& title)
{
    auto* header = new QLabel(
      QString(title).replace(QStringLiteral("&&"), QStringLiteral("&")));
    header->setObjectName(QStringLiteral("sectionHeader"));
    m_scrollAreaLayout->addWidget(header);

    auto* card = new QFrame();
    card->setObjectName(QStringLiteral("groupCard"));
    card->setFrameShape(QFrame::NoFrame);
    m_groupLayout = new QVBoxLayout(card);
    m_groupLayout->setContentsMargins(4, 4, 4, 4);
    m_groupLayout->setSpacing(0);
    m_scrollAreaLayout->addWidget(card);
}

void GeneralConf::addSetting(QWidget* widget)
{
    m_groupLayout->addWidget(widget);
}

void GeneralConf::addSettingLayout(QLayout* layout)
{
    m_groupLayout->addLayout(layout);
}

void GeneralConf::initRackSettings()
{
    beginGroup(tr("Rack"));
    auto* layout = m_groupLayout;
    QWidget* group = m_groupLayout->parentWidget();

    m_rackDisplayMode = new QComboBox(group);
    m_rackDisplayMode->addItem(tr("Expand on hover"), QStringLiteral("hover"));
    m_rackDisplayMode->addItem(tr("Always expanded"), QStringLiteral("always"));
    connect(m_rackDisplayMode, &QComboBox::currentIndexChanged, this, [this]() {
        ConfigHandler().setRackDisplayMode(
          m_rackDisplayMode->currentData().toString());
    });
    layout->addWidget(m_rackDisplayMode);

    auto* positionRow = new QHBoxLayout;
    auto* positionLabel = new QLabel(tr("Position"), group);
    m_rackPosition = new QComboBox(group);
    m_rackPosition->addItem(tr("Left"), QStringLiteral("left"));
    m_rackPosition->addItem(tr("Center"), QStringLiteral("center"));
    m_rackPosition->addItem(tr("Right"), QStringLiteral("right"));
    connect(m_rackPosition, &QComboBox::currentIndexChanged, this, [this]() {
        ConfigHandler().setRackPosition(
          m_rackPosition->currentData().toString());
    });
    positionRow->addWidget(positionLabel);
    positionRow->addWidget(m_rackPosition, 1);
    layout->addLayout(positionRow);
}

void GeneralConf::saveAfterCopyChanged(bool checked)
{
    ConfigHandler().setSaveAfterCopy(checked);
}

void GeneralConf::changeSavePath()
{
    QString path = ConfigHandler().savePath();
    path = chooseFolder(path);
    if (!path.isEmpty()) {
        m_savePath->setText(path);
        ConfigHandler().setSavePath(path);
    }
}

void GeneralConf::initCopyPathAfterSave()
{
    m_copyPathAfterSave = new SwitchRow(tr("Copy file path after save"), this);
    m_copyPathAfterSave->setToolTip(tr("Copy the file path to clipboard after "
                                       "the file is saved"));
    addSetting(m_copyPathAfterSave);
    connect(m_copyPathAfterSave, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setCopyPathAfterSave(checked);
    });
}

void GeneralConf::initAntialiasingPinZoom()
{
    m_antialiasingPinZoom =
      new SwitchRow(tr("Anti-aliasing image when zoom the pinned image"), this);
    m_antialiasingPinZoom->setToolTip(
      tr("After zooming the pinned image, should the image get smoothened or "
         "stay pixelated"));
    addSetting(m_antialiasingPinZoom);
    connect(m_antialiasingPinZoom, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setAntialiasingPinZoom(checked);
    });
}

void GeneralConf::initUploadWithoutConfirmation()
{
    m_uploadWithoutConfirmation =
      new SwitchRow(tr("Upload image without confirmation"), this);
    m_uploadWithoutConfirmation->setToolTip(
      tr("Upload image without confirmation"));
    addSetting(m_uploadWithoutConfirmation);
    connect(m_uploadWithoutConfirmation, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setUploadWithoutConfirmation(checked);
    });
}

const QString GeneralConf::chooseFolder(const QString& pathDefault)
{
    QString path;
    if (pathDefault.isEmpty()) {
        path =
          QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    }
    path = QFileDialog::getExistingDirectory(
      this,
      tr("Choose a Folder"),
      path,
      QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty()) {
        return path;
    }

    if (!QFileInfo(path).isWritable()) {
        QMessageBox::about(
          this, tr("Error"), tr("Unable to write to directory."));
        return QString();
    }

    return path;
}

void GeneralConf::initShowMagnifier()
{
    m_showMagnifier = new SwitchRow(tr("Show magnifier"), this);
    m_showMagnifier->setToolTip(tr("Enable a magnifier while selecting the "
                                   "screenshot area"));

    addSetting(m_showMagnifier);
    connect(m_showMagnifier, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setShowMagnifier(checked);
    });
}

void GeneralConf::initSquareMagnifier()
{
    m_squareMagnifier = new SwitchRow(tr("Square shaped magnifier"), this);
    m_squareMagnifier->setToolTip(tr("Make the magnifier to be square-shaped"));
    addSetting(m_squareMagnifier);
    connect(m_squareMagnifier, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setSquareMagnifier(checked);
    });
}

void GeneralConf::initShowSelectionGeometry()
{
    auto* tobox = new QHBoxLayout();

    int timeout =
      ConfigHandler().value("showSelectionGeometryHideTime").toInt();
    m_xywhTimeout = new QSpinBox();
    m_xywhTimeout->setRange(0, INT_MAX);
    m_xywhTimeout->setToolTip(
      tr("Milliseconds before geometry display hides; 0 means do not hide"));
    m_xywhTimeout->setValue(timeout);
    tameSpinBox(m_xywhTimeout);
    tobox->addWidget(new QLabel(tr("Set geometry display timeout (ms)")));
    tobox->addWidget(m_xywhTimeout);
    tobox->addStretch();

    addSettingLayout(tobox);
    connect(m_xywhTimeout,
            static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
            this,
            &GeneralConf::setSelGeoHideTime);

    auto* box = createCard(tr("Selection Geometry Display"));
    m_scrollAreaLayout->addWidget(box);

    auto* vboxLayout = new QVBoxLayout();
    box->setLayout(vboxLayout);
    auto* selGeoLayout = new QHBoxLayout();
    selGeoLayout->addWidget(new QLabel(tr("Display Location")));
    m_selectGeometryLocation = new QComboBox(this);

    m_selectGeometryLocation->addItem(tr("None"), GeneralConf::xywh_none);
    m_selectGeometryLocation->addItem(tr("Top Left"),
                                      GeneralConf::xywh_top_left);
    m_selectGeometryLocation->addItem(tr("Top Right"),
                                      GeneralConf::xywh_top_right);
    m_selectGeometryLocation->addItem(tr("Bottom Left"),
                                      GeneralConf::xywh_bottom_left);
    m_selectGeometryLocation->addItem(tr("Bottom Right"),
                                      GeneralConf::xywh_bottom_right);
    m_selectGeometryLocation->addItem(tr("Center"), GeneralConf::xywh_center);

    // pick up int from config and use findData
    int pos = ConfigHandler().value("showSelectionGeometry").toInt();
    m_selectGeometryLocation->setCurrentIndex(
      m_selectGeometryLocation->findData(pos));

    connect(
      m_selectGeometryLocation,
      static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
      this,
      &GeneralConf::setGeometryLocation);

    selGeoLayout->addWidget(m_selectGeometryLocation);
    vboxLayout->addLayout(selGeoLayout);
    vboxLayout->addStretch();
}

void GeneralConf::initJpegQuality()
{
    auto* tobox = new QHBoxLayout();

    int quality = ConfigHandler().value("jpegQuality").toInt();
    m_jpegQuality = new QSpinBox();
    m_jpegQuality->setRange(0, 100);
    m_jpegQuality->setToolTip(tr("Quality range of 0-100; Higher number is "
                                 "better quality and larger file size"));
    m_jpegQuality->setValue(quality);
    tameSpinBox(m_jpegQuality);
    tobox->addWidget(new QLabel(tr("JPEG Quality")));
    tobox->addWidget(m_jpegQuality);
    tobox->addStretch();

    addSettingLayout(tobox);
    connect(m_jpegQuality,
            static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
            this,
            &GeneralConf::setJpegQuality);
}

void GeneralConf::initReverseArrow()
{
    m_reverseArrow = new SwitchRow(tr("Reverse arrow"), this);
    m_reverseArrow->setToolTip(tr("Draw the arrow head first"));
    addSetting(m_reverseArrow);

    connect(
      m_reverseArrow, &QCheckBox::clicked, this, &GeneralConf::setReverseArrow);
}

void GeneralConf::initDrawCircleCounterOutline()
{
    m_drawCircleCounterOutline =
      new SwitchRow(tr("Draw outline around circle counter"), this);
    m_drawCircleCounterOutline->setToolTip(
      tr("Draw a contrasting ring around the counter bubble so it stays "
         "visible on any background"));
    addSetting(m_drawCircleCounterOutline);

    connect(m_drawCircleCounterOutline, &QCheckBox::clicked, [](bool checked) {
        ConfigHandler().setDrawCircleCounterOutline(checked);
    });
}

void GeneralConf::initInsecurePixelate()
{
    m_insecurePixelate = new SwitchRow(tr("Insecure Pixelate"), this);
    m_insecurePixelate->setToolTip(
      tr("Draw the pixelation effect in an insecure but more asethetic way."));
    m_insecurePixelate->setChecked(ConfigHandler().insecurePixelate());
    addSetting(m_insecurePixelate);

    connect(m_insecurePixelate,
            &QCheckBox::clicked,
            this,
            &GeneralConf::setInsecurePixelate);
}

void GeneralConf::setSelGeoHideTime(int v)
{
    ConfigHandler().setValue("showSelectionGeometryHideTime", v);
}

void GeneralConf::setJpegQuality(int v)
{
    ConfigHandler().setJpegQuality(v);
}

void GeneralConf::setGeometryLocation(int index)
{
    ConfigHandler().setValue("showSelectionGeometry",
                             m_selectGeometryLocation->itemData(index));
}

void GeneralConf::togglePathFixed()
{
    ConfigHandler().setSavePathFixed(m_screenshotPathFixedCheck->isChecked());
}

void GeneralConf::setSaveAsFileExtension(const QString& extension)
{
    ConfigHandler().setSaveAsFileExtension(extension);
}

void GeneralConf::useJpgForClipboardChanged(bool checked)
{
    ConfigHandler().setUseJpgForClipboard(checked);
}

void GeneralConf::setReverseArrow(bool checked)
{
    ConfigHandler().setReverseArrow(checked);
}

void GeneralConf::setInsecurePixelate(bool checked)
{
    ConfigHandler().setInsecurePixelate(checked);
}

#if !defined(Q_OS_MACOS)
void GeneralConf::initCaptureActiveMonitor()
{
    m_captureActiveMonitor = new SwitchRow(
      tr("Capture active monitor in X11 and Windows (skip monitor selection)"),
      this);
    m_captureActiveMonitor->setToolTip(
      tr("Automatically capture the monitor where the cursor is located "
         "instead of showing the monitor selection dialog. "
         "Turn this off to always show the selection dialog. "
         "On Wayland, where the cursor position cannot be tracked, the "
         "selection dialog is shown regardless of this setting."));
    addSetting(m_captureActiveMonitor);

    connect(m_captureActiveMonitor,
            &QCheckBox::clicked,
            this,
            &GeneralConf::captureActiveMonitorChanged);
}

void GeneralConf::captureActiveMonitorChanged(bool checked)
{
    ConfigHandler().setCaptureActiveMonitor(checked);
}
#endif

#if defined(Q_OS_MACOS)
void GeneralConf::initUseNativeFullscreen()
{
    m_useNativeFullscreen =
      new SwitchRow(tr("Use native fullscreen for capture overlay"), this);
    m_useNativeFullscreen->setToolTip(
      tr("Use macOS native fullscreen mode for the capture overlay. "
         "When disabled (default), the overlay avoids the fullscreen "
         "desktop animation."));
    addSetting(m_useNativeFullscreen);

    connect(m_useNativeFullscreen,
            &QCheckBox::clicked,
            this,
            &GeneralConf::useNativeFullscreenChanged);
}

void GeneralConf::useNativeFullscreenChanged(bool checked)
{
    ConfigHandler().setUseNativeFullscreen(checked);
}
#endif

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
void GeneralConf::initUseX11LegacyScreenshot()
{
    m_useX11LegacyScreenshot =
      new SwitchRow(tr("Use legacy X11 screenshot method"), this);
    m_useX11LegacyScreenshot->setToolTip(
      tr("Bypass the freedesktop portal and use Qt's native X11 screen "
         "capture. Enable this if your window manager lacks "
         "xdg-desktop-portal (e.g. xmonad, i3). "
         "Only effective on X11; ignored on Wayland."));
    addSetting(m_useX11LegacyScreenshot);

    connect(m_useX11LegacyScreenshot,
            &QCheckBox::clicked,
            this,
            &GeneralConf::useX11LegacyScreenshotChanged);
}

void GeneralConf::useX11LegacyScreenshotChanged(bool checked)
{
    ConfigHandler().setUseX11LegacyScreenshot(checked);
}
#endif
