// Copyright (C) 2016 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "fancytabwidget.h"

#include "coreconstants.h"
#include "fancyactionbar.h"

#include <utils/hostosinfo.h>
#include <utils/layoutbuilder.h>
#include <utils/qtcassert.h>
#include <utils/styledbar.h>
#include <utils/stylehelper.h>
#include <utils/theme/theme.h>

#include <QApplication>
#include <QDebug>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QStackedLayout>
#include <QStatusBar>
#include <QStyleFactory>
#include <QStyleOption>
// OPENMV-DIFF //
#include <QToolBar>
// OPENMV-DIFF //
#include <QToolTip>
#include <QVBoxLayout>

using namespace Core;
using namespace Internal;
using namespace Utils;

static const int kMenuButtonWidth = 16;

void FancyTab::fadeIn()
{
    m_animator.stop();
    m_animator.setDuration(80);
    m_animator.setEndValue(1);
    m_animator.start();
}

void FancyTab::fadeOut()
{
    m_animator.stop();
    m_animator.setDuration(160);
    m_animator.setEndValue(0);
    m_animator.start();
}

void FancyTab::setFader(qreal value)
{
    m_fader = value;
    m_tabbar->update();
}

FancyTabBar::FancyTabBar(QWidget *parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true); // Needed for hover events
}

QSize FancyTabBar::tabSizeHint(bool minimum) const
{
    if (m_iconsOnly) {
        return {Core::Constants::MODEBAR_ICONSONLY_BUTTON_SIZE,
                    Core::Constants::MODEBAR_ICONSONLY_BUTTON_SIZE / (minimum ? 3 : 1)};
    }

    const QFont boldFont = StyleHelper::uiFont(StyleHelper::UiElementCaptionStrong);
    const QFontMetrics fm(boldFont);
    const int spacing = 8;
    const int width = 60 + spacing + 2;
    int maxLabelwidth = 0;
    for (auto tab : std::as_const(m_tabs)) {
        const int width = fm.horizontalAdvance(tab->text);
        if (width > maxLabelwidth)
            maxLabelwidth = width;
    }
    const int iconHeight = minimum ? 0 : 32;
    return {qMax(width, maxLabelwidth + 4), iconHeight + spacing + fm.height()};
}

void FancyTabBar::paintEvent(QPaintEvent *event)
{
    QPainter p(this);
    if (creatorTheme()->flag(Theme::FlatToolBars)) {
        // draw background of upper part of left tab widget
        // (Welcome, ... Help)
        p.fillRect(event->rect(), StyleHelper::baseColor());
    }

    int visibleIndex = 0;
    int visibleCurrentIndex = -1;
    for (int i = 0; i < count(); ++i) {
        if (!m_tabs.at(i)->visible)
            continue;
        if (i != currentIndex())
            paintTab(&p, i, visibleIndex, QIcon::Off);
        else
            visibleCurrentIndex = visibleIndex;
        ++visibleIndex;
    }

    // paint active tab last, since it overlaps the neighbors
    if (currentIndex() != -1)
        paintTab(&p, currentIndex(), visibleCurrentIndex, QIcon::On);

    if (m_isDragging && m_dragToIndex >= 0) {
        QRect accentRect = tabRect(this->visibleIndex(m_dragToIndex));
        accentRect.setHeight(StyleHelper::HighlightThickness);
        accentRect.moveTop(accentRect.y() - StyleHelper::HighlightThickness / 2);
        p.fillRect(accentRect, creatorColor(Theme::FancyToolButtonHighlightColor));
    }
}

// Handle hover events for mouse fade ins
void FancyTabBar::mouseMoveEvent(QMouseEvent *event)
{
    if (m_draggedIndex >= 0) {
        const int prevDragToIndex = m_dragToIndex;
        if (!m_isDragging) {
            m_isDragging = (m_dragStartPos - event->pos()).manhattanLength()
                           > QApplication::startDragDistance();
        }
        if (m_isDragging)
            m_dragToIndex = tabAt(event->pos()).dragToIndex;
        if (prevDragToIndex != m_dragToIndex)
            update();
        return;
    }
    const int newHover = tabAt(event->pos()).index;
    if (newHover == m_hoverIndex)
        return;

    if (validIndex(m_hoverIndex))
        m_tabs[m_hoverIndex]->fadeOut();

    m_hoverIndex = newHover;

    if (validIndex(m_hoverIndex)) {
        m_tabs[m_hoverIndex]->fadeIn();
    }
}

bool FancyTabBar::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        if (validIndex(m_hoverIndex)) {
            const QString tt = tabToolTip(m_hoverIndex);
            if (!tt.isEmpty()) {
                QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(), tt, this);
                return true;
            }
        }
    }
    return QWidget::event(event);
}

// Resets hover animation on mouse enter
void FancyTabBar::enterEvent(QEnterEvent *event)
{
    Q_UNUSED(event)
    m_hoverIndex = -1;
}

// Resets hover animation on mouse enter
void FancyTabBar::leaveEvent(QEvent *event)
{
    Q_UNUSED(event)
    resetDragging();
    m_hoverIndex = -1;
    for (auto tab : std::as_const(m_tabs))
        tab->fadeOut();
}

QSize FancyTabBar::sizeHint() const
{
    const QSize sh = tabSizeHint();
    return {sh.width(), sh.height() * int(m_tabs.count())};
}

QSize FancyTabBar::minimumSizeHint() const
{
    const QSize sh = tabSizeHint(true);
    return {sh.width(), sh.height() * int(m_tabs.count())};
}

QRect FancyTabBar::tabRect(int visibleIndex) const
{
    QSize sh = tabSizeHint();

    if (sh.height() * m_tabs.count() > height())
        sh.setHeight(height() / m_tabs.count());

    return {0, visibleIndex * sh.height(), sh.width(), sh.height()};
}

int FancyTabBar::visibleIndex(int index) const
{
    int vIndex = 0;
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (i == index)
            return vIndex;
        if (m_tabs.at(i)->visible)
            ++vIndex;
    }
    return vIndex;
}

void FancyTabBar::resetDragging()
{
    m_draggedIndex = -1;
    m_dragToIndex = -1;
    m_dragStartPos = QPoint();
    m_isDragging = false;
    update();
}

FancyTabBar::TabAtInfo FancyTabBar::tabAt(const QPoint &position) const
{
    int visibleIndex = 0;
    for (int index = 0; index < m_tabs.count(); ++index) {
        if (!m_tabs.at(index)->visible)
            continue;
        const QRect rect = tabRect(visibleIndex);
        if (rect.contains(position)) {
            const bool openMenu = m_tabs.at(index)->hasMenu
                                  && (!m_iconsOnly
                                      && rect.right() - position.x() <= kMenuButtonWidth);
            const int dragToIndex = position.y() <= rect.center().y() ? index : index + 1;
            return {index, dragToIndex, openMenu};
        }
        ++visibleIndex;
    }
    return {-1, -1, false};
}

void FancyTabBar::mousePressEvent(QMouseEvent *event)
{
    const TabAtInfo info = tabAt(event->pos());
    m_draggedIndex = info.index;
    m_dragStartPos = event->pos();
}

void FancyTabBar::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_isDragging && m_dragToIndex >= 0) {
        const int dragToIndexAfterRemoval = m_draggedIndex < m_dragToIndex ? m_dragToIndex - 1
                                                                           : m_dragToIndex;
        if (m_draggedIndex != dragToIndexAfterRemoval)
            emit tabDragged(m_draggedIndex, dragToIndexAfterRemoval);
        resetDragging();
        return;
    }
    resetDragging();
    event->accept();
    const TabAtInfo info = tabAt(event->pos());
    if (info.index >= 0) {
        if (isTabEnabled(info.index) && event->button() == Qt::LeftButton) {
            if (info.openMenu) {
                // menu arrow clicked
                emit menuTriggered(info.index, event);
            } else {
                if (info.index != m_currentIndex) {
                    bool okToSwitch = true;
                    emit currentAboutToChange(info.index, &okToSwitch);
                    if (!okToSwitch)
                        return;
                    m_currentIndex = info.index;
                    update();
                    emit currentChanged(m_currentIndex);
                }
            }
        } else if (event->button() == Qt::RightButton) {
            emit menuTriggered(info.index, event);
        }
        return;
    }
    // not in a mode button
    if (event->button() == Qt::RightButton)
        emit menuTriggered(-1, event);
}

static void paintSelectedTabBackground(QPainter *painter, const QRect &spanRect)
{
    const int verticalOverlap = 2; // Grows up and down for the overlaps
    // OPENMV-DIFF //
    // const int dpr = painter->device()->devicePixelRatio();
    // OPENMV-DIFF //
    // QPaintDevice::devicePixelRatio() returns int, which truncates fractional
    // scale factors (e.g. 1.5 -> 1) and renders blurry on fractionally scaled
    // displays.
    const qreal dpr = painter->device()->devicePixelRatioF();
    // OPENMV-DIFF //
    const QString cacheKey = QLatin1String(Q_FUNC_INFO) + QString::number(spanRect.width())
                             + QLatin1Char('x') + QString::number(spanRect.height())
                             + QLatin1Char('@') + QString::number(dpr);
    QPixmap selection;
    if (!QPixmapCache::find(cacheKey, &selection)) {
        // OPENMV-DIFF //
        // selection = QPixmap(QSize(spanRect.width(), spanRect.height() + 2 * verticalOverlap) * dpr);
        // OPENMV-DIFF //
        selection = QPixmap((QSizeF(spanRect.width(), spanRect.height() + 2 * verticalOverlap) * dpr).toSize());
        // OPENMV-DIFF //
        selection.fill(Qt::transparent);
        selection.setDevicePixelRatio(dpr);
        QPainter p(&selection);
        p.translate(QPoint(0, verticalOverlap));

        const QRect rect(QPoint(), spanRect.size());
        const QRectF borderRect = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);

        //background
        p.save();
        QLinearGradient grad(rect.topLeft(), rect.topRight());
        grad.setColorAt(0, QColor(255, 255, 255, 140));
        grad.setColorAt(1, QColor(255, 255, 255, 210));
        p.fillRect(rect, grad);
        p.restore();

        //shadows
        p.setPen(QColor(0, 0, 0, 110));
        p.drawLine(borderRect.topLeft() + QPointF(1, -1), borderRect.topRight() - QPointF(0, 1));
        p.drawLine(borderRect.bottomLeft(), borderRect.bottomRight());
        p.setPen(QColor(0, 0, 0, 40));
        p.drawLine(borderRect.topLeft(), borderRect.bottomLeft());

        //highlights
        p.setPen(QColor(255, 255, 255, 50));
        p.drawLine(borderRect.topLeft() + QPointF(0, -2), borderRect.topRight() - QPointF(0, 2));
        p.drawLine(borderRect.bottomLeft() + QPointF(0, 1),
                   borderRect.bottomRight() + QPointF(0, 1));
        p.setPen(QColor(255, 255, 255, 40));
        p.drawLine(borderRect.topLeft() + QPointF(0, 0), borderRect.topRight());
        p.drawLine(borderRect.topRight() + QPointF(0, 1), borderRect.bottomRight() - QPointF(0, 1));
        p.drawLine(borderRect.bottomLeft() + QPointF(0, -1),
                   borderRect.bottomRight() - QPointF(0, 1));
        p.end();

        QPixmapCache::insert(cacheKey, selection);
    }
    painter->drawPixmap(spanRect.topLeft() + QPoint(0, -verticalOverlap), selection);
}

static void paintHighlight(QPainter *painter, const QRect &rect)
{
    QRect accentRect = rect;
    accentRect.setWidth(StyleHelper::HighlightThickness);
    painter->fillRect(accentRect, creatorColor(Theme::FancyToolButtonHighlightColor));
}

static void paintIcon(QPainter *painter, const QRect &rect,
                      const QIcon &icon, QIcon::State iconState,
                      bool enabled, bool selected)
{
    painter->save();
    const QIcon::Mode iconMode = enabled ? (selected ? QIcon::Active : QIcon::Normal)
                                         : QIcon::Disabled;
    QRect iconRect(0, 0, Core::Constants::MODEBAR_ICON_SIZE, Core::Constants::MODEBAR_ICON_SIZE);
    iconRect.moveCenter(rect.center());
    iconRect = iconRect.intersected(rect);
    if (!enabled && !creatorTheme()->flag(Theme::FlatToolBars))
        painter->setOpacity(0.7);
    // OPENMV-DIFF //
    if (enabled && !selected && creatorTheme()->flag(Theme::FlatToolBars))
        painter->setOpacity(0.65);
    // OPENMV-DIFF //
    StyleHelper::drawIconWithShadow(icon, iconRect, painter, iconMode, iconState);
    painter->restore();
}

static void paintIconAndText(QPainter *painter, const QRect &rect,
                             const QIcon &icon, QIcon::State iconState, const QString &text,
                             bool enabled, bool selected)
{
    painter->save();
    const QFont boldFont = StyleHelper::uiFont(StyleHelper::UiElementCaptionStrong);
    painter->setFont(boldFont);

    const bool drawIcon = rect.height() > 36;
    if (drawIcon) {
        const int textHeight =
                painter->fontMetrics().boundingRect(rect, Qt::TextWordWrap, text).height();
        const QRect tabIconRect(rect.adjusted(0, 4, 0, -textHeight));
        const QIcon::Mode iconMode = enabled ? (selected ? QIcon::Active : QIcon::Normal)
                                             : QIcon::Disabled;
        QRect iconRect(0, 0, Core::Constants::MODEBAR_ICON_SIZE, Core::Constants::MODEBAR_ICON_SIZE);
        iconRect.moveCenter(tabIconRect.center());
        iconRect = iconRect.intersected(tabIconRect);
        if (!enabled && !creatorTheme()->flag(Theme::FlatToolBars))
            painter->setOpacity(0.7);
        // OPENMV-DIFF //
        // Unselected modes are dimmed, as in VS Code's activity bar.
        if (enabled && !selected && creatorTheme()->flag(Theme::FlatToolBars))
            painter->setOpacity(0.65);
        // OPENMV-DIFF //
        StyleHelper::drawIconWithShadow(icon, iconRect, painter, iconMode, iconState);
    }

    painter->setOpacity(1.0); //FIXME: was 0.7 before?
    if (enabled) {
        painter->setPen(
            selected ? creatorColor(Theme::FancyTabWidgetEnabledSelectedTextColor)
                     : creatorColor(Theme::FancyTabWidgetEnabledUnselectedTextColor));
    } else {
        painter->setPen(
            selected ? creatorColor(Theme::FancyTabWidgetDisabledSelectedTextColor)
                     : creatorColor(Theme::FancyTabWidgetDisabledUnselectedTextColor));
    }

    painter->translate(0, -1);
    QRect tabTextRect(rect);
    tabTextRect.translate(0, drawIcon ? -2 : 1);
    const int textFlags = Qt::AlignCenter | (drawIcon ? Qt::AlignBottom : Qt::AlignVCenter)
                          | Qt::TextWordWrap;
    painter->drawText(tabTextRect, textFlags, text);
    painter->restore();
}

void FancyTabBar::paintTab(QPainter *painter, int tabIndex, int visibleIndex,
                           QIcon::State iconState) const
{
    if (!validIndex(tabIndex)) {
        qWarning("invalid index");
        return;
    }
    painter->save();

    const FancyTab *tab = m_tabs.at(tabIndex);
    const QRect rect = tabRect(visibleIndex);
    const bool selected = (tabIndex == m_currentIndex);
    const bool enabled = isTabEnabled(tabIndex);

    if (selected) {
        if (creatorTheme()->flag(Theme::FlatToolBars)) {
            // background color of a fancy tab that is active
            painter->fillRect(rect, creatorColor(Theme::FancyTabBarSelectedBackgroundColor));
        } else {
            paintSelectedTabBackground(painter, rect);
        }
    }

    const qreal fader = tab->fader();
    const bool shouldFade = !HostOsInfo::isMacHost() || m_isDragging;
    if (shouldFade && fader > 0 && !selected && enabled) {
        painter->save();
        painter->setOpacity(fader);
        if (creatorTheme()->flag(Theme::FlatToolBars))
            painter->fillRect(rect, creatorColor(Theme::FancyToolButtonHoverColor));
        else
            FancyToolButton::hoverOverlay(painter, rect);
        painter->restore();
    }

    if (m_iconsOnly)
        paintIcon(painter, rect, tab->icon, iconState, enabled, selected);
    else
        paintIconAndText(painter, rect, tab->icon, iconState, tab->text, enabled, selected);

    if (selected && creatorTheme()->flag(Theme::FlatToolBars))
        paintHighlight(painter, rect);

    // menu arrow
    if (tab->hasMenu && !m_iconsOnly) {
        QStyleOption opt;
        opt.initFrom(this);
        opt.rect = rect.adjusted(rect.width() - kMenuButtonWidth, 0, -8, 0);
        StyleHelper::drawArrow(QStyle::PE_IndicatorArrowRight, painter, &opt);
    }
    painter->restore();
}

void FancyTabBar::setCurrentIndex(int index)
{
    if ((index == -1 || isTabEnabled(index)) && index != m_currentIndex) {
        bool okToSwitch = true;
        emit currentAboutToChange(index, &okToSwitch);
        if (!okToSwitch)
            return;
        m_currentIndex = index;
        update();
        emit currentChanged(m_currentIndex);
    }
}

void FancyTabBar::setIconsOnly(bool iconsOnly)
{
    m_iconsOnly = iconsOnly;
    updateGeometry();
}

void FancyTabBar::setTabEnabled(int index, bool enable)
{
    Q_ASSERT(index < m_tabs.size());
    Q_ASSERT(index >= 0);

    if (index < m_tabs.size() && index >= 0) {
        m_tabs[index]->enabled = enable;
        if (m_tabs[index]->visible)
            update(tabRect(visibleIndex(index)));
    }
}

bool FancyTabBar::isTabEnabled(int index) const
{
    Q_ASSERT(index < m_tabs.size());
    Q_ASSERT(index >= 0);

    if (index < m_tabs.size() && index >= 0)
        return m_tabs[index]->enabled;

    return false;
}

void FancyTabBar::setTabVisible(int index, bool visible)
{
    QTC_ASSERT(index < m_tabs.size(), return);
    QTC_ASSERT(index >= 0, return);

    m_tabs[index]->visible = visible;
    update();
}

void FancyTabBar::moveTab(int fromIndex, int toIndex)
{
    if (fromIndex == toIndex)
        return;
    FancyTab *tab = m_tabs.at(fromIndex);
    m_tabs.removeAt(fromIndex);
    m_tabs.insert(toIndex, tab);
    update();
    const int previousCurrentIndex = m_currentIndex;
    if (fromIndex == m_currentIndex)
        m_currentIndex = toIndex;
    else if (fromIndex > m_currentIndex && toIndex <= m_currentIndex)
        ++m_currentIndex;
    else if (fromIndex < m_currentIndex && toIndex >= m_currentIndex)
        --m_currentIndex;
    if (previousCurrentIndex != m_currentIndex)
        emit currentChanged(m_currentIndex);
}

class FancyColorButton : public QWidget
{
    Q_OBJECT

public:
    explicit FancyColorButton(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);
    }

    void mousePressEvent(QMouseEvent *ev) override { emit clicked(ev); }

    void paintEvent(QPaintEvent *event) override
    {
        QWidget::paintEvent(event);

        // Some Themes do not want highlights, shadows and borders in the toolbars.
        // But we definitely want a separator between FancyColorButton and FancyTabBar
        if (!creatorTheme()->flag(Theme::DrawToolBarHighlights)
            && !creatorTheme()->flag(Theme::DrawToolBarBorders)) {
            QPainter p(this);
            p.setPen(StyleHelper::toolBarBorderColor());
            // OPENMV-DIFF //
            // const QRectF innerRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
            // p.drawLine(innerRect.bottomLeft(), innerRect.bottomRight());
            // OPENMV-DIFF //
        }
    }

signals:
    void clicked(QMouseEvent *ev);
};

//////
// FancyTabWidget
//////

// OPENMV-DIFF //
#ifndef Q_OS_MAC
static QString scrollBarThumbColor(int alpha)
{
    const QColor c = Utils::creatorTheme()->color(Utils::Theme::TextColorNormal);
    return QString(QStringLiteral("rgba(%1,%2,%3,%4)")).arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}
#endif
// OPENMV-DIFF //

FancyTabWidget::FancyTabWidget(QWidget *parent)
    : QWidget(parent)
{
    m_tabBar = new FancyTabBar(this);
    // OPENMV-DIFF //
    // The mode tabs (Edit, AI, Settings) are the left strip now; viewer mode
    // hides the whole selection widget instead.
    // m_tabBar->hide();
    // OPENMV-DIFF //
    m_tabBar->setObjectName("ModeSelector"); // used for UI introduction

    auto bar = new StyledBar;
    // OPENMV-DIFF //
    bar->setProperty("NoDrawToolBarBorders", true);
    // One pixel shorter than a toolbar (the style's single-row height), so the
    // first mode tab starts on the editor toolbar's bottom line instead of a
    // pixel below it. Not single-row, or the style would fix the height back.
    bar->setSingleRow(false);
    bar->setFixedHeight(qMax(StyleHelper::navigationWidgetHeight(),
                             QFontMetrics(QApplication::font()).height()) - 1);
    // OPENMV-DIFF //
    auto fancyButton = new FancyColorButton;
    // OPENMV-DIFF //
    // connect(fancyButton, &FancyColorButton::clicked, this, [this](QMouseEvent *event) {
    //     if (event->button() == Qt::RightButton)
    //         emit menuTriggered(-1, event);
    //     else
    //         emit topAreaClicked(event);
    // });
    // OPENMV-DIFF //

    m_modesStack = new QStackedLayout;
    m_modesStack->addWidget(new QWidget(this));
    m_statusBar = new QStatusBar;
    m_statusBar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

    QVBoxLayout *vlayout;

    // clang-format off
    using namespace Layouting;
    Row { fancyButton, noMargin }.attachTo(bar);
    Row {
        Widget {
            bindTo(&m_selectionWidget),
            Column {
                bar,
                m_tabBar,
                Widget {
                    bindTo(&m_cornerWidgetContainer),
                    Column { spacing(0), noMargin },
                },
                spacing(0), noMargin,
            },
        },
        // OPENMV-DIFF //
        // Column { bindTo(&vlayout), m_modesStack, m_statusBar, spacing(0) },
        // OPENMV-DIFF //
        Column { bindTo(&vlayout), m_statusBar, spacing(0) },
        // OPENMV-DIFF //
        spacing(1), noMargin,
    }.attachTo(this);
    // clang-format on

    // OPENMV-DIFF //
    {
        m_msplitter = new MiniSplitter;
        m_hsplitter = new MiniSplitter;
        m_vsplitter = new MiniSplitter(Qt::Vertical);

        QWidget *tempWidget = new QWidget;
        tempWidget->setLayout(m_modesStack);
        m_hsplitter->insertWidget(0, tempWidget);

        QWidget *tempWidget2 = new QWidget;
        QVBoxLayout *tempLayout2 = new QVBoxLayout;
        tempLayout2->setContentsMargins(0, 0, 0, 0);
        tempLayout2->setSpacing(0);

        Utils::StyledBar *topBar = new Utils::StyledBar;
        topBar->setSingleRow(true);
        topBar->setProperty("NoDrawToolBarBorders", false);
        QHBoxLayout *topBarLayout = new QHBoxLayout;
        topBarLayout->setContentsMargins(0, 0, 0, 0);
        topBarLayout->setSpacing(0);
        m_topDrawer = new QToolButton;
        m_topDrawer->setArrowType(Qt::DownArrow);
        m_topDrawer->setSizePolicy(QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred, QSizePolicy::Label));
        topBarLayout->addWidget(m_topDrawer);
        topBar->setLayout(topBarLayout);
        tempLayout2->addWidget(topBar);

        tempLayout2->addWidget(m_vsplitter);

        Utils::StyledBar *bottomBar = new Utils::StyledBar;
        bottomBar->setSingleRow(true);
        bottomBar->setProperty("NoDrawToolBarBorders", true);
        QHBoxLayout *bottomBarLayout = new QHBoxLayout;
        bottomBarLayout->setContentsMargins(0, 0, 0, 0);
        bottomBarLayout->setSpacing(0);
        m_bottomDrawer = new QToolButton;
        m_bottomDrawer->setArrowType(Qt::UpArrow);
        m_bottomDrawer->setSizePolicy(QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred, QSizePolicy::Label));
        bottomBarLayout->addWidget(m_bottomDrawer);
        bottomBar->setLayout(bottomBarLayout);
        tempLayout2->addWidget(bottomBar);

        tempWidget2->setLayout(tempLayout2);
        m_hsplitter->insertWidget(1, tempWidget2);

        m_hsplitter->setStretchFactor(0, 1);
        m_hsplitter->setStretchFactor(1, 0);
        m_hsplitter->setCollapsible(0, true);
        m_hsplitter->setCollapsible(1, true);

        QWidget *tempWidget3 = new QWidget;
        QHBoxLayout *tempLayout3 = new QHBoxLayout;
        tempLayout3->setContentsMargins(0, 0, 0, 0);
        tempLayout3->setSpacing(0);

        Utils::StyledBar *leftBar = new Utils::StyledBar;
        leftBar->setSingleRow(false);
        leftBar->setProperty("NoDrawToolBarBorders", true);
        QVBoxLayout *leftBarLayout = new QVBoxLayout;
        leftBarLayout->setContentsMargins(0, 0, 0, 0);
        leftBarLayout->setSpacing(0);
        m_leftDrawer = new QToolButton;
        m_leftDrawer->setArrowType(Qt::RightArrow);
        m_leftDrawer->setMinimumHeight(160);
        leftBarLayout->addSpacing(22);
        leftBarLayout->addWidget(m_leftDrawer);
        leftBarLayout->addSpacing(160);
        leftBar->setLayout(leftBarLayout);
        tempLayout3->addWidget(leftBar);

        tempLayout3->addWidget(m_hsplitter);

        Utils::StyledBar *rightBar = new Utils::StyledBar;
        rightBar->setSingleRow(false);
        rightBar->setProperty("NoDrawToolBarBorders", true);
        QVBoxLayout *rightBarLayout = new QVBoxLayout;
        rightBarLayout->setContentsMargins(0, 0, 0, 0);
        rightBarLayout->setSpacing(0);
        m_rightDrawer = new QToolButton;
        m_rightDrawer->setArrowType(Qt::LeftArrow);
        m_rightDrawer->setMinimumHeight(160);
        rightBarLayout->addSpacing(22);
        rightBarLayout->addWidget(m_rightDrawer);
        rightBarLayout->addSpacing(160);
        rightBar->setLayout(rightBarLayout);
        tempLayout3->addWidget(rightBar);

        tempWidget3->setLayout(tempLayout3);
        m_msplitter->insertWidget(0, tempWidget3);
        m_msplitter->setStretchFactor(0, 1);
        m_msplitter->setCollapsible(0, false);
        vlayout->insertWidget(0, m_msplitter);
    }
    // OPENMV-DIFF //

    m_selectionWidget->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);

    m_cornerWidgetContainer->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    m_cornerWidgetContainer->setAutoFillBackground(false);

    m_infoBarDisplay.setTarget(vlayout, 1);
    m_infoBarDisplay.setEdge(Qt::BottomEdge);

    connect(m_tabBar, &FancyTabBar::currentAboutToChange, this, &FancyTabWidget::currentAboutToShow);
    connect(m_tabBar, &FancyTabBar::currentChanged, this, &FancyTabWidget::showWidget);
    connect(m_tabBar, &FancyTabBar::menuTriggered, this, &FancyTabWidget::menuTriggered);
    connect(m_tabBar, &FancyTabBar::tabDragged, this, &FancyTabWidget::tabDragged);

    // OPENMV-DIFF //
#ifndef Q_OS_MAC
    m_styleSheet = QString(QStringLiteral(
    "QAbstractScrollArea::corner{background-color:%1;}"
    "QScrollBar:vertical{margin-top:17px;margin-right:0px;margin-bottom:17px;margin-left:0px;min-width:14px;background-color:%1;}"
    "QScrollBar::sub-line:vertical{subcontrol-origin:margin;subcontrol-position:top;height:17px;background-color:%1;}"
    "QScrollBar::add-line:vertical{subcontrol-origin:margin;subcontrol-position:bottom;height:17px;background-color:%1;}"
    "QScrollBar::up-arrow:vertical{margin-left:1px;margin-right:1px;border-image:url(:/core/images/scroll-arrowup-%5.png);}"
    "QScrollBar::down-arrow:vertical{margin-left:1px;margin-right:1px;border-image:url(:/core/images/scroll-arrowdown-%5.png);}"
    "QScrollBar::sub-page:vertical{margin-left:1px;margin-right:1px;background-color:%1;}"
    "QScrollBar::add-page:vertical{margin-left:1px;margin-right:1px;background-color:%1;}"
    "QScrollBar::handle:vertical{margin-left:1px;margin-right:1px;min-height:20px;background-color:%2;}"
    "QScrollBar:horizontal{margin-top:0px;margin-right:17px;margin-bottom:0px;margin-left:17px;min-height:14px;background-color:%1;}"
    "QScrollBar::sub-line:horizontal{subcontrol-origin:margin;subcontrol-position:left;width:17px;background-color:%1;}"
    "QScrollBar::add-line:horizontal{subcontrol-origin:margin;subcontrol-position:right;width:17px;background-color:%1;}"
    "QScrollBar::left-arrow:horizontal{margin-top:1px;margin-bottom:1px;border-image:url(:/core/images/scroll-arrowleft-%5.png);}"
    "QScrollBar::right-arrow:horizontal{margin-top:1px;margin-bottom:1px;border-image:url(:/core/images/scroll-arrowright-%5.png);}"
    "QScrollBar::sub-page:horizontal{margin-top:1px;margin-bottom:1px;background-color:%1;}"
    "QScrollBar::add-page:horizontal{margin-top:1px;margin-bottom:1px;background-color:%1;}"
    "QScrollBar::handle:horizontal{margin-top:1px;margin-bottom:1px;min-width:20px;background-color:%2;}"
    "QScrollBar::up-arrow:hover,QScrollBar::right-arrow:hover,QScrollBar::down-arrow:hover,QScrollBar::left-arrow:hover,QScrollBar::handle:hover{background-color:%3;}"
    "QScrollBar::up-arrow:pressed,QScrollBar::right-arrow:pressed,QScrollBar::down-arrow:pressed,QScrollBar::left-arrow:pressed,QScrollBar::handle:pressed{background-color:%4;}"
    )).
    arg(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorDark).name(QColor::HexArgb)).
    // OPENMV-DIFF //
    // arg(Utils::creatorTheme()->color(Utils::Theme::SplitterColor).name(QColor::HexArgb)).
    // arg(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorHover).name(QColor::HexArgb)).
    // arg(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorNormal).name(QColor::HexArgb)).
    // A translucent text-colored thumb, as VS Code has, so it shows on light and dark themes.
    arg(scrollBarThumbColor(64), scrollBarThumbColor(96), scrollBarThumbColor(128)).
    // OPENMV-DIFF //
    arg(Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ? QStringLiteral("dark") : QStringLiteral("light"));
#endif

    m_highDPIStyleSheet = QString(m_styleSheet).replace(QStringLiteral(".png"), QStringLiteral("_2x.png"));

    QPalette pal = palette();
    pal.setColor(QPalette::Base, Utils::creatorTheme()->color(Utils::Theme::BackgroundColorNormal));
    setAutoFillBackground(true);
    setPalette(pal);

    m_devicePixelRatio = 0;
    // OPENMV-DIFF //
}

void FancyTabWidget::setSelectionWidgetVisible(bool visible)
{
    m_selectionWidget->setVisible(visible);
}

bool FancyTabWidget::isSelectionWidgetVisible() const
{
    return m_selectionWidget->isVisible();
}

void FancyTabWidget::insertTab(int index, QWidget *tab, const QIcon &icon, const QString &label, bool hasMenu)
{
    m_modesStack->insertWidget(index + 1, tab);
    m_tabBar->insertTab(index, icon, label, hasMenu);
}

void FancyTabWidget::removeTab(int index)
{
    m_modesStack->removeWidget(m_modesStack->widget(index + 1));
    m_tabBar->removeTab(index);
}

/*!
    Moves a tab from \a fromIndex to \a toIndex, where \a toIndex is the index
    after the tab has been removed.
*/
void FancyTabWidget::moveTab(int fromIndex, int toIndex)
{
    if (fromIndex == toIndex)
        return;
    QWidget *w = m_modesStack->widget(fromIndex + 1);
    m_modesStack->removeWidget(w);
    m_modesStack->insertWidget(toIndex + 1, w);
    m_tabBar->moveTab(fromIndex, toIndex);
    showWidget(m_tabBar->currentIndex());
}

void FancyTabWidget::setBackgroundBrush(const QBrush &brush)
{
    QPalette pal;
    pal.setBrush(QPalette::Mid, brush);
    m_tabBar->setPalette(pal);
    m_cornerWidgetContainer->setPalette(pal);
}

void FancyTabWidget::paintEvent(QPaintEvent *event)
{
    // OPENMV-DIFF //
    // We have to do this because Qt does not update the icons when switching between
    // a non-high dpi screen and a high-dpi screen.
    qreal ratio = devicePixelRatioF();
    if (!qFuzzyCompare(ratio, m_devicePixelRatio))
    {
        m_devicePixelRatio = ratio;
        setStyleSheet(qFuzzyCompare(1.0, ratio) ? m_styleSheet : m_highDPIStyleSheet); // reload icons
    }
    // OPENMV-DIFF //

    Q_UNUSED(event)
    if (m_selectionWidget->isVisible()) {
        QPainter painter(this);

        QRect rect = m_selectionWidget->rect().adjusted(0, 0, 1, 0);
        rect = QStyle::visualRect(layoutDirection(), geometry(), rect);
        const QRectF boderRect = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);

        if (creatorTheme()->flag(Theme::FlatToolBars)) {
            painter.fillRect(rect, StyleHelper::baseColor());
            painter.setPen(StyleHelper::toolBarBorderColor());
            // OPENMV-DIFF //
            // painter.drawLine(boderRect.topRight(), boderRect.bottomRight());
            // When the mode's content starts with a toolbar strip, the edge starts at the strip's
            // bottom border so the strip reads as one header across the window (as in VS Code).
            int stripBottom = 0;
            const int x = QStyle::visualRect(layoutDirection(), this->rect(),
                                             QRect(rect.right() + 1, 0, 1, 1)).x();
            for (QWidget *w = childAt(x, 0); w && w != this; w = w->parentWidget()) {
                if (dynamic_cast<StyledBar *>(w) || qobject_cast<QToolBar *>(w)) {
                    if (w->mapTo(this, QPoint(0, 0)).y() == 0)
                        stripBottom = w->height() - 1;
                    break;
                }
            }
            painter.drawLine(boderRect.topRight() + QPointF(0, stripBottom), boderRect.bottomRight());
            // OPENMV-DIFF //
        } else {
            StyleHelper::verticalGradient(&painter, rect, rect);
            painter.setPen(StyleHelper::borderColor());
            painter.drawLine(boderRect.topRight(), boderRect.bottomRight());

            // OPENMV-DIFF //
            // const QColor light = StyleHelper::sidebarHighlight();
            // painter.setPen(light);
            // painter.drawLine(boderRect.bottomLeft(), boderRect.bottomRight());
            // OPENMV-DIFF //
        }
    }
}

void FancyTabWidget::insertCornerWidget(int pos, QWidget *widget)
{
    auto layout = static_cast<QVBoxLayout *>(m_cornerWidgetContainer->layout());
    layout->insertWidget(pos, widget);
}

int FancyTabWidget::cornerWidgetCount() const
{
    return m_cornerWidgetContainer->layout()->count();
}

void FancyTabWidget::addCornerWidget(QWidget *widget)
{
    m_cornerWidgetContainer->layout()->addWidget(widget);
}

int FancyTabWidget::currentIndex() const
{
    return m_tabBar->currentIndex();
}

QStatusBar *FancyTabWidget::statusBar() const
{
    return m_statusBar;
}

void FancyTabWidget::setInfoBar(InfoBar *infoBar)
{
    m_infoBarDisplay.setInfoBar(infoBar);
}

void FancyTabWidget::setCurrentIndex(int index)
{
    m_tabBar->setCurrentIndex(index);
}

void FancyTabWidget::showWidget(int index)
{
    m_modesStack->setCurrentIndex(index + 1);
    QWidget *w = m_modesStack->currentWidget();
    if (QTC_GUARD(w)) {
        if (QWidget *focusWidget = w->focusWidget())
            w = focusWidget;
        w->setFocus();
    }
    emit currentChanged(index);
}

void FancyTabWidget::setTabToolTip(int index, const QString &toolTip)
{
    m_tabBar->setTabToolTip(index, toolTip);
}

void FancyTabWidget::setTabEnabled(int index, bool enable)
{
    m_tabBar->setTabEnabled(index, enable);
}

bool FancyTabWidget::isTabEnabled(int index) const
{
    return m_tabBar->isTabEnabled(index);
}

void FancyTabWidget::setTabVisible(int index, bool visible)
{
    m_tabBar->setTabVisible(index, visible);
}

void FancyTabWidget::setIconsOnly(bool iconsOnly)
{
    m_tabBar->setIconsOnly(iconsOnly);
}

#include "fancytabwidget.moc"
