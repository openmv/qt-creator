// Copyright (C) 2026 OpenMV, LLC.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "openmvicons.h"

#include <utils/theme/theme.h>

#include <QIconEngine>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>

#include <cmath>
#include <functional>

using namespace Utils;

namespace OpenMV::Internal::Icons {

namespace {

// The artwork is drawn on a 24 unit grid that fills 30 of the button's 34 px (the buttons show
// these larger than the other mode bar icons); badges and glows may use the grid's margin.
constexpr qreal kBox = 34;
constexpr qreal kArt = 30;
constexpr qreal kStroke = 1.35;

using Artwork = std::function<void(QPainter &, bool disabled)>;

class ArtworkEngine final : public QIconEngine
{
public:
    explicit ArtworkEngine(Artwork artwork) : m_artwork(std::move(artwork)) {}

    QIconEngine *clone() const final { return new ArtworkEngine(m_artwork); }
    QString key() const final { return QStringLiteral("OpenMVArtwork"); }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) final
    {
        painter->drawPixmap(rect, scaledPixmap(rect.size(), mode, state,
                                               painter->device()->devicePixelRatioF()));
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) final
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    // Drawn into a transparent image of its own, so badges can knock out the artwork beneath.
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State, qreal scale) final
    {
        QImage image(size * scale, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal unit = std::min(image.width(), image.height()) / kBox;
        p.translate(image.width() / 2.0, image.height() / 2.0);
        p.scale(unit * kArt / 24, unit * kArt / 24);
        p.translate(-12, -12);
        m_artwork(p, mode == QIcon::Disabled);
        p.end();
        QPixmap pixmap = QPixmap::fromImage(image);
        pixmap.setDevicePixelRatio(scale);
        return pixmap;
    }

private:
    Artwork m_artwork;
};

QIcon makeIcon(Artwork artwork)
{
    return QIcon(new ArtworkEngine(std::move(artwork)));
}

QColor iconColor(Theme::Color role, bool disabled)
{
    return creatorColor(disabled ? Theme::IconsDisabledColor : role);
}

QColor withAlpha(QColor color, qreal alpha)
{
    color.setAlphaF(color.alphaF() * alpha);
    return color;
}

QPen outline(const QColor &color, qreal width = kStroke)
{
    return QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
}

// One connector half, along the x axis: a body with grip ridges, the cable leaving through a
// strain relief on the outer side, and prongs (or socket holes) on the inner side.
void drawConnectorHalf(QPainter &p, qreal inner, qreal outer, qreal cableEnd, bool prongs,
                       bool holes)
{
    const qreal dir = outer > inner ? 1 : -1;
    const QRectF body(std::min(inner, outer), -4, std::abs(outer - inner), 8);
    p.drawRoundedRect(body, 1.6, 1.6);
    for (const qreal at : {0.45, 0.65})
        p.drawLine(QPointF(inner + dir * at * body.width(), -1.9),
                   QPointF(inner + dir * at * body.width(), 1.9));
    const QRectF relief(dir > 0 ? outer : outer - 1.8, -2.1, 1.8, 4.2);
    p.drawRoundedRect(relief, 0.7, 0.7);
    p.drawLine(QPointF(outer + dir * 1.8, 0), QPointF(cableEnd, 0));
    if (prongs) {
        p.drawLine(QPointF(inner, -1.7), QPointF(inner - dir * 3, -1.7));
        p.drawLine(QPointF(inner, 1.7), QPointF(inner - dir * 3, 1.7));
    }
    if (holes) {
        p.drawLine(QPointF(inner + dir * 1.2, -1.7), QPointF(inner + dir * 1.9, -1.7));
        p.drawLine(QPointF(inner + dir * 1.2, 1.7), QPointF(inner + dir * 1.9, 1.7));
    }
}

// Two connectors on the top-left to bottom-right diagonal: plugged together, or pulled apart
// with sparks in the gap.
void drawPlug(QPainter &p, const QColor &color, bool joined)
{
    p.save();
    p.translate(12, 12);
    p.rotate(45);
    p.setPen(outline(color));
    p.setBrush(withAlpha(color, 0.12));
    if (joined) {
        drawConnectorHalf(p, -0.6, -7, -13, false, false);
        drawConnectorHalf(p, 0.6, 7, 13, false, false);
    } else {
        drawConnectorHalf(p, -3.6, -9.8, -13.5, true, false);
        drawConnectorHalf(p, 2.6, 8.8, 13.5, false, true);
        p.setPen(outline(color, kStroke * 0.85));
        p.drawLine(QPointF(-0.5, -5.6), QPointF(-0.1, -7.6));
        p.drawLine(QPointF(-0.5, 5.6), QPointF(-0.9, 7.6));
        p.drawLine(QPointF(1.0, -5.4), QPointF(2.2, -6.9));
        p.drawLine(QPointF(-2.0, 5.4), QPointF(-3.2, 6.9));
    }
    p.restore();
}

// A badge is cut out of the artwork beneath it before it is drawn, so the two never touch.
void drawBadge(QPainter &p, const QPainterPath &strokes, const QPainterPath &fills,
               const QColor &color)
{
    p.save();
    p.setCompositionMode(QPainter::CompositionMode_Clear);
    p.setPen(outline(Qt::black, 1.3 + 2.6));
    p.setBrush(Qt::black);
    p.drawPath(strokes);
    p.drawPath(fills);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setPen(outline(color, 1.3));
    p.setBrush(Qt::NoBrush);
    p.drawPath(strokes);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPath(fills);
    p.restore();
}

// The USB trident, in the top right corner.
void drawUsbBadge(QPainter &p, const QColor &color)
{
    p.save();
    p.translate(20.8, 4.2);
    p.scale(1.15, 1.15);
    QPainterPath strokes;
    strokes.moveTo(0, 4.4);
    strokes.lineTo(0, -2.8);
    strokes.moveTo(0, 2.2);
    strokes.lineTo(-2.4, 0.4);
    strokes.lineTo(-2.4, -0.6);
    strokes.moveTo(0, 1.2);
    strokes.lineTo(2.4, -0.4);
    strokes.lineTo(2.4, -1.2);
    QPainterPath fills;
    fills.addPolygon(QPolygonF{QPointF(0, -4.8), QPointF(-1.5, -2.6), QPointF(1.5, -2.6)});
    fills.closeSubpath();
    fills.addEllipse(QPointF(0, 4.7), 1.2, 1.2);
    fills.addEllipse(QPointF(-2.4, -1.2), 0.95, 0.95);
    fills.addRect(QRectF(1.6, -2.7, 1.6, 1.6));
    drawBadge(p, strokes, fills, color);
    p.restore();
}

// Network (Wi-Fi style arcs), in the bottom left corner.
void drawNetworkBadge(QPainter &p, const QColor &color)
{
    const QPointF origin(3.6, 23.6);
    QPainterPath strokes;
    for (const qreal radius : {3.2, 6.2}) {
        const QRectF box(origin.x() - radius, origin.y() - radius, 2 * radius, 2 * radius);
        strokes.arcMoveTo(box, 45);
        strokes.arcTo(box, 45, 90);
    }
    QPainterPath fills;
    fills.addEllipse(origin, 1.3, 1.3);
    drawBadge(p, strokes, fills, color);
}

// One heartbeat: the glow brightens and dims smoothly, at 0.5 Hz.
constexpr int kHeartbeatPeriodMs = 2000;

// Heartbeat glow, 0.1..1, for a phase of 0..1 through the period.
qreal heartbeat(qreal phase)
{
    return 0.1 + 0.9 * (0.5 - 0.5 * std::cos(2 * M_PI * phase));
}

QIcon stopIcon(qreal glow)
{
    return makeIcon([glow](QPainter &p, bool disabled) {
        const QColor red = iconColor(Theme::IconsStopToolBarColor, disabled);
        const QRectF square(4.5, 4.5, 15, 15);
        if (!disabled && glow > 0) {
            QRadialGradient halo(QPointF(12, 12), 13.6);
            halo.setColorAt(0.45, withAlpha(red, 0.6 * glow));
            halo.setColorAt(0.75, withAlpha(red, 0.22 * glow));
            halo.setColorAt(1, withAlpha(red, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(halo);
            p.drawEllipse(QPointF(12, 12), 13.6, 13.6);
        }
        const qreal fill = disabled ? 0.12 : 0.16 + 0.4 * glow;
        p.setPen(outline(disabled ? red : red.lighter(100 + int(45 * glow))));
        p.setBrush(withAlpha(red, fill));
        p.drawRoundedRect(square, 3, 3);
    });
}

} // namespace

QIcon connect(bool usb, bool network)
{
    return makeIcon([usb, network](QPainter &p, bool disabled) {
        drawPlug(p, iconColor(Theme::IconsBaseColor, disabled), true);
        const QColor badge = iconColor(Theme::Token_Accent_Default, disabled);
        if (usb)
            drawUsbBadge(p, badge);
        if (network)
            drawNetworkBadge(p, badge);
    });
}

QIcon disconnect()
{
    return makeIcon([](QPainter &p, bool disabled) {
        drawPlug(p, iconColor(Theme::IconsBaseColor, disabled), false);
    });
}

QIcon run()
{
    return makeIcon([](QPainter &p, bool disabled) {
        const QColor green = iconColor(Theme::IconsRunToolBarColor, disabled);
        QPainterPath triangle;
        triangle.moveTo(6.5, 3.5);
        triangle.lineTo(20.5, 12);
        triangle.lineTo(6.5, 20.5);
        triangle.closeSubpath();
        p.setPen(outline(green, kStroke * 1.1));
        p.setBrush(withAlpha(green, 0.16));
        p.drawPath(triangle);
    });
}

QIcon stop()
{
    return stopIcon(0);
}

QList<QIcon> stopHeartbeat()
{
    QList<QIcon> frames;
    for (int ms = 0; ms < kHeartbeatPeriodMs; ms += kFramePeriodMs)
        frames.append(stopIcon(heartbeat(qreal(ms) / kHeartbeatPeriodMs)));
    return frames;
}

} // namespace OpenMV::Internal::Icons
