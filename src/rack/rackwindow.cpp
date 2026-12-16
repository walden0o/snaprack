// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "rackwindow.h"

#include "rackplatform.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDrag>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QStandardPaths>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <utility>

namespace {
class RackList final : public QListWidget
{
public:
    using QListWidget::QListWidget;
    std::function<void(const QString&)> drag;

protected:
    void startDrag(Qt::DropActions) override
    {
        if (currentItem() && drag) {
            drag(currentItem()->data(Qt::UserRole).toString());
        }
    }
};

// Screenshots hang like photos on a clothesline: a pin and string drop from
// the rope (painted by the window) to a slightly tilted paper card.
inline constexpr int RackRopeOffset = 3;
inline constexpr int RackPinLength = 11;

class RackCardDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        const auto* view = qobject_cast<const QListView*>(option.widget);
        if (!view || view->viewMode() != QListView::IconMode) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect cell = option.rect;
        const qreal centerX = cell.x() + cell.width() / 2.0;
        const QPointF ropePoint(centerX, cell.top() + RackRopeOffset);
        const QPointF pinPoint(centerX, ropePoint.y() + RackPinLength);

        const QRectF cardBounds(
          0, 0, cell.width() - 26, cell.height() - RackPinLength - 14);
        // Alternate the tilt so neighbouring cards hang at slightly different
        // angles.
        const qreal tilt = (index.row() % 4 - 1.5) * 1.6;

        QPen pinString(option.palette.color(QPalette::Mid), 1.0);
        pinString.setCapStyle(Qt::RoundCap);
        painter->setPen(pinString);
        painter->drawLine(ropePoint, pinPoint);

        painter->translate(pinPoint);
        painter->rotate(tilt);
        painter->translate(-cardBounds.width() / 2.0, 0);
        const QRectF paper(0, 0, cardBounds.width(), cardBounds.height());

        QColor shadow = option.palette.color(QPalette::Shadow);
        shadow.setAlpha(70);
        painter->setPen(Qt::NoPen);
        painter->setBrush(shadow);
        painter->drawRoundedRect(paper.translated(0, 2.5), 7, 7);

        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;
        QLinearGradient paperGrad(paper.topLeft(), paper.bottomLeft());
        paperGrad.setColorAt(0, option.palette.color(QPalette::Base));
        paperGrad.setColorAt(1,
                             option.palette.color(QPalette::Base).darker(104));
        painter->setBrush(paperGrad);
        painter->setPen(QPen(selected
                               ? option.palette.color(QPalette::Highlight)
                               : option.palette.color(QPalette::Mid),
                             selected ? 1.6 : 1.0));
        painter->drawRoundedRect(paper, 6, 6);
        if (hovered && !selected) {
            QColor tint = option.palette.color(QPalette::Highlight);
            tint.setAlpha(20);
            painter->setPen(Qt::NoPen);
            painter->setBrush(tint);
            painter->drawRoundedRect(paper, 6, 6);
        }

        const QRectF imageRect = paper.adjusted(5, 5, -5, -20);
        const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
        const QPixmap thumbnail =
          icon.isNull() ? QPixmap() : icon.pixmap(QSize(288, 200));
        if (!thumbnail.isNull()) {
            const QSizeF fit = QSizeF(thumbnail.size())
                                 .scaled(imageRect.size(), Qt::KeepAspectRatio);
            const QRectF thumbRect((paper.center().x() - fit.width() / 2.0),
                                   imageRect.top() +
                                     (imageRect.height() - fit.height()) / 2.0,
                                   fit.width(),
                                   fit.height());
            painter->setPen(Qt::NoPen);
            painter->drawPixmap(thumbRect, thumbnail, QRectF(thumbnail.rect()));
        }
        painter->setPen(option.palette.color(QPalette::WindowText));
        painter->drawText(QRectF(4, paper.bottom() - 16, paper.width() - 8, 13),
                          Qt::AlignCenter,
                          index.data(Qt::DisplayRole).toString());
        painter->restore();

        // Pin stays upright regardless of card tilt, clipped over the card
        // edge.
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(option.palette.color(QPalette::Highlight));
        painter->drawRoundedRect(
          QRectF(pinPoint.x() - 4, pinPoint.y() - 4, 8, 15), 3, 3);
        painter->restore();
    }
};
} // namespace

// Transparent overlay raised above the card list so the clothesline rope is
// never overpainted by the list viewport. Mouse-transparent: it only paints.
class RopeOverlay : public QWidget
{
public:
    explicit RopeOverlay(RackWindow* rack)
      : QWidget(rack)
      , m_rack(rack)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        m_rack->paintRope(painter);
    }

private:
    RackWindow* m_rack;
};

RackWindow::RackWindow(RackContentModel& model,
                       RackContentModel& clipboardModel)
  : QWidget(nullptr,
            Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
  , m_model(model)
  , m_clipboardModel(clipboardModel)
  , m_screen(QGuiApplication::primaryScreen())
  , m_animation()
{
    setObjectName(QStringLiteral("rack-window"));
    setAttribute(Qt::WA_TranslucentBackground);
#ifdef Q_OS_MACOS
    // Qt tool windows are panels that hide while the application is inactive
    // and reappear as soon as any window activates it. The capture overlay
    // activates the application, which would resurrect the rack in the middle
    // of a capture even though it was explicitly hidden beforehand.
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_QuitOnClose, false);
    m_body = new QWidget(this);
    auto* layout = new QVBoxLayout(m_body);
    layout->setContentsMargins(8, 4, 8, 8);
    layout->setSpacing(8);
    auto* header = new QHBoxLayout;
    header->setSpacing(4);
    m_settings = new QToolButton(m_body);
    m_close = new QToolButton(m_body);
    m_settings->setObjectName(QStringLiteral("rack-settings"));
    m_close->setObjectName(QStringLiteral("rack-collapse"));
    m_screenshotsTab = new QToolButton(m_body);
    m_clipboardTab = new QToolButton(m_body);
    m_clearHistory = new QToolButton(m_body);
    m_screenshotsTab->setObjectName(QStringLiteral("rack-screenshots-tab"));
    m_clipboardTab->setObjectName(QStringLiteral("rack-clipboard-tab"));
    m_clearHistory->setObjectName(QStringLiteral("rack-clear-clipboard"));
    m_screenshotsTab->setCheckable(true);
    m_clipboardTab->setCheckable(true);
    m_screenshotsTab->setAutoExclusive(true);
    m_clipboardTab->setAutoExclusive(true);
    m_search = new QLineEdit(m_body);
    m_search->setObjectName(QStringLiteral("rack-clipboard-search"));
    m_search->setClearButtonEnabled(true);
    // macOS-style segmented control: both tabs inside one rounded track,
    // centered like a Dynamic Island pill.
    auto* tabs = new QWidget(m_body);
    tabs->setObjectName(QStringLiteral("rack-segmented"));
    auto* tabsLayout = new QHBoxLayout(tabs);
    tabsLayout->setContentsMargins(2, 2, 2, 2);
    tabsLayout->setSpacing(0);
    tabsLayout->addWidget(m_screenshotsTab);
    tabsLayout->addWidget(m_clipboardTab);
    header->addStretch();
    header->addWidget(tabs);
    header->addWidget(m_search, 1);
    header->addStretch();
    header->addWidget(m_clearHistory);
    header->addWidget(m_settings);
    header->addWidget(m_close);
    layout->addLayout(header);
    m_body->setStyleSheet(QStringLiteral(
      "#rack-segmented { background: rgba(127,127,127,45);"
      "  border-radius: 9px; }"
      "QToolButton { border: none; background: transparent;"
      "  padding: 3px 10px; border-radius: 7px; }"
      "QToolButton:hover { background: rgba(127,127,127,50); }"
      "QToolButton:checked { background: rgba(127,127,127,90); }"
      "QLineEdit { border: none; background: rgba(127,127,127,45);"
      "  border-radius: 9px; padding: 3px 10px; }"));
    auto* list = new RackList(m_body);
    m_list = list;
    list->drag = [this](const QString& id) { dragEntry(id); };
    list->setObjectName(QStringLiteral("rack-cards"));
    list->setViewMode(QListView::IconMode);
    list->setFlow(QListView::LeftToRight);
    list->setWrapping(false);
    list->setIconSize(QSize(144, 100));
    list->setGridSize(QSize(168, 140));
    list->setSpacing(4);
    list->setItemDelegate(new RackCardDelegate(list));
    list->setDragEnabled(true);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setContextMenuPolicy(Qt::CustomContextMenu);
    list->setFrameShape(QFrame::NoFrame);
    list->setMouseTracking(true);
    layout->addWidget(list, 1);
    m_empty = new QLabel(m_body);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    layout->addWidget(m_empty);
    m_hint = new QLabel(m_body);
    m_hint->setWordWrap(true);
    layout->addWidget(m_hint);
    connect(
      list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
          if (const auto selected =
                entry(item->data(Qt::UserRole).toString())) {
              emit copyRequested(*selected);
              m_hint->setText(!selected->isImage()
                                ? tr("Text copied to clipboard")
                                : tr("Copied to clipboard"));
          }
      });
    connect(list,
            &QWidget::customContextMenuRequested,
            this,
            &RackWindow::contextMenu);
    connect(m_settings, &QAbstractButton::clicked, this, [this] {
        dismiss();
        emit settingsRequested();
    });
    connect(m_close, &QAbstractButton::clicked, this, &RackWindow::dismiss);
    connect(&m_model, &RackContentModel::changed, this, &RackWindow::refresh);
    connect(&m_clipboardModel,
            &RackContentModel::changed,
            this,
            &RackWindow::refresh);
    connect(m_screenshotsTab, &QAbstractButton::clicked, this, [this] {
        setView(View::Screenshots);
    });
    connect(m_clipboardTab, &QAbstractButton::clicked, this, [this] {
        setView(View::Clipboard);
    });
    connect(m_clearHistory, &QAbstractButton::clicked, this, [this] {
        for (const auto& value : currentModel().entries()) {
            removeExportedFile(value.id);
        }
        currentModel().clear();
    });
    connect(m_search, &QLineEdit::textChanged, this, &RackWindow::refresh);
    connect(qApp, &QGuiApplication::screenRemoved, this, [this] {
        m_screen = QGuiApplication::primaryScreen();
        relayout();
    });
    m_animation.setDuration(RackAnimationMs);
    connect(&m_animation,
            &QVariantAnimation::valueChanged,
            this,
            [this](const QVariant& value) { applyReveal(value.toReal()); });
    connect(&m_animation, &QAbstractAnimation::finished, this, [this] {
        m_body->setVisible(m_expanded);
        if (!m_expanded) {
            updateVisibility();
        }
    });
    m_closeTimer.setSingleShot(true);
    m_closeTimer.setInterval(RackCollapseDelayMs);
    connect(&m_closeTimer, &QTimer::timeout, this, [this] {
        if (rackCollapseAfterDelay(pointerInHoverArea(QCursor::pos()),
                                   interacting())) {
            collapse();
        }
    });
    m_pointerTimer.setInterval(RackPointerPollMs);
    connect(&m_pointerTimer, &QTimer::timeout, this, &RackWindow::trackPointer);
    m_pointerTimer.start();
    setView(View::Screenshots);
    relayout();
}

void RackWindow::setClipboardHistoryEnabled(bool enabled)
{
    m_clipboardEnabled = enabled;
    refresh();
}

void RackWindow::setView(View view)
{
    m_view = view;
    if (view == View::Screenshots) {
        m_search->clear();
    }
    m_screenshotsTab->setChecked(view == View::Screenshots);
    m_clipboardTab->setChecked(view == View::Clipboard);
    if (!m_ropeOverlay) {
        // Paints above the card list. One overlay serves every view; it must
        // be created once instead of stacking a new one per tab switch.
        m_ropeOverlay = new RopeOverlay(this);
        m_ropeOverlay->setGeometry(rect());
        m_ropeOverlay->show();
    }
    m_ropeOverlay->raise();
    retranslateUi();
}

RackWindow::View RackWindow::view() const
{
    return m_view;
}

void RackWindow::showClipboardHistory()
{
    if (m_expanded && m_view == View::Clipboard) {
        dismiss();
        return;
    }
    setView(View::Clipboard);
    expand(true);
    focusWhenVisible(m_search);
}

RackContentModel& RackWindow::currentModel() const
{
    return m_view == View::Clipboard ? m_clipboardModel : m_model;
}

void RackWindow::setDisplayMode(const QString& mode)
{
    if (m_mode == mode) {
        // The daemon reapplies the mode on every configuration change; only
        // a real switch may reset the expansion state.
        return;
    }
    m_mode = mode;
    m_hotZoneSince.invalidate();
    if (mode == QStringLiteral("always")) {
        expand();
    } else {
        collapse();
    }
}

void RackWindow::setPosition(const QString& position)
{
    if (m_position == position) {
        return;
    }
    m_position = position;
    relayout();
}

// Hover mode keeps the window fully hidden while collapsed: it only
// exists on screen while expanded. Always mode stays visible.
void RackWindow::updateVisibility()
{
    // A capture in progress owns the screen: the rack must stay hidden no
    // matter which state change re-evaluates visibility, or it ends up both
    // on screen during the capture and inside the grabbed pixels.
    if (!m_captureSources.isEmpty()) {
        hide();
        return;
    }
    if (m_serviceEnabled &&
        (m_expanded || m_mode == QStringLiteral("always"))) {
        show();
    } else {
        hide();
    }
}

bool RackWindow::setCaptureActive(const QString& source, bool active)
{
    const bool wasVisible = active && isVisible();
    if (active) {
        m_captureSources.insert(source);
    } else {
        m_captureSources.remove(source);
    }
    m_closeTimer.stop();
    if (!m_captureSources.isEmpty()) {
        m_animation.stop();
#ifdef Q_OS_MACOS
        // Window server transactions are ordered per client but the
        // compositor applies them asynchronously, so a screen grab issued
        // right after hide() can still catch the rack. Moving the window
        // off screen first makes every intermediate frame harmless: while
        // the removal is in flight the window is simply not on any display.
        move(-10000, -10000);
#endif
        hide();
    } else if (m_serviceEnabled) {
        m_expanded = m_mode == QStringLiteral("always");
        relayout();
        applyReveal(m_expanded ? 1.0 : 0.0);
        updateVisibility();
    }
    return wasVisible;
}

void RackWindow::setServiceEnabled(bool enabled)
{
    if (m_serviceEnabled == enabled) {
        return;
    }
    m_serviceEnabled = enabled;
    m_closeTimer.stop();
    if (!enabled) {
        // Drop the expanded state so a hidden rack never reappears unfolded
        // when the module is switched back on. An expand animation still in
        // flight would otherwise finish and leave the rack marked unfolded.
        m_animation.stop();
        animate(false);
    } else if (m_mode == QStringLiteral("always") && !m_expanded) {
        // An always-mode rack unfolds again as soon as it is enabled.
        expand();
    }
    updateVisibility();
}

void RackWindow::toggle()
{
    if (m_expanded) {
        dismiss();
    } else {
        expand(true);
    }
}

void RackWindow::expand(bool activate)
{
    // A disabled module must never put its window on screen, whatever
    // re-applies the display mode.
    if (!m_serviceEnabled || !m_captureSources.isEmpty()) {
        return;
    }
    m_closeTimer.stop();
    if (!m_screen) {
        m_screen = QGuiApplication::primaryScreen();
    }
    animate(true);
    show();
    if (activate) {
        raise();
        activateWindow();
        focusWhenVisible(m_list);
    }
}

RackWindow::~RackWindow()
{
    purgeExportedFiles();
}

void RackWindow::dismiss()
{
    if (m_mode == QStringLiteral("always") ||
        rackCollapseBlocked(interactionState(),
                            RackCollapseTrigger::Explicit)) {
        return;
    }
    if (m_search->hasFocus()) {
        m_search->clearFocus();
    }
    m_closeTimer.stop();
    animate(false);
}

void RackWindow::collapse()
{
    if (m_mode == QStringLiteral("always") || interacting()) {
        return;
    }
    m_closeTimer.stop();
    animate(false);
}

bool RackWindow::expanded() const
{
    return m_expanded;
}

bool RackWindow::interacting() const
{
    return rackCollapseBlocked(interactionState(),
                               RackCollapseTrigger::Automatic);
}

RackInteractionState RackWindow::interactionState() const
{
    return { .contentInteraction = m_interactionDepth > 0,
             .popupOpen = QApplication::activePopupWidget() != nullptr,
             .modalOpen = QApplication::activeModalWidget() != nullptr,
             .searchFocused = isActiveWindow() && m_search->hasFocus() };
}

QRect RackWindow::targetGeometry(bool expanded) const
{
    const QRect screen =
      m_screen ? m_screen->geometry() : QRect(0, 0, 1024, 768);
    return rackTargetGeometry(screen,
                              m_screen ? m_screen->availableGeometry() : screen,
                              expanded,
                              rackPositionFromName(m_position));
}

bool RackWindow::pointerInHoverArea(const QPoint& cursor) const
{
    return rackInHoverArea(
      geometry(), m_screen ? m_screen->geometry() : geometry(), cursor);
}

void RackWindow::animate(bool expanded)
{
    if (m_expanded == expanded &&
        (m_animation.state() == QAbstractAnimation::Running ||
         m_revealed == expanded)) {
        return;
    }
    m_expanded = expanded;
    if (!expanded) {
        m_focusWhenRevealed = nullptr;
    }
    relayout();
    m_animation.stop();
    // Unfolding eases in: the window has just been mapped, and a compositing
    // window manager needs a few frames before it shows a new window, so an
    // animation that starts fast is half over by the time it can be seen.
    // Folding plays on a window that is already on screen and starts at once.
    m_animation.setEasingCurve(expanded ? QEasingCurve::InOutCubic
                                        : QEasingCurve::OutCubic);
    m_animation.setStartValue(m_revealProgress);
    m_animation.setEndValue(expanded ? 1.0 : 0.0);
    m_animation.start();
}

// The window is never resized while it is on screen. Resizing a top-level
// window goes through the window manager and makes the compositor recreate
// the window on every frame, which drops most of them: measured on X11 with
// Muffin, a geometry animation took about 200 ms to appear at all and then
// played in two jumps. Only the visible part of the contents moves instead.
void RackWindow::applyReveal(qreal progress)
{
    const QRegion was(m_reveal);
    m_revealProgress = progress;
    m_revealed = progress >= 1.0;
    // Grows from the collapsed handle's spot to the whole window.
    const QRect start = targetGeometry(false).translated(-pos());
    m_reveal =
      QRect(qRound(start.x() * (1.0 - progress)),
            qRound(start.y() * (1.0 - progress)),
            qRound(start.width() + (width() - start.width()) * progress),
            qRound(start.height() + (height() - start.height()) * progress));

    const QRect bodyReveal = m_reveal.intersected(m_body->geometry());
    // Until the reveal reaches the body none of it may show. A mask cannot
    // express "nothing": an empty region clears the mask.
    m_body->setVisible(!bodyReveal.isEmpty());
    if (!bodyReveal.isEmpty() && m_focusWhenRevealed) {
        // The body just became able to take focus.
        QWidget* widget = std::exchange(m_focusWhenRevealed, nullptr);
        widget->setFocus();
    }
    if (!bodyReveal.isEmpty()) {
        if (bodyReveal == m_body->geometry()) {
            m_body->clearMask();
        } else {
            m_body->setMask(QRegion(bodyReveal.translated(-m_body->pos())));
        }
    }
    if (m_ropeOverlay) {
        if (m_revealed) {
            m_ropeOverlay->clearMask();
        } else {
            m_ropeOverlay->setMask(QRegion(m_reveal));
        }
    }
    update(was ^ QRegion(m_reveal));
}

void RackWindow::relayout()
{
    const QRect panel = targetGeometry(true);
    m_body->setGeometry(8, 22, panel.width() - 16, panel.height() - 28);
    setGeometry(panel);
    if (m_ropeOverlay) {
        m_ropeOverlay->setGeometry(rect());
    }
    applyReveal(m_revealProgress);
}

void RackWindow::focusWhenVisible(QWidget* widget)
{
    if (m_body->isVisible()) {
        widget->setFocus();
    } else {
        m_focusWhenRevealed = widget;
    }
}

void RackWindow::trackPointer()
{
    // Nothing to track while hidden, during a capture, or in always mode,
    // where the pointer never expands or collapses anything: skip the two X
    // server round trips per tick.
    if (!m_serviceEnabled || !m_captureSources.isEmpty() ||
        rackDisplayModeFromName(m_mode) != RackDisplayMode::Hover) {
        return;
    }
    const QPoint cursor = QCursor::pos();
    QScreen* hovered = m_expanded ? nullptr : QGuiApplication::screenAt(cursor);
    const bool inHotZone =
      hovered && rackInHotZone(hovered->geometry(),
                               hovered->availableGeometry(),
                               cursor,
                               rackPositionFromName(m_position));
    // Clicking menus, tray icons and window buttons shares the screen edge
    // with the hot zone, so hovering alone cannot tell a deliberate summon
    // apart from unrelated edge activity. Any click while collapsed blocks
    // expansion until the cursor has left the hot zone at least once.
    if (!m_expanded && rackplatform::mouseButtonsPressed()) {
        m_clickBlocked = true;
    }
    if (!inHotZone) {
        m_clickBlocked = false;
    }
    if (inHotZone && !m_clickBlocked) {
        if (!m_hotZoneSince.isValid()) {
            m_hotZoneSince.start();
        }
    } else {
        m_hotZoneSince.invalidate();
    }
    const RackPointerState state{
        .mode = rackDisplayModeFromName(m_mode),
        .expanded = m_expanded,
        .inHotZone = inHotZone,
        .hotZoneDwellMs =
          inHotZone ? static_cast<int>(m_hotZoneSince.elapsed()) : 0,
        .inHoverArea = m_expanded && pointerInHoverArea(cursor),
        .interacting = interacting(),
        .collapsePending = m_closeTimer.isActive()
    };
    switch (rackPointerAction(state)) {
        case RackPointerAction::Expand:
            m_screen = hovered;
            expand();
            break;
        case RackPointerAction::CancelCollapse:
            m_closeTimer.stop();
            break;
        case RackPointerAction::ScheduleCollapse:
            m_closeTimer.start();
            break;
        case RackPointerAction::None:
            break;
    }
}

void RackWindow::refresh()
{
    if (m_interactionDepth > 0) {
        m_refreshPending = true;
        return;
    }
    const QString selected =
      m_list->currentItem()
        ? m_list->currentItem()->data(Qt::UserRole).toString()
        : QString();
    m_list->clear();
    const bool clipboard = m_view == View::Clipboard;
    // Search and Clear stay put in both views so switching tabs does not
    // reflow the header.
    m_search->setEnabled(clipboard || !m_model.entries().isEmpty());
    m_search->setPlaceholderText(clipboard ? tr("Search clipboard history")
                                           : tr("Search screenshots"));
    m_clearHistory->setEnabled(clipboard ? m_clipboardEnabled
                                         : !m_model.entries().isEmpty());
    if (clipboard) {
        m_list->setViewMode(QListView::ListMode);
        m_list->setFlow(QListView::TopToBottom);
        m_list->setIconSize(QSize(48, 32));
        m_list->setGridSize({});
    } else {
        m_list->setViewMode(QListView::IconMode);
        m_list->setFlow(QListView::LeftToRight);
        m_list->setIconSize(QSize(144, 100));
        m_list->setGridSize(QSize(168, 140));
    }
    QVector<RackEntry> values;
    if (clipboard) {
        values = m_clipboardEnabled ? m_clipboardModel.search(m_search->text())
                                    : QVector<RackEntry>();
    } else {
        values = m_model.entries();
        const QString query = m_search->text().trimmed();
        if (!query.isEmpty()) {
            QVector<RackEntry> matched;
            for (const auto& value : values) {
                const QString time = value.createdUtc.toLocalTime().toString(
                  QStringLiteral("HH:mm:ss"));
                if (time.contains(query, Qt::CaseInsensitive) ||
                    value.text.contains(query, Qt::CaseInsensitive)) {
                    matched.append(value);
                }
            }
            values = matched;
        }
    }
    for (const auto& value : values) {
        auto* item = new QListWidgetItem(m_list);
        item->setData(Qt::UserRole, value.id);
        const QString time =
          value.createdUtc.toLocalTime().toString(QStringLiteral("HH:mm:ss"));
        if (!value.isImage()) {
            const QString line = value.text.simplified();
            item->setText(QStringLiteral("%1  %2").arg(time, line.left(120)));
            item->setToolTip(value.text.left(1000));
        } else {
            const QSize size = value.imageSize.isValid()
                                 ? value.imageSize
                                 : value.preview.size();
            item->setText(clipboard ? QStringLiteral("%1  %2 × %3")
                                        .arg(time)
                                        .arg(size.width())
                                        .arg(size.height())
                                    : time);
            item->setToolTip(tr("Click to copy image; drag to share"));
            item->setIcon(thumbnail(value));
        }
        if (value.id == selected) {
            m_list->setCurrentItem(item);
        }
    }
    if (clipboard) {
        m_empty->setText(m_clipboardEnabled
                           ? (m_search->text().isEmpty()
                                ? tr("Copied text and images appear here")
                                : tr("No matching clipboard items"))
                           : tr("Clipboard history is off. Turn it on in "
                                "Settings"));
    } else {
        m_empty->setText(m_search->text().isEmpty()
                           ? tr("Your next screenshot will appear here")
                           : tr("No matching screenshots"));
    }
    m_empty->setVisible(m_list->count() == 0);
    m_list->setVisible(m_list->count() > 0);
    // Forget the thumbnails of entries that were removed or trimmed.
    for (auto it = m_thumbnails.begin(); it != m_thumbnails.end();) {
        if (m_model.contains(it.key()) || m_clipboardModel.contains(it.key())) {
            ++it;
        } else {
            it = m_thumbnails.erase(it);
        }
    }
}

QIcon RackWindow::thumbnail(const RackEntry& entry)
{
    // Entries carry an already downscaled preview, so a refresh is cheap;
    // the icons are still cached per id until the entry is gone, because the
    // list asks for them on every keystroke in the search box.
    const auto cached = m_thumbnails.constFind(entry.id);
    if (cached != m_thumbnails.constEnd()) {
        return *cached;
    }
    // The preview is already a QPixmap, so the icon shares its pixel data
    // instead of keeping a second full copy of every thumbnail.
    const QIcon icon(entry.preview);
    m_thumbnails.insert(entry.id, icon);
    return icon;
}

std::optional<RackEntry> RackWindow::entry(const QString& id) const
{
    for (const auto& value : currentModel().entries()) {
        if (value.id == id) {
            return value;
        }
    }
    return std::nullopt;
}

QDir RackWindow::exportDirectory()
{
    return QDir(
      QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
      QStringLiteral("/rack"));
}

void RackWindow::removeExportedFile(const QString& id)
{
    exportDirectory().remove(QStringLiteral("SnapRack-%1.png").arg(id));
}

void RackWindow::purgeExportedFiles()
{
    QDir directory = exportDirectory();
    const auto files =
      directory.entryList({ QStringLiteral("SnapRack-*.png") }, QDir::Files);
    for (const QString& file : files) {
        directory.remove(file);
    }
}

QString RackWindow::exportEntry(const RackEntry& value)
{
    return exportImage(value, value.loadFullImage());
}

QString RackWindow::exportImage(const RackEntry& value, const QImage& image)
{
    const QDir directory = exportDirectory();
    if (!QDir().mkpath(directory.path())) {
        m_hint->setText(tr("Could not prepare the image file"));
        return {};
    }
    const QString path =
      directory.filePath(QStringLiteral("SnapRack-%1.png").arg(value.id));
    if (image.isNull() || !image.save(path, "PNG")) {
        m_hint->setText(tr("Could not prepare the image file"));
        return {};
    }
    return path;
}

void RackWindow::dragEntry(const QString& id)
{
    const auto selected = entry(id);
    if (!selected) {
        return;
    }
    ++m_interactionDepth;
    m_closeTimer.stop();
    if (!selected->isImage()) {
        QDrag drag(m_list);
        auto* mime = new QMimeData;
        mime->setText(selected->text);
        drag.setMimeData(mime);
        drag.exec(Qt::CopyAction, Qt::CopyAction);
        finishInteraction();
        return;
    }
    // Decode the original once for both the exported file and the drag data.
    const QImage image = selected->loadFullImage();
    const QString path = exportImage(*selected, image);
    if (!path.isEmpty()) {
        QDrag drag(m_list);
        auto* mime = new QMimeData;
        mime->setUrls({ QUrl::fromLocalFile(path) });
        mime->setImageData(image);
        drag.setMimeData(mime);
        drag.setPixmap(QPixmap::fromImage(image.scaled(
          144, 100, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        drag.exec(Qt::CopyAction, Qt::CopyAction);
    }
    finishInteraction();
}

void RackWindow::openEntry(const RackEntry& selected)
{
    const QString path = exportEntry(selected);
    if (!path.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
}

void RackWindow::contextMenu(const QPoint& point)
{
    const auto* item = m_list->itemAt(point);
    if (!item) {
        return;
    }
    const auto selected = entry(item->data(Qt::UserRole).toString());
    if (!selected) {
        return;
    }
    ++m_interactionDepth;
    m_closeTimer.stop();
    QMenu menu(this);
    const bool image = selected->isImage();
    auto& model = currentModel();
    menu.addAction(image ? tr("Copy image") : tr("Copy text"),
                   this,
                   [this, selected] { emit copyRequested(*selected); });
    if (image) {
        menu.addAction(
          tr("Open image"), this, [this, selected] { openEntry(*selected); });
    }
    menu.addSeparator();
    menu.addAction(m_view == View::Clipboard ? tr("Remove from history")
                                             : tr("Remove from Rack"),
                   this,
                   [this, &model, selected] {
                       removeExportedFile(selected->id);
                       model.remove(selected->id);
                   });
    menu.exec(m_list->viewport()->mapToGlobal(point));
    finishInteraction();
}

void RackWindow::finishInteraction()
{
    --m_interactionDepth;
    if (m_refreshPending) {
        m_refreshPending = false;
        refresh();
    }
    trackPointer();
}

void RackWindow::retranslateUi()
{
    setWindowTitle(tr("Rack"));
    setAccessibleName(tr("Screenshot Rack"));
    m_settings->setText(QStringLiteral("\u2699"));
    m_settings->setToolTip(tr("Settings"));
    m_close->setText(QStringLiteral("\u2715"));
    m_close->setToolTip(tr("Collapse"));
    m_screenshotsTab->setText(tr("Screenshots"));
    m_clipboardTab->setText(tr("Clipboard"));
    m_clearHistory->setText(tr("Clear"));
    m_hint->setText(m_view == View::Clipboard
                      ? tr("Click to copy again; drag to share")
                      : tr("Click to copy image; drag to share"));
    m_list->setAccessibleName(m_view == View::Clipboard
                                ? tr("Clipboard history")
                                : tr("Rack screenshots"));
    refresh();
}

void RackWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_ropeOverlay) {
        m_ropeOverlay->setGeometry(rect());
        m_ropeOverlay->raise();
    }
}

void RackWindow::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!m_revealed) {
        // While animating only the revealed part of the capsule exists.
        painter.setClipRegion(QRegion(m_reveal));
    }
    const QRectF bodyRect = QRectF(rect()).adjusted(0.5, -12, -0.5, -0.5);
    QLinearGradient bodyGrad(bodyRect.topLeft(), bodyRect.bottomLeft());
    QColor windowColor = palette().color(QPalette::Window);
    // Slight translucency gives the capsule a frosted, mac-like feel.
    windowColor.setAlpha(232);
    bodyGrad.setColorAt(0, windowColor.lighter(106));
    bodyGrad.setColorAt(1, windowColor.darker(104));
    painter.setPen(palette().color(QPalette::Mid));
    painter.setBrush(bodyGrad);
    painter.drawRoundedRect(bodyRect, 18, 18);

    painter.setPen(Qt::NoPen);
    painter.setBrush(palette().color(QPalette::Text));
    painter.drawRoundedRect(QRectF(width() / 2.0 - 20, 2, 40, 3), 1.5, 1.5);
}

// Painted on the RopeOverlay above the card list: one sagging rope anchored
// across the cards row. Delegates drop a string and pin from each card up to
// this line, so the rope must sit exactly at the delegates' anchor height.
void RackWindow::paintRope(QPainter& painter)
{
    if (!m_expanded || m_view != View::Screenshots || m_list->count() == 0) {
        return;
    }
    const QRect itemRect = m_list->visualItemRect(m_list->item(0));
    const qreal top =
      m_list->viewport()->mapTo(this, QPoint(0, itemRect.top())).y() +
      RackRopeOffset;
    const qreal left = m_body->geometry().left() + 14;
    const qreal right = m_body->geometry().right() - 14;
    QPainterPath rope;
    rope.moveTo(QPointF(left, top));
    rope.quadTo(QPointF((left + right) / 2.0, top + 12), QPointF(right, top));

    // Soft shadow under the rope, then the rope itself: the contrast pair
    // keeps the line visible on both light and dark card content.
    QColor shadow = palette().color(QPalette::Shadow);
    shadow.setAlpha(90);
    painter.setPen(QPen(shadow, 3.2, Qt::SolidLine, Qt::RoundCap));
    painter.setBrush(Qt::NoBrush);
    QPainterPath ropeShadow;
    ropeShadow.moveTo(QPointF(left, top + 1.2));
    ropeShadow.quadTo(QPointF((left + right) / 2.0, top + 13.2),
                      QPointF(right, top + 1.2));
    painter.drawPath(ropeShadow);

    painter.setPen(
      QPen(palette().color(QPalette::Dark), 2.0, Qt::SolidLine, Qt::RoundCap));
    painter.drawPath(rope);

    painter.setPen(Qt::NoPen);
    painter.setBrush(palette().color(QPalette::Dark));
    painter.drawEllipse(QPointF(left, top), 3.2, 3.2);
    painter.drawEllipse(QPointF(right, top), 3.2, 3.2);
}

void RackWindow::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        retranslateUi();
    }
}

void RackWindow::closeEvent(QCloseEvent* event)
{
    // The rack is always-on: closing only dismisses the panel. The event
    // must still be accepted — ignoring it vetoes QApplication::quit.
    event->accept();
    dismiss();
    // QWidget hides the window after an accepted close, so restoring an
    // always-mode panel must happen after closeEvent returns.
    QTimer::singleShot(0, this, [this] { updateVisibility(); });
}

void RackWindow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && event->position().y() < 22) {
        toggle();
    } else {
        QWidget::mousePressEvent(event);
    }
}

void RackWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        return;
    }
    if (auto* item = m_list->currentItem()) {
        const auto selected = entry(item->data(Qt::UserRole).toString());
        if (selected &&
            (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
             event->matches(QKeySequence::Copy))) {
            emit copyRequested(*selected);
            return;
        }
        if (selected && event->key() == Qt::Key_Delete) {
            removeExportedFile(selected->id);
            currentModel().remove(selected->id);
            return;
        }
    }
    QWidget::keyPressEvent(event);
}
