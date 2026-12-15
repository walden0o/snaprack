// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QWidget>
#include <QVector>
#include <functional>

class QFileSystemWatcher;
class QListWidget;
class QScrollArea;
class QStackedWidget;
class QIcon;
class QShowEvent;

class ConfigWindow : public QWidget
{
    Q_OBJECT
public:
    explicit ConfigWindow(QWidget* parent = nullptr);

signals:
    void updateChildren();
    // Emitted when the user closes the window, before destruction. Owners
    // that hold resources for the window's lifetime must listen to this
    // rather than destroyed(): the process can outlive the window.
    void closing();

protected:
    void keyPressEvent(QKeyEvent*);
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    // A sidebar page. Its contents are created on first visit: building all
    // five pages (color wheels, shortcut table, every settings row) up front
    // cost tens of MB and delayed opening for pages the user never looked at.
    struct Page
    {
        QWidget* tab = nullptr;
        QScrollArea* scroll = nullptr;
        QWidget* content = nullptr;
        std::function<QWidget*()> build;
        std::function<void(QWidget*)> update;
    };

    QListWidget* m_navList;
    QStackedWidget* m_stack;
    QVector<Page> m_pages;

    void addPage(std::function<QWidget*()> build,
                 std::function<void(QWidget*)> update,
                 const QIcon& icon,
                 const QString& title);
    void ensurePageBuilt(int row);
    // Gives the sidebar rows their final box. QListWidgetItem::sizeHint()
    // still reports its (-1, -1) placeholder right after insertion, and Qt
    // throws away a size hint whose width is invalid: the row then keeps the
    // font's layout height while the stylesheet paints it 40px tall, so the
    // rows overlap each other. The viewport width is only known after polish.
    void syncNavRows();
    void initErrorIndicator(QWidget* tab, QWidget* widget);
};
