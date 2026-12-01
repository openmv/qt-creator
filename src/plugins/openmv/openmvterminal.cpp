/* Copyright (C) 2023-2024 OpenMV, LLC.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 * 3. Any redistribution, use, or modification in source or binary form
 *    is done solely for personal benefit and not for any commercial
 *    purpose or for monetary gain. For commercial licensing options,
 *    please contact openmv@openmv.io
 *
 * THIS SOFTWARE IS PROVIDED BY THE LICENSOR AND COPYRIGHT OWNER "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE LICENSOR OR COPYRIGHT
 * OWNER BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "openmvterminal.h"
#include <coreplugin/icore.h>

#include "openmvpluginio.h"

#include "openmvtr.h"

#include <utils/fileutils.h>
#include <utils/theme/theme.h>

#include <QCoreApplication>

#define TERMINAL_SETTINGS_GROUP "OpenMVTerminal"
#define GEOMETRY "Geometry"
#define HSPLITTER_STATE "HSplitterState"
#define VSPLITTER_STATE "VSplitterState"
#define ZOOM_STATE "ZoomState"
#define FONT_ZOOM_STATE "FontZoomState"
#define LAST_SAVE_IMAGE_PATH "LastSaveImagePath"
#define HISTOGRAM_COLOR_SPACE_STATE "HistogramColorSpace"
#define LAST_SAVE_LOG_PATH "LastSaveLogPath"
#define LAST_RUN_SCRIPT_PATH "LastRunScriptPath"
#define TEXT_WRAP_STATE "TextWrapState"

#include "mcp/omvui.h"

namespace OpenMV {
namespace Internal {

MyPlainTextEdit::MyPlainTextEdit(qreal fontPointSizeF, QWidget *parent) : QPlainTextEdit(parent)
{
    // In viewer mode the Text Editor settings page is hidden, so the serial terminal
    // tab width comes from the Core setting (Environment > Interface) instead.
    if(QCoreApplication::arguments().contains(QStringLiteral("-viewer_mode")))
        m_tabWidth = Core::ICore::serialTerminalTabSize();
    else
        m_tabWidth = TextEditor::TextEditorSettings::codeStyle()->tabSettings().m_serialTerminalTabSize;
    m_textCursor = QTextCursor(document());
    m_stateMachine = ASCII;
    m_strip_newline = false;
    m_shiftReg = QByteArray();
    m_frameBufferData = QByteArray();
    m_handler = Utils::AnsiEscapeCodeHandler();
    m_parser = new Core::OpenMVPluginEscapeCodeParser(this);
    m_lastChar = QChar();

    if(QCoreApplication::arguments().contains(QStringLiteral("-viewer_mode")))
        connect(Core::ICore::instance(), &Core::ICore::serialTerminalTabSizeChanged, this, [this] (int tabSize) {
            m_tabWidth = tabSize;
        });
    else
        connect(TextEditor::TextEditorSettings::codeStyle(), &TextEditor::ICodeStylePreferences::tabSettingsChanged, this, [this] (const TextEditor::TabSettings &settings) {
            m_tabWidth = settings.m_serialTerminalTabSize;
        });

    setReadOnly(true);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setFrameShape(QFrame::NoFrame);
    setUndoRedoEnabled(false);
    setMaximumBlockCount(100000);
    setWordWrapMode(QTextOption::NoWrap);

    QFont font = TextEditor::TextEditorSettings::fontSettings().defaultFixedFontFamily();
    font.setPointSize(fontPointSizeF);
    setFont(font);

    QPalette p = palette();
    p.setColor(QPalette::Highlight, p.color(QPalette::Active, QPalette::Highlight));
    p.setColor(QPalette::HighlightedText, p.color(QPalette::Active, QPalette::HighlightedText));
    p.setColor(QPalette::Base, Utils::creatorTheme()->color(Utils::Theme::BackgroundColorNormal));
    p.setColor(QPalette::Text, Utils::creatorTheme()->color(Utils::Theme::TextColorNormal));
    setPalette(p);

    m_isCursorVisible = true;
    m_cursorBlinkTimer = new QTimer(this);
    m_cursorBlinkTimer->setInterval(500);

    connect(m_cursorBlinkTimer, &QTimer::timeout, this, [this] {
        m_isCursorVisible = !m_isCursorVisible;
        viewport()->update();
    });
}

void MyPlainTextEdit::readBytes(const QByteArray &data)
{
    QByteArray REPLString = "raw REPL; CTRL-B to exit\r\n>OK";

    bool atBottom = verticalScrollBar()->value() == verticalScrollBar()->maximum();

    QByteArray buffer;

    for(int i = 0, j = data.size(); i < j; i++)
    {
        if((m_stateMachine == UTF_8) && ((data.at(i) & 0xC0) != 0x80))
        {
            m_stateMachine = ASCII;
        }

        if((m_stateMachine == EXIT_0) && ((data.at(i) & 0xFF) != 0x00))
        {
            m_stateMachine = ASCII;
        }

        switch(m_stateMachine)
        {
            case ASCII:
            {
                if(((data.at(i) & 0xE0) == 0xC0)
                || ((data.at(i) & 0xF0) == 0xE0)
                || ((data.at(i) & 0xF8) == 0xF0)
                || ((data.at(i) & 0xFC) == 0xF8)
                || ((data.at(i) & 0xFE) == 0xFC)) // UTF_8
                {
                    m_shiftReg.clear();

                    m_stateMachine = UTF_8;
                }
                else if((data.at(i) & 0xFF) == 0xFF)
                {
                    m_stateMachine = EXIT_0;
                }
                else if((data.at(i) & 0xC0) == 0x80)
                {
                    m_frameBufferData.append(data.at(i));
                }
                else if((data.at(i) & 0xFF) == 0xFE)
                {
                    int size = m_frameBufferData.size();
                    QByteArray temp;

                    for(int k = 0, l = (size / 4) * 4; k < l; k += 4)
                    {
                        int x = 0;
                        x |= (m_frameBufferData.at(k + 0) & 0x3F) << 0;
                        x |= (m_frameBufferData.at(k + 1) & 0x3F) << 6;
                        x |= (m_frameBufferData.at(k + 2) & 0x3F) << 12;
                        x |= (m_frameBufferData.at(k + 3) & 0x3F) << 18;
                        temp.append((x >> 0) & 0xFF);
                        temp.append((x >> 8) & 0xFF);
                        temp.append((x >> 16) & 0xFF);
                    }

                    if((size % 4) == 3) // 2 bytes -> 16-bits -> 24-bits sent
                    {
                        int x = 0;
                        x |= (m_frameBufferData.at(size - 3) & 0x3F) << 0;
                        x |= (m_frameBufferData.at(size - 2) & 0x3F) << 6;
                        x |= (m_frameBufferData.at(size - 1) & 0x0F) << 12;
                        temp.append((x >> 0) & 0xFF);
                        temp.append((x >> 8) & 0xFF);
                    }

                    if((size % 4) == 2) // 1 byte -> 8-bits -> 16-bits sent
                    {
                        int x = 0;
                        x |= (m_frameBufferData.at(size - 2) & 0x3F) << 0;
                        x |= (m_frameBufferData.at(size - 1) & 0x03) << 6;
                        temp.append((x >> 0) & 0xFF);
                    }

                    QPixmap pixmap = QPixmap::fromImage(QImage::fromData(temp));

                    if(!pixmap.isNull())
                    {
                        emit frameBufferData(pixmap);
                    }

                    m_frameBufferData.clear();

                    m_strip_newline = true;
                }
                else if((data.at(i) & 0x80) == 0x00) // ASCII
                {
                    if(m_strip_newline)
                    {
                        if(data.at(i) == '\r') break;
                        m_strip_newline = false;
                        if(data.at(i) == '\n') break;
                    }

                    buffer.append(data.at(i));
                }

                break;
            }

            case UTF_8:
            {
                if((((m_shiftReg.at(0) & 0xE0) == 0xC0) && (m_shiftReg.size() == 1))
                || (((m_shiftReg.at(0) & 0xF0) == 0xE0) && (m_shiftReg.size() == 2))
                || (((m_shiftReg.at(0) & 0xF8) == 0xF0) && (m_shiftReg.size() == 3))
                || (((m_shiftReg.at(0) & 0xFC) == 0xF8) && (m_shiftReg.size() == 4))
                || (((m_shiftReg.at(0) & 0xFE) == 0xFC) && (m_shiftReg.size() == 5)))
                {
                    buffer.append(m_shiftReg + data.at(i));

                    m_stateMachine = ASCII;
                }

                break;
            }

            case EXIT_0:
            {
                m_stateMachine = EXIT_1;

                break;
            }

            case EXIT_1:
            {
                m_stateMachine = ASCII;

                break;
            }
        }

        m_shiftReg = m_shiftReg.append(data.at(i)).right(qMax(5, REPLString.size()));

        if(m_shiftReg.endsWith(REPLString)) buffer.append('\n');
    }

    for(const Utils::FormattedText &text : m_handler.parseText(Utils::FormattedText(QString::fromUtf8(buffer))))
    {
        if(text.text.isEmpty())
        {
            m_parser->parseEscapeCodes(m_handler.getEscapeCodes());
        }

        QString string;
        int column = m_textCursor.columnNumber();

        if(m_lastChar.unicode() == '\n')
        {
            string.append(QLatin1Char('\n'));
        }

        for(int i = 0, j = text.text.size(); i < j; i++)
        {
            switch(text.text.at(i).unicode())
            {
                case 15:
                case 17: // XON
                case 19: // XOFF
                case 23:
                case 24:
                case 25:
                case 26:
                case 27: // Escape - AnsiEscapeCodeHandler
                case 28:
                case 29:
                case 30:
                case 31:
                {
                    break;
                }

                case 0: // Null
                {
                    m_textCursor.insertText(string, text.format);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 1: // Home Cursor
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::Start);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 2: // Move Cursor Left
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::Left);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 3: // Clear Screen
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.select(QTextCursor::Document);
                    m_textCursor.removeSelectedText();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 4:
                case 127: // Delete
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.deleteChar();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 5: // End Cursor
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::End);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 6: // Move Cursor Right
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::Right);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 7: // Beep Speaker
                {
                    m_textCursor.insertText(string, text.format);
                    QApplication::beep();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 8: // Backspace
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.deletePreviousChar();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 9: // Tab
                {
                    for(int k = m_tabWidth - (column % m_tabWidth); k > 0; k--)
                    {
                        string.append(QLatin1Char(' '));
                        column += 1;
                    }

                    break;
                }

                case 10: // Line Feed
                {
                    if(m_lastChar.unicode() != '\r')
                    {
                        string.append(QLatin1Char('\n'));
                        column = 0;
                    }

                    break;
                }

                case 11: // Clear to end of line.
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::EndOfLine, QTextCursor::KeepAnchor);
                    m_textCursor.removeSelectedText();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 12: // Clear lines below.
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
                    m_textCursor.removeSelectedText();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 13: // Carriage Return
                {
                    string.append(QLatin1Char('\n'));
                    column = 0;
                    break;
                }

                case 14: // Move Cursor Down
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::Down);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 16: // Move Cursor Up
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::Up);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 18: // Move to start of line.
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::StartOfLine);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 20: // Move to end of line.
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::EndOfLine);
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 21: // Clear to start of line.
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::StartOfLine, QTextCursor::KeepAnchor);
                    m_textCursor.removeSelectedText();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                case 22: // Clear lines above.
                {
                    m_textCursor.insertText(string, text.format);
                    m_textCursor.movePosition(QTextCursor::Start, QTextCursor::KeepAnchor);
                    m_textCursor.removeSelectedText();
                    string.clear();
                    column = m_textCursor.columnNumber();
                    break;
                }

                default:
                {
                    string.append(text.text.at(i));
                    column += 1;
                    break;
                }
            }

            m_lastChar = text.text.at(i);
        }

        if(string.endsWith(QLatin1Char('\n')))
        {
            string.chop(1);
        }

        if(m_textCursor.document()->isEmpty())
        {
            string.remove(QRegularExpression(QStringLiteral("^\\s+")));
        }

        string = m_parser->parseText(string);

        if(string.isEmpty())
        {
            continue;
        }

        m_textCursor.insertText(string, text.format);
    }

    if(atBottom)
    {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        // QPlainTextEdit destroys the first calls value in case of multiline
        // text, so make sure that the scroll bar actually gets the value set.
        // Is a noop if the first call succeeded.
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}

void MyPlainTextEdit::clear()
{
    m_textCursor.select(QTextCursor::Document);
    m_textCursor.removeSelectedText();
    m_textCursor = QTextCursor(document());
    m_stateMachine = ASCII;
    m_strip_newline = false;
    m_shiftReg = QByteArray();
    m_frameBufferData = QByteArray();
    m_handler = Utils::AnsiEscapeCodeHandler();
    m_parser->resetParser();
    m_lastChar = QChar();
}

void MyPlainTextEdit::save()
{
    Utils::QtcSettings *settings = Core::ICore::settings();

    QString path;

    forever
    {
        path =
        OMVUI::getSaveFileName(Core::ICore::dialogParent(), Tr::tr("Save Log"),
            settings->value(TERMINAL_SETTINGS_GROUP "/" LAST_SAVE_LOG_PATH, QDir::homePath()).toString(),
            Tr::tr("Text Files (*.txt);;All files (*)"));

        if((!path.isEmpty()) && QFileInfo(path).completeSuffix().isEmpty())
        {
            OMVUI::warning(Core::ICore::dialogParent(),
                Tr::tr("Save Log"),
                Tr::tr("Please add a file extension!"));

            continue;
        }

        break;
    }

    if(!path.isEmpty())
    {
        Utils::FileSaver file(Utils::FilePath::fromString(path));

        if(!file.hasError())
        {
            if((!file.write(toPlainText().toUtf8())) || (!file.finalize()))
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Save Log"),
                    Tr::tr("Error: %L1!").arg(file.errorString()));
            }
            else
            {
                settings->setValue(TERMINAL_SETTINGS_GROUP "/" LAST_SAVE_LOG_PATH, path);
            }
        }
        else
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                Tr::tr("Save Log"),
                Tr::tr("Error: %L1!").arg(file.errorString()));
        }
    }
}

void MyPlainTextEdit::execute()
{
    // Runs the current editor script. Terminals without an editor (viewer mode /
    // standalone) don't call this -- their run button opens a file from disk.
    emit execScript(QString::fromUtf8(Core::EditorManager::currentEditor()->document()->contents()).toUtf8());
}

void MyPlainTextEdit::interrupt()
{
    emit interruptScript();
}

void MyPlainTextEdit::reload()
{
    emit reloadScript();
}

void MyPlainTextEdit::keyPressEvent(QKeyEvent *event)
{
    switch(event->key())
    {
        case Qt::Key_Delete:
        {
            emit writeBytes("\x04"); // CTRL+D (4)
            break;
        }
        case Qt::Key_Home:
        {
            if(!(event->modifiers() & Qt::ControlModifier))
            {
                emit writeBytes("\x01"); // CTRL+A (1)
            }

            break;
        }
        case Qt::Key_End:
        {
            if(!(event->modifiers() & Qt::ControlModifier))
            {
                emit writeBytes("\x05"); // CTRL+E (5)
            }

            break;
        }
        case Qt::Key_Left:
        {
            emit writeBytes("\x02"); // CTRL+B (2)
            break;
        }
        case Qt::Key_Up:
        {
            emit writeBytes("\x10"); // CTRL+P (16)
            break;
        }
        case Qt::Key_Right:
        {
            emit writeBytes("\x06"); // CTRL+F (6)
            break;
        }
        case Qt::Key_Down:
        {
            emit writeBytes("\x0E"); // CTRL+N (14)
            break;
        }
        case Qt::Key_PageUp:
        {
            QPlainTextEdit::keyPressEvent(event);
            break;
        }
        case Qt::Key_PageDown:
        {
            QPlainTextEdit::keyPressEvent(event);
            break;
        }
        case Qt::Key_Tab:
        case Qt::Key_Backspace:
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Shift:
        case Qt::Key_Control:
        case Qt::Key_Space:
        case Qt::Key_Exclam:
        case Qt::Key_QuoteDbl:
        case Qt::Key_NumberSign:
        case Qt::Key_Dollar:
        case Qt::Key_Percent:
        case Qt::Key_Ampersand:
        case Qt::Key_Apostrophe:
        case Qt::Key_ParenLeft:
        case Qt::Key_ParenRight:
        case Qt::Key_Asterisk:
        case Qt::Key_Plus:
        case Qt::Key_Comma:
        case Qt::Key_Minus:
        case Qt::Key_Period:
        case Qt::Key_Slash:
        case Qt::Key_0:
        case Qt::Key_1:
        case Qt::Key_2:
        case Qt::Key_3:
        case Qt::Key_4:
        case Qt::Key_5:
        case Qt::Key_6:
        case Qt::Key_7:
        case Qt::Key_8:
        case Qt::Key_9:
        case Qt::Key_Colon:
        case Qt::Key_Semicolon:
        case Qt::Key_Less:
        case Qt::Key_Equal:
        case Qt::Key_Greater:
        case Qt::Key_Question:
        case Qt::Key_At:
        case Qt::Key_A:
        case Qt::Key_B:
        case Qt::Key_C:
        case Qt::Key_D:
        case Qt::Key_E:
        case Qt::Key_F:
        case Qt::Key_G:
        case Qt::Key_H:
        case Qt::Key_I:
        case Qt::Key_J:
        case Qt::Key_K:
        case Qt::Key_L:
        case Qt::Key_M:
        case Qt::Key_N:
        case Qt::Key_O:
        case Qt::Key_P:
        case Qt::Key_Q:
        case Qt::Key_R:
        case Qt::Key_S:
        case Qt::Key_T:
        case Qt::Key_U:
        case Qt::Key_V:
        case Qt::Key_W:
        case Qt::Key_X:
        case Qt::Key_Y:
        case Qt::Key_Z:
        case Qt::Key_BracketLeft:
        case Qt::Key_Backslash:
        case Qt::Key_BracketRight:
        case Qt::Key_AsciiCircum:
        case Qt::Key_Underscore:
        case Qt::Key_QuoteLeft:
        case Qt::Key_BraceLeft:
        case Qt::Key_Bar:
        case Qt::Key_BraceRight:
        case Qt::Key_AsciiTilde:
        {
            QByteArray data = event->text().toUtf8();

            if((data == "\r") || (data == "\r\n") || (data == "\n"))
            {
                emit writeBytes("\r");
                emit writeBytes("\n");
            }
            else
            {
                emit writeBytes(data);
            }

            break;
        }
    }

    // Ensure we scroll also on Ctrl+Home or Ctrl+End

    if(event->matches(QKeySequence::MoveToStartOfDocument))
    {
        verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMinimum);
    }
    else if(event->matches(QKeySequence::MoveToEndOfDocument))
    {
        verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMaximum);
    }
}

void MyPlainTextEdit::wheelEvent(QWheelEvent *event)
{
    QPlainTextEdit::wheelEvent(event);

    if(event->modifiers() & Qt::ControlModifier) {
        Utils::FadingIndicator::showText(this, Tr::tr("Zoom: %1%").arg(int(100 * (font().pointSizeF() / TextEditor::TextEditorSettings::fontSettings().defaultFontSize()))), Utils::FadingIndicator::SmallText);
    }
}

void MyPlainTextEdit::resizeEvent(QResizeEvent *event)
{
    bool atBottom = verticalScrollBar()->value() == verticalScrollBar()->maximum();
    QPlainTextEdit::resizeEvent(event);

    if(atBottom)
    {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        // QPlainTextEdit destroys the first calls value in case of multiline
        // text, so make sure that the scroll bar actually gets the value set.
        // Is a noop if the first call succeeded.
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}

void MyPlainTextEdit::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu;

    connect(menu.addAction(Tr::tr("Copy")), &QAction::triggered, this, [this] {
        copy();
    });

    connect(menu.addAction(Tr::tr("Paste")), &QAction::triggered, this, [this] {
        emit paste(QApplication::clipboard()->text().toUtf8());
    });

    menu.addSeparator();

    connect(menu.addAction(Tr::tr("Select All")), &QAction::triggered, this, [this] {
        selectAll();
    });

    menu.addSeparator();

    connect(menu.addAction(Tr::tr("Find")), &QAction::triggered, this, [] {
        Core::ActionManager::command(Core::Constants::FIND_IN_DOCUMENT)->action()->trigger();
    });

    menu.exec(event->globalPos());
}

bool MyPlainTextEdit::focusNextPrevChild(bool next)
{
    Q_UNUSED(next)
    return false;
}

void MyPlainTextEdit::focusInEvent(QFocusEvent *event)
{
    m_cursorBlinkTimer->start();
    QPlainTextEdit::focusInEvent(event);
}

void MyPlainTextEdit::focusOutEvent(QFocusEvent *event)
{
    m_cursorBlinkTimer->stop();
    m_isCursorVisible = true;
    viewport()->update();
    QPlainTextEdit::focusOutEvent(event);
}

void MyPlainTextEdit::paintEvent(QPaintEvent *event)
{
    if(m_isCursorVisible)
    {
        QPainter painter(viewport());
        QRect r = cursorRect();
        r.setWidth(font().pointSize());
        // OPENMV-DIFF //
        // painter.fillRect(r, Qt::white);
        // The background follows the theme, so white vanishes on light themes.
        painter.fillRect(r, palette().color(QPalette::Text));
        // OPENMV-DIFF //
    }

    QPlainTextEdit::paintEvent(event);
}

// OPENMV-DIFF //
#ifndef Q_OS_MAC
static QString scrollBarThumbColor(int alpha)
{
    const QColor c = Utils::creatorTheme()->color(Utils::Theme::TextColorNormal);
    return QString(QStringLiteral("rgba(%1,%2,%3,%4)")).arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}
#endif
// OPENMV-DIFF //

OpenMVTerminal::OpenMVTerminal(const QString &displayName, Utils::QtcSettings *settings, const Core::Context &context, bool stand_alone, QWidget *parent) : QWidget(parent)
{
    setWindowTitle(displayName);
    setAttribute(Qt::WA_DeleteOnClose);

    m_settings = new Utils::QtcSettings(settings->fileName(), settings->format(), this);
    m_settings->beginGroup(TERMINAL_SETTINGS_GROUP);
    m_settings->beginGroup(displayName.toUtf8());

    ///////////////////////////////////////////////////////////////////////////

    Utils::StyledBar *styledBar0 = new Utils::StyledBar;
    QHBoxLayout *styledBar0Layout = new QHBoxLayout;
    styledBar0Layout->setContentsMargins(0, 0, 0, 0);
    styledBar0Layout->setSpacing(0);
    styledBar0Layout->addSpacing(4);
    // Carries the resolution/ROI/focus readout (moved here from a separate bar); eliding so the
    // long text shrinks gracefully instead of shoving the buttons.
    Utils::ElidingLabel *frameBufferLabel = new Utils::ElidingLabel(Tr::tr("Frame Buffer"));
    frameBufferLabel->setSizePolicy(QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred, QSizePolicy::Label));
    styledBar0Layout->addWidget(frameBufferLabel);
    styledBar0Layout->addSpacing(6);
    styledBar0->setLayout(styledBar0Layout);

    QToolButton *beginRecordingButton = new QToolButton;
    beginRecordingButton->setText(Tr::tr("Record"));
    beginRecordingButton->setToolTip(Tr::tr("Record the Frame Buffer"));
    beginRecordingButton->setEnabled(false);
    styledBar0Layout->addWidget(beginRecordingButton);

    QToolButton *endRecordingButton = new QToolButton;
    endRecordingButton->setText(Tr::tr("Stop"));
    endRecordingButton->setToolTip(Tr::tr("Stop recording"));
    endRecordingButton->setVisible(false);
    styledBar0Layout->addWidget(endRecordingButton);

    m_zoomButton = new QToolButton;
    m_zoomButton->setText(Tr::tr("Zoom"));
    m_zoomButton->setToolTip(Tr::tr("Zoom to fit"));
    m_zoomButton->setCheckable(true);
    styledBar0Layout->addWidget(m_zoomButton);

    Utils::ElidingLabel *recordingLabel = new Utils::ElidingLabel(Tr::tr("Elapsed: 0h:00m:00s:000ms - Size: 0 B - FPS: 0"));
    recordingLabel->setSizePolicy(QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred, QSizePolicy::Label));
    recordingLabel->setStyleSheet(QString(QStringLiteral("background-color:%1;color:%2;padding:4px;")).
                                  arg(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorNormal).name()).
                                  arg(Utils::creatorTheme()->color(Utils::Theme::TextColorNormal).name()));
    recordingLabel->setAlignment(Qt::AlignCenter);
    recordingLabel->setVisible(false);
    recordingLabel->setFont(TextEditor::TextEditorSettings::fontSettings().defaultFixedFontFamily());

    OpenMVPluginFB *frameBuffer = new OpenMVPluginFB;
    QWidget *tempWidget0 = new QWidget;
    QVBoxLayout *tempLayout0 = new QVBoxLayout;
    tempLayout0->setContentsMargins(0, 0, 0, 0);
    tempLayout0->setSpacing(0);
    tempLayout0->addWidget(styledBar0);
    tempLayout0->addWidget(frameBuffer);
    tempLayout0->addWidget(recordingLabel);
    tempWidget0->setLayout(tempLayout0);

    connect(m_zoomButton, &QToolButton::toggled, frameBuffer, &OpenMVPluginFB::enableFitInView);
    m_zoomButton->setChecked(m_settings->value(ZOOM_STATE, false).toBool());

    connect(frameBuffer, &OpenMVPluginFB::saveImage, this, [this] (const QPixmap &data) {
        QString path;

        forever
        {
            path =
            OMVUI::getSaveFileName(this, Tr::tr("Save Image"),
                m_settings->value(LAST_SAVE_IMAGE_PATH, QDir::homePath()).toString(),
                Tr::tr("Image Files (*.bmp *.jpg *.jpeg *.png *.ppm)"));

            if((!path.isEmpty()) && QFileInfo(path).completeSuffix().isEmpty())
            {
                OMVUI::warning(Core::ICore::dialogParent(),
                    Tr::tr("Save Image"),
                    Tr::tr("Please add a file extension!"));

                continue;
            }

            break;
        }

        if(!path.isEmpty())
        {
            if(data.save(path))
            {
                m_settings->setValue(LAST_SAVE_IMAGE_PATH, path);
            }
            else
            {
                OMVUI::critical(this,
                    Tr::tr("Save Image"),
                    Tr::tr("Failed to save the image file for an unknown reason!"));
            }
        }
    });

    connect(frameBuffer, &OpenMVPluginFB::imageWriterTick, recordingLabel, &Utils::ElidingLabel::setText);

    connect(frameBuffer, &OpenMVPluginFB::pixmapUpdate, this, [beginRecordingButton] (const QPixmap &pixmap) {
        beginRecordingButton->setEnabled(!pixmap.isNull());
    });

    connect(beginRecordingButton, &QToolButton::clicked, this, [beginRecordingButton, endRecordingButton, recordingLabel, frameBuffer] {
        if(frameBuffer->beginImageWriter())
        {
            beginRecordingButton->setVisible(false);
            endRecordingButton->setVisible(true);
            recordingLabel->setVisible(true);
        }
    });

    connect(endRecordingButton, &QToolButton::clicked, this, [beginRecordingButton, endRecordingButton, recordingLabel, frameBuffer] {
        frameBuffer->endImageWriter();
        beginRecordingButton->setVisible(true);
        endRecordingButton->setVisible(false);
        recordingLabel->setVisible(false);
    });

    connect(frameBuffer, &OpenMVPluginFB::imageWriterShutdown, this, [beginRecordingButton, endRecordingButton, recordingLabel] {
        beginRecordingButton->setVisible(true);
        endRecordingButton->setVisible(false);
        recordingLabel->setVisible(false);
    });

    Utils::StyledBar *styledBar1 = new Utils::StyledBar;
    QHBoxLayout *styledBar1Layout = new QHBoxLayout;
    styledBar1Layout->setContentsMargins(0, 0, 0, 0);
    styledBar1Layout->setSpacing(0);
    styledBar1Layout->addSpacing(4);
    styledBar1Layout->addWidget(new QLabel(Tr::tr("Histogram")));
    styledBar1Layout->addSpacing(6);
    styledBar1->setLayout(styledBar1Layout);

    m_colorSpace = new QComboBox;
    m_colorSpace->setProperty("hideborder", true);
    m_colorSpace->setProperty("drawleftborder", false);
    m_colorSpace->insertItem(RGB_COLOR_SPACE, Tr::tr("RGB Color Space"));
    m_colorSpace->insertItem(GRAYSCALE_COLOR_SPACE, Tr::tr("Grayscale Color Space"));
    m_colorSpace->insertItem(LAB_COLOR_SPACE, Tr::tr("LAB Color Space"));
    m_colorSpace->insertItem(YUV_COLOR_SPACE, Tr::tr("YUV Color Space"));
    m_colorSpace->setToolTip(Tr::tr("Use Grayscale/LAB for color tracking"));
    styledBar1Layout->addWidget(m_colorSpace);

    OpenMVPluginHistogram *histogram = new OpenMVPluginHistogram;
    QWidget *tempWidget1 = new QWidget;
    QVBoxLayout *tempLayout1 = new QVBoxLayout;
    tempLayout1->setContentsMargins(0, 0, 0, 0);
    tempLayout1->setSpacing(0);
    tempLayout1->addWidget(styledBar1);
    tempLayout1->addWidget(histogram);
    tempWidget1->setLayout(tempLayout1);

    connect(m_colorSpace, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), histogram, &OpenMVPluginHistogram::colorSpaceChanged);
    m_colorSpace->setCurrentIndex(m_settings->value(HISTOGRAM_COLOR_SPACE_STATE, RGB_COLOR_SPACE).toInt());

    connect(frameBuffer, &OpenMVPluginFB::pixmapUpdate, histogram, &OpenMVPluginHistogram::pixmapUpdate);
    connect(histogram, &OpenMVPluginHistogram::focusMetric, frameBuffer, &OpenMVPluginFB::focusMetric);
    connect(frameBuffer, &OpenMVPluginFB::resolutionAndROIUpdate, this, [frameBufferLabel] (const QSize &res, const QRect &roi, int focus) {
        if(res.isValid())
        {
            if(roi.isValid())
            {
                if((roi.width() > 1)
                || (roi.height() > 1))
                {
                    frameBufferLabel->setText(Tr::tr("Frame Buffer - Res (w:%1, h:%2) - ROI (x:%3, y:%4, w:%5, h:%6) - Pixels (%7) - Focus (%8)").arg(res.width()).arg(res.height()).arg(roi.x()).arg(roi.y()).arg(roi.width()).arg(roi.height()).arg(roi.width() * roi.height()).arg(focus));
                }
                else
                {
                    frameBufferLabel->setText(Tr::tr("Frame Buffer - Res (w:%1, h:%2) - Point (x:%3, y:%4)").arg(res.width()).arg(res.height()).arg(roi.x()).arg(roi.y()));
                }
            }
            else
            {
                frameBufferLabel->setText(Tr::tr("Frame Buffer - Res (w:%1, h:%2) - Focus (%3)").arg(res.width()).arg(res.height()).arg(focus));
            }
        }
        else
        {
            frameBufferLabel->setText(Tr::tr("Frame Buffer"));
        }
    });

    ///////////////////////////////////////////////////////////////////////////

    Utils::StyledBar *styledBar2 = new Utils::StyledBar;
    QHBoxLayout *styledBar2Layout = new QHBoxLayout;
    styledBar2Layout->setContentsMargins(0, 0, 0, 0);
    styledBar2Layout->setSpacing(0);
    styledBar2Layout->addSpacing(5);
    styledBar2Layout->addWidget(new QLabel(Tr::tr("Serial Terminal")));
    styledBar2Layout->addSpacing(7);
    styledBar2Layout->addWidget(new Utils::StyledSeparator);
    styledBar2->setLayout(styledBar2Layout);

    QToolButton *clearButton = new QToolButton;
    clearButton->setIcon(Utils::Icons::CLEAN_TOOLBAR.icon());
    clearButton->setToolTip(Tr::tr("Clear"));
    styledBar2Layout->addWidget(clearButton);

    QToolButton *saveButton = new QToolButton;
    saveButton->setIcon(Utils::Icons::SAVEFILE_TOOLBAR.icon());
    saveButton->setToolTip(Tr::tr("Save"));
    styledBar2Layout->addWidget(saveButton);

    m_wrapButton = new QToolButton;
    m_wrapButton->setIcon(Utils::Icons::WRAP_TOOLBAR.icon());
    m_wrapButton->setToolTip(Tr::tr("Wrap Text"));
    m_wrapButton->setCheckable(true);
    styledBar2Layout->addWidget(m_wrapButton);

    // Viewer mode and standalone terminals (launched via -open_*_terminal) both run
    // without an editor window, so the run button opens a script file from disk and
    // runs its contents on the cam instead of the current editor script. (To re-run
    // the onboard main.py, use the soft-reset button -- a soft reset re-runs
    // boot.py/main.py from whatever filesystem they live on; execfile("/main.py")
    // would be wrong since main.py may be on flash or an SD card.)
    const bool viewer_mode = QCoreApplication::arguments().contains(QLatin1String("-viewer_mode"));
    const bool runFromDisk = viewer_mode || stand_alone;

    QToolButton *executeButton = new QToolButton;
    executeButton->setIcon(Utils::Icons::RUN_SMALL_TOOLBAR.icon());
    executeButton->setToolTip(runFromDisk
        ? Tr::tr("Run a script file from disk")
        : Tr::tr("Run current script in editor window"));
    styledBar2Layout->addWidget(executeButton);
    if(!runFromDisk) connect(Core::EditorManager::instance(), &Core::EditorManager::currentEditorChanged, executeButton, [executeButton] (Core::IEditor *editor) {
        executeButton->setEnabled(editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false);
    });

    QToolButton *interruptButton = new QToolButton;
    interruptButton->setIcon(Utils::Icons::STOP_SMALL_TOOLBAR.icon());
    interruptButton->setToolTip(Tr::tr("Stop running script"));
    styledBar2Layout->addWidget(interruptButton);

    QToolButton *reloadButton = new QToolButton;
    reloadButton->setIcon(Utils::Icons::RELOAD_TOOLBAR.icon());
    reloadButton->setToolTip(Tr::tr("Soft reset"));
    styledBar2Layout->addWidget(reloadButton);
    styledBar2Layout->addStretch(1);

    m_edit = new MyPlainTextEdit(m_settings->value(FONT_ZOOM_STATE, TextEditor::TextEditorSettings::fontSettings().defaultFontSize()).toReal());
    connect(this, &OpenMVTerminal::readBytes, m_edit, &MyPlainTextEdit::readBytes);
    connect(this, &OpenMVTerminal::readBytes, this, [this] (const QByteArray &data) {
        // MCP: a bounded copy of everything shown, read with absolute cursors.
        m_mcpLog.append(data);
        if(m_mcpLog.size() > (1 << 20)) { const int drop = m_mcpLog.size() - (1 << 20); m_mcpLog.remove(0, drop); m_mcpLogBase += drop; }
    });
    connect(m_edit, &MyPlainTextEdit::writeBytes, this, &OpenMVTerminal::writeBytes);
    connect(m_edit, &MyPlainTextEdit::execScript, this, &OpenMVTerminal::execScript);
    connect(m_edit, &MyPlainTextEdit::interruptScript, this, &OpenMVTerminal::interruptScript);
    connect(m_edit, &MyPlainTextEdit::reloadScript, this, &OpenMVTerminal::reloadScript);
    connect(m_edit, &MyPlainTextEdit::paste, this, &OpenMVTerminal::paste);
    connect(m_edit, &MyPlainTextEdit::frameBufferData, frameBuffer, &OpenMVPluginFB::frameBufferData);
    connect(clearButton, &QToolButton::clicked, m_edit, &MyPlainTextEdit::clear);
    connect(saveButton, &QToolButton::clicked, m_edit, &MyPlainTextEdit::save);
    connect(m_wrapButton, &QToolButton::toggled, m_edit, [this] (bool checked) {
        m_edit->setWordWrapMode(checked ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
    });
    m_wrapButton->setChecked(m_settings->value(TEXT_WRAP_STATE).toBool());
    connect(executeButton, &QToolButton::clicked, this, [this, runFromDisk] {
        if(runFromDisk)
        {
            QString path = OMVUI::getOpenFileName(Core::ICore::dialogParent(), Tr::tr("Run Script"),
                m_settings->value(LAST_RUN_SCRIPT_PATH, QDir::homePath()).toString(),
                Tr::tr("Python Files (*.py);;Text Files (*.txt);;All Files (*)"));

            if(!path.isEmpty())
            {
                QFile file(path);

                if(file.open(QIODevice::ReadOnly))
                {
                    emit execScript(file.readAll());
                    file.close();
                    m_settings->setValue(LAST_RUN_SCRIPT_PATH, path);
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(), Tr::tr("Run Script"),
                        Tr::tr("Error: Cannot open \"%L1\"!").arg(path));
                }
            }
        }
        else
        {
            m_edit->execute();
        }
    });
    connect(interruptButton, &QToolButton::clicked, m_edit, &MyPlainTextEdit::interrupt);
    connect(reloadButton, &QToolButton::clicked, m_edit, &MyPlainTextEdit::reload);

    Aggregation::Aggregate *aggregate = new Aggregation::Aggregate;
    aggregate->add(m_edit);
    aggregate->add(new Core::BaseTextFind(m_edit));

    QWidget *tempWidget2 = new QWidget;
    QVBoxLayout *tempLayout2 = new QVBoxLayout;
    tempLayout2->setContentsMargins(0, 0, 0, 0);
    tempLayout2->setSpacing(0);
    tempLayout2->addWidget(styledBar2);
    tempLayout2->addWidget(m_edit);
    tempLayout2->addWidget(new Core::FindToolBarPlaceHolder(this));
    tempWidget2->setLayout(tempLayout2);

    QWidget *tempWidget3 = new QWidget;
    QVBoxLayout *tempLayout3 = new QVBoxLayout;
    tempLayout3->setContentsMargins(0, 0, 0, 0);
    tempLayout3->setSpacing(0);

    ///////////////////////////////////////////////////////////////////////////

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
    tempLayout3->addWidget(topBar);

    m_vsplitter = new Core::MiniSplitter(Qt::Vertical);
    m_vsplitter->insertWidget(0, tempWidget0);
    m_vsplitter->insertWidget(1, tempWidget1);
    m_vsplitter->setStretchFactor(0, 0);
    m_vsplitter->setStretchFactor(1, 1);
    m_vsplitter->setCollapsible(0, true);
    m_vsplitter->setCollapsible(1, true);
    tempLayout3->addWidget(m_vsplitter);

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
    tempLayout3->addWidget(bottomBar);

    tempWidget3->setLayout(tempLayout3);
    m_hsplitter = new Core::MiniSplitter(Qt::Horizontal);
    m_hsplitter->insertWidget(0, tempWidget2);
    m_hsplitter->insertWidget(1, tempWidget3);
    m_hsplitter->setStretchFactor(0, 1);
    m_hsplitter->setStretchFactor(1, 0);
    m_hsplitter->setCollapsible(0, true);
    m_hsplitter->setCollapsible(1, true);

    QHBoxLayout *layout = new QHBoxLayout();
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(1);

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
    layout->addWidget(leftBar);

    layout->addWidget(m_hsplitter);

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
    layout->addWidget(rightBar);

    setLayout(layout);

    connect(m_leftDrawer, &QToolButton::clicked, this, [this] {
        m_hsplitter->setSizes(QList<int>() << 1 << m_hsplitter->sizes().at(1));
        m_leftDrawer->parentWidget()->hide();
    });

    connect(m_hsplitter, &Core::MiniSplitter::splitterMoved, this, [this] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) m_leftDrawer->parentWidget()->setVisible(!m_hsplitter->sizes().at(0));
    });

    connect(m_rightDrawer, &QToolButton::clicked, this, [this] {
        m_hsplitter->setSizes(QList<int>() << m_hsplitter->sizes().at(0) << 1);
        m_rightDrawer->parentWidget()->hide();
    });

    connect(m_hsplitter, &Core::MiniSplitter::splitterMoved, this, [this] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) m_rightDrawer->parentWidget()->setVisible(!m_hsplitter->sizes().at(1));
    });

    connect(m_topDrawer, &QToolButton::clicked, this, [this] {
        m_vsplitter->setSizes(QList<int>() << 1 <<  m_vsplitter->sizes().at(1));
        m_topDrawer->parentWidget()->hide();
        // Handle Special Case to fix 1px Graphical issue.
        m_vsplitter->setProperty("NoDrawToolBarBorders", false);
    });

    connect(m_vsplitter, &Core::MiniSplitter::splitterMoved, this, [this] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) m_topDrawer->parentWidget()->setVisible(!m_vsplitter->sizes().at(0));
        // Handle Special Case to fix 1px Graphical issue.
        m_vsplitter->setProperty("NoDrawToolBarBorders", m_topDrawer->parentWidget()->isVisible());
    });

    connect(m_bottomDrawer, &QToolButton::clicked, this, [this] {
        m_vsplitter->setSizes(QList<int>() << m_vsplitter->sizes().at(0) << 1);
        m_bottomDrawer->parentWidget()->hide();
    });

    connect(m_vsplitter, &Core::MiniSplitter::splitterMoved, this, [this] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) m_bottomDrawer->parentWidget()->setVisible(!m_vsplitter->sizes().at(1));
    });

    ///////////////////////////////////////////////////////////////////////////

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

    m_context = new Core::IContext(this);
    m_context->setContext(context);
    m_context->setWidget(this);

    Core::ICore::addContextObject(m_context);

    Core::Command *overrideCtrlE = Core::ActionManager::registerAction(new QAction(QString(), Q_NULLPTR), Utils::Id("OpenMV.Terminal.Ctrl.E"), context);
    overrideCtrlE->setDefaultKeySequence(QStringLiteral("Ctrl+E"));

    Core::Command *overrideCtrlR = Core::ActionManager::registerAction(new QAction(QString(), Q_NULLPTR), Utils::Id("OpenMV.Terminal.Ctrl.R"), context);
    overrideCtrlR->setDefaultKeySequence(QStringLiteral("Ctrl+R"));
}

OpenMVTerminal::~OpenMVTerminal()
{
    Core::ICore::removeContextObject(m_context);
}

void OpenMVTerminal::showEvent(QShowEvent *event)
{
    if(m_settings->contains(GEOMETRY))
    {
        restoreGeometry(m_settings->value(GEOMETRY).toByteArray());
    }

    if(m_settings->contains(HSPLITTER_STATE))
    {
        m_hsplitter->restoreState(m_settings->value(HSPLITTER_STATE).toByteArray());
    }

    if(m_settings->contains(VSPLITTER_STATE))
    {
        m_vsplitter->restoreState(m_settings->value(VSPLITTER_STATE).toByteArray());
    }

    m_leftDrawer->parentWidget()->setVisible(m_settings->contains(HSPLITTER_STATE) ? (!m_hsplitter->sizes().at(0)) : false);
    m_rightDrawer->parentWidget()->setVisible(m_settings->contains(HSPLITTER_STATE) ? (!m_hsplitter->sizes().at(1)) : false);
    m_topDrawer->parentWidget()->setVisible(m_settings->contains(VSPLITTER_STATE) ? (!m_vsplitter->sizes().at(0)) : false);
    m_bottomDrawer->parentWidget()->setVisible(m_settings->contains(VSPLITTER_STATE) ? (!m_vsplitter->sizes().at(1)) : false);
    // Handle Special Case to fix 1px Graphical issue.
    m_vsplitter->setProperty("NoDrawToolBarBorders", m_topDrawer->parentWidget()->isVisible());

    QWidget::showEvent(event);
}

void OpenMVTerminal::closeEvent(QCloseEvent *event)
{
    m_settings->setValue(GEOMETRY, saveGeometry());
    m_settings->setValue(HSPLITTER_STATE, m_hsplitter->saveState());
    m_settings->setValue(VSPLITTER_STATE, m_vsplitter->saveState());
    m_settings->setValue(ZOOM_STATE, m_zoomButton->isChecked());
    m_settings->setValue(TEXT_WRAP_STATE, m_wrapButton->isChecked());
    m_settings->setValue(FONT_ZOOM_STATE, m_edit->font().pointSizeF());
    m_settings->setValue(HISTOGRAM_COLOR_SPACE_STATE, m_colorSpace->currentIndex());

    QWidget::closeEvent(event);
}

void OpenMVTerminal::paintEvent(QPaintEvent *event)
{
    // We have to do this because Qt does not update the icons when switching between
    // a non-high dpi screen and a high-dpi screen.
    qreal ratio = devicePixelRatioF();
    if (!qFuzzyCompare(ratio, m_devicePixelRatio))
    {
        m_devicePixelRatio = ratio;
        setStyleSheet(qFuzzyCompare(1.0, ratio) ? m_styleSheet : m_highDPIStyleSheet); // reload icons
    }

    QWidget::paintEvent(event);
}

OpenMVTerminalSerialPort_private::OpenMVTerminalSerialPort_private(QObject *parent) : QObject(parent)
{
    m_port = Q_NULLPTR;
    m_readEnabled = true;
}

void OpenMVTerminalSerialPort_private::open(const QString &portName, int buadRate)
{
    if(m_port)
    {
        delete m_port;
    }

    m_port = new QSerialPort(portName, this);
    // QSerialPort is buggy unless this is set.
    m_port->setReadBufferSize(1000000);

    connect(m_port, &QSerialPort::readyRead, this, [this] {
        if(m_readEnabled) emit readBytes(m_port->readAll());
    });

    if((!m_port->setBaudRate(buadRate))
    || (!m_port->open(QIODevice::ReadWrite))
    || (!m_port->setDataTerminalReady(true)))
    {
        emit openResult(m_port->errorString());
        delete m_port;
        m_port = Q_NULLPTR;
    }
    else
    {
        emit openResult(QString());
    }
}

void OpenMVTerminalSerialPort_private::writeBytes(const QByteArray &data)
{
    if(m_port)
    {
        m_port->clearError();

        if((m_port->write(data) != data.size()) || (!m_port->flush()))
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            QThread::msleep(1);
        }
    }
}

void OpenMVTerminalSerialPort_private::execScript(const QByteArray &data)
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");

    do
    {
        m_port->waitForReadyRead(10);
    }
    while(!m_port->readAll().isEmpty());

    writeBytes("\r\x01");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("raw REPL; CTRL-B to exit\r\n>")) break;
        }
    }

    writeBytes("\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("raw REPL; CTRL-B to exit\r\n>")) break;
        }
    }

    for(int i = 0; i < data.size(); i += 256)
    {
        writeBytes(data.mid(i, qMin(data.size(), 256)));
        QThread::msleep(10);
    }

    writeBytes("\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("OK")) break;
        }
    }

    emit readBytes(QByteArray("OK\n"));

execScriptFinished:

    m_readEnabled = true;

    writeBytes("\r\x02");
}

void OpenMVTerminalSerialPort_private::interruptScript()
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) break;
            array.append(temp);
        }

        array = array.replace("\x04>\r\n", "");
        array = array.replace("\x04", "");
        array = array.replace("\r\n>>> \r\n>>> \r\n>>> ", "\r\n>>> ");
        array = array.replace("\r\n>>> \r\n>>> ", "\r\n>>> ");
        emit readBytes(array);
    }

    m_readEnabled = true;
}

void OpenMVTerminalSerialPort_private::reloadScript()
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");

    do
    {
        m_port->waitForReadyRead(10);
    }
    while(!m_port->readAll().isEmpty());

    writeBytes("\r\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) break;
            array.append(temp);
        }

        emit readBytes(array.replace("\r\n>>> \r\n", "\r\n"));
    }

    m_readEnabled = true;
}

void OpenMVTerminalSerialPort_private::paste(const QByteArray &data)
{
    QByteArray out = QString::fromUtf8(data).split(QRegularExpression(QStringLiteral("\n|\r\n|\r"))).join("\r\n").toUtf8();

    for(int i = 0; i < out.size(); i += 256)
    {
        writeBytes(out.mid(i, qMin(out.size(), 256)));
        QThread::msleep(10);
    }
}

OpenMVTerminalSerialPort::OpenMVTerminalSerialPort(QObject *parent) : OpenMVTerminalPort(parent)
{
    QThread *thread = new QThread;
    OpenMVTerminalSerialPort_private* port = new OpenMVTerminalSerialPort_private;
    port->moveToThread(thread);

    connect(this, &OpenMVTerminalSerialPort::open,
            port, &OpenMVTerminalSerialPort_private::open);

    connect(port, &OpenMVTerminalSerialPort_private::openResult,
            this, &OpenMVTerminalSerialPort::openResult);

    connect(this, &OpenMVTerminalSerialPort::writeBytes,
            port, &OpenMVTerminalSerialPort_private::writeBytes);

    connect(this, &OpenMVTerminalSerialPort::execScript,
            port, &OpenMVTerminalSerialPort_private::execScript);

    connect(this, &OpenMVTerminalSerialPort::interruptScript,
            port, &OpenMVTerminalSerialPort_private::interruptScript);

    connect(this, &OpenMVTerminalSerialPort::reloadScript,
            port, &OpenMVTerminalSerialPort_private::reloadScript);

    connect(this, &OpenMVTerminalSerialPort::paste,
            port, &OpenMVTerminalSerialPort_private::paste);

    connect(port, &OpenMVTerminalSerialPort_private::readBytes,
            this, &OpenMVTerminalSerialPort::readBytes);

    connect(this, &OpenMVTerminalSerialPort::destroyed,
            port, &OpenMVTerminalSerialPort_private::deleteLater);

    connect(port, &OpenMVTerminalSerialPort_private::destroyed,
            thread, &QThread::quit);

    connect(thread, &QThread::finished,
            thread, &QThread::deleteLater);

    thread->start();
}

OpenMVTerminalUDPPort_private::OpenMVTerminalUDPPort_private(QObject *parent) : QObject(parent)
{
    m_port = Q_NULLPTR;
    m_readEnabled = true;
}

void OpenMVTerminalUDPPort_private::open(const QString &hostName, int port)
{
    if(m_port)
    {
        delete m_port;
    }

    m_port = new QUdpSocket(this);

    connect(m_port, &QSerialPort::readyRead, this, [this] {
        if(m_readEnabled) emit readBytes(m_port->readAll());
    });

    if(!hostName.isEmpty())
    {
        m_port->connectToHost(hostName, port);

        if(!m_port->waitForConnected())
        {
            emit openResult(m_port->errorString());
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            emit openResult(QString());
        }
    }
    else
    {
        if(!m_port->bind(port))
        {
            emit openResult(m_port->errorString());
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            if(m_port->localAddress() != QHostAddress::Any)
            {
                emit openResult(QString(QStringLiteral("OPENMV::%1:%2")).arg(m_port->localAddress().toString()).arg(m_port->localPort()));
            }
            else
            {
                QStringList addresses;

                for(const QNetworkInterface &interface : QNetworkInterface::allInterfaces())
                {
                    if(interface.flags().testFlag(QNetworkInterface::IsUp)
                    && interface.flags().testFlag(QNetworkInterface::IsRunning)
                    && interface.flags().testFlag(QNetworkInterface::CanBroadcast)
                    && (!interface.flags().testFlag(QNetworkInterface::IsLoopBack))
                    && (!interface.flags().testFlag(QNetworkInterface::IsPointToPoint))
                    && interface.flags().testFlag(QNetworkInterface::CanMulticast))
                    {
                        for(const QNetworkAddressEntry &entry : interface.addressEntries())
                        {
                            if((!entry.broadcast().isNull())
                            && (!entry.ip().isNull())
                            && (!entry.netmask().isNull())
                            && (!entry.ip().toString().endsWith(QStringLiteral(".1")))) // gateway
                            {
                                addresses.append(entry.ip().toString());
                            }
                        }
                    }
                }

                if(!addresses.isEmpty())
                {
                    emit openResult(QString(QStringLiteral("OPENMV::%1:%2")).arg(addresses.first()).arg(m_port->localPort()));
                }
                else
                {
                    emit openResult(QString(QStringLiteral("OPENMV::%1")).arg(m_port->localPort()));
                }
            }
        }
    }
}

void OpenMVTerminalUDPPort_private::writeBytes(const QByteArray &data)
{
    if(m_port)
    {
        if((m_port->write(data) != data.size()) || (!m_port->flush()))
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            QThread::msleep(1);
        }
    }
}

void OpenMVTerminalUDPPort_private::execScript(const QByteArray &data)
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");

    do
    {
        m_port->waitForReadyRead(10);
    }
    while(!m_port->readAll().isEmpty());

    writeBytes("\r\x01");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("raw REPL; CTRL-B to exit\r\n>")) break;
        }
    }

    writeBytes("\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("raw REPL; CTRL-B to exit\r\n>")) break;
        }
    }

    for(int i = 0; i < data.size(); i += 256)
    {
        writeBytes(data.mid(i, qMin(data.size(), 256)));
        QThread::msleep(10);
    }

    writeBytes("\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("OK")) break;
        }
    }

    emit readBytes(QByteArray("OK\n"));

execScriptFinished:

    m_readEnabled = true;

    writeBytes("\r\x02");
}

void OpenMVTerminalUDPPort_private::interruptScript()
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) break;
            array.append(temp);
        }

        array = array.replace("\x04>\r\n", "");
        array = array.replace("\x04", "");
        array = array.replace("\r\n>>> \r\n>>> \r\n>>> ", "\r\n>>> ");
        array = array.replace("\r\n>>> \r\n>>> ", "\r\n>>> ");
        emit readBytes(array);
    }

    m_readEnabled = true;
}

void OpenMVTerminalUDPPort_private::reloadScript()
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");

    do
    {
        m_port->waitForReadyRead(10);
    }
    while(!m_port->readAll().isEmpty());

    writeBytes("\r\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) break;
            array.append(temp);
        }

        emit readBytes(array.replace("\r\n>>> \r\n", "\r\n"));
    }

    m_readEnabled = true;
}

void OpenMVTerminalUDPPort_private::paste(const QByteArray &data)
{
    QByteArray out = QString::fromUtf8(data).split(QRegularExpression(QStringLiteral("\n|\r\n|\r"))).join("\r\n").toUtf8();

    for(int i = 0; i < out.size(); i += 256)
    {
        writeBytes(out.mid(i, qMin(out.size(), 256)));
        QThread::msleep(10);
    }
}

OpenMVTerminalUDPPort::OpenMVTerminalUDPPort(QObject *parent) : OpenMVTerminalPort(parent)
{
    QThread *thread = new QThread;
    OpenMVTerminalUDPPort_private* port = new OpenMVTerminalUDPPort_private;
    port->moveToThread(thread);

    connect(this, &OpenMVTerminalUDPPort::open,
            port, &OpenMVTerminalUDPPort_private::open);

    connect(port, &OpenMVTerminalUDPPort_private::openResult,
            this, &OpenMVTerminalUDPPort::openResult);

    connect(this, &OpenMVTerminalUDPPort::writeBytes,
            port, &OpenMVTerminalUDPPort_private::writeBytes);

    connect(this, &OpenMVTerminalUDPPort::execScript,
            port, &OpenMVTerminalUDPPort_private::execScript);

    connect(this, &OpenMVTerminalUDPPort::interruptScript,
            port, &OpenMVTerminalUDPPort_private::interruptScript);

    connect(this, &OpenMVTerminalUDPPort::reloadScript,
            port, &OpenMVTerminalUDPPort_private::reloadScript);

    connect(this, &OpenMVTerminalUDPPort::paste,
            port, &OpenMVTerminalUDPPort_private::paste);

    connect(port, &OpenMVTerminalUDPPort_private::readBytes,
            this, &OpenMVTerminalUDPPort::readBytes);

    connect(this, &OpenMVTerminalUDPPort::destroyed,
            port, &OpenMVTerminalUDPPort_private::deleteLater);

    connect(port, &OpenMVTerminalUDPPort_private::destroyed,
            thread, &QThread::quit);

    connect(thread, &QThread::finished,
            thread, &QThread::deleteLater);

    thread->start();
}

OpenMVTerminalTCPPort_private::OpenMVTerminalTCPPort_private(QObject *parent) : QObject(parent)
{
    m_port = Q_NULLPTR;
    m_readEnabled = true;
}

void OpenMVTerminalTCPPort_private::open(const QString &hostName, int port)
{
    if(m_port)
    {
        delete m_port;
    }

    m_port = new QTcpSocket(this);

    connect(m_port, &QSerialPort::readyRead, this, [this] {
        if(m_readEnabled) emit readBytes(m_port->readAll());
    });

    if(!hostName.isEmpty())
    {
        m_port->connectToHost(hostName, port);

        if(!m_port->waitForConnected())
        {
            emit openResult(m_port->errorString());
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            emit openResult(QString());
        }
    }
    else
    {
        if(!m_port->bind(port))
        {
            emit openResult(m_port->errorString());
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            if(m_port->localAddress() != QHostAddress::Any)
            {
                emit openResult(QString(QStringLiteral("OPENMV::%1:%2")).arg(m_port->localAddress().toString()).arg(m_port->localPort()));
            }
            else
            {
                QStringList addresses;

                for(const QNetworkInterface &interface : QNetworkInterface::allInterfaces())
                {
                    if(interface.flags().testFlag(QNetworkInterface::IsUp)
                    && interface.flags().testFlag(QNetworkInterface::IsRunning)
                    && interface.flags().testFlag(QNetworkInterface::CanBroadcast)
                    && (!interface.flags().testFlag(QNetworkInterface::IsLoopBack))
                    && (!interface.flags().testFlag(QNetworkInterface::IsPointToPoint))
                    && interface.flags().testFlag(QNetworkInterface::CanMulticast))
                    {
                        for(const QNetworkAddressEntry &entry : interface.addressEntries())
                        {
                            if((!entry.broadcast().isNull())
                            && (!entry.ip().isNull())
                            && (!entry.netmask().isNull())
                            && (!entry.ip().toString().endsWith(QStringLiteral(".1")))) // gateway
                            {
                                addresses.append(entry.ip().toString());
                            }
                        }
                    }
                }

                if(!addresses.isEmpty())
                {
                    emit openResult(QString(QStringLiteral("OPENMV::%1:%2")).arg(addresses.first()).arg(m_port->localPort()));
                }
                else
                {
                    emit openResult(QString(QStringLiteral("OPENMV::%1")).arg(m_port->localPort()));
                }
            }
        }
    }
}

void OpenMVTerminalTCPPort_private::writeBytes(const QByteArray &data)
{
    if(m_port)
    {
        if((m_port->write(data) != data.size()) || (!m_port->flush()))
        {
            delete m_port;
            m_port = Q_NULLPTR;
        }
        else
        {
            QThread::msleep(1);
        }
    }
}

void OpenMVTerminalTCPPort_private::execScript(const QByteArray &data)
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");

    do
    {
        m_port->waitForReadyRead(10);
    }
    while(!m_port->readAll().isEmpty());

    writeBytes("\r\x01");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("raw REPL; CTRL-B to exit\r\n>")) break;
        }
    }

    writeBytes("\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("raw REPL; CTRL-B to exit\r\n>")) break;
        }
    }

    for(int i = 0; i < data.size(); i += 256)
    {
        writeBytes(data.mid(i, qMin(data.size(), 256)));
        QThread::msleep(10);
    }

    writeBytes("\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) goto execScriptFinished;
            array.append(temp);
            if (array.endsWith("OK")) break;
        }
    }

    emit readBytes(QByteArray("OK\n"));

execScriptFinished:

    m_readEnabled = true;

    writeBytes("\r\x02");
}

void OpenMVTerminalTCPPort_private::interruptScript()
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) break;
            array.append(temp);
        }

        array = array.replace("\x04>\r\n", "");
        array = array.replace("\x04", "");
        array = array.replace("\r\n>>> \r\n>>> \r\n>>> ", "\r\n>>> ");
        array = array.replace("\r\n>>> \r\n>>> ", "\r\n>>> ");
        emit readBytes(array);
    }

    m_readEnabled = true;
}

void OpenMVTerminalTCPPort_private::reloadScript()
{
    m_readEnabled = false;

    writeBytes("\r\x03\x03");

    do
    {
        m_port->waitForReadyRead(10);
    }
    while(!m_port->readAll().isEmpty());

    writeBytes("\r\x04");
    {
        QByteArray array;

        forever
        {
            m_port->waitForReadyRead(10);
            QByteArray temp = m_port->readAll();
            if (temp.isEmpty()) break;
            array.append(temp);
        }

        emit readBytes(array.replace("\r\n>>> \r\n", "\r\n"));
    }

    m_readEnabled = true;
}

void OpenMVTerminalTCPPort_private::paste(const QByteArray &data)
{
    QByteArray out = QString::fromUtf8(data).split(QRegularExpression(QStringLiteral("\n|\r\n|\r"))).join("\r\n").toUtf8();

    for(int i = 0; i < out.size(); i += 256)
    {
        writeBytes(out.mid(i, qMin(out.size(), 256)));
        QThread::msleep(10);
    }
}

OpenMVTerminalTCPPort::OpenMVTerminalTCPPort(QObject *parent) : OpenMVTerminalPort(parent)
{
    QThread *thread = new QThread;
    OpenMVTerminalTCPPort_private* port = new OpenMVTerminalTCPPort_private;
    port->moveToThread(thread);

    connect(this, &OpenMVTerminalTCPPort::open,
            port, &OpenMVTerminalTCPPort_private::open);

    connect(port, &OpenMVTerminalTCPPort_private::openResult,
            this, &OpenMVTerminalTCPPort::openResult);

    connect(this, &OpenMVTerminalTCPPort::writeBytes,
            port, &OpenMVTerminalTCPPort_private::writeBytes);

    connect(this, &OpenMVTerminalTCPPort::execScript,
            port, &OpenMVTerminalTCPPort_private::execScript);

    connect(this, &OpenMVTerminalTCPPort::interruptScript,
            port, &OpenMVTerminalTCPPort_private::interruptScript);

    connect(this, &OpenMVTerminalTCPPort::reloadScript,
            port, &OpenMVTerminalTCPPort_private::reloadScript);

    connect(this, &OpenMVTerminalTCPPort::paste,
            port, &OpenMVTerminalTCPPort_private::paste);

    connect(port, &OpenMVTerminalTCPPort_private::readBytes,
            this, &OpenMVTerminalTCPPort::readBytes);

    connect(this, &OpenMVTerminalTCPPort::destroyed,
            port, &OpenMVTerminalTCPPort_private::deleteLater);

    connect(port, &OpenMVTerminalTCPPort_private::destroyed,
            thread, &QThread::quit);

    connect(thread, &QThread::finished,
            thread, &QThread::deleteLater);

    thread->start();
}

} // namespace Internal
} // namespace OpenMV
