// Copyright (C) 2026 OpenMV, LLC.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

// OPENMV-DIFF //
// Windows only: the menu bar moves into the window's title bar, as in VS Code. The window keeps
// its native frame (resizing, Aero Snap, shadow, animations); only the caption is handed to the
// client area, where this widget draws the icon, menus, title and caption buttons.
// OPENMV-DIFF //

#pragma once

#include <QAbstractNativeEventFilter>
#include <QWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QMainWindow;
class QMenuBar;
QT_END_NAMESPACE

namespace Utils { class ElidingLabel; }

namespace Core::Internal {

class CaptionButton;

class WindowsTitleBar final : public QWidget, public QAbstractNativeEventFilter
{
public:
    WindowsTitleBar(QMainWindow *window, QMenuBar *menuBar);
    ~WindowsTitleBar() final;

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) final;

protected:
    bool eventFilter(QObject *watched, QEvent *event) final;
    void paintEvent(QPaintEvent *event) final;

private:
    int hitTest(const QPoint &globalPos) const;
    void applyMargins(long style);
    void updateFrame();
    void updateButtons();
    void updateTitle();

    QMainWindow *m_window = nullptr;
    QMenuBar *m_menuBar = nullptr;
    QLabel *m_icon = nullptr;
    Utils::ElidingLabel *m_title = nullptr;
    CaptionButton *m_minimize = nullptr;
    CaptionButton *m_maximize = nullptr;
    CaptionButton *m_close = nullptr;
};

} // namespace Core::Internal
