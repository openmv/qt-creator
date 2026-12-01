#include "plugin.h"

#include "constants.h"
#include "tabbar.h"

#include <coreplugin/editormanager/editormanager.h>
#include <coreplugin/icore.h>
#include <utils/stylehelper.h>
#include <utils/theme/theme.h>

#include <QBoxLayout>
#include <QFile>
#include <QMainWindow>

// OPENMV-DIFF //
#include <extensionsystem/pluginmanager.h>
#include <coreplugin/editortoolbar.h>
#include <texteditor/fontsettings.h>
#include <texteditor/texteditorconstants.h>
#include <texteditor/texteditorsettings.h>

#include <QApplication>
// OPENMV-DIFF //

using namespace TabbedEditor::Internal;

TabbedEditorPlugin::TabbedEditorPlugin() :
    m_tabBar(nullptr),
    m_styleUpdatedToBaseColor(false)
{
}

Utils::Result<> TabbedEditorPlugin::initialize(const QStringList &arguments)
{
    Q_UNUSED(arguments)

    // OPENMV-DIFF //
    // connect(Core::ICore::instance(), SIGNAL(themeChanged()), this, SLOT(updateStyleToBaseColor()));
    // connect(Core::EditorManager::instance(), SIGNAL(editorOpened(Core::IEditor*)), SLOT(showTabBar()));
    // OPENMV-DIFF //
#ifdef Q_OS_MAC
    connect(Core::EditorManager::instance(), SIGNAL(editorOpened(Core::IEditor*)), SLOT(showTabBar()));
#else
    connect(Core::ICore::instance(), &Core::ICore::coreOpened, this, &TabbedEditorPlugin::updateStyleToBaseColor);
#endif
    // OPENMV-DIFF //

    // The tab bar belongs to the editor area (beside the frame buffer), not
    // across the whole window above every mode. It goes just below the editor
    // view's toolbar so that toolbar lines up with the frame buffer's title bar.
    // The Edit mode's widget exists once the core has opened; fall back to the
    // top of the editor area, then to wrapping the central widget.
    m_tabBar = new TabBar();
    connect(Core::ICore::instance(), &Core::ICore::coreOpened, this, [this] {
        QMainWindow *mainWindow = qobject_cast<QMainWindow *>(Core::ICore::mainWindow());
        QWidget *editorArea = mainWindow->findChild<QWidget *>(QLatin1String("EditModeEditorArea"));
        QVBoxLayout *editorLayout = editorArea ? qobject_cast<QVBoxLayout *>(editorArea->layout()) : nullptr;

        // The main editor view's toolbar; its parent is the (internal) EditorView.
        for (QWidget *widget : QApplication::allWidgets()) {
            Core::EditorToolBar *editorToolBar = qobject_cast<Core::EditorToolBar *>(widget);
            QWidget *editorView = editorToolBar ? editorToolBar->parentWidget() : nullptr;
            if (!editorView || qstrcmp(editorView->metaObject()->className(), "Core::Internal::EditorView"))
                continue;
            QVBoxLayout *viewLayout = qobject_cast<QVBoxLayout *>(editorView->layout());
            if (viewLayout && viewLayout->indexOf(editorToolBar) >= 0) {
                viewLayout->insertWidget(viewLayout->indexOf(editorToolBar) + 1, m_tabBar);
                return;
            }
        }

        if (editorLayout) {
            editorLayout->insertWidget(0, m_tabBar);
            return;
        }

        mainWindow->layout()->setSpacing(0);

        QWidget *wrapper = new QWidget(mainWindow);
        wrapper->setMinimumHeight(0);

        QVBoxLayout *layout = new QVBoxLayout();
        layout->setSpacing(0);
        layout->setContentsMargins(0, 0, 0, 0);

        layout->addWidget(m_tabBar);
        layout->addWidget(mainWindow->centralWidget());

        wrapper->setLayout(layout);

        mainWindow->setCentralWidget(wrapper);
    });

    return Utils::ResultOk;
}

QString TabbedEditorPlugin::getStylesheetPatternFromFile(const QString &filepath)
{
    QFile stylesheetFile(filepath);
    if (!stylesheetFile.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(stylesheetFile.readAll());
}

// OPENMV-DIFF //
// The stylesheet is applyStyleSheet(), so it can be re-applied when the text
// editor's color scheme changes (the selected tab takes its background); the
// rest runs once at startup.
void TabbedEditorPlugin::updateStyleToBaseColor()
{
    applyStyleSheet();
    connect(TextEditor::TextEditorSettings::instance(), &TextEditor::TextEditorSettings::fontSettingsChanged,
            this, &TabbedEditorPlugin::applyStyleSheet, Qt::UniqueConnection);

    connect(Core::ICore::instance(), &Core::ICore::saveSettingsRequested, this, [this] {
        Utils::QtcSettings *settings = Core::ICore::settings();
        settings->beginGroup("TabbedEditor");
        QStringList positions;
        for (Core::IEditor *editor : m_tabBar->editors()) {
            if (!editor->document()->isTemporary())
            {
                positions << editor->document()->filePath().toFSPathString();
            }
        }
        settings->setValue("TabPositions", positions);
        settings->endGroup();
    });

    Utils::QtcSettings *settings = Core::ICore::settings();
    settings->beginGroup("TabbedEditor");
    QStringList positions = settings->value("TabPositions").toStringList();

    for (int i = 0; i < positions.size(); i++) {
        int from = -1;
        for (int j = 0; j < m_tabBar->editors().size(); j++) {
            Core::IEditor *editor = m_tabBar->editors().at(j);
            if (!editor->document()->isTemporary() && editor->document()->filePath().toFSPathString() == positions[i]) {
                from = j;
                break;
            }
        }
        if (from != -1) {
            m_tabBar->moveTab(from, i);
        }
    }

    settings->endGroup();
}
// OPENMV-DIFF //

// OPENMV-DIFF //
// void TabbedEditorPlugin::updateStyleToBaseColor()
// OPENMV-DIFF //
void TabbedEditorPlugin::applyStyleSheet()
// OPENMV-DIFF //
{
    Utils::Theme *theme = Utils::creatorTheme();

    QString baseColorQss;
    QString borderColorQss;
    QString highlightColorQss;
    QString selectedTabBorderColorQss;
    QString shadowColorQss;

    // OPENMV-DIFF //
    // if(theme->preferredStyles().isEmpty()) {
    // OPENMV-DIFF //
    if(0) { // if(theme->preferredStyles().isEmpty()) {
    // OPENMV-DIFF //
        baseColorQss = getQssStringFromColor(Utils::StyleHelper::baseColor().lighter(130));
        borderColorQss = getQssStringFromColor(Utils::StyleHelper::borderColor());
        highlightColorQss = getQssStringFromColor(Utils::StyleHelper::baseColor());
        selectedTabBorderColorQss
                = getQssStringFromColor(Utils::StyleHelper::highlightColor().lighter());
        shadowColorQss = getQssStringFromColor(Utils::StyleHelper::shadowColor());
    } else { // Flat widget style
        // OPENMV-DIFF //
        // baseColorQss
        //         = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorHover));
        // borderColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorHover));
        // OPENMV-DIFF //
        // OPENMV-DIFF //
        // baseColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorDark));
        // OPENMV-DIFF //
        // The selected tab is the editor's own background so it opens into the
        // code; the tab row and the other tabs are the toolbar's color.
        const QColor editorBackground = TextEditor::TextEditorSettings::fontSettings()
            .toTextCharFormat(TextEditor::C_TEXT).background().color();
        baseColorQss = getQssStringFromColor(editorBackground.isValid()
            ? editorBackground : theme->color(Utils::Theme::BackgroundColorNormal));
        // OPENMV-DIFF //
        borderColorQss = getQssStringFromColor(theme->color(Utils::Theme::SplitterColor));
        // OPENMV-DIFF //
        // OPENMV-DIFF //
        // highlightColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorDark));
        // selectedTabBorderColorQss
        //         = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorDark));
        // OPENMV-DIFF //
        // OPENMV-DIFF //
        // highlightColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorNormal));
        // OPENMV-DIFF //
        highlightColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorDark));
        // OPENMV-DIFF //
        selectedTabBorderColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorHover));
        // OPENMV-DIFF //
        // OPENMV-DIFF //
        // shadowColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorNormal));
        // OPENMV-DIFF //
        shadowColorQss = getQssStringFromColor(theme->color(Utils::Theme::BackgroundColorDark));
        // OPENMV-DIFF //
    }

    QString stylesheetPattern = getStylesheetPatternFromFile(QStringLiteral(":/styles/default.qss"));

    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%FRAME_BACKGROUND_COLOR%"), highlightColorQss);
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_SELECTED_BORDER_COLOR%"), selectedTabBorderColorQss);
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_SELECTED_BACKGROUND_COLOR%"), baseColorQss);
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_SELECTED_BOTTOM_BORDER_COLOR%"), baseColorQss);

    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_BACKGROUND_COLOR_FROM%"), shadowColorQss);
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_BACKGROUND_COLOR_TO%"), shadowColorQss);
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_BORDER_COLOR%"), borderColorQss);
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_BOTTOM_BORDER_COLOR%"), borderColorQss);
    // OPENMV-DIFF //
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_HOVER_BACKGROUND_COLOR%"),
                                                  getQssStringFromColor(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorHover)));
    stylesheetPattern = stylesheetPattern.replace(QLatin1String("%TAB_TEXT_COLOR%"),
                                                  getQssStringFromColor(Utils::creatorTheme()->color(Utils::Theme::TextColorNormal)));
    if (!Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface)) {
        stylesheetPattern = stylesheetPattern.replace(QStringLiteral("close_button_light_grey.png"), QStringLiteral("close_button_dark.png"));
    }
    // OPENMV-DIFF //

    m_tabBar->setStyleSheet(stylesheetPattern);
    // OPENMV-DIFF //
    // Other tab bars that want the same look (the AI chat tabs) pick it up by
    // object name, and later ones read it from the application.
    qApp->setProperty("openmv.tabBarStyleSheet", stylesheetPattern);
    const QList<QWidget *> styled = Core::ICore::mainWindow()->findChildren<QWidget *>(QLatin1String("OpenMVStyledTabBar"));
    for (QWidget *w : styled) {
        // w->setStyleSheet(stylesheetPattern);
        // A tab bar over something other than the editor (the shell) names the background its
        // selected tab should open into.
        const QColor selected = w->property("openmv.selectedTabBackground").value<QColor>();
        w->setStyleSheet(selected.isValid()
            ? stylesheetPattern + QStringLiteral("\nQTabBar::tab:selected { background-color: %1; }")
                                      .arg(selected.name())
            : stylesheetPattern);
    }
    // OPENMV-DIFF //
}

void TabbedEditorPlugin::showTabBar()
{
    updateStyleToBaseColor();

    if (m_styleUpdatedToBaseColor) {
        disconnect(Core::EditorManager::instance(), SIGNAL(editorOpened(Core::IEditor*)),
                   this, SLOT(showTabBar()));
        return;
    }

    m_styleUpdatedToBaseColor = true;
}

QString TabbedEditorPlugin::getQssStringFromColor(const QColor &color)
{
    return QString::fromLatin1("rgba(%1, %2, %3, %4)").arg(
                QString::number(color.red()),
                QString::number(color.green()),
                QString::number(color.blue()),
                QString::number(color.alpha()));
}
