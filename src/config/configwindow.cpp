// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "configwindow.h"
#include "config/configresolver.h"
#include "config/filenameeditor.h"
#include "config/generalconf.h"
#include "config/modulespage.h"
#include "config/settingstheme.h"
#include "config/shortcutswidget.h"
#include "config/visualseditor.h"
#include "rack/rackplatform.h"
#include "utils/colorutils.h"
#include "utils/confighandler.h"
#include "utils/globalvalues.h"
#include "utils/pathinfo.h"

#include <QApplication>
#include <QCloseEvent>
#include <QFile>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <utility>

namespace {
// The sidebar rows are hand-sized (see ConfigWindow::syncNavRows). The size
// hint replaces the box Qt would otherwise derive from settings.qss, so it
// has to cover both the 40px row and the 4px gap below it declared there.
constexpr int NavRowHeight = 44;
} // namespace

// ConfigWindow contains the menus where you can configure the application

ConfigWindow::ConfigWindow(QWidget* parent)
  : QWidget(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName(QStringLiteral("SettingsWindow"));
    setWindowIcon(QIcon(GlobalValues::iconPath()));
    setWindowTitle(tr("Configuration"));
    resize(760, 640);

    QFile qssFile(QStringLiteral(":/settings/settings.qss"));
    if (qssFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QString qss = QString::fromUtf8(qssFile.readAll());
        const auto theme = settingstheme::tokens();
        for (auto it = theme.constBegin(); it != theme.constEnd(); ++it) {
            qss.replace(QLatin1Char('@') + it.key() + QLatin1Char('@'),
                        it.value());
        }
        setStyleSheet(qss);
    }

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_navList = new QListWidget(this);
    m_navList->setObjectName(QStringLiteral("navList"));
    m_navList->setFixedWidth(168);
    m_navList->setIconSize(QSize(20, 20));
    m_navList->setFrameShape(QFrame::NoFrame);
    // The rows are sized from code (see syncNavRows); a horizontal scroll
    // bar could only ever appear by a rounding pixel and cut into the rows.
    m_navList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(m_navList);

    m_stack = new QStackedWidget(this);
    layout->addWidget(m_stack, 1);

    connect(ConfigHandler::getInstance(),
            &ConfigHandler::fileChanged,
            this,
            &ConfigWindow::updateChildren);

    QColor background = this->palette().window().color();
    bool isDark = ColorUtils::colorIsDark(background);
    QString modifier =
      isDark ? PathInfo::whiteIconPath() : PathInfo::blackIconPath();

    // Modules (landing page) — hidden where the rack platform is
    // unsupported (e.g. Wayland), since its toggles would be dead switches.
    if (rackplatform::rackSupported()) {
        addPage([] { return new ModulesPage(); },
                [](QWidget* page) {
                    static_cast<ModulesPage*>(page)->updateComponents();
                },
                QIcon(QStringLiteral(":/img/settings/nav_modules.svg")),
                tr("Modules"));
    }

    // general
    addPage([] { return new GeneralConf(); },
            [](QWidget* page) {
                static_cast<GeneralConf*>(page)->updateComponents();
            },
            QIcon(modifier + "config.svg"),
            tr("General"));

    // visuals
    addPage([] { return new VisualsEditor(); },
            [](QWidget* page) {
                static_cast<VisualsEditor*>(page)->updateComponents();
            },
            QIcon(modifier + "graphics.svg"),
            tr("Interface"));

    // filename
    addPage([] { return new FileNameEditor(); },
            [](QWidget* page) {
                static_cast<FileNameEditor*>(page)->updateComponents();
            },
            QIcon(modifier + "name_edition.svg"),
            tr("Filename Editor"));

    // shortcuts
    addPage([] { return new ShortcutsWidget(); },
            {},
            QIcon(modifier + "shortcut.svg"),
            tr("Shortcuts"));

    connect(m_navList,
            &QListWidget::currentRowChanged,
            this,
            [this](int row) {
                ensurePageBuilt(row);
                m_stack->setCurrentIndex(row);
            });
    m_navList->setCurrentRow(0);
}

void ConfigWindow::addPage(std::function<QWidget*()> build,
                           std::function<void(QWidget*)> update,
                           const QIcon& icon,
                           const QString& title)
{
    auto* tab = new QWidget();
    tab->setStyleSheet(
      QStringLiteral("background: %1;")
        .arg(settingstheme::token(QStringLiteral("pageBg"))));
    auto* tabLayout = new QVBoxLayout(tab);
    auto* scroll = new QScrollArea(tab);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    // The viewport autofills from the palette; align it with the themed
    // page background so no light frame shows around the content.
    QPalette vp = scroll->viewport()->palette();
    vp.setColor(QPalette::Window,
                QColor(settingstheme::token(QStringLiteral("pageBg"))));
    scroll->viewport()->setPalette(vp);
    tabLayout->addWidget(scroll);

    // The row box is applied in syncNavRows(): QListWidgetItem::sizeHint()
    // is not usable this early, and an invalid hint makes the nav overlap.
    new QListWidgetItem(icon, title, m_navList);
    m_stack->addWidget(tab);

    m_pages.append(
      { tab, scroll, nullptr, std::move(build), std::move(update) });
}

void ConfigWindow::ensurePageBuilt(int row)
{
    if (row < 0 || row >= m_pages.size()) {
        return;
    }
    Page& page = m_pages[row];
    if (page.content != nullptr) {
        return;
    }
    page.content = page.build();
    page.scroll->setWidget(page.content);
    initErrorIndicator(page.tab, page.content);
    if (page.update) {
        connect(this, &ConfigWindow::updateChildren, page.content, [this, row] {
            const Page& built = m_pages[row];
            built.update(built.content);
        });
    }
}

void ConfigWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    syncNavRows();
}

void ConfigWindow::syncNavRows()
{
    // Polishing applies the stylesheet padding, which is what leaves the
    // viewport its final width.
    m_navList->ensurePolished();
    const int width = m_navList->viewport()->width();
    if (width <= 0) {
        return;
    }
    const QSize rowSize(width, NavRowHeight);
    bool changed = false;
    for (int row = 0; row < m_navList->count(); ++row) {
        QListWidgetItem* item = m_navList->item(row);
        if (item->sizeHint() == rowSize) {
            continue;
        }
        item->setSizeHint(rowSize);
        changed = true;
    }
    if (changed) {
        // Rebuild the row positions from the new boxes: an earlier layout
        // pass cached the font's row height and would otherwise keep
        // stacking the 40px rows on top of each other.
        m_navList->doItemsLayout();
    }
}

void ConfigWindow::closeEvent(QCloseEvent* event)
{
    emit closing();
    QWidget::closeEvent(event);
}

void ConfigWindow::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        close();
    }
}

void ConfigWindow::initErrorIndicator(QWidget* tab, QWidget* widget)
{
    auto* label = new QLabel(tab);
    auto* btnResolve = new QPushButton(tr("Resolve"), tab);
    auto* btnLayout = new QHBoxLayout();

    // Set up label
    label->setText(tr(
      "<b>Configuration file has errors. Resolve them before continuing.</b>"));
    label->setStyleSheet(QStringLiteral(":disabled { color: %1; }")
                           .arg(qApp->palette().color(QPalette::Text).name()));
    label->setVisible(ConfigHandler().hasError());

    // Set up "Show errors" button
    btnResolve->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    btnLayout->addWidget(btnResolve);
    btnResolve->setVisible(ConfigHandler().hasError());

    widget->setEnabled(!ConfigHandler().hasError());

    // Add label and button to the parent widget's layout
    auto* layout = static_cast<QBoxLayout*>(tab->layout());
    if (layout != nullptr) {
        layout->insertWidget(0, label);
        layout->insertLayout(1, btnLayout);
    } else {
        widget->layout()->addWidget(label);
        widget->layout()->addWidget(btnResolve);
    }

    // Sigslots
    connect(
      ConfigHandler::getInstance(), &ConfigHandler::error, widget, [=, this]() {
          widget->setEnabled(false);
          label->show();
          btnResolve->show();
      });
    connect(ConfigHandler::getInstance(),
            &ConfigHandler::errorResolved,
            widget,
            [=]() {
                widget->setEnabled(true);
                label->hide();
                btnResolve->hide();
            });
    connect(btnResolve, &QPushButton::clicked, this, [this]() {
        ConfigResolver().exec();
    });
}
