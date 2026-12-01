// Copyright (C) 2016 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "minisplitter.h"

#include "generalsettings.h"

#include <extensionsystem/pluginmanager.h>
#include <utils/styledbar.h>
#include <utils/stylehelper.h>
#include <utils/theme/theme.h>

#include <QApplication>
// OPENMV-DIFF //
#include <QMouseEvent>
#include <QPointer>
// OPENMV-DIFF //
#include <QPaintEvent>
#include <QPainter>
#include <QSplitterHandle>
// OPENMV-DIFF //
#include <QToolBar>
// OPENMV-DIFF //

namespace Core {
namespace Internal {

static QBitmap scaledBitmap(const QBitmap &other, qreal factor)
{
    QTransform trans = QTransform::fromScale(factor, factor);
    return other.transformed(trans);
}

// cursor images / masks taken from qplatformcursor.cpp
static QCursor hsplitCursor(qreal ratio)
{
    static const uchar hsplit_bits[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00, 0x40, 0x02, 0x00,
        0x00, 0x40, 0x02, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00, 0x40, 0x02, 0x00,
        0x00, 0x41, 0x82, 0x00, 0x80, 0x41, 0x82, 0x01, 0xc0, 0x7f, 0xfe, 0x03,
        0x80, 0x41, 0x82, 0x01, 0x00, 0x41, 0x82, 0x00, 0x00, 0x40, 0x02, 0x00,
        0x00, 0x40, 0x02, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00, 0x40, 0x02, 0x00,
        0x00, 0x40, 0x02, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const uchar hsplitm_bits[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xe0, 0x07, 0x00, 0x00, 0xe0, 0x07, 0x00, 0x00, 0xe0, 0x07, 0x00,
        0x00, 0xe0, 0x07, 0x00, 0x00, 0xe2, 0x47, 0x00, 0x00, 0xe3, 0xc7, 0x00,
        0x80, 0xe3, 0xc7, 0x01, 0xc0, 0xff, 0xff, 0x03, 0xe0, 0xff, 0xff, 0x07,
        0xc0, 0xff, 0xff, 0x03, 0x80, 0xe3, 0xc7, 0x01, 0x00, 0xe3, 0xc7, 0x00,
        0x00, 0xe2, 0x47, 0x00, 0x00, 0xe0, 0x07, 0x00, 0x00, 0xe0, 0x07, 0x00,
        0x00, 0xe0, 0x07, 0x00, 0x00, 0xe0, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static QBitmap cursorImg = QBitmap::fromData({32, 32}, hsplit_bits);
    static QBitmap mask = QBitmap::fromData({32, 32}, hsplitm_bits);
    return QCursor(scaledBitmap(cursorImg, ratio), scaledBitmap(mask, ratio),
                   15 * ratio, 15 * ratio);
}

static QCursor vsplitCursor(qreal ratio)
{
    static const uchar vsplit_bits[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x80, 0x00, 0x00, 0x00, 0xc0, 0x01, 0x00, 0x00, 0xe0, 0x03, 0x00,
        0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xff, 0x7f, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x7f, 0x00,
        0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0xe0, 0x03, 0x00,
        0x00, 0xc0, 0x01, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const uchar vsplitm_bits[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
        0x00, 0xc0, 0x01, 0x00, 0x00, 0xe0, 0x03, 0x00, 0x00, 0xf0, 0x07, 0x00,
        0x00, 0xf8, 0x0f, 0x00, 0x00, 0xc0, 0x01, 0x00, 0x00, 0xc0, 0x01, 0x00,
        0x00, 0xc0, 0x01, 0x00, 0x80, 0xff, 0xff, 0x00, 0x80, 0xff, 0xff, 0x00,
        0x80, 0xff, 0xff, 0x00, 0x80, 0xff, 0xff, 0x00, 0x80, 0xff, 0xff, 0x00,
        0x80, 0xff, 0xff, 0x00, 0x00, 0xc0, 0x01, 0x00, 0x00, 0xc0, 0x01, 0x00,
        0x00, 0xc0, 0x01, 0x00, 0x00, 0xf8, 0x0f, 0x00, 0x00, 0xf0, 0x07, 0x00,
        0x00, 0xe0, 0x03, 0x00, 0x00, 0xc0, 0x01, 0x00, 0x00, 0x80, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static QBitmap cursorImg = QBitmap::fromData({32, 32}, vsplit_bits);
    static QBitmap mask = QBitmap::fromData({32, 32}, vsplitm_bits);
    return QCursor(scaledBitmap(cursorImg, ratio), scaledBitmap(mask, ratio),
                   15 * ratio, 15 * ratio);
}

class MiniSplitterHandle : public QSplitterHandle
{
public:
    MiniSplitterHandle(Qt::Orientation orientation, QSplitter *parent, bool lightColored = false)
            : QSplitterHandle(orientation, parent),
              m_lightColored(lightColored)
    {
        // OPENMV-DIFF //
        // setMask(QRegion(contentsRect()));
        // setAttribute(Qt::WA_MouseNoMask, true);
        // OPENMV-DIFF //
        // No masks: the handle is a non-opaque child, so anything paintEvent leaves unpainted is
        // composited from the parent automatically. The 1px line look comes from painting only
        // contentsRect(). Masks left stale pixels behind whenever they shrank (the uncovered
        // region belonged to nobody who repainted it).
        //
        // Hover events only arrive with WA_Hover set. The Fusion style sets it for splitter
        // handles when polishing widgets (so the halo worked on Windows/Linux), the macOS style
        // does not -- set it here so the halo and cursor work the same everywhere.
        setAttribute(Qt::WA_Hover, true);
        // OPENMV-DIFF //
    }

    // OPENMV-DIFF //
    // Sibling coupling: while this handle is dragged with Ctrl (Cmd on macOS) held, the sibling is
    // moved to the same on-screen position along its axis. Register both handles as each other's
    // sibling (see Core::coupleSplitterDividers) for the bidirectional effect.
    void setSibling(MiniSplitterHandle *sibling) { m_sibling = sibling; }
    MiniSplitterHandle *sibling() const { return m_sibling; }
    // OPENMV-DIFF //

protected:
    bool event(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    // OPENMV-DIFF //
    int toolBarStripBottom() const;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    // OPENMV-DIFF //

private:
    // OPENMV-DIFF //
    // Move this handle so its start lines up with a global-screen coordinate along this splitter's
    // axis, and whether it's safe/sensible to move it from a sibling's drag right now.
    void moveToGlobal(int globalAxisPos);
    bool couplingAllowed() const;
    // OPENMV-DIFF //
    bool m_lightColored;
    // OPENMV-DIFF //
    bool m_hovering = false;
    QPointer<MiniSplitterHandle> m_sibling;
    // Offset of the press point within the handle along the splitter axis -- mirrors
    // QSplitterHandle's private mouseOffset so we can compute the same target position it moves to.
    int m_grabOffset = 0;
    // OPENMV-DIFF //
};

} // namespace Internal
} // namespace Core

using namespace Core;
using namespace Core::Internal;

bool MiniSplitterHandle::event(QEvent *event)
{
    // OPENMV-DIFF //
    // Hover halo: the handle is wider than the 1px line it draws, so while hovered glow across
    // the full width to make the draggable seam visible -- the cursor change alone is easy to
    // miss. Just a flag + repaint; unpainted areas composite from the parent (no masks).
    if (event->type() == QEvent::HoverEnter) {
        m_hovering = true;
        update();
    } else if (event->type() == QEvent::HoverLeave) {
        m_hovering = false;
        update();
    }
    // OPENMV-DIFF //
    if (!ExtensionSystem::PluginManager::isShuttingDown()
        && generalSettings().provideSplitterCursors()) {
        if (event->type() == QEvent::HoverEnter) {
            const qreal ratio = screen()->devicePixelRatio();
            setCursor(orientation() == Qt::Horizontal ? hsplitCursor(ratio) : vsplitCursor(ratio));
        } else if (event->type() == QEvent::HoverLeave) {
            unsetCursor();
        }
    }
    return QSplitterHandle::event(event);
}

void MiniSplitterHandle::resizeEvent(QResizeEvent *event)
{
    if (orientation() == Qt::Horizontal)
        setContentsMargins(2, 0, 2, 0);
    else
        setContentsMargins(0, 2, 0, 2);
    // OPENMV-DIFF //
    // setMask(QRegion(contentsRect()));
    // QSplitterHandle::resizeEvent(event);
    // OPENMV-DIFF //
    // No mask (see the constructor); the margins above only define contentsRect for painting.
    // Do NOT call QSplitterHandle::resizeEvent here: with a handle wider than 2px it resets the
    // contents margins to zero (Qt's built-in wide-handle mode) -- and since every margin change
    // synthesizes another resize event, the base and this override ping-pong the margins in
    // infinite mutual recursion (stack overflow at startup). Its only other duty is
    // QWidget::resizeEvent, so call that directly.
    QWidget::resizeEvent(event);
    // OPENMV-DIFF //
}

void MiniSplitterHandle::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    // OPENMV-DIFF //
    Q_UNUSED(event)
    // Hover halo: translucent accent across the full handle width with a solid accent line in
    // the center (where the normal 1px line lives). The palette highlight tracks the theme, so
    // it is blue-ish in both dark and light modes.
    if (m_hovering) {
        const QColor accent = palette().color(QPalette::Highlight);
        QColor halo = accent;
        halo.setAlpha(80);
        // painter.fillRect(rect(), halo);
        // painter.fillRect(contentsRect(), accent);
        // Like the line, the halo starts below a toolbar strip that spans both sides.
        const int stripBottom = toolBarStripBottom();
        if (stripBottom > 0)
            painter.fillRect(QRect(0, 0, width(), stripBottom),
                             Utils::StyleHelper::toolbarBaseColor(m_lightColored));
        painter.fillRect(rect().adjusted(0, stripBottom, 0, 0), halo);
        painter.fillRect(contentsRect().adjusted(0, stripBottom, 0, 0), accent);
        return;
    }
    // OPENMV-DIFF //
    // OPENMV-DIFF //
    // const QColor color = Utils::creatorColor(
    // OPENMV-DIFF //
    QColor color = Utils::creatorColor(
    // OPENMV-DIFF //
                m_lightColored ? Utils::Theme::FancyToolBarSeparatorColor
                               : Utils::Theme::SplitterColor);
    // OPENMV-DIFF //
    if (parent()->property("NoDrawToolBarBorders").toBool()) color = Utils::creatorColor(Utils::Theme::BackgroundColorDark);
    // OPENMV-DIFF //
    // OPENMV-DIFF //
    // painter.fillRect(event->rect(), color);
    // OPENMV-DIFF //
    // Paint ONLY the 1px center line; the rest of the (wider) handle stays unpainted and shows
    // the parent's background -- the maskless replacement for the old contentsRect mask.
    // painter.fillRect(contentsRect(), color);
    // When a toolbar strip runs along the top on both sides, the line starts at the strip's
    // bottom border, so the strip reads as one header across the panes (as in VS Code).
    QRect line = contentsRect();
    const int stripBottom = toolBarStripBottom();
    if (stripBottom > 0)
        line.setTop(stripBottom);
    painter.fillRect(line, color);
    if (stripBottom > 0) { // Continue the strip and its bottom border across the handle.
        painter.fillRect(QRect(0, 0, width(), stripBottom),
                         Utils::StyleHelper::toolbarBaseColor(m_lightColored));
        painter.fillRect(QRect(0, stripBottom, width(), 1), color);
    }
    // OPENMV-DIFF //
}

// OPENMV-DIFF //
// Bottom border row (in handle coordinates) of the toolbar strips at the top of the panes on
// both sides of a vertical divider, or 0 when either side has none.
int MiniSplitterHandle::toolBarStripBottom() const
{
    if (orientation() != Qt::Horizontal)
        return 0;
    QSplitter *s = splitter();
    const auto barBottom = [s, this](int x) -> int {
        for (QWidget *w = s->childAt(x, 0); w && w != s; w = w->parentWidget()) {
            if (dynamic_cast<Utils::StyledBar *>(w) || qobject_cast<QToolBar *>(w)) {
                const int top = w->mapTo(s, QPoint(0, 0)).y();
                return (top == 0) ? (top + w->height() - 1 - geometry().top()) : 0;
            }
        }
        return 0;
    };
    const int left = barBottom(geometry().left() - 1);
    const int right = barBottom(geometry().right() + 1);
    return (left > 0 && right > 0) ? qMin(left, right) : 0;
}
// OPENMV-DIFF //

// OPENMV-DIFF //
void MiniSplitterHandle::mousePressEvent(QMouseEvent *event)
{
    QSplitterHandle::mousePressEvent(event);

    // Record where within the handle the drag grabbed, along the splitter axis -- this mirrors
    // QSplitterHandle's private mouseOffset so mouseMoveEvent can compute the exact position the base
    // class moves this handle to, without reading back the handle geometry (which lags a frame).
    m_grabOffset = (orientation() == Qt::Horizontal) ? int(event->position().x())
                                                     : int(event->position().y());
}

void MiniSplitterHandle::mouseMoveEvent(QMouseEvent *event)
{
    QSplitterHandle::mouseMoveEvent(event); // move this handle normally

    // Ctrl (Cmd on macOS -> Qt::ControlModifier) couples the sibling: move it to the same on-screen
    // position this handle is being dragged to. Compute that target from the event the same way the
    // base class does (mouse minus grab offset) rather than reading this handle's geometry -- the
    // geometry updates a frame late, which left the two dividers slightly out of line.
    if ((event->modifiers() & Qt::ControlModifier) && m_sibling)
    {
        const QPointF g = event->globalPosition();
        const int globalAxisPos =
            ((orientation() == Qt::Horizontal) ? int(g.x()) : int(g.y())) - m_grabOffset;
        m_sibling->moveToGlobal(globalAxisPos);
    }
}

void MiniSplitterHandle::moveToGlobal(int globalAxisPos)
{
    if (!couplingAllowed())
        return;

    QSplitter *s = splitter();
    const QPoint global = (orientation() == Qt::Horizontal) ? QPoint(globalAxisPos, 0)
                                                            : QPoint(0, globalAxisPos);
    const QPoint local = s->mapFromGlobal(global);
    const int pos = (orientation() == Qt::Horizontal) ? local.x() : local.y();
    moveSplitter(closestLegalPosition(pos));
}

bool MiniSplitterHandle::couplingAllowed() const
{
    if (!isVisible())
        return false;

    QSplitter *s = splitter();
    if (!s)
        return false;

    // Handle i sits between widget i-1 and widget i; find our own index.
    int idx = -1;
    for (int i = 1; i < s->count(); ++i) {
        if (s->handle(i) == static_cast<const QSplitterHandle *>(this)) {
            idx = i;
            break;
        }
    }
    if (idx < 0)
        return false;

    const QWidget *a = s->widget(idx - 1);
    const QWidget *b = s->widget(idx);
    if (!a || !b || !a->isVisible() || !b->isVisible())
        return false;

    // Don't move the divider when either side is collapsed to nothing.
    const QList<int> sizes = s->sizes();
    return (sizes.value(idx - 1) > 0) && (sizes.value(idx) > 0);
}

void Core::coupleSplitterDividers(QSplitter *first, QSplitter *second)
{
    if (!first || !second)
        return;

    // Wire each splitter's first divider as the other's sibling (both directions). dynamic_cast so
    // it is a safe no-op on any splitter whose handles are not MiniSplitterHandles.
    auto *firstHandle = dynamic_cast<MiniSplitterHandle *>(first->handle(1));
    auto *secondHandle = dynamic_cast<MiniSplitterHandle *>(second->handle(1));
    if (firstHandle && secondHandle) {
        firstHandle->setSibling(secondHandle);
        secondHandle->setSibling(firstHandle);
    }
}
// OPENMV-DIFF //

/*!
    \class Core::MiniSplitter
    \inheaderfile coreplugin/minisplitter.h
    \inmodule QtCreator

    \brief The MiniSplitter class is a simple helper-class to obtain
    \macos style 1-pixel wide splitters.
*/

/*!
    \enum Core::MiniSplitter::SplitterStyle
    This enum value holds the splitter style.

    \value Dark  Dark style.
    \value Light Light style.
*/

QSplitterHandle *MiniSplitter::createHandle()
{
    return new MiniSplitterHandle(orientation(), this, m_style == Light);
}

MiniSplitter::MiniSplitter(QWidget *parent, SplitterStyle style)
    : QSplitter(parent),
      m_style(style)
{
    // OPENMV-DIFF //
    // setHandleWidth(1);
    // OPENMV-DIFF //
    // 5px handle, drawn as a 1px line via the handle's contents-margins/mask trick: 5x easier
    // to hit, and gives the hover halo pixels to glow in.
    setHandleWidth(5);
    // OPENMV-DIFF //
    setChildrenCollapsible(false);
    setProperty(Utils::StyleHelper::C_MINI_SPLITTER, true);
}

MiniSplitter::MiniSplitter(Qt::Orientation orientation, QWidget *parent, SplitterStyle style)
    : QSplitter(orientation, parent),
      m_style(style)
{
    // OPENMV-DIFF //
    // setHandleWidth(1);
    // OPENMV-DIFF //
    setHandleWidth(5);  // see above
    // OPENMV-DIFF //
    setChildrenCollapsible(false);
    setProperty(Utils::StyleHelper::C_MINI_SPLITTER, true);
}

/*!
    \class Core::NonResizingSplitter
    \inheaderfile coreplugin/minisplitter.h
    \inmodule QtCreator

    \brief The NonResizingSplitter class is a MiniSplitter that keeps its
    first widget's size fixed when it is resized.
*/

/*!
    Constructs a non-resizing splitter with \a parent and \a style.

    The default style is MiniSplitter::Light.
*/
NonResizingSplitter::NonResizingSplitter(QWidget *parent, SplitterStyle style)
    : MiniSplitter(parent, style)
{
}

/*!
    \internal
*/
void NonResizingSplitter::resizeEvent(QResizeEvent *ev)
{
    // bypass QSplitter magic
    int leftSplitWidth = qMin(sizes().at(0), ev->size().width());
    int rightSplitWidth = qMax(0, ev->size().width() - leftSplitWidth);
    setSizes(QList<int>() << leftSplitWidth << rightSplitWidth);
    QWidget::resizeEvent(ev);
}
