// Copyright (C) 2026 OpenMV, LLC.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

// OPENMV-DIFF //
#include "windowstitlebar.h"

#include <utils/elidinglabel.h>
#include <utils/stylehelper.h>
#include <utils/theme/theme.h>

#include <QAbstractButton>
#include <QApplication>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QPainter>
#include <QTimer>
#include <QWindow>

#include <qpa/qplatformwindow_p.h>

#include <qt_windows.h>
#include <windowsx.h>

using namespace Utils;

namespace Core::Internal {

static int systemMetric(HWND hwnd, int index)
{
    // Per-monitor DPI aware metrics (Windows 10 1607+), else the system DPI ones.
    using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
    using GetSystemMetricsForDpiFn = int(WINAPI *)(int, UINT);
    static const auto getDpiForWindow = reinterpret_cast<GetDpiForWindowFn>(reinterpret_cast<void *>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    static const auto getSystemMetricsForDpi = reinterpret_cast<GetSystemMetricsForDpiFn>(
        reinterpret_cast<void *>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi")));
    if (getDpiForWindow && getSystemMetricsForDpi)
        return getSystemMetricsForDpi(index, getDpiForWindow(hwnd));
    return GetSystemMetrics(index);
}

// The resize band along the top edge, and how far a maximized window hangs off the screen.
static int resizeBand(HWND hwnd) { return systemMetric(hwnd, SM_CYFRAME); }
static int frameThickness(HWND hwnd)
{
    return systemMetric(hwnd, SM_CYFRAME) + systemMetric(hwnd, SM_CXPADDEDBORDER);
}

class CaptionButton final : public QAbstractButton
{
public:
    enum Kind { Minimize, Maximize, Restore, Close };

    CaptionButton(Kind kind, QWidget *parent)
        : QAbstractButton(parent)
        , m_kind(kind)
    {
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover);
    }

    void setKind(Kind kind) { m_kind = kind; update(); }
    // The maximize button is a non-client area (for Windows 11 Snap Layouts), so its hover and
    // press come from WM_NC* messages instead of mouse events.
    void setNonClientHover(bool on) { if (m_ncHover != on) { m_ncHover = on; update(); } }
    void setNonClientPressed(bool on) { if (m_ncPressed != on) { m_ncPressed = on; update(); } }
    bool nonClientPressed() const { return m_ncPressed; }

    QSize sizeHint() const final { return {46, 30}; }

protected:
    void paintEvent(QPaintEvent *) final
    {
        QPainter p(this);
        const bool hovered = (underMouse() || m_ncHover) && isEnabled();
        const bool pressed = (isDown() || m_ncPressed) && hovered;
        QColor glyph = creatorColor(Theme::TextColorNormal);
        if (m_kind == Close && hovered) {
            p.fillRect(rect(), pressed ? QColor(0xc4, 0x2b, 0x1c).lighter(115)
                                       : QColor(0xc4, 0x2b, 0x1c));
            glyph = Qt::white;
        } else if (hovered) {
            QColor tint = creatorColor(Theme::TextColorNormal);
            tint.setAlphaF(pressed ? 0.18 : 0.1);
            p.fillRect(rect(), tint);
        }
        if (!window()->isActiveWindow() && !hovered)
            glyph.setAlphaF(0.5);

        static const QString family = [] {
            const QStringList families = QFontDatabase::families();
            return families.contains(QStringLiteral("Segoe Fluent Icons"))
                       ? QStringLiteral("Segoe Fluent Icons")
                       : QStringLiteral("Segoe MDL2 Assets");
        }();
        QFont font(family);
        font.setPixelSize(10);
        p.setFont(font);
        p.setPen(glyph);
        static const QChar glyphs[] = {QChar(0xE921), QChar(0xE922), QChar(0xE923), QChar(0xE8BB)};
        p.drawText(rect(), Qt::AlignCenter, QString(glyphs[m_kind]));
    }

private:
    Kind m_kind;
    bool m_ncHover = false;
    bool m_ncPressed = false;
};

WindowsTitleBar::WindowsTitleBar(QMainWindow *window, QMenuBar *menuBar)
    : m_window(window)
    , m_menuBar(menuBar)
{
    setAttribute(Qt::WA_StyledBackground, false);

    m_icon = new QLabel(this);
    m_icon->setFixedSize(16, 16);
    m_icon->setScaledContents(true);
    // The same icon the main window sets on the native title bar and task bar.
    m_icon->setPixmap(QPixmap(QStringLiteral(":/core/openmv-media/icons/openmv-icon/openmv16x16@2x.png")));

    m_title = new ElidingLabel(this);
    m_title->setAlignment(Qt::AlignCenter);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_title->setAttribute(Qt::WA_TransparentForMouseEvents);

    m_minimize = new CaptionButton(CaptionButton::Minimize, this);
    m_maximize = new CaptionButton(CaptionButton::Maximize, this);
    m_close = new CaptionButton(CaptionButton::Close, this);
    connect(m_minimize, &QAbstractButton::clicked, m_window, &QWidget::showMinimized);
    connect(m_close, &QAbstractButton::clicked, m_window, &QWidget::close);

    auto layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addSpacing(10);
    layout->addWidget(m_icon, 0, Qt::AlignVCenter);
    layout->addSpacing(6);
    layout->addWidget(m_menuBar, 0, Qt::AlignVCenter);
    layout->addWidget(m_title, 1);
    layout->addWidget(m_minimize);
    layout->addWidget(m_maximize);
    layout->addWidget(m_close);

    setFixedHeight(30);

    m_window->installEventFilter(this);
    qApp->installNativeEventFilter(this);
    updateTitle();
    updateButtons();
}

WindowsTitleBar::~WindowsTitleBar()
{
    qApp->removeNativeEventFilter(this);
}

void WindowsTitleBar::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), StyleHelper::baseColor());
}

void WindowsTitleBar::updateTitle()
{
    m_title->setText(m_window->windowTitle());
    QPalette pal = m_title->palette();
    QColor text = creatorColor(Theme::TextColorNormal);
    if (!m_window->isActiveWindow())
        text.setAlphaF(0.6);
    pal.setColor(QPalette::WindowText, text);
    m_title->setPalette(pal);
}

void WindowsTitleBar::updateButtons()
{
    const Qt::WindowStates states = m_window->windowState();
    const bool fullScreen = states & Qt::WindowFullScreen;
    m_minimize->setVisible(!fullScreen);
    m_maximize->setVisible(!fullScreen);
    m_close->setVisible(!fullScreen);
    m_maximize->setKind((states & Qt::WindowMaximized) ? CaptionButton::Restore
                                                        : CaptionButton::Maximize);
    m_minimize->update();
    m_close->update();
}

// The caption and top frame become client area while the window has a caption. Full screen
// (no caption style) has none; the margins follow the style as it changes (WM_STYLECHANGING),
// so Qt already sees the right margins when it places a full screen or restored window.
static QMargins captionMargins(HWND hwnd, LONG style)
{
    if (!(style & WS_CAPTION))
        return {};
    return QMargins(0, -(systemMetric(hwnd, SM_CYCAPTION) + frameThickness(hwnd)), 0, 0);
}

void WindowsTitleBar::applyMargins(LONG style)
{
    QWindow *w = m_window->windowHandle();
    if (!w || !w->handle())
        return;
    const auto hwnd = reinterpret_cast<HWND>(w->winId());
    auto native = w->nativeInterface<QNativeInterface::Private::QWindowsWindow>();
    const QMargins margins = captionMargins(hwnd, style);
    if (!native || native->customMargins() == margins)
        return;
    // Qt keeps the client size and moves the frame. Once the window is up, keep the frame
    // where it is instead (a DPI change must not grow or shrink the window).
    RECT frame;
    const bool keepFrame = m_window->isVisible() && (style & WS_CAPTION)
                           && GetWindowRect(hwnd, &frame);
    native->setCustomMargins(margins);
    if (keepFrame) {
        SetWindowPos(hwnd, nullptr, frame.left, frame.top, frame.right - frame.left,
                     frame.bottom - frame.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}

// A maximized window hangs its frame off the screen, so its content is pushed back down by
// that much.
void WindowsTitleBar::updateFrame()
{
    QWindow *w = m_window->windowHandle();
    if (!w || !w->handle())
        return;
    const auto hwnd = reinterpret_cast<HWND>(w->winId());
    applyMargins(GetWindowLongW(hwnd, GWL_STYLE));

    const Qt::WindowStates states = m_window->windowState();
    const int hang = (states & Qt::WindowMaximized) && !(states & Qt::WindowFullScreen)
                         ? qRound(frameThickness(hwnd) / m_window->devicePixelRatioF())
                         : 0;
    m_window->setContentsMargins(0, hang, 0, 0);
}

bool WindowsTitleBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_window) {
        switch (event->type()) {
        case QEvent::WinIdChange:
        case QEvent::Show:
        case QEvent::WindowStateChange:
        case QEvent::ScreenChangeInternal:
            updateFrame();
            updateButtons();
            break;
        case QEvent::ActivationChange:
            updateTitle();
            updateButtons();
            break;
        case QEvent::WindowTitleChange:
            updateTitle();
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// Window-local point (logical pixels) -> Windows hit-test code, or 0 when outside the title bar.
int WindowsTitleBar::hitTest(const QPoint &windowPos) const
{
    if (!isVisible())
        return 0;
    const QPoint pos = mapFrom(m_window, windowPos);
    if (!rect().contains(pos))
        return 0;
    QWidget *child = childAt(pos);
    if (child == m_maximize)
        return HTMAXBUTTON;
    if (child == m_minimize || child == m_close)
        return HTCLIENT;
    if (child == m_icon)
        return HTSYSMENU;
    if (child && (child == m_menuBar || m_menuBar->isAncestorOf(child))
        && m_menuBar->actionAt(m_menuBar->mapFrom(this, pos)))
        return HTCLIENT;
    return HTCAPTION;
}

bool WindowsTitleBar::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType != "windows_generic_MSG")
        return false;
    const auto msg = static_cast<MSG *>(message);
    QWindow *w = m_window->windowHandle();
    if (!w || !w->handle() || msg->hwnd != reinterpret_cast<HWND>(w->winId()))
        return false;

    // Mouse input reaches the filters only from the event loop, before dispatch, and without a
    // result (Qt skips input messages in its window procedure); returning true there drops the
    // message, so Windows never handles (or draws) the non-client maximize button itself.
    const auto setResult = [result](LRESULT value) {
        if (result)
            *result = value;
    };

    if (msg->message == WM_STYLECHANGING && msg->wParam == WPARAM(GWL_STYLE)) {
        applyMargins(reinterpret_cast<const STYLESTRUCT *>(msg->lParam)->styleNew);
        return false;
    }

    const Qt::WindowStates states = m_window->windowState();
    if (states & Qt::WindowFullScreen)
        return false;

    switch (msg->message) {
    case WM_NCHITTEST: {
        if (!result)
            return false;
        // The sides and bottom keep their native resize borders.
        const LRESULT native = DefWindowProcW(msg->hwnd, msg->message, msg->wParam, msg->lParam);
        if (native != HTCLIENT) {
            *result = native;
            return true;
        }
        const POINT screen{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        RECT frame;
        GetWindowRect(msg->hwnd, &frame);
        if (!(states & Qt::WindowMaximized) && screen.y < frame.top + resizeBand(msg->hwnd)) {
            const int corner = frameThickness(msg->hwnd) * 2;
            *result = screen.x < frame.left + corner    ? HTTOPLEFT
                      : screen.x >= frame.right - corner ? HTTOPRIGHT
                                                         : HTTOP;
            return true;
        }
        POINT client = screen;
        ScreenToClient(msg->hwnd, &client);
        const qreal dpr = m_window->devicePixelRatioF();
        const int code = hitTest(QPoint(qRound(client.x / dpr), qRound(client.y / dpr)));
        if (!code)
            return false;
        *result = code;
        return true;
    }
    case WM_NCMOUSEMOVE:
        m_maximize->setNonClientHover(msg->wParam == HTMAXBUTTON);
        if (msg->wParam != HTMAXBUTTON) {
            m_maximize->setNonClientPressed(false);
            return false;
        }
        {
            TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE | TME_NONCLIENT, msg->hwnd, 0};
            TrackMouseEvent(&track);
        }
        setResult(0);
        return true;
    case WM_NCMOUSELEAVE:
        m_maximize->setNonClientHover(false);
        m_maximize->setNonClientPressed(false);
        return false;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (msg->wParam != HTMAXBUTTON)
            return false;
        m_maximize->setNonClientPressed(true);
        setResult(0);
        return true;
    case WM_NCLBUTTONUP:
        if (msg->wParam != HTMAXBUTTON)
            return false;
        if (m_maximize->nonClientPressed()) {
            m_maximize->setNonClientPressed(false);
            if (states & Qt::WindowMaximized)
                m_window->showNormal();
            else
                m_window->showMaximized();
        }
        setResult(0);
        return true;
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
    case WM_NCMOUSEHOVER:
        if (msg->wParam != HTMAXBUTTON)
            return false;
        setResult(0);
        return true;
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE:
        QTimer::singleShot(0, this, [this] { updateFrame(); });
        return false;
    default:
        return false;
    }
}

} // namespace Core::Internal
// OPENMV-DIFF //
