// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QWidget>

class FileNameEditor;
class ShortcutsWidget;
class GeneralConf;
class ModulesPage;
class QFileSystemWatcher;
class VisualsEditor;
class QListWidget;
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
    QListWidget* m_navList;
    QStackedWidget* m_stack;

    FileNameEditor* m_filenameEditor;
    QWidget* m_filenameEditorTab;

    ShortcutsWidget* m_shortcuts;
    QWidget* m_shortcutsTab;

    GeneralConf* m_generalConfig;
    QWidget* m_generalConfigTab;

    VisualsEditor* m_visuals;
    QWidget* m_visualsTab;

    ModulesPage* m_modulesPage = nullptr;
    QWidget* m_modulesTab;

    void addPage(QWidget* widget,
                 const QIcon& icon,
                 const QString& title,
                 QWidget*& tabOut);
    // Gives the sidebar rows their final box. QListWidgetItem::sizeHint()
    // still reports its (-1, -1) placeholder right after insertion, and Qt
    // throws away a size hint whose width is invalid: the row then keeps the
    // font's layout height while the stylesheet paints it 40px tall, so the
    // rows overlap each other. The viewport width is only known after polish.
    void syncNavRows();
    void initErrorIndicator(QWidget* tab, QWidget* widget);
};
