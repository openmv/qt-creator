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

#include "openmvplugin.h"
#include "openmvicons.h"

#include "openmvaimode.h"
#include <acpclient/acpclientapi.h>
#include <coreplugin/modemanager.h>
#include <coreplugin/icore.h>

#include "app/app_version.h"

#include "openmvtr.h"

#include "protocol/omv_debug.h"
#include "protocol/omv_image.h"
#include "protocol/omv_transport.h"
#include "openmvsharedaccess.h"

#include <QGuiApplication>

#include "mcp/omvui.h"
#include "mcp/omvmcpcontext.h"

namespace OpenMV {
namespace Internal {

OpenMVPlugin::OpenMVPlugin() : IPlugin()
{
    qRegisterMetaType<OpenMVPluginSerialPortCommand>("OpenMVPluginSerialPortCommand");
    qRegisterMetaType<OpenMVPluginSerialPortCommandResult>("OpenMVPluginSerialPortCommandResult");

    m_resourceFoldersToCopy = QStringList()
        << QStringLiteral("examples")
        << QStringLiteral("firmware")
        << QStringLiteral("html")
        << QStringLiteral("models");

    m_resourceFoldersToDelete = QStringList(m_resourceFoldersToCopy)
        << QStringLiteral("micropython-headers");

    m_tempDir = QTemporaryDir();

    m_viewerMode = false;

    m_autoConnect = false;
    m_autoUpdate = QString();
    m_autoErase = false;
    m_autoRun = false;
    m_disableStop = false;

    m_ioport = Q_NULLPTR;
    m_iodevice = Q_NULLPTR;
    m_boardInfoView = Q_NULLPTR;
    m_memoryView = Q_NULLPTR;
    m_channelsView = Q_NULLPTR;
    m_statisticsView = Q_NULLPTR;

    m_frameSizeDumpTimer.start();
    m_getScriptRunningTimer.start();
    m_getTxBufferTimer.start();
    m_getStateTimer.start();
    m_readProfileTimer.start();
    m_memoryStatsTimer.start();
    m_systemInfoTimer.start();
    m_protocolStatsTimer.start();
    m_readChannelsTimer.start();

    m_timer.start();
    m_queue = QQueue<qint64>();
    m_cameraQueue = QQueue<double>();

    m_boardPresentStringListHistory = QList<bool>();
    m_boardPresentDFUDevicesHistory = QList<bool>();
    m_nonDFUBoardPresent = false;
    m_boardPresent = false;
    m_working = false;
    m_connected = false;
    m_running = false;
    m_major = int();
    m_minor = int();
    m_patch = int();
    m_developmentCam = false;
    m_boardTypeFolder = QString();
    m_boardResourceRoot = QString();
    m_boardVendor = QString();
    m_boardFirmwareFolderAlias = QString();
    m_fullBoardType = QString();
    m_boardType = QString();
    m_boardId = QString();
    m_boardVID = 0;
    m_boardPID = 0;
    m_sensorType = QString();
    m_reconnects = int();
    m_firmwareUpdateInProgress = false;
    m_portName = QString();
    m_portPath = QString();
    m_portDriveSerialNumber = QString();
    m_formKey = QString();

    m_serialNumberFilter = QString();
    m_errorFilterRegex = QRegularExpression(QStringLiteral(
        "  File \"(.+?)\", line (\\d+).*?\n"
        "(?!Exception: IDE interrupt|KeyboardInterrupt:|  File )(.+?:.+?)\n"));
    m_errorFilterString = QString();
    m_useGetState = true;
    m_frameSizeDumpSpacing = FRAME_SIZE_DUMP_SPACING;
    m_getScriptRunningSpacing = GET_SCRIPT_RUNNING_SPACING;
    m_getTxBufferSpacing = GET_TX_BUFFER_SPACING;
    m_getStateSpacing = GET_STATE_SPACING;
    m_readProfileSpacing = READ_PROFILE_SPACING;
    m_readChannelsSpacing = READ_CHANNELS_SPACING;
    m_userChannelsPresent = false;
    m_dynamicFrameReading = true;
    m_dynamicFrameReadingLock = false;
    m_dynamicFrameReadingPending = false;

    // Timer is started on connect and stopped on disconnect.
    m_processEventsTimer = new QTimer(this);
    connect(m_processEventsTimer, &QTimer::timeout, this, &OpenMVPlugin::processEvents);
}

static QString openmvServerUserAgent()
{
    // Identify honestly as the IDE. A bare "Mozilla/5.0 (X11; Linux x86_64)" (browser
    // impersonation with no engine tokens) trips Cloudflare bot-management in front of
    // upload.openmv.io, which returns a 403 challenge at the edge before the request
    // reaches the origin -- so the Linux license check silently never arrived.
    const QString version = QStringLiteral("OpenMV-IDE/%1.%2.%3")
        .arg(IDE_VERSION_MAJOR).arg(IDE_VERSION_MINOR).arg(IDE_VERSION_RELEASE);
    if (Utils::HostOsInfo::isWindowsHost())
        return version + QStringLiteral(" (Windows NT 10.0; Win64; x64)");
    if (Utils::HostOsInfo::isMacHost())
        return version + QStringLiteral(" (Macintosh; Intel Mac OS X 10_15_7)");
    return version + QStringLiteral(" (X11; Linux x86_64)");
}

static void noShow()
{
    Core::ICore::disableShow(true);
}

static bool isNoShow()
{
    return Core::ICore::isShowDisabled();
}

static void displayError(const QString &string)
{
    if(Utils::HostOsInfo::isWindowsHost())
    {
        OMVUI::critical(Q_NULLPTR, QString(), string);
    }
    else
    {
        qCritical("%s", qPrintable(string));
    }
}

static bool removeRecursively(const Utils::FilePath &path, const QList<QString> &subFolders, QString *error)
{
    bool ok = true;

    for (const QString &subFolder : subFolders)
    {
        const Utils::Result<> res = path.pathAppended(subFolder).removeRecursively();
        ok = res.has_value();

        if(!ok)
        {
            if (error)
                *error = res.error();
            break;
        }
    }

    return ok;
}

// Defined below (near aboutToShowExamplesRecursive); used by the Examples menu builder above it.
static void mergeExampleActions(QMenu *into, const QList<QAction *> &fromActions);

static Utils::Result<Utils::FileUtils::CopyResult> copyOperator(const Utils::FilePath &src, const Utils::FilePath &dest)
{
    dest.parentDir().ensureWritableDir();

    if (!src.copyFile(dest))
    {
        return Utils::ResultError(
            Tr::tr("Could not copy file \"%1\" to \"%2\".").arg(src.toUserOutput(), dest.toUserOutput()));
    }

    return Utils::FileUtils::CopyResult::Done;
}

QUrl OpenMVPlugin::webChangelogUrl(const QString &product, int major, int minor, int patch)
{
    // Rolling-latest "dev" docs channel always has every version's page,
    // including a release that is newer than the bundled docs.
    return QUrl(QString(QStringLiteral("https://docs.openmv.io/dev/changelog/%1/v%2.%3.%4.html"))
                    .arg(product).arg(major).arg(minor).arg(patch));
}

QUrl OpenMVPlugin::localChangelogUrl(const QString &product, const QString &version)
{
    // The viewer build ships no offline docs (the html resource is stripped), so
    // point its release-notes links at the rolling-latest web docs instead.
    if(QCoreApplication::arguments().contains(QStringLiteral("-viewer_mode")))
        return QUrl(QString(QStringLiteral("https://docs.openmv.io/dev/changelog/%1/v%2.html"))
                        .arg(product, version));

    // Release notes for the currently-installed version come from the docs that
    // shipped with this IDE (works offline). Fall back to the per-product
    // changelog index if the exact version page is not in the bundle.
    Utils::FilePath page = Core::ICore::allUsersResourcePath(
        QString(QStringLiteral("html/changelog/%1/v%2.html")).arg(product, version));

    if(!page.exists())
    {
        page = Core::ICore::allUsersResourcePath(
            QString(QStringLiteral("html/changelog/%1/index.html")).arg(product));
    }

    return QUrl::fromLocalFile(page.toFSPathString());
}

void OpenMVPlugin::openUrlOrWarn(const QUrl &url)
{
    // macOS drops the "#anchor" of a local file it opens in the browser, so the
    // docs opened at the top of the page instead of at the symbol. Open a small
    // page that redirects to the full URL instead.
    if(Utils::HostOsInfo::isMacHost() && url.isLocalFile() && url.hasFragment())
    {
        const QString target = url.toString(QUrl::FullyEncoded).toHtmlEscaped();
        QFile redirect(QDir::temp().filePath(QStringLiteral("openmv-ide-docs.html")));

        if(redirect.open(QIODevice::WriteOnly | QIODevice::Truncate))
        {
            redirect.write(QStringLiteral("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                                          "<meta http-equiv=\"refresh\" content=\"0; url=%1\">"
                                          "<script>location.replace(\"%1\");</script></head><body></body></html>")
                           .arg(target).toUtf8());
            redirect.close();

            if(QDesktopServices::openUrl(QUrl::fromLocalFile(redirect.fileName())))
            {
                return;
            }
        }
    }

    if(!QDesktopServices::openUrl(url))
    {
        OMVUI::critical(Core::ICore::dialogParent(),
                              QString(),
                              Tr::tr("Failed to open: \"%L1\"").arg(url.toString()));
    }
}

Utils::Result<> OpenMVPlugin::initialize(const QStringList &arguments)
{
    m_viewerMode = arguments.contains(QStringLiteral("-viewer_mode"));

    // The viewer build ships none of these resource folders (stripped from its
    // install), so don't try to extract them into the user resources on update --
    // copyRecursively would fail on the missing source and abort startup. firmware
    // stays (the viewer keeps firmware/ROMFS recovery).
    if(m_viewerMode)
    {
        for(const QString &dir : {QStringLiteral("examples"), QStringLiteral("html"), QStringLiteral("models")})
        {
            m_resourceFoldersToCopy.removeAll(dir);
            m_resourceFoldersToDelete.removeAll(dir);
        }
    }

    if(arguments.contains(QStringLiteral("-open_serial_terminal"))
    || arguments.contains(QStringLiteral("-open_udp_client_terminal"))
    || arguments.contains(QStringLiteral("-open_udp_server_terminal"))
    || arguments.contains(QStringLiteral("-open_tcp_client_terminal"))
    || arguments.contains(QStringLiteral("-open_tcp_server_terminal")))
    {
        noShow();
    }

    ///////////////////////////////////////////////////////////////////////////

    int index_serial_number_filter = arguments.indexOf(QRegularExpression(QStringLiteral("-serial_number_filter")));
    #ifdef FORCE_SERIAL_NUMBER_FILTER
    index_serial_number_filter = -1;
    m_serialNumberFilter = QStringLiteral("FORCE_SERIAL_NUMBER_FILTER");
    #endif

    if(index_serial_number_filter != -1)
    {
        if(arguments.size() > (index_serial_number_filter + 1))
        {
            m_serialNumberFilter = arguments.at(index_serial_number_filter + 1);
        }
        else
        {
            displayError(Tr::tr("Missing argument for -serial_number_filter"));
            exit(-1);
        }
    }

    m_autoConnect = arguments.contains(QStringLiteral("-auto_connect"));
    #ifdef FORCE_AUTO_CONNECT
    m_autoConnect = true;
    #endif

    int index_auto_update = arguments.indexOf(QRegularExpression(QStringLiteral("-auto_update")));
    #ifdef FORCE_AUTO_UPDATE
    #define STRINGIFY_INTERNAL(x) #x
    #define STRINGIFY(x) STRINGIFY_INTERNAL(x)
    index_auto_update = -1;
    m_autoUpdate = QStringLiteral(STRINGIFY(FORCE_AUTO_UPDATE));
    #undef STRINGIFY
    #undef STRINGIFY_INTERNAL
    #endif

    if(index_auto_update != -1)
    {
        if(arguments.size() > (index_auto_update + 1))
        {
            m_autoUpdate = arguments.at(index_auto_update + 1);

            if((m_autoUpdate != QStringLiteral("release"))
            && (m_autoUpdate != QStringLiteral("development"))
            && (!QFileInfo(m_autoUpdate).isFile()))
            {
                displayError(Tr::tr("Invalid argument (%1) for -auto_update").arg(arguments.at(index_auto_update + 1)));
                exit(-1);
            }
        }
        else
        {
            displayError(Tr::tr("Missing argument for -auto_update"));
            exit(-1);
        }
    }

    m_autoErase = arguments.contains(QStringLiteral("-auto_erase"));
    #ifdef FORCE_AUTO_ERASE
    m_autoErase = true;
    #endif
    m_autoRun = arguments.contains(QStringLiteral("-auto_run"));
    #ifdef FORCE_AUTO_RUN
    m_autoRun = true;
    #endif
    m_disableStop = arguments.contains(QStringLiteral("-disable_stop"));
    #ifdef FORCE_DISABLE_STOP
    m_disableStop = true;
    #endif

    #ifdef FORCE_FULL_SCREEN
    if(true)
    #else
    if(arguments.contains(QStringLiteral("-full_screen")))
    #endif
    {
        connect(ExtensionSystem::PluginManager::instance(), &ExtensionSystem::PluginManager::initializationDone, this, [] {
            QAction *action = Core::ActionManager::command(Core::Constants::TOGGLE_FULLSCREEN)->action();

            if(!Core::ICore::mainWindow()->isFullScreen())
            {
                QTimer::singleShot(0, action, &QAction::trigger);
            }
        });
    }

    ///////////////////////////////////////////////////////////////////////////

    Utils::QtcSettings *settings = Core::ICore::settings();
    QSplashScreen *splashScreen = new QSplashScreen(QPixmap(Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ? QStringLiteral(DARK_SPLASH_PATH) : QStringLiteral(LIGHT_SPLASH_PATH)));
    // Show the splash on the screen the main window was last closed on. Restoring
    // the main window geometry here would corrupt it on mixed-DPI multi-display
    // systems; the real restore happens later in ICorePrivate::restoreWindowState().
    QScreen *splashScreenTarget = QGuiApplication::primaryScreen();
    const QString lastScreenName = settings->value("MainWindow/WindowScreenName").toString();
    for(QScreen *candidate : QGuiApplication::screens())
    {
        if(candidate->name() == lastScreenName)
        {
            splashScreenTarget = candidate;
            break;
        }
    }

    splashScreen->setScreen(splashScreenTarget);
    splashScreen->move(splashScreenTarget->availableGeometry().center() - splashScreen->rect().center());

    if(!qFuzzyCompare(splashScreenTarget->devicePixelRatio(), 1.0))
    {
        QPixmap hdpi = QPixmap(Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ? QStringLiteral(DARK_SPLASH_HIDPI_PATH) : QStringLiteral(LIGHT_SPLASH_HIDPI_PATH));
        hdpi.setDevicePixelRatio(2.0);
        splashScreen->setPixmap(hdpi);
    }

    connect(Core::ICore::instance(), &Core::ICore::coreOpened,
            splashScreen, &QSplashScreen::deleteLater);

    if(!isNoShow()) splashScreen->show();

    ///////////////////////////////////////////////////////////////////////////

    int major = 0;
    int minor = 0;
    int patch = 0;
    QJsonObject resourcesSettings;

    // The shared resources are updated by whichever account runs a new version first,
    // so every account needs to be able to modify what another account copied there.
    grantUsersModifyAccess(Core::ICore::allUsersResourcePath().parentDir().toFSPathString(),
                           {Core::ICore::allUsersResourcePath().toFSPathString()});

    QFile resourcesSettingsFile(Core::ICore::allUsersResourcePath(QStringLiteral("../%1.json").arg(Core::Constants::IDE_CASED_ID)).toFSPathString());

    if (resourcesSettingsFile.open(QFile::ReadOnly))
    {
        resourcesSettings = QJsonDocument::fromJson(resourcesSettingsFile.readAll()).object();
        resourcesSettingsFile.close();

        major = resourcesSettings.value(QStringLiteral(RESOURCES_MAJOR)).toInt();
        minor = resourcesSettings.value(QStringLiteral(RESOURCES_MINOR)).toInt();
        patch = resourcesSettings.value(QStringLiteral(RESOURCES_PATCH)).toInt();
    }

    bool resources_updated = false;

    #ifdef FORCE_UPDATE_RESOURCES
    if(true
    #else
    if((arguments.contains(QStringLiteral("-update_resources")))
    #endif
    || (major < IDE_VERSION_MAJOR)
    || ((major == IDE_VERSION_MAJOR) && (minor < IDE_VERSION_MINOR))
    || ((major == IDE_VERSION_MAJOR) && (minor == IDE_VERSION_MINOR) && (patch < IDE_VERSION_RELEASE)))
    {
        resourcesSettings[QStringLiteral(RESOURCES_MAJOR)] = 0;
        resourcesSettings[QStringLiteral(RESOURCES_MINOR)] = 0;
        resourcesSettings[QStringLiteral(RESOURCES_PATCH)] = 0;

        if (resourcesSettingsFile.open(QFile::WriteOnly))
        {
            QByteArray data = QJsonDocument(resourcesSettings).toJson();

            if (resourcesSettingsFile.write(data) != data.size())
            {
                resourcesSettingsFile.close();

                OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
                exit(-1);
            }

            resourcesSettingsFile.close();
        }
        else
        {
            OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
            exit(-1);
        }

        bool ok = true;

        QString error;

        if(!removeRecursively(Core::ICore::allUsersResourcePath(), m_resourceFoldersToDelete, &error))
        {
            OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
            ok = false;
        }
        else
        {
            Utils::FilePath oldUserResourcesPath = Core::ICore::userResourcePath().parentDir().pathAppended(QStringLiteral("qtcreator"));

            if(oldUserResourcesPath.exists())
            {
                if(!oldUserResourcesPath.removeRecursively())
                {
                    OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
                    ok = false;
                }
            }

            // Utils::FilePath oldUserResourcesPath2 = Core::ICore::userResourcePath();

            // if(oldUserResourcesPath2.exists())
            // {
            //     if(!oldUserResourcesPath2.removeRecursively())
            //     {
            //         OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
            //         ok = false;
            //     }
            // }

            if(ok)
            {
                for(const QString &dir : m_resourceFoldersToCopy)
                {
                    QString error;

                    if(!Utils::FileUtils::copyRecursively(Core::ICore::resourcePath(dir),
                                                          Core::ICore::allUsersResourcePath(dir),
                                                          copyOperator))

                    {
                        OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
                        ok = false;
                        break;
                    }
                }
            }
        }

        if(ok)
        {
            resourcesSettings[QStringLiteral(RESOURCES_MAJOR)] = IDE_VERSION_MAJOR;
            resourcesSettings[QStringLiteral(RESOURCES_MINOR)] = IDE_VERSION_MINOR;
            resourcesSettings[QStringLiteral(RESOURCES_PATCH)] = IDE_VERSION_RELEASE;

            if (resourcesSettingsFile.open(QFile::WriteOnly))
            {
                QByteArray data = QJsonDocument(resourcesSettings).toJson();

                if (resourcesSettingsFile.write(data) == data.size())
                {
                    resourcesSettingsFile.close();

                    resources_updated = true;
                }
                else
                {
                    resourcesSettingsFile.close();

                    OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
                    exit(-1);
                }
            }
            else
            {
                OMVUI::critical(Q_NULLPTR, QString(), Tr::tr("\n\nPlease close any programs that are viewing/editing %1's application data and then restart %1!").arg(QGuiApplication::applicationDisplayName()));
                exit(-1);
            }
        }
        else
        {
            exit(-1);
        }
    }

    // Keep backwards compatibility with old versions of OpenMV IDE.
    settings->setValue(SETTINGS_GROUP "/" RESOURCES_MAJOR,
                      resourcesSettings.value(QStringLiteral(RESOURCES_MAJOR)).toInt());
    settings->setValue(SETTINGS_GROUP "/" RESOURCES_MINOR,
                      resourcesSettings.value(QStringLiteral(RESOURCES_MINOR)).toInt());
    settings->setValue(SETTINGS_GROUP "/" RESOURCES_PATCH,
                      resourcesSettings.value(QStringLiteral(RESOURCES_PATCH)).toInt());
    settings->sync();

    ///////////////////////////////////////////////////////////////////////////

    if(!loadDocs(resources_updated, true))
    {
        exit(-1);
    }

    if(!alifSyncTools())
    {
        exit(-1);
    }

    ///////////////////////////////////////////////////////////////////////////

    // Third Party Repositories: mirror install-dir repos into the writable area
    // and enumerate them. Problems never abort startup (unlike the built-in
    // settings.json below) - a broken vendor folder must not brick the IDE.
    QStringList thirdPartyErrors;   // mirror/scan problems: noisy every startup
    QStringList thirdPartyWarnings; // merge notes (rejected boards): noisy once

    OpenMVThirdParty::mirrorInstallDirRepos(&thirdPartyErrors);
    m_thirdPartyRepos = OpenMVThirdParty::scanRepos(&thirdPartyErrors);

    // Feed the third-party repo stub directories to the Python language server as
    // jedi extra_paths so vendor .pyi stubs complete their custom firmware APIs.
    Python::Internal::PyLSClient::setExtraStubPaths(OpenMVThirdParty::stubPaths());

    ///////////////////////////////////////////////////////////////////////////

    QFile firmwareSettings(Core::ICore::allUsersResourcePath(QStringLiteral("firmware/settings.json")).toFSPathString());

    if(firmwareSettings.open(QIODevice::ReadOnly))
    {
        QJsonParseError error;

        m_firmwareSettings = QJsonDocument::fromJson(firmwareSettings.readAll(), &error);

        if(error.error == QJsonParseError::NoError)
        {
            if(!m_thirdPartyRepos.isEmpty())
            {
                m_firmwareSettings = OpenMVThirdParty::mergeFirmwareSettings(m_firmwareSettings,
                                                                             m_thirdPartyRepos,
                                                                             &m_thirdPartyOverrides,
                                                                             &thirdPartyWarnings);
            }
        }
        else
        {
            OMVUI::critical(Q_NULLPTR, QString(),
                Tr::tr("Error in parsing <user_resources>/openmvide/firmware/settings.json - %L1!"
                       "\n\nCheck the json file for errors and fix them.").
                       arg(error.errorString()));
            exit(-1);
        }
    }
    else
    {
        OMVUI::critical(Q_NULLPTR, QString(),
            Tr::tr("Error reading <user_resources>/openmvide/firmware/settings.json: %L1."
                   "\n\n%2 versions before v4.3.0 do not have this file and would have deleted it on installing resources.").
                   arg(firmwareSettings.errorString()).arg(QGuiApplication::applicationDisplayName()));
        exit(-1);
    }

    // Third Party Repositories notes: everything goes to the log each startup,
    // but the message box is "noisy once" - merge notes and override records pop
    // up only when a repo is seen for the first time (afterwards the preferences
    // page's dynamic panel is the persistent visibility mechanism). Mirror/scan
    // errors (broken repos) stay noisy every startup.
    {
        const QStringList overrideLines = OpenMVThirdParty::overrideLines(m_thirdPartyRepos, m_thirdPartyOverrides);

        const QStringList allLines = QStringList() << thirdPartyErrors << thirdPartyWarnings << overrideLines;

        for(const QString &line : allLines)
        {
            qWarning("[Third Party Repositories] %s", qPrintable(line));
        }

        QStringList noisy = thirdPartyErrors;

        if(OpenMVThirdParty::noteNewRepos(m_thirdPartyRepos))
        {
            noisy << thirdPartyWarnings << overrideLines;
        }

        if((!noisy.isEmpty()) && (!isNoShow()))
        {
            OMVUI::warning(Q_NULLPTR, Tr::tr("Third Party Repositories"), noisy.join(QStringLiteral("\n\n")));
        }
    }

    #ifdef FORCE_LIST_PORTS
    if(true)
    #else
    if(arguments.contains(QStringLiteral("-list_ports")))
    #endif
    {
        QStringList stringList;

        for(QSerialPortInfo raw_port : QSerialPortInfo::availablePorts())
        {
            MyQSerialPortInfo port(raw_port);

            if(validPort(m_firmwareSettings, QString(), port))
            {
                stringList.append(port.portName());
            }
        }

        if(Utils::HostOsInfo::isMacHost())
        {
            stringList = stringList.filter(QStringLiteral("cu"), Qt::CaseInsensitive);
        }

        QTextStream out(stdout);

        for(const QString &port : stringList)
        {
            QSerialPortInfo raw_info = QSerialPortInfo(port);
            MyQSerialPortInfo info(raw_info);

            out << QString(QStringLiteral("\"name\":\"%1\", \"description\":\"%2\", \"manufacturer\":\"%3\", \"vid\":0x%4, \"pid\":0x%5, \"serial\":\"%6\", \"location\":\"%7\""))
                   .arg(info.portName())
                   .arg(info.description())
                   .arg(info.manufacturer())
                   .arg(QString(QStringLiteral("%1").arg(info.vendorIdentifier(), 4, 16, QLatin1Char('0'))).toUpper())
                   .arg(QString(QStringLiteral("%1").arg(info.productIdentifier(), 4, 16, QLatin1Char('0'))).toUpper())
                   .arg(info.serialNumber().toUpper())
                   .arg(info.systemLocation()) << endl;
        }

        exit(0);
    }

    m_ioport = new OpenMVPluginSerialPort(QJsonDocument(m_firmwareSettings), this);
    m_iodevice = new OpenMVPluginIO(m_ioport, this);

    connect(this, &OpenMVPlugin::workingDone, this, &OpenMVPlugin::drainDeferred);

    ///////////////////////////////////////////////////////////////////////////

    loadExampleFilters(QStringLiteral("examples"));

    ///////////////////////////////////////////////////////////////////////////

    qRegisterMetaType<importDataList_t>("importDataList_t");

    // Scan examples.
    {
        QThread *thread = new QThread;
        examplesLoadFolderThread = new LoadFolderThread(Core::ICore::allUsersResourcePath(QStringLiteral("examples")).toFSPathString(), true);
        examplesLoadFolderThread->moveToThread(thread);
        m_scanExamplesTimer = new QTimer(this);

        connect(m_scanExamplesTimer, &QTimer::timeout,
                examplesLoadFolderThread, &LoadFolderThread::loadFolderSlot);

        connect(examplesLoadFolderThread, &LoadFolderThread::folderLoaded, this, [this] (const importDataList_t &output) {
            m_exampleModules = output;
        });

        connect(this, &OpenMVPlugin::destroyed,
                examplesLoadFolderThread, &LoadFolderThread::deleteLater);

        connect(examplesLoadFolderThread, &LoadFolderThread::destroyed,
                thread, &QThread::quit);

        connect(thread, &QThread::finished,
                thread, &QThread::deleteLater);

        thread->start();
    }

    // Scan documents folder.
    {
        QThread *thread = new QThread;
        documentsLoadFolderThread = new LoadFolderThread(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/OpenMV"), false);
        documentsLoadFolderThread->moveToThread(thread);
        m_scanDocumentsTimer = new QTimer(this);

        connect(m_scanDocumentsTimer, &QTimer::timeout,
                documentsLoadFolderThread, &LoadFolderThread::loadFolderSlot);

        connect(documentsLoadFolderThread, &LoadFolderThread::folderLoaded, this, [this] (const importDataList_t &output) {
            m_documentsModules = output;
        });

        connect(this, &OpenMVPlugin::destroyed,
                documentsLoadFolderThread, &LoadFolderThread::deleteLater);

        connect(documentsLoadFolderThread, &LoadFolderThread::destroyed,
                thread, &QThread::quit);

        connect(thread, &QThread::finished,
                thread, &QThread::deleteLater);

        thread->start();
    }

    ///////////////////////////////////////////////////////////////////////////

    int index_form_key = arguments.indexOf(QRegularExpression(QStringLiteral("-form_key")));
    #ifdef FORCE_FORM_KEY
    index_form_key = -1;
    m_formKey = FORCE_FORM_KEY;
    #endif

    if(index_form_key != -1)
    {
        if(arguments.size() > (index_form_key + 1))
        {
            m_formKey = arguments.at(index_form_key + 1);
        }
        else
        {
            displayError(Tr::tr("Missing argument for -form_key"));
            exit(-1);
        }
    }

    int index_form_key_dialog = arguments.indexOf(QRegularExpression(QStringLiteral("-form_key_dialog")));
    #if !defined(FORCE_FORM_KEY) && defined(FORCE_FORM_KEY_DIALOG)
    index_form_key_dialog = 0;
    #endif

    if((!isNoShow()) && (index_form_key == -1) && (index_form_key_dialog != -1))
    {

        bool formkeyOk;
        QString formKey = OMVUI::getText(splashScreen,
            Tr::tr("Form Key"), Tr::tr("Please enter the form key"),
            QLineEdit::Normal, settings->value(SETTINGS_GROUP "/" LAST_FORM_KEY).toString(), &formkeyOk,
            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint));

        if(formkeyOk && (!formKey.isEmpty()))
        {
            m_formKey = formKey;
            settings->setValue(SETTINGS_GROUP "/" LAST_FORM_KEY, formKey);
        }
        else
        {
            exit(-1);
        }
    }

    // MCP tools before the server can be reached: the registry buffers them, so
    // this works whether or not the mcpserver plugin has initialized yet.
    registerMcpTools();

    return Utils::ResultOk;
}

// The left strip is the mode tabs (Edit, AI, Settings) plus the camera
// buttons. Viewer mode hides the strip altogether (see below) and has no AI
// mode; Settings there is a mode too, so Escape is its way out everywhere.
void OpenMVPlugin::setupModes()
{
    if(!m_viewerMode)
    {
        // Core applies the saved selector style in its own extensionsInitialized(),
        // which runs after ours: set the style a tick later.
        QTimer::singleShot(0, this, [] { Core::ModeManager::setModeStyle(Core::ModeManager::Style::IconsAndText); });

        m_aiMode = new OpenMVAIMode(this);
        m_aiMode->setChatWidget(AcpClient::chatWidget());

        // Remember the mode (Edit, AI or Preferences) so the next launch opens in
        // it; restored at the end of delayedInitialize(). Written on each switch
        // (in memory; saved with the other settings at exit), but not before the
        // restore: startup switches to Edit by itself (opening the first script,
        // restoring the session), which would overwrite the saved mode first.
        m_startupMode = Utils::Id::fromSetting(Core::ICore::settings()->value(SETTINGS_GROUP "/" LAST_MODE));
        // Start in it right away, so there's no flash of Edit first: just before
        // the window shows (other plugins may switch modes while they start up);
        // the startup steps that switch to Edit later are told not to.
        connect(Core::ICore::instance(), &Core::ICore::coreAboutToOpen, this, [this] {
            if(m_startupMode.isValid())
                Core::ModeManager::activateMode(m_startupMode);
        });
        connect(Core::ModeManager::instance(), &Core::ModeManager::currentModeChanged,
                this, [this](Utils::Id mode) {
            if(m_modeRestored)
                Core::ICore::settings()->setValue(SETTINGS_GROUP "/" LAST_MODE, mode.toSetting());
        });

        // Preferences is a mode on the strip, so the Edit menu doesn't repeat
        // it (its shortcut still works). Viewer mode has no strip and keeps it,
        // and macOS keeps it in the application menu where it's expected.
        if(!Utils::HostOsInfo::isMacHost())
        {
            QMenu *editMenu = Core::ActionManager::actionContainer(Core::Constants::M_EDIT)->menu();
            QAction *optionsAction = Core::ActionManager::command(Core::Constants::OPTIONS)->action();
            connect(editMenu, &QMenu::aboutToShow, this, [optionsAction] { optionsAction->setVisible(false); });
        }
    }

    QAction *leaveSettings = new QAction(Tr::tr("Leave Settings"), this);
    Core::Command *leaveSettingsCommand = Core::ActionManager::registerAction(leaveSettings, Utils::Id("OpenMV.LeaveSettingsMode"), Core::Context(Core::Constants::C_SETTINGS_MODE));
    // Esc leaves Preferences through Core's "Return to Editor" (see
    // ICorePrivate::setFocusToEditor()); a second Esc action made the key ambiguous.
    // leaveSettingsCommand->setDefaultKeySequence(QKeySequence(Qt::Key_Escape));
    Q_UNUSED(leaveSettingsCommand)
    connect(leaveSettings, &QAction::triggered, this, [] { Core::ModeManager::activatePreviousMode(); });
}

void OpenMVPlugin::extensionsInitialized()
{
    setupModes();


    if(!m_viewerMode)
    {
        connect(Core::ActionManager::command(Core::Constants::NEW_FILE)->action(), &QAction::triggered, this, [this] {
            Core::EditorManager::cutForwardNavigationHistory();
            Core::EditorManager::addCurrentPositionToNavigationHistory();
            QString titlePattern = Tr::tr("untitled_$.py");

            QByteArray data =
            QStringLiteral("# Untitled - By: %1 - %2\n"
                           "\n"
                           "import csi\n"
                           "import time\n"
                           "\n"
                           "csi0 = csi.CSI()\n"
                           "csi0.reset()\n"
                           "csi0.pixformat(csi.RGB565)\n"
                           "csi0.framesize(csi.VGA)\n"
                           "csi0.snapshot(time=2000)\n"
                           "\n"
                           "clock = time.clock()\n"
                           "\n"
                           "while True:\n"
                           "    clock.tick()\n"
                           "    img = csi0.snapshot()\n"
                           "    print(clock.fps())\n").arg(Utils::Environment::systemEnvironment().toDictionary().userName(), QDate::currentDate().toString()).toUtf8();

            // The script opened at startup doesn't switch to Edit when the IDE is
            // reopening in another mode (see setupModes()).
            const Core::EditorManager::OpenEditorFlags modeFlags =
                ((!m_modeRestored) && m_startupMode.isValid() && (m_startupMode != Core::Constants::MODE_EDIT))
                    ? Core::EditorManager::DoNotSwitchToEditMode : Core::EditorManager::NoFlags;

            TextEditor::BaseTextEditor *editor = qobject_cast<TextEditor::BaseTextEditor *>(
                Core::EditorManager::openEditorWithContents("PythonEditor.PythonEditor", &titlePattern, fixScriptForSensor(data, false, true), QString(), modeFlags));

            if(editor)
            {
                QTemporaryFile file(QDir::tempPath() + QDir::separator() + QString(editor->document()->displayName()).replace(QStringLiteral(".py"), QStringLiteral("_XXXXXX.py")));

                if(file.open())
                {
                    if(file.write(data) == data.size())
                    {
                        file.setAutoRemove(false);
                        file.close();

                        editor->document()->setProperty("diffFilePath", QFileInfo(file).canonicalFilePath());
                        Core::EditorManager::addCurrentPositionToNavigationHistory();
                        editor->editorWidget()->configureGenericHighlighter();
                        Core::EditorManager::activateEditor(editor, modeFlags);

                        QTimer::singleShot(0, this, [this, editor, data] () {
                            QString filePath = tempFileForPythonEditor(data, editor->document()->displayName());

                            if(!filePath.isEmpty())
                            {
                                editor->document()->setTemporary(true);
                                editor->document()->setFilePath(Utils::FilePath::fromString(filePath));
                                emit qobject_cast<TextEditor::TextDocument *>(editor->document())->openFinishedSuccessfully();
                            }
                        });
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("New File"),
                            Tr::tr("Can't open the new file!"));
                    }
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("New File"),
                        Tr::tr("Can't open the new file!"));
                }
            }
            else
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("New File"),
                    Tr::tr("Can't open the new file!"));
            }
        });

        Core::ActionContainer *filesMenu = Core::ActionManager::actionContainer(Core::Constants::M_FILE);

        Core::ActionContainer *documentsFolder = Core::ActionManager::createMenu(Utils::Id("OpenMV.DocumentsFolder"));
        filesMenu->addMenu(Core::ActionManager::actionContainer(Core::Constants::M_FILE_RECENTFILES), documentsFolder);
        documentsFolder->menu()->setTitle(Tr::tr("Documents Folder"));
        documentsFolder->setOnAllDisabledBehavior(Core::ActionContainer::Show);
        connect(filesMenu->menu(), &QMenu::aboutToShow, this, [this, documentsFolder] {
            documentsFolder->menu()->clear();
            QMultiMap<QString, QAction *> actions = aboutToShowExamplesRecursive(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/OpenMV"), documentsFolder->menu(), true);

            if(actions.isEmpty())
            {
                QAction *action = new QAction(Tr::tr("Add some code to \"%L1\"").arg(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/OpenMV")), documentsFolder->menu());
                action->setDisabled(true);
                documentsFolder->menu()->addAction(action);
            }
            else
            {
                documentsFolder->menu()->addActions(actions.values());
            }
        });

        Core::ActionContainer *examplesMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.Examples"));
        filesMenu->addMenu(Core::ActionManager::actionContainer(Core::Constants::M_FILE_RECENTFILES), examplesMenu);
        examplesMenu->menu()->setTitle(Tr::tr("Examples"));
        examplesMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
        connect(filesMenu->menu(), &QMenu::aboutToShow, this, [this, examplesMenu] {
            examplesMenu->menu()->clear();

            if((!m_enableFilteringExamplesAction->isChecked()) || m_connected)
            {
                // Build the base (OpenMV) examples menu, then overlay each
                // third-party repo that ships examples, merging by category.
                // Repos are applied lowest priority first (m_thirdPartyRepos is
                // highest first) so the highest-priority version wins a same-name
                // collision -- matching the firmware override rule.
                QMultiMap<QString, QAction *> actions = aboutToShowExamplesRecursive(Core::ICore::allUsersResourcePath(devResourceFolder(QStringLiteral("examples"))).toFSPathString(), examplesMenu->menu());
                examplesMenu->menu()->addActions(actions.values());

                for(auto it = m_thirdPartyRepos.crbegin(); it != m_thirdPartyRepos.crend(); ++it)
                {
                    Utils::FilePath examplesDir = it->writablePath.pathAppended(QStringLiteral("examples"));

                    if(examplesDir.exists())
                    {
                        // Build this repo's examples parented to the persistent Examples
                        // menu (so they are reclaimed by its clear() on the next open),
                        // then overlay them onto what's already there.
                        QMultiMap<QString, QAction *> vendorActions = aboutToShowExamplesRecursive(examplesDir.toFSPathString(), examplesMenu->menu());
                        mergeExampleActions(examplesMenu->menu(), vendorActions.values());
                    }
                }

                if(examplesMenu->menu()->isEmpty())
                {
                    QAction *action = new QAction(Tr::tr("No examples found for your board"), examplesMenu->menu());
                    action->setDisabled(true);
                    examplesMenu->menu()->addAction(action);
                }
            }
            else
            {
                QAction *action = new QAction(Tr::tr("Connect to your board first to see examples"), examplesMenu->menu());
                action->setDisabled(true);
                examplesMenu->menu()->addAction(action);
            }
        });
    }
    else
    {
        // Keep the File and Edit menus, but show only Exit and Preferences
        // respectively. Re-applied on aboutToShow so items added by other plugins
        // (or re-shown by editor-context changes) stay hidden.
        QMenu *fileMenu = Core::ActionManager::actionContainer(Core::Constants::M_FILE)->menu();
        QAction *exitAction = Core::ActionManager::command(Core::Constants::EXIT)->action();
        connect(fileMenu, &QMenu::aboutToShow, this, [fileMenu, exitAction] {
            const QList<QAction *> actions = fileMenu->actions();
            for(QAction *action : actions) action->setVisible(action == exitAction);
        });

        QMenu *editMenu = Core::ActionManager::actionContainer(Core::Constants::M_EDIT)->menu();
        QAction *optionsAction = Core::ActionManager::command(Core::Constants::OPTIONS)->action();
        connect(editMenu, &QMenu::aboutToShow, this, [editMenu, optionsAction] {
            const QList<QAction *> actions = editMenu->actions();
            for(QAction *action : actions) action->setVisible(action == optionsAction);
        });

        // Filtering the menus doesn't disable the commands' keyboard shortcuts, so
        // clear the authoring shortcuts too (Ctrl+N would open a file into the hidden
        // editor, Ctrl+S save it, Ctrl+Z/X/V edit it, etc.). Copy/Select All/Find are
        // left bound -- they're read-only and useful on the serial terminal.
        const Utils::Id editingCommands[] = {
            Core::Constants::NEW_FILE, Core::Constants::OPEN, Core::Constants::SAVE,
            Core::Constants::SAVEAS, Core::Constants::PRINT, Core::Constants::CLOSE,
            Core::Constants::CLOSE_ALTERNATIVE, // Ctrl+F4 duplicate of CLOSE (Windows only)
            Core::Constants::CLOSEALL, Core::Constants::UNDO, Core::Constants::REDO,
            Core::Constants::CUT, Core::Constants::PASTE, Core::Constants::GOTO,
        };
        for(const Utils::Id &id : editingCommands)
        {
            if(Core::Command *cmd = Core::ActionManager::command(id))
            {
                // Clear the DEFAULT sequences too: ActionManager persists any command
                // whose current sequences differ from its defaults into the shared
                // settings file on shutdown ("KeyboardShortcutsV2/<id> = ''"), which
                // permanently killed Ctrl+S/N/Z/... in the non-viewer IDE after one
                // viewer run. With both cleared they compare equal, nothing persists,
                // and a stale cleared entry from before this fix gets removed.
                cmd->setDefaultKeySequences({});
                cmd->setKeySequences({});
            }
        }
    }

    Core::ActionContainer *toolsMenu = Core::ActionManager::actionContainer(Core::Constants::M_TOOLS);
    Core::ActionContainer *windowMenu = Core::ActionManager::actionContainer(Core::Constants::M_WINDOW);
    Core::ActionContainer *helpMenu = Core::ActionManager::actionContainer(Core::Constants::M_HELP);

    m_bootloaderAction = new QAction(Tr::tr("Load Custom Firmware"), this);
    Core::Command *bootloaderCommand = Core::ActionManager::registerAction(m_bootloaderAction, Utils::Id("OpenMV.Bootloader"));
    bootloaderCommand->setDefaultKeySequence(QKeySequence(Tr::tr("Ctrl+Shift+L")));
    toolsMenu->addAction(bootloaderCommand);
    connect(m_bootloaderAction, &QAction::triggered, this, &OpenMVPlugin::bootloaderClicked);

    m_eraseAction = new QAction(Tr::tr("Erase Internal FAT File System"), this);
    Core::Command *eraseCommand = Core::ActionManager::registerAction(m_eraseAction, Utils::Id("OpenMV.Erase"));
    eraseCommand->setDefaultKeySequence(QKeySequence(Tr::tr("Ctrl+Shift+E")));
    toolsMenu->addAction(eraseCommand);
    connect(m_eraseAction, &QAction::triggered, this, [this] {
        if(OMVUI::warning(Core::ICore::dialogParent(),
            Tr::tr("Erase Internal FAT File System"),
            Tr::tr("Are you sure you want to erase your OpenMV Cam's internal FAT file system?"),
            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes)
        == QMessageBox::Yes) connectClicked(true, QString(), true, true);
    });

    toolsMenu->addSeparator();

    // ROM File System. In viewer mode the only supported operations are loading a
    // provided image and resetting, so those two are promoted directly into the
    // Tools menu (no submenu, no extra divider). The full editor submenu -- with
    // New (author from scratch) and Edit ROMFS on Cam (suck it out and edit) -- is
    // for the normal IDE; sucking a ROMFS off a camera isn't a maintenance task.
    Core::ActionContainer *romFsMenu = toolsMenu;
    if(!m_viewerMode)
    {
        Core::ActionContainer *romFsSubmenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.ROMFSMenu"));
        romFsSubmenu->menu()->setTitle(Tr::tr("ROM File System"));
        toolsMenu->addMenu(romFsSubmenu);
        romFsMenu = romFsSubmenu;

        QAction *newRomfsAction = new QAction(Tr::tr("New ROMFS File"), this);
        Core::Command *newRomfsCommand = Core::ActionManager::registerAction(newRomfsAction, Utils::Id("OpenMV.NewROMFS"));
        romFsMenu->addAction(newRomfsCommand);
        connect(newRomfsAction, &QAction::triggered, this,  [this] { OpenMVPlugin::editRomfsClicked(false, true); });
    }

    // In viewer mode this is "Load ROMFS Image" and short-circuits to a load-only
    // flow (see editRomfsClicked); in the IDE it's the full "Open ROMFS File" editor.
    QAction *openRomfsAction = new QAction(m_viewerMode ? Tr::tr("Load ROMFS onto OpenMV Cam") : Tr::tr("Open ROMFS File"), this);
    Core::Command *openRomfsCommand = Core::ActionManager::registerAction(openRomfsAction, Utils::Id("OpenMV.OpenROMFS"));
    romFsMenu->addAction(openRomfsCommand);
    connect(openRomfsAction, &QAction::triggered, this,  [this] { OpenMVPlugin::editRomfsClicked(); });

    if(!m_viewerMode)
    {
        romFsMenu->addSeparator();

        QAction *editRomfsAction = new QAction(Tr::tr("Edit ROMFS on OpenMV Cam"), this);
        Core::Command *editRomfsCommand = Core::ActionManager::registerAction(editRomfsAction, Utils::Id("OpenMV.EditROMFS"));
        romFsMenu->addAction(editRomfsCommand);
        connect(editRomfsAction, &QAction::triggered, this, [this] { OpenMVPlugin::editRomfsClicked(true); });
    }

    QAction *resetRomfsAction = new QAction(Tr::tr("Reset ROMFS on OpenMV Cam"), this);
    Core::Command *resetRomfsCommand = Core::ActionManager::registerAction(resetRomfsAction, Utils::Id("OpenMV.ResetROMFS"));
    romFsMenu->addAction(resetRomfsCommand);
    connect(resetRomfsAction, &QAction::triggered, this, [this] { OpenMVPlugin::resetRomfsClicked(); });

    toolsMenu->addSeparator();

    m_autoReconnectAction = new QAction(Tr::tr("Auto Reconnect to OpenMV Cam"), this);
    m_autoReconnectAction->setToolTip(Tr::tr("When Auto Reconnect is enabled %1 will automatically reconnect to your OpenMV if detected.").arg(QGuiApplication::applicationDisplayName()));
    Core::Command *autoReconnectCommand = Core::ActionManager::registerAction(m_autoReconnectAction, Utils::Id("OpenMV.AutoReconnect"));
    toolsMenu->addAction(autoReconnectCommand);
    m_autoReconnectAction->setCheckable(true);
    m_autoReconnectAction->setChecked(m_autoConnect);
    m_autoReconnectAction->setDisabled(m_autoConnect);

    m_stopOnConnectDiconnectionAction = new QAction(Tr::tr("Stop Script on Connect/Disconnect"), this);
    m_stopOnConnectDiconnectionAction->setToolTip(Tr::tr("Stop the script on Connect or Disconnect (note that the IDE disconnects on close if connected)."));
    Core::Command *stopOnConnectDiconnectionCommand = Core::ActionManager::registerAction(m_stopOnConnectDiconnectionAction, Utils::Id("OpenMV.StopOnConnectDisconnect"));
    toolsMenu->addAction(stopOnConnectDiconnectionCommand);
    m_stopOnConnectDiconnectionAction->setCheckable(true);
    // Default off in viewer mode (connecting to watch shouldn't kill the running
    // app); still user-toggleable and persisted. m_disableStop forces it off.
    m_stopOnConnectDiconnectionAction->setChecked((!m_disableStop) && (!m_viewerMode));
    m_stopOnConnectDiconnectionAction->setDisabled(m_disableStop);

    m_enableSyncingImportsAction = new QAction(Tr::tr("Sync Imports between OpenMV Cam and Documents Folder"), this);
    m_enableSyncingImportsAction->setToolTip(Tr::tr("Syncs libraries between your OpenMV Cam and Documents Folder automatically."));
    Core::Command *enableSyncingImportsCommand = Core::ActionManager::registerAction(m_enableSyncingImportsAction, Utils::Id("OpenMV.EnableSyncingImports"));
    toolsMenu->addAction(enableSyncingImportsCommand);
    m_enableSyncingImportsAction->setCheckable(true);
    m_enableSyncingImportsAction->setChecked(false);
    m_enableSyncingImportsAction->setDisabled(false);
    connect(m_enableSyncingImportsAction, &QAction::toggled, this, [this] (bool checked) {
        if (checked)
        {
            m_scanExamplesTimer->start(FOLDER_SCAN_TIME);
            m_scanDocumentsTimer->start(FOLDER_SCAN_TIME);

            QTimer::singleShot(0, examplesLoadFolderThread, &LoadFolderThread::loadFolderSlot);
            QTimer::singleShot(0, documentsLoadFolderThread, &LoadFolderThread::loadFolderSlot);
        }
        else
        {
            m_scanExamplesTimer->stop();
            m_scanDocumentsTimer->stop();
        }
    });
    // DISABLED
    m_enableSyncingImportsAction->setVisible(false);

    m_enableFilteringExamplesAction = new QAction(Tr::tr("Filter examples by board and sensor type"), this);
    m_enableFilteringExamplesAction->setToolTip(Tr::tr("Only show examples that are relevant for your board and sensor type."));
    Core::Command *enableFilteringExamplesCommand = Core::ActionManager::registerAction(m_enableFilteringExamplesAction, Utils::Id("OpenMV.EnableFilteringExamples"));
    toolsMenu->addAction(enableFilteringExamplesCommand);
    m_enableFilteringExamplesAction->setCheckable(true);
    m_enableFilteringExamplesAction->setChecked(true);
    m_enableFilteringExamplesAction->setDisabled(false);

    toolsMenu->addSeparator();

    m_openDriveFolderAction = new QAction(Tr::tr("Open OpenMV Cam Drive folder"), this);
    m_openDriveFolderCommand = Core::ActionManager::registerAction(m_openDriveFolderAction, Utils::Id("OpenMV.OpenDriveFolder"));
    toolsMenu->addAction(m_openDriveFolderCommand);
    m_openDriveFolderAction->setEnabled(false);
    connect(m_openDriveFolderAction, &QAction::triggered, this, [this] {Core::FileUtils::showInGraphicalShell(Utils::FilePath::fromString(m_portPath).pathAppended(Utils::HostOsInfo::isWindowsHost() ? QStringLiteral("") : QStringLiteral(".openmv_disk"))); });

    // WiFi Debugging: create or edit the on-cam boot.py that brings the network up on boot and bridges
    // the debug protocol over UDP. Writes to the cam's USB drive, so it's gated like the other drive
    // actions (enabled once a drive is found). It's created and added unconditionally (the gating
    // references it), then hidden in viewer mode -- writing boot.py isn't a read-only viewer op.
    m_editWifiDebugAction = new QAction(Tr::tr("Edit boot.py for WiFi Debugging"), this);
    m_editWifiDebugCommand = Core::ActionManager::registerAction(m_editWifiDebugAction, Utils::Id("OpenMV.EditWiFiDebugBootPy"));
    toolsMenu->addAction(m_editWifiDebugCommand);
    m_editWifiDebugAction->setEnabled(false);
    m_editWifiDebugAction->setVisible(!m_viewerMode);
    connect(m_editWifiDebugAction, &QAction::triggered, this, [this] {
        editWifiDebugBootPy(m_portPath, m_portDriveSerialNumber,
            [this] (const QString &p, const QByteArray &d, QString *e) { return writeFileToDriveAndFlush(p, d, e); });
    });
    // DISABLED: waiting on firmware that carries micropython PR 19467 (the one-arg
    // schedule(kbd_intr) special case the agent's Stop path uses) and re-init support in
    // omv_protocol_init(). Verified working on firmware with the PR cherry-picked;
    // re-enable once released firmware carries them.
    m_editWifiDebugAction->setVisible(false);

    m_saveAction = new QAction(Tr::tr("Save open script to OpenMV Cam (as main.py)"), this);
    m_saveCommand = Core::ActionManager::registerAction(m_saveAction, Utils::Id("OpenMV.Save"));
    toolsMenu->addAction(m_saveCommand);
    m_saveAction->setEnabled(false);
    connect(m_saveAction, &QAction::triggered, this, &OpenMVPlugin::saveScript);

    m_resetAction = new QAction(Tr::tr("Reset OpenMV Cam"), this);
    m_resetCommand = Core::ActionManager::registerAction(m_resetAction, Utils::Id("OpenMV.Reset"));
    toolsMenu->addAction(m_resetCommand);
    m_resetAction->setEnabled(false);
    connect(m_resetAction, &QAction::triggered, this, [this] {disconnectClicked(true);});

    m_enterBootloaderAction = new QAction(Tr::tr("Force enter OpenMV Cam bootloader"), this);
    m_enterBootloaderCommand = Core::ActionManager::registerAction(m_enterBootloaderAction, Utils::Id("OpenMV.EnterBootloader"));
    toolsMenu->addAction(m_enterBootloaderCommand);
    m_enterBootloaderAction->setEnabled(false);
    connect(m_enterBootloaderAction, &QAction::triggered, this, [this] {disconnectClicked(true, true);});

    m_developmentReleaseAction = new QAction(Tr::tr("Install the Latest Development Release"), this);
    m_developmentReleaseCommand = Core::ActionManager::registerAction(m_developmentReleaseAction, Utils::Id("OpenMV.InstallTheLatestDevelopmentRelease"));
    toolsMenu->addAction(m_developmentReleaseCommand);
    m_developmentReleaseAction->setEnabled(false);
    connect(m_developmentReleaseAction, &QAction::triggered, this, &OpenMVPlugin::installTheLatestDevelopmentRelease);

    // Settings Editor: a JSON-driven config GUI. Useful in viewer mode too, but there only for
    // opening/editing an existing config -- authoring a new one ("Create Default Config") is a
    // developer tool. So viewer mode gets a single self-describing action instead of the submenu.
    toolsMenu->addSeparator();
    if (m_viewerMode) {
        QAction *openConfigAction = new QAction(Tr::tr("Open OpenMV Cam Settings Config File"), this);
        Core::Command *openConfigCommand = Core::ActionManager::registerAction(openConfigAction, Utils::Id("OpenMV.OpenConfigFile"));
        toolsMenu->addAction(openConfigCommand);
        connect(openConfigAction, &QAction::triggered, this, [this] {
            settingsEditorAction(m_portPath, [this] (const QString &p, const QByteArray &d, QString *e) { return writeFileToDriveAndFlush(p, d, e); });
        });
    } else {
        Core::ActionContainer *settingsEditorMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.SettingsEditorMenu"));
        settingsEditorMenu->menu()->setTitle(Tr::tr("OpenMV Cam Settings Editor"));
        settingsEditorMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
        toolsMenu->addMenu(settingsEditorMenu);

        QAction *createDefaultConfigActionItem = new QAction(Tr::tr("Create Default Config"), this);
        Core::Command *createDefaultConfigCommand = Core::ActionManager::registerAction(createDefaultConfigActionItem, Utils::Id("OpenMV.CreateDefaultConfig"));
        settingsEditorMenu->addAction(createDefaultConfigCommand);
        connect(createDefaultConfigActionItem, &QAction::triggered, this, [this] {
            createDefaultConfigAction(m_portPath, [this] (const QString &p, const QByteArray &d, QString *e) { return writeFileToDriveAndFlush(p, d, e); });
        });

        QAction *openConfigAction = new QAction(Tr::tr("Open Config File"), this);
        Core::Command *openConfigCommand = Core::ActionManager::registerAction(openConfigAction, Utils::Id("OpenMV.OpenConfigFile"));
        settingsEditorMenu->addAction(openConfigCommand);
        connect(openConfigAction, &QAction::triggered, this, [this] {
            settingsEditorAction(m_portPath, [this] (const QString &p, const QByteArray &d, QString *e) { return writeFileToDriveAndFlush(p, d, e); });
        });
    }

    // MicroPython Tools are PC-side scripting utilities, not part of the read-only viewer,
    // so the submenu is left out in viewer mode. It shares the section divider above with
    // the Settings Editor (no separator between the two).
    if(!m_viewerMode)
    {
        Core::ActionContainer *microPythonToolsMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.MicroPythonMenu"));
        microPythonToolsMenu->menu()->setTitle(Tr::tr("MicroPython Tools"));
        toolsMenu->addMenu(microPythonToolsMenu);

        // Same as "Copy/Convert Python File" below, but the source is the current
        // editor buffer instead of a file picked from disk. Listed above it.
        QAction *copyEditorScriptAction = new QAction(Tr::tr("Copy/Convert Current Script"), this);
        Core::Command *copyEditorScriptCommand = Core::ActionManager::registerAction(copyEditorScriptAction, Utils::Id("OpenMV.CopyEditorScript"));
        microPythonToolsMenu->addAction(copyEditorScriptCommand);
        // Enable this only when there's a script in the editor to copy; the menu
        // refreshes the state each time it is shown (so no error dialog is needed).
        connect(microPythonToolsMenu->menu(), &QMenu::aboutToShow, this, [copyEditorScriptAction] {
            Core::IEditor *editor = Core::EditorManager::currentEditor();
            copyEditorScriptAction->setEnabled(editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false);
        });
        connect(copyEditorScriptAction, &QAction::triggered, this, [this] {
            Utils::QtcSettings *settings = Core::ICore::settings();

            QJsonObject boardSettings = getBoardSettings(Tr::tr("Copy/Convert Current Script"), settings);

            if (boardSettings.isEmpty())
            {
                return;
            }

            // The action is disabled unless the current editor holds a non-empty script
            // (see the MicroPython Tools aboutToShow handler), so just bail quietly here.
            Core::IEditor *editor = Core::EditorManager::currentEditor();

            if (!(editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false))
            {
                return;
            }

            // convertScript() works on a file path, so stage the editor buffer to a temp
            // .py. The QTemporaryFile stays in scope for the whole operation, so the file
            // persists while mpy-cross (and the final copy, when "just copy" returns this
            // same path) read it, then auto-removes at the end. baseName drives the default
            // save name below; the temp file's unique name stays internal.
            QString baseName = QFileInfo(editor->document()->displayName()).completeBaseName();
            if (baseName.isEmpty()) baseName = QStringLiteral("untitled");

            QTemporaryFile srcFile(QDir::tempPath() + QDir::separator() + baseName + QStringLiteral("_XXXXXX.py"));
            if ((!srcFile.open())
             || (srcFile.write(editor->document()->contents()) != editor->document()->contents().size()))
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Copy/Convert Current Script"),
                    Tr::tr("Unable to stage the current script!"));
                return;
            }
            srcFile.close(); // release the handle so mpy-cross / the copy can read it (file stays until scope end)
            QString src = srcFile.fileName();

            QString convertedSrc = convertScript(boardSettings, src, settings);

            if (convertedSrc.isEmpty())
            {
                return;
            }

            for (;;)
            {
                QString dst = OMVUI::getSaveFileName(Core::ICore::dialogParent(), Tr::tr("Copy/Convert Current Script"),
                    m_portPath.isEmpty()
                    ? (settings->value(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_NO_CAM_PATH, QString(QDir::homePath())).toString() + QDir::separator() + baseName + QChar('.') + QFileInfo(convertedSrc).suffix())
                    : (settings->value(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_WITH_CAM_PATH, QString(m_portPath)).toString() + QDir::separator() + baseName + QChar('.') + QFileInfo(convertedSrc).suffix()));

                if (dst.isEmpty())
                {
                    return;
                }

                // Only a *compiled* main/boot is a problem: main.py/boot.py auto-run fine,
                // but the cam never auto-runs a .mpy, so main.mpy/boot.mpy silently won't run.
                QString dstBase = QFileInfo(dst).completeBaseName();

                if (((dstBase.compare(QStringLiteral("main"), Qt::CaseInsensitive) == 0)
                  || (dstBase.compare(QStringLiteral("boot"), Qt::CaseInsensitive) == 0))
                 && (QFileInfo(dst).suffix().compare(QStringLiteral("mpy"), Qt::CaseInsensitive) == 0))
                {
                    int answer = OMVUI::question(Core::ICore::dialogParent(),
                        Tr::tr("Copy/Convert Current Script"),
                        Tr::tr("\"%L1\" won't auto-run: your OpenMV Cam only auto-runs main.py/boot.py "
                               "source files, never a compiled .mpy.\n\n"
                               "Would you like to choose a different name?").arg(QFileInfo(dst).fileName()),
                        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);

                    if (answer == QMessageBox::Yes)
                    {
                        continue; // re-open the save dialog so they can rename
                    }
                    else if (answer != QMessageBox::No)
                    {
                        return; // Cancel
                    }
                    // No -> save under the reserved name anyway
                }

                if ((!QFile(dst).exists()) || QFile::remove(dst))
                {
                    if (QFile::copy(convertedSrc, dst))
                    {
                        if (m_portPath.isEmpty())
                            settings->setValue(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_NO_CAM_PATH, QFileInfo(dst).path());
                        else
                            settings->setValue(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_WITH_CAM_PATH, QFileInfo(dst).path());
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("Copy/Convert Current Script"),
                            QObject::tr("Unable to overwrite output file!"));
                    }
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Copy/Convert Current Script"),
                        QObject::tr("Unable to overwrite output file!"));
                }

                break;
            }
        });

        QAction *copyScriptAction = new QAction(Tr::tr("Copy/Convert Python File"), this);
        Core::Command *copyScriptCommand = Core::ActionManager::registerAction(copyScriptAction, Utils::Id("OpenMV.CopyScript"));
        microPythonToolsMenu->addAction(copyScriptCommand);
        connect(copyScriptAction, &QAction::triggered, this, [this] {
            Utils::QtcSettings *settings = Core::ICore::settings();

            QJsonObject boardSettings = getBoardSettings(Tr::tr("Copy/Convert Python File"), settings);

            if (boardSettings.isEmpty())
            {
                return;
            }

            QString src = OMVUI::getOpenFileName(Core::ICore::dialogParent(), Tr::tr("Copy/Convert Python File"),
                                                       settings->value(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_OPEN_PATH,
                                                                      QDir::homePath()).toString());

            if (!src.isEmpty())
            {
                QString convertedSrc = convertScript(boardSettings, src, settings);

                if (convertedSrc.isEmpty())
                {
                    return;
                }

                for (;;)
                {
                    QString dst = OMVUI::getSaveFileName(Core::ICore::dialogParent(), QObject::tr("Copy/Convert Python File"),
                        m_portPath.isEmpty()
                        ? (settings->value(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_NO_CAM_PATH, QString(QDir::homePath())).toString() + QDir::separator() + QFileInfo(src).baseName() + QChar('.') + QFileInfo(convertedSrc).suffix())
                        : (settings->value(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_WITH_CAM_PATH, QString(m_portPath)).toString() + QDir::separator() + QFileInfo(src).baseName() + QChar('.') + QFileInfo(convertedSrc).suffix()));

                    if (dst.isEmpty())
                    {
                        return;
                    }

                    // Only a *compiled* main/boot is a problem: main.py/boot.py auto-run fine,
                    // but the cam never auto-runs a .mpy, so main.mpy/boot.mpy silently won't run.
                    QString dstBase = QFileInfo(dst).completeBaseName();

                    if (((dstBase.compare(QStringLiteral("main"), Qt::CaseInsensitive) == 0)
                      || (dstBase.compare(QStringLiteral("boot"), Qt::CaseInsensitive) == 0))
                     && (QFileInfo(dst).suffix().compare(QStringLiteral("mpy"), Qt::CaseInsensitive) == 0))
                    {
                        int answer = OMVUI::question(Core::ICore::dialogParent(),
                            Tr::tr("Copy/Convert Python File"),
                            Tr::tr("\"%L1\" won't auto-run: your OpenMV Cam only auto-runs main.py/boot.py "
                                   "source files, never a compiled .mpy.\n\n"
                                   "Would you like to choose a different name?").arg(QFileInfo(dst).fileName()),
                            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);

                        if (answer == QMessageBox::Yes)
                        {
                            continue; // re-open the save dialog so they can rename
                        }
                        else if (answer != QMessageBox::No)
                        {
                            return; // Cancel
                        }
                        // No -> save under the reserved name anyway
                    }

                    if((!QFile(dst).exists()) || QFile::remove(dst))
                    {
                        if(QFile::copy(convertedSrc, dst))
                        {
                            settings->setValue(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_OPEN_PATH, QFileInfo(src).path());
                            if (m_portPath.isEmpty())
                                settings->setValue(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_NO_CAM_PATH, QFileInfo(dst).path());
                            if (!m_portPath.isEmpty())
                                settings->setValue(SETTINGS_GROUP "/" LAST_COPY_SCRIPT_WITH_CAM_PATH, QFileInfo(dst).path());
                        }
                        else
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                Tr::tr("Copy/Convert Python File"),
                                QObject::tr("Unable to overwrite output file!"));
                        }
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("Copy/Convert Python File"),
                            QObject::tr("Unable to overwrite output file!"));
                    }

                    break;
                }
            }

        });
    }

    toolsMenu->addSeparator();
    m_openTerminalMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.OpenTermnial"));
    m_openTerminalMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
    m_openTerminalMenu->menu()->setTitle(Tr::tr("Open Terminal"));
    toolsMenu->addMenu(m_openTerminalMenu);
    connect(m_openTerminalMenu->menu(), &QMenu::aboutToShow, this, &OpenMVPlugin::openTerminalAboutToShow);

    Core::ActionContainer *machineVisionToolsMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.MachineVision"));
    machineVisionToolsMenu->menu()->setTitle(Tr::tr("Machine Vision"));
    machineVisionToolsMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
    toolsMenu->addMenu(machineVisionToolsMenu);

    // Developer vision/ML tools (Model Zoo, NPU model conversion, Threshold and
    // Keypoints editors) author vision apps -- not relevant to the viewer's
    // trade-show/field audience -- so they're left out in viewer mode. The
    // fiducial generators below (AprilTag/QR/DataMatrix/Barcode) are PC-side and
    // harmless, so they stay.
    if(!m_viewerMode)
    {
        QAction *openmvModelZooAction = new QAction(Tr::tr("Open Model Zoo"), this);
        Core::Command *openmvModelZooCommand = Core::ActionManager::registerAction(openmvModelZooAction, Utils::Id("OpenMV.OpenModelZoo"));
        machineVisionToolsMenu->addAction(openmvModelZooCommand);
        connect(openmvModelZooAction, &QAction::triggered, this, [this] {
            Utils::QtcSettings *settings = Core::ICore::settings();

            QJsonObject boardSettings = getBoardSettings(Tr::tr("Model Zoo"), settings);

            if (boardSettings.isEmpty())
            {
                return;
            }

            if (boardSettings.contains(QStringLiteral("romfsConfig")))
            {
                QJsonObject romfsConfigSettings = getROMFSConfig(Tr::tr("Model Zoo"), boardSettings, settings);

                if (romfsConfigSettings.isEmpty())
                {
                    return;
                }

                boardSettings[QStringLiteral("romfsConfig")] = romfsConfigSettings;
            }

            OpenMVModelZooBrowser *dialog = new OpenMVModelZooBrowser(boardSettings, settings, Core::ICore::dialogParent(), true);

            if (OMVUI::exec(dialog) == QDialog::Accepted)
            {
                QString src = dialog->selectedModel();
                QString convertedSrc = convertModel(boardSettings, src, settings);

                if (convertedSrc.isEmpty())
                {
                    delete dialog;
                    return;
                }

                QString dst = OMVUI::getSaveFileName(Core::ICore::dialogParent(), QObject::tr("Model Zoo"),
                    m_portPath.isEmpty()
                    ? (settings->value(SETTINGS_GROUP "/" LAST_MODEL_NO_CAM_PATH, QString(QDir::homePath())).toString() + QDir::separator() + QFileInfo(src).baseName() + QChar('.') + QFileInfo(convertedSrc).suffix())
                    : (settings->value(SETTINGS_GROUP "/" LAST_MODEL_WITH_CAM_PATH, QString(m_portPath)).toString() + QDir::separator() + QFileInfo(src).baseName() + QChar('.') + QFileInfo(convertedSrc).suffix()));

                if(!dst.isEmpty())
                {
                    if((!QFile(dst).exists()) || QFile::remove(dst))
                    {
                        if(QFile::copy(convertedSrc, dst))
                        {
                            if (m_portPath.isEmpty())
                                settings->setValue(SETTINGS_GROUP "/" LAST_MODEL_NO_CAM_PATH, QFileInfo(dst).path());
                            if (!m_portPath.isEmpty())
                                settings->setValue(SETTINGS_GROUP "/" LAST_MODEL_WITH_CAM_PATH, QFileInfo(dst).path());

                            // Copy labels over too if they exist.
                            QString labels = dialog->selectedModelLabels();

                            if (!labels.isEmpty())
                            {
                                QFileInfo fileInfo(dst);
                                QString path = fileInfo.absolutePath() + QDir::separator() + fileInfo.baseName() + ".txt";

                                if ((!QFile(path).exists()) || QFile::remove(path))
                                {
                                    QFile::copy(labels, path);
                                }
                            }
                        }
                        else
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                Tr::tr("Model Zoo"),
                                QObject::tr("Unable to overwrite output file!"));
                        }
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("Model Zoo"),
                            QObject::tr("Unable to overwrite output file!"));
                    }
                }
            }

            delete dialog;
        });

        QAction *convertModelAction = new QAction(Tr::tr("Convert Model for NPU"), this);
        Core::Command *convertModelCommand = Core::ActionManager::registerAction(convertModelAction, Utils::Id("OpenMV.ConvertModel"));
        machineVisionToolsMenu->addAction(convertModelCommand);
        connect(convertModelAction, &QAction::triggered, this, [this] {
            Utils::QtcSettings *settings = Core::ICore::settings();

            QJsonObject boardSettings = getBoardSettings(Tr::tr("Convert Model"), settings);

            if (boardSettings.isEmpty())
            {
                return;
            }

            if (boardSettings.contains(QStringLiteral("romfsConfig")))
            {
                QJsonObject romfsConfigSettings = getROMFSConfig(Tr::tr("Convert Model"), boardSettings, settings);

                if (romfsConfigSettings.isEmpty())
                {
                    return;
                }

                boardSettings[QStringLiteral("romfsConfig")] = romfsConfigSettings;

                if (!romfsConfigSettings.contains(QStringLiteral("npuAcceleratorConfig")))
                {
                    OMVUI::information(Core::ICore::dialogParent(),
                        Tr::tr("Convert Model"),
                        QObject::tr("Model conversion is unnecessary for this board, as it lacks an NPU accelerator."));

                    return;
                }
            }

            QString src = OMVUI::getOpenFileName(Core::ICore::dialogParent(), Tr::tr("Convert Model"),
                                                       settings->value(SETTINGS_GROUP "/" LAST_MODEL_CONVERT_OPEN_PATH,
                                                                      QDir::homePath()).toString());

            if (!src.isEmpty())
            {
                QString convertedSrc = convertModel(boardSettings, src, settings);

                if (convertedSrc.isEmpty())
                {
                    return;
                }

                QString dst = OMVUI::getSaveFileName(Core::ICore::dialogParent(), QObject::tr("Convert Model"),
                    m_portPath.isEmpty()
                    ? (settings->value(SETTINGS_GROUP "/" LAST_MODEL_NO_CAM_PATH, QString(QDir::homePath())).toString() + QDir::separator() + QFileInfo(src).baseName() + QChar('.') + QFileInfo(convertedSrc).suffix())
                    : (settings->value(SETTINGS_GROUP "/" LAST_MODEL_WITH_CAM_PATH, QString(m_portPath)).toString() + QDir::separator() + QFileInfo(src).baseName() + QChar('.') + QFileInfo(convertedSrc).suffix()));

                if(!dst.isEmpty())
                {
                    if((!QFile(dst).exists()) || QFile::remove(dst))
                    {
                        if(QFile::copy(convertedSrc, dst))
                        {
                            settings->setValue(SETTINGS_GROUP "/" LAST_MODEL_CONVERT_OPEN_PATH, QFileInfo(src).path());
                            if (m_portPath.isEmpty())
                                settings->setValue(SETTINGS_GROUP "/" LAST_MODEL_NO_CAM_PATH, QFileInfo(dst).path());
                            if (!m_portPath.isEmpty())
                                settings->setValue(SETTINGS_GROUP "/" LAST_MODEL_WITH_CAM_PATH, QFileInfo(dst).path());
                        }
                        else
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                Tr::tr("Convert Model"),
                                QObject::tr("Unable to overwrite output file!"));
                        }
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("Convert Model"),
                            QObject::tr("Unable to overwrite output file!"));
                    }
                }
            }

        });

        machineVisionToolsMenu->addSeparator();

        QAction *thresholdEditorAction = new QAction(Tr::tr("Threshold Editor"), this);
        Core::Command *thresholdEditorCommand = Core::ActionManager::registerAction(thresholdEditorAction, Utils::Id("OpenMV.ThresholdEditor"));
        machineVisionToolsMenu->addAction(thresholdEditorCommand);
        connect(thresholdEditorAction, &QAction::triggered, this, &OpenMVPlugin::openThresholdEditor);

        QAction *keypointsEditorAction = new QAction(Tr::tr("Keypoints Editor"), this);
        Core::Command *keypointsEditorCommand = Core::ActionManager::registerAction(keypointsEditorAction, Utils::Id("OpenMV.KeypointsEditor"));
        machineVisionToolsMenu->addAction(keypointsEditorCommand);
        connect(keypointsEditorAction, &QAction::triggered, this, &OpenMVPlugin::openKeypointsEditor);

        machineVisionToolsMenu->addSeparator();
    }

    Core::ActionContainer *aprilTagGeneratorSubmenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.AprilTagGenerator"));
    aprilTagGeneratorSubmenu->menu()->setTitle(Tr::tr("AprilTag Generator"));
    machineVisionToolsMenu->addMenu(aprilTagGeneratorSubmenu);

    QAction *tag16h5Action = new QAction(Tr::tr("TAG16H5 Family (30 Tags)"), this);
    Core::Command *tag16h5Command = Core::ActionManager::registerAction(tag16h5Action, Utils::Id("OpenMV.TAG16H5"));
    aprilTagGeneratorSubmenu->addAction(tag16h5Command);
    connect(tag16h5Action, &QAction::triggered, this, [this] {openAprilTagGenerator(tag16h5_create());});

    QAction *tag25h7Action = new QAction(Tr::tr("TAG25H7 Family (242 Tags)"), this);
    Core::Command *tag25h7Command = Core::ActionManager::registerAction(tag25h7Action, Utils::Id("OpenMV.TAG25H7"));
    aprilTagGeneratorSubmenu->addAction(tag25h7Command);
    connect(tag25h7Action, &QAction::triggered, this, [this] {openAprilTagGenerator(tag25h7_create());});

    QAction *tag25h9Action = new QAction(Tr::tr("TAG25H9 Family (35 Tags)"), this);
    Core::Command *tag25h9Command = Core::ActionManager::registerAction(tag25h9Action, Utils::Id("OpenMV.TAG25H9"));
    aprilTagGeneratorSubmenu->addAction(tag25h9Command);
    connect(tag25h9Action, &QAction::triggered, this, [this] {openAprilTagGenerator(tag25h9_create());});

    QAction *tag36h10Action = new QAction(Tr::tr("TAG36H10 Family (2320 Tags)"), this);
    Core::Command *tag36h10Command = Core::ActionManager::registerAction(tag36h10Action, Utils::Id("OpenMV.TAG36H10"));
    aprilTagGeneratorSubmenu->addAction(tag36h10Command);
    connect(tag36h10Action, &QAction::triggered, this, [this] {openAprilTagGenerator(tag36h10_create());});

    QAction *tag36h11Action = new QAction(Tr::tr("TAG36H11 Family (587 Tags - Recommended)"), this);
    Core::Command *tag36h11Command = Core::ActionManager::registerAction(tag36h11Action, Utils::Id("OpenMV.TAG36H11"));
    aprilTagGeneratorSubmenu->addAction(tag36h11Command);
    connect(tag36h11Action, &QAction::triggered, this, [this] {openAprilTagGenerator(tag36h11_create());});

    QAction *tag36artoolkitAction = new QAction(Tr::tr("ARKTOOLKIT Family (512 Tags)"), this);
    Core::Command *tag36artoolkitCommand = Core::ActionManager::registerAction(tag36artoolkitAction, Utils::Id("OpenMV.ARKTOOLKIT"));
    aprilTagGeneratorSubmenu->addAction(tag36artoolkitCommand);
    connect(tag36artoolkitAction, &QAction::triggered, this, [this] {openAprilTagGenerator(tag36artoolkit_create());});

    QAction *QRCodeGeneratorAction = new QAction(Tr::tr("QRCode Generator"), this);
    Core::Command *QRCodeGeneratorCommand = Core::ActionManager::registerAction(QRCodeGeneratorAction, Utils::Id("OpenMV.QRCodeGenerator"));
    machineVisionToolsMenu->addAction(QRCodeGeneratorCommand);
    connect(QRCodeGeneratorAction, &QAction::triggered, this, [] {
        QUrl url = QUrl(QStringLiteral("https://www.google.com/search?q=qr+code+generator"));

        if(!QDesktopServices::openUrl(url))
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                                  QString(),
                                  Tr::tr("Failed to open: \"%L1\"").arg(url.toString()));
        }
    });

    QAction *DatamatrixGeneratorAction = new QAction(Tr::tr("DataMatrix Generator"), this);
    Core::Command *DataMatrixGeneratorCommand = Core::ActionManager::registerAction(DatamatrixGeneratorAction, Utils::Id("OpenMV.DataMatrixGenerator"));
    machineVisionToolsMenu->addAction(DataMatrixGeneratorCommand);
    connect(DatamatrixGeneratorAction, &QAction::triggered, this, [] {
        QUrl url = QUrl(QStringLiteral("https://www.google.com/search?q=data+matrix+generator"));

        if(!QDesktopServices::openUrl(url))
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                                  QString(),
                                  Tr::tr("Failed to open: \"%L1\"").arg(url.toString()));
        }
    });

    QAction *BarcodeGeneratorAction = new QAction(Tr::tr("Barcode Generator"), this);
    Core::Command *BarcodeGeneratorCommand = Core::ActionManager::registerAction(BarcodeGeneratorAction, Utils::Id("OpenMV.BarcodeGenerator"));
    machineVisionToolsMenu->addAction(BarcodeGeneratorCommand);
    connect(BarcodeGeneratorAction, &QAction::triggered, this, [] {
        QUrl url = QUrl(QStringLiteral("https://www.google.com/search?q=barcode+generator"));

        if(!QDesktopServices::openUrl(url))
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                                  QString(),
                                  Tr::tr("Failed to open: \"%L1\"").arg(url.toString()));
        }
    });

    Core::ActionContainer *videoToolsMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.VideoTools"));
    videoToolsMenu->menu()->setTitle(Tr::tr("Video Tools"));
    videoToolsMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
    toolsMenu->addMenu(videoToolsMenu);

    QAction *convertVideoFile = new QAction(Tr::tr("Convert Video File"), this);
    Core::Command *convertVideoFileCommand = Core::ActionManager::registerAction(convertVideoFile, Utils::Id("OpenMV.ConvertVideoFile"));
    videoToolsMenu->addAction(convertVideoFileCommand);
    connect(convertVideoFile, &QAction::triggered, this, [this] {convertVideoFileAction(m_portPath);});

    QAction *playVideoFile = new QAction(Tr::tr("Play Video File"), this);
    Core::Command *playVideoFileCommand = Core::ActionManager::registerAction(playVideoFile, Utils::Id("OpenMV.PlayVideoFile"));
    if(!(Utils::HostOsInfo::isLinuxHost()
    && ((QSysInfo::buildCpuArchitecture() == QStringLiteral("i386"))
    || (QSysInfo::buildCpuArchitecture() == QStringLiteral("arm")))))
    {
        videoToolsMenu->addAction(playVideoFileCommand);
    }
    connect(playVideoFile, &QAction::triggered, this, [this] {playVideoFileAction(m_portPath);});

    QAction *playRTSPStream = new QAction(Tr::tr("Play RTSP Stream"), this);
    Core::Command *playRTSPStreamCommand = Core::ActionManager::registerAction(playRTSPStream, Utils::Id("OpenMV.PlayRTSPStream"));
    if(!(Utils::HostOsInfo::isLinuxHost()
    && ((QSysInfo::buildCpuArchitecture() == QStringLiteral("i386"))
    || (QSysInfo::buildCpuArchitecture() == QStringLiteral("arm")))))
    {
        videoToolsMenu->addSeparator();
        videoToolsMenu->addAction(playRTSPStreamCommand);
    }
    connect(playRTSPStream, &QAction::triggered, this, [] {playRTSPStreamAction();});

    Core::ActionContainer *datasetEditorMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.DatasetEditor"));
    datasetEditorMenu->menu()->setTitle(Tr::tr("Dataset Editor"));
    datasetEditorMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
    toolsMenu->addMenu(datasetEditorMenu);

    QAction *newDatasetAction = new QAction(Tr::tr("New Dataset"), this);
    Core::Command *newDatasetCommand = Core::ActionManager::registerAction(newDatasetAction, Utils::Id("OpenMV.NewDataset"));
    datasetEditorMenu->addAction(newDatasetCommand);
    connect(newDatasetAction, &QAction::triggered, this, [this] {
        Utils::QtcSettings *settings = Core::ICore::settings();

        QString path =
            OMVUI::getExistingDirectory(Core::ICore::dialogParent(), Tr::tr("Dataset Editor - Choose a folder to build the dataset in"),
                settings->value(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_PATH, QDir::homePath()).toString(), QFileDialog::ShowDirsOnly, OMV_UI_SITE("dataset.new_path"));

        if(!path.isEmpty())
        {
            bool ok = !QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).count();

            if(!ok)
            {
                if(OMVUI::warning(Core::ICore::dialogParent(),
                    Tr::tr("New Dataset"),
                    Tr::tr("The selected folder is not empty and the contents will be deleted. Continue?"),
                    QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::No, OMV_UI_SITE("dataset.new_clear"))
                == QMessageBox::Yes)
                {
                    if(QDir::cleanPath(QDir::fromNativeSeparators(m_datasetEditor->rootPath())) == QDir::cleanPath(QDir::fromNativeSeparators(path)))
                    {
                        m_datasetEditor->setRootPath(QString());
                    }

                    QString error;

                    if(!Utils::FilePath::fromString(path).removeRecursively())
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("New Dataset"),
                            Tr::tr("Failed to remove \"%L1\"!").arg(path));
                    }
                    else if(!QDir().mkdir(path))
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("New Dataset"),
                            Tr::tr("Failed to create \"%L1\"!").arg(path));
                    }
                    else
                    {
                        ok = true;
                    }
                }
            }

            if(ok)
            {
                QByteArray contents = QStringLiteral("# Dataset Capture Script - By: %1 - %2\n"
                                                     "\n"
                                                     "# Use this script to control how your OpenMV Cam captures images for your\n"
                                                     "# dataset. You should apply the same image pre-processing steps you expect\n"
                                                     "# to run on images that you will feed to your model during run-time.\n"
                                                     "\n"
                                                     "import csi\n"
                                                     "import time\n"
                                                     "\n"
                                                     "csi0 = csi.CSI()\n"
                                                     "csi0.reset()\n"
                                                     "csi0.pixformat(csi.RGB565)  # Modify as you like.\n"
                                                     "csi0.framesize(csi.QVGA)  # Modify as you like.\n"
                                                     "csi0.snapshot(time=2000)\n"
                                                     "\n"
                                                     "clock = time.clock()\n"
                                                     "\n"
                                                     "while True:\n"
                                                     "    clock.tick()\n"
                                                     "    img = csi0.snapshot()\n"
                                                     "    # Apply lens correction if you need it.\n"
                                                     "    # img.lens_corr()\n"
                                                     "    # Apply rotation correction if you need it.\n"
                                                     "    # img.rotation_corr()\n"
                                                     "    # Apply other filters...\n"
                                                     "    # E.g. mean/median/mode/midpoint/etc.\n"
                                                     "    print(clock.fps())\n").
                                      arg(Utils::Environment::systemEnvironment().toDictionary().userName()).arg(QDate::currentDate().toString()).toUtf8();

                Utils::FileSaver file(Utils::FilePath::fromString(path).pathAppended(QStringLiteral("dataset_capture_script.py")));

                if(!file.hasError())
                {
                    if((!file.write(fixScriptForSensor(contents, false, true))) || (!file.finalize()))
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("New Dataset"),
                            Tr::tr("Error: %L1!").arg(file.errorString()));
                    }
                    else
                    {
                        TextEditor::BaseTextEditor *editor = qobject_cast<TextEditor::BaseTextEditor *>(Core::EditorManager::openEditor(file.filePath(), "PythonEditor.PythonEditor"));

                        if(editor)
                        {
                            m_datasetEditor->setRootPath(path);
                            Core::EditorManager::addCurrentPositionToNavigationHistory();
                            Core::EditorManager::activateEditor(editor);
                            settings->setValue(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_PATH, path);
                        }
                    }
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("New Dataset"),
                        Tr::tr("Error: %L1!").arg(file.errorString()));
                }
            }
        }

    });

    QAction *openDatasetAction = new QAction(Tr::tr("Open Dataset"), this);
    Core::Command *openDatasetCommand = Core::ActionManager::registerAction(openDatasetAction, Utils::Id("OpenMV.OpenDataset"));
    datasetEditorMenu->addAction(openDatasetCommand);
    connect(openDatasetAction, &QAction::triggered, this, [this] {
        Utils::QtcSettings *settings = Core::ICore::settings();

        QString path =
            OMVUI::getExistingDirectory(Core::ICore::dialogParent(), Tr::tr("Dataset Editor - Choose a dataset folder to open"),
                settings->value(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_PATH, QDir::homePath()).toString(), QFileDialog::ShowDirsOnly, OMV_UI_SITE("dataset.open_path"));

        if(!path.isEmpty())
        {
            QString name = path + QStringLiteral("/dataset_capture_script.py");

            if(QFile(name).exists())
            {
                TextEditor::BaseTextEditor *editor = qobject_cast<TextEditor::BaseTextEditor *>(Core::EditorManager::openEditor(Utils::FilePath::fromString(name), "PythonEditor.PythonEditor"));

                if(editor)
                {
                    m_datasetEditor->setRootPath(path);
                    Core::EditorManager::addCurrentPositionToNavigationHistory();
                    Core::EditorManager::activateEditor(editor);
                    settings->setValue(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_PATH, path);
                }
            }
            else
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Open Dataset"),
                    Tr::tr("The selected folder does not appear to be a valid OpenMV Cam Image Dataset!"));
            }
        }

    });

    datasetEditorMenu->addSeparator();

    Core::ActionContainer *datasetEditorExportMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.DatasetEditorExport"));
    datasetEditorExportMenu->menu()->setTitle(Tr::tr("Export"));
    datasetEditorExportMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
    datasetEditorMenu->addMenu(datasetEditorExportMenu);

    QAction *exportDataseFlatAction = new QAction(Tr::tr("Export Dataset to Zip File"), this);
    Core::Command *exportDatasetFlatCommand = Core::ActionManager::registerAction(exportDataseFlatAction, Utils::Id("OpenMV.ExportDataset"));
    datasetEditorExportMenu->addAction(exportDatasetFlatCommand);
    connect(exportDataseFlatAction, &QAction::triggered, this, [this] {
        Utils::QtcSettings *settings = Core::ICore::settings();

        QString path;

        forever
        {
            path =
            OMVUI::getSaveFileName(Core::ICore::dialogParent(), Tr::tr("Export Dataset"),
                settings->value(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_EXPORT_PATH, QDir::homePath()).toString(),
                Tr::tr("Zip Files (*.zip)"), Q_NULLPTR, QFileDialog::Options(), OMV_UI_SITE("dataset.export_path"));

            if((!path.isEmpty()) && QFileInfo(path).completeSuffix().isEmpty())
            {
                OMVUI::warning(Core::ICore::dialogParent(),
                    Tr::tr("Export Dataset"),
                    Tr::tr("Please add a file extension!"));

                continue;
            }

            break;
        }

        if(!path.isEmpty())
        {
            QList< QPair<QString, QString> > list;

            for(const QString &className : m_datasetEditor->classFolderList())
            {
                for(const QString &snapshotName : m_datasetEditor->snapshotList(className))
                {
                    list.append(QPair<QString, QString>(m_datasetEditor->rootPath() + QDir::separator() + className + QDir::separator() + snapshotName, QString(className).remove(QStringLiteral(".class")) + QLatin1Char('.') + snapshotName));
                }
            }

            OMVUI::Progress progress(Tr::tr("Exporting..."), Tr::tr("Cancel"), 0, list.size(), Core::ICore::dialogParent(),
                Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowType(0)));

            progress.setWindowModality(Qt::ApplicationModal);

            QZipWriter writer(path);

            for(QPair<QString, QString> pair : list)
            {
                QFile file(pair.first);

                if(file.open(QIODevice::ReadOnly))
                {
                    writer.addFile(pair.second, file.readAll());
                }
                else
                {
                    progress.cancel();

                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Export Dataset"),
                        Tr::tr("Error: %L1!").arg(file.errorString()));
                }

                if(progress.wasCanceled())
                {
                    break;
                }

                progress.setValue(progress.value() + 1);
            }

            writer.close();

            if(!progress.wasCanceled())
            {
                settings->setValue(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_EXPORT_PATH, path);
            }
            else if(!QFile::remove(path))
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Export Dataset"),
                    Tr::tr("Failed to remove \"%L1\"!").arg(path));
            }
        }

    });

    datasetEditorExportMenu->addSeparator();

    QAction *uploadToEdgeImpulseProjectAction = new QAction(Tr::tr("Upload to Edge Impulse Project"), this);
    Core::Command *uploadToEdgeImpulseProjectCommand = Core::ActionManager::registerAction(uploadToEdgeImpulseProjectAction, Utils::Id("OpenMV.UploadToEdgeImpulseProjectAction"));
    datasetEditorExportMenu->addAction(uploadToEdgeImpulseProjectCommand);
    connect(uploadToEdgeImpulseProjectAction, &QAction::triggered, this, [this] { uploadToSelectedProject(m_datasetEditor); });

    QAction *logInToEdgeImpulseAccountAction = new QAction(Tr::tr("Login to Edge Impulse Account"), this);
    Core::Command *loginToEdgeImpulseAccountCommand = Core::ActionManager::registerAction(logInToEdgeImpulseAccountAction, Utils::Id("OpenMV.LogInToEdgeImpulseAccount"));
    datasetEditorExportMenu->addAction(loginToEdgeImpulseAccountCommand);
    connect(logInToEdgeImpulseAccountAction, &QAction::triggered, this, [this] { loginToEdgeImpulse(m_datasetEditor); });

    QAction *logOutFromEdgeImpulseAccountAction = new QAction(Tr::tr("Logout from Account: %L1").arg(loggedIntoEdgeImpulse()), this);
    Core::Command *logOutFromEdgeImpulseAccountCommand = Core::ActionManager::registerAction(logOutFromEdgeImpulseAccountAction, Utils::Id("OpenMV.LogOutFromEdgeImpulseAccount"));
    datasetEditorExportMenu->addAction(logOutFromEdgeImpulseAccountCommand);
    connect(logOutFromEdgeImpulseAccountAction, &QAction::triggered, this, [] { logoutFromEdgeImpulse(); });

    connect(datasetEditorMenu->menu(), &QMenu::aboutToShow, this,
        [this, uploadToEdgeImpulseProjectAction, logInToEdgeImpulseAccountAction, logOutFromEdgeImpulseAccountAction, loginToEdgeImpulseAccountCommand, logOutFromEdgeImpulseAccountCommand] {
        QString accountName = loggedIntoEdgeImpulse();
        uploadToEdgeImpulseProjectAction->setVisible(!accountName.isEmpty());
        uploadToEdgeImpulseProjectAction->setEnabled(m_datasetEditor->isVisible() && (!accountName.isEmpty()));
        logInToEdgeImpulseAccountAction->setVisible(accountName.isEmpty());
        // Text/Image has to be set through the proxy action - enabled/visible through regular action.
        loginToEdgeImpulseAccountCommand->action()->setText(m_datasetEditor->isVisible() ? Tr::tr("Login to Edge Impulse Account and Upload to Project") : Tr::tr("Login to Edge Impulse Account"));
        logOutFromEdgeImpulseAccountAction->setVisible(!accountName.isEmpty());
        // Text/Image has to be set through the proxy action - enabled/visible through regular action.
        logOutFromEdgeImpulseAccountCommand->action()->setText(Tr::tr("Logout from Account: %L1").arg(accountName));
    });

    datasetEditorExportMenu->addSeparator();

    QAction *uploadToEdgeImpulseByAPIKeyAction = new QAction(Tr::tr("Upload to Edge Impulse by API Key"), this);
    Core::Command *uploadToEdgeImpulseByAPIKeyCommand = Core::ActionManager::registerAction(uploadToEdgeImpulseByAPIKeyAction, Utils::Id("OpenMV.UploadEdgeImpulseAPIKey"));
    datasetEditorExportMenu->addAction(uploadToEdgeImpulseByAPIKeyCommand);
    connect(uploadToEdgeImpulseByAPIKeyAction, &QAction::triggered, this, [this] { uploadProjectByAPIKey(m_datasetEditor); });

    datasetEditorMenu->addSeparator();

    QAction *closeDatasetAction = new QAction(Tr::tr("Close Dataset"), this);
    Core::Command *closeDatasetCommand = Core::ActionManager::registerAction(closeDatasetAction, Utils::Id("OpenMV.CloseDataset"));
    datasetEditorMenu->addAction(closeDatasetCommand);

    QAction *showCodeProfilerAction = new QAction(Tr::tr("Show Code Profiler"), this);
    Core::Command *showCodeProfilerCommand = Core::ActionManager::registerAction(showCodeProfilerAction, Utils::Id("OpenMV.ShowCodeProfiler"));
    windowMenu->addAction(showCodeProfilerCommand, Core::Constants::G_WINDOW_OTHER);
    connect(showCodeProfilerAction, &QAction::triggered, this, [this] {
        if(m_profile && m_profile->isVisible())
        {
            return;
        }

        if(!m_profile)
        {
            m_profile = new OpenMVProfileView(Core::ICore::settings());
            m_profile->setAttribute(Qt::WA_DeleteOnClose);
            connect(m_iodevice, &OpenMVPluginIO::readProfileDone, m_profile, &OpenMVProfileView::setRecords);
            connect(m_profile, &OpenMVProfileView::setProfileMode, m_iodevice, &OpenMVPluginIO::setProfileMode);
            connect(m_profile, &OpenMVProfileView::setEventCounter, m_iodevice, &OpenMVPluginIO::setEventCounter);
            connect(m_profile, &OpenMVProfileView::profileReset, m_iodevice, &OpenMVPluginIO::profileReset);
        }

        m_profile->show();
        m_profile->raise();
        m_profile->activateWindow();
    });

    connect(windowMenu->menu(), &QMenu::aboutToShow, this, [this, showCodeProfilerAction] {
        showCodeProfilerAction->setEnabled(m_iodevice->getProfileEnabled());
    });

    if(!m_viewerMode)
    {
        // Help -> OpenMV Docs -> the docs home page plus its 10 top-level
        // sections (the toctree in openmv-doc's index.rst, incl. Changelog
        // and License).
        Core::ActionContainer *docsMenu = Core::ActionManager::createMenu(Utils::Id("OpenMV.DocsMenu"));
        docsMenu->menu()->setTitle(Tr::tr("OpenMV Docs"));
        docsMenu->setOnAllDisabledBehavior(Core::ActionContainer::Show);
        helpMenu->addMenu(docsMenu, Core::Constants::G_HELP_SUPPORT);

        // id is the English page name (kept ASCII/stable) so the command reads e.g. "OpenMV.Docs.Home"
        // -- that is what shows up in the keyboard shortcut editor; title is the translated menu text.
        struct DocsPage { const char *id; QString title; QString path; };
        const QList<DocsPage> docsPages = {
            {"Home",      Tr::tr("Home"),      QStringLiteral("html/index.html")},
            {"Tutorial",  Tr::tr("Tutorial"),  QStringLiteral("html/openmvcam/tutorial/index.html")},
            {"Libraries", Tr::tr("Libraries"), QStringLiteral("html/library/index.html")},
            {"Boards",    Tr::tr("Boards"),    QStringLiteral("html/openmvcam/quickref.html")},
            {"Shields",   Tr::tr("Shields"),   QStringLiteral("html/openmvcam/shields.html")},
            {"Sensors",   Tr::tr("Sensors"),   QStringLiteral("html/openmvcam/sensors.html")},
            {"Language",  Tr::tr("Language"),  QStringLiteral("html/reference/index.html")},
            {"CPython",   Tr::tr("CPython"),   QStringLiteral("html/genrst/index.html")},
            {"Internals", Tr::tr("Internals"), QStringLiteral("html/develop/index.html")},
            {"Changelog", Tr::tr("Changelog"), QStringLiteral("html/changelog/index.html")},
            {"License",   Tr::tr("License"),   QStringLiteral("html/license.html")},
        };

        for(const DocsPage &page : docsPages)
        {
            const QString path = page.path;
            QAction *docsPageAction = new QAction(page.title, this);
            const QByteArray commandId = QByteArrayLiteral("OpenMV.Docs.") + page.id;
            Core::Command *docsPageCommand = Core::ActionManager::registerAction(docsPageAction,
                Utils::Id::fromName(commandId));
            docsMenu->addAction(docsPageCommand);
            if(page.path == docsPages.first().path)
                docsMenu->addSeparator();
            connect(docsPageAction, &QAction::triggered, this, [this, path] {
                // Resolve "html/..." against the dev docs (html-dev) when a dev cam
                // is attached and that cache exists, otherwise the released html.
                QString devPath = path;
                devPath.replace(0, 4, devResourceFolder(QStringLiteral("html")));
                openUrlOrWarn(QUrl::fromLocalFile(Core::ICore::allUsersResourcePath(devPath).toFSPathString()));
            });
        }

        QAction *forumsAction = new QAction(Tr::tr("OpenMV Forums"), this);
        Core::Command *forumsCommand = Core::ActionManager::registerAction(forumsAction, Utils::Id("OpenMV.Forums"));
        helpMenu->addAction(forumsCommand, Core::Constants::G_HELP_SUPPORT);
        connect(forumsAction, &QAction::triggered, this, [] {
            QUrl url = QUrl(QStringLiteral("https://forums.openmv.io/"));

            if(!QDesktopServices::openUrl(url))
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                                      QString(),
                                      Tr::tr("Failed to open: \"%L1\"").arg(url.toString()));
            }
        });

    }

    QAction *aboutAction = new QAction(QIcon::fromTheme(QStringLiteral("help-about")),
        Utils::HostOsInfo::isMacHost()
            ? Tr::tr("About %1").arg(QGuiApplication::applicationDisplayName())
            : Tr::tr("About %1...").arg(QGuiApplication::applicationDisplayName()), this);
    aboutAction->setMenuRole(QAction::AboutRole);
     Core::Command *aboutCommand = Core::ActionManager::registerAction(aboutAction, Utils::Id("OpenMV.About"));
    helpMenu->addAction(aboutCommand, Core::Constants::G_HELP_ABOUT);
    connect(aboutAction, &QAction::triggered, this, [this] {
        const QString fw = m_firmwareSettings.object().value(QStringLiteral("firmware_version")).toString();
        const QString theme = Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ? QStringLiteral("dark") : QStringLiteral("light");
        QMessageBox::about(Core::ICore::dialogParent(), Tr::tr("About %1").arg(QGuiApplication::applicationDisplayName()), Tr::tr(
        "<p><b>About %L4 %L1</b></p>"
        "<p>By: Ibrahim Abdelkader & Kwabena W. Agyeman</p>"
#ifdef OPENMV_FACTORY_IDE
        "<p><b>FACTORY VERSION</b></p>"
        "<p>Meant for licensed manufacturers only.</p>"
#endif
        "<p><b>GNU GENERAL PUBLIC LICENSE</b></p>"
        "<p>Copyright (C) %L2 %L3</p>"
        "<p>This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the <a href=\"https://github.com/openmv/qt-creator/raw/master/LICENSE.GPL3-EXCEPT\">GNU General Public License</a> for more details.</p>"
        "<p><b>Questions or Comments?</b></p>"
        "<p>Contact us at <a href=\"mailto:openmv@openmv.io\">openmv@openmv.io</a>.</p>"
        ).arg(QLatin1String(Core::Constants::IDE_VERSION_LONG)).arg(QString::number(QDate::currentDate().year())).arg(QLatin1String(Core::Constants::IDE_AUTHOR)).arg(QGuiApplication::applicationDisplayName()) +
        Tr::tr("<p><b>Release Notes</b></p>") +
        QStringLiteral("<p>") +
        QString(QStringLiteral("<a href=\"%1\">%2</a>")).arg(
            localChangelogUrl(QStringLiteral("ide"), QLatin1String(Core::Constants::IDE_VERSION_LONG)).toString(),
            Tr::tr("%1 %2").arg(QGuiApplication::applicationDisplayName(), QLatin1String(Core::Constants::IDE_VERSION_LONG))) +
        QStringLiteral(" &middot; ") +
        QString(QStringLiteral("<a href=\"%1\">%2</a>")).arg(
            localChangelogUrl(QStringLiteral("firmware"), fw).toString(),
            Tr::tr("OpenMV Firmware %1").arg(fw)) +
        QStringLiteral("</p>") +
        Tr::tr("<p><b>Partners</b></p>") +
        QStringLiteral("<table cellspacing=\"8\" cellpadding=\"4\"><tr>") +
        QStringLiteral("<td><a href=\"https://www.arduino.cc/\"><img source=\":/openmv/images/arduino-partnership.png\"></a></td>") +
        QString(QStringLiteral("<td><a href=\"https://edgeimpulse.com/\"><img source=\":/openmv/images/edge-impulse-partnership-%1.png\"></a></td>")).arg(theme) +
        QStringLiteral("</tr><tr>") +
        QString(QStringLiteral("<td><a href=\"https://www.st.com/\"><img source=\":/openmv/images/st-logo-%1.png\"></a></td>")).arg(theme) +
        QString(QStringLiteral("<td><a href=\"https://www.alifsemi.com/\"><img source=\":/openmv/images/alif-logo-%1.png\"></a></td>")).arg(theme) +
        QStringLiteral("</tr><tr>") +
        QString(QStringLiteral("<td><a href=\"https://www.nxp.com/\"><img source=\":/openmv/images/nxp-logo-%1.png\"></a></td>")).arg(theme) +
        QStringLiteral("</tr></table>")
        );
    });

    ///////////////////////////////////////////////////////////////////////////

    m_connectCommand =
        Core::ActionManager::registerAction(m_connectAction = new QAction(Icons::connect(false, false),
        Tr::tr("Connect"), this), Utils::Id("OpenMV.Connect"));
    m_connectCommand->setDefaultKeySequence(QStringLiteral("Ctrl+E"));
    m_connectAction->setEnabled(true);
    m_connectAction->setVisible(true);
    connect(m_connectAction, &QAction::triggered, this, [this] {
        if((m_autoUpdate.isEmpty()) && (!m_autoErase)) connectClicked();
        else if(m_autoUpdate == QStringLiteral("release")) connectClicked(true, QString(), m_autoErase);
        else if(m_autoUpdate == QStringLiteral("development")) connectClicked(true, QString(), m_autoErase, false, true);
        else if(QFileInfo(m_autoUpdate).isFile()) connectClicked(true, m_autoUpdate, m_autoErase);
        else if(m_autoErase) connectClicked(true, QString(), true, true);
    });

    m_disconnectCommand =
        Core::ActionManager::registerAction(m_disconnectAction = new QAction(Icons::disconnect(),
        Tr::tr("Disconnect"), this), Utils::Id("OpenMV.Disconnect"));
    m_disconnectCommand->setDefaultKeySequence(QStringLiteral("Ctrl+E"));
    m_disconnectAction->setEnabled(false);
    m_disconnectAction->setVisible(false);
    connect(m_disconnectAction, &QAction::triggered, this, [this] {disconnectClicked();});
    connect(m_autoReconnectAction, &QAction::toggled, this, [this] (bool state) {
        m_connectAction->setEnabled(!state);
        m_disconnectAction->setEnabled(!state);
        if(state) {
            static_cast<Utils::ProxyAction *>(m_connectCommand->action())->setOverrideToolTip(m_autoReconnectAction->toolTip());
            static_cast<Utils::ProxyAction *>(m_disconnectCommand->action())->setOverrideToolTip(m_autoReconnectAction->toolTip());
        } else {
            static_cast<Utils::ProxyAction *>(m_connectCommand->action())->setOverrideToolTip(QString());
            static_cast<Utils::ProxyAction *>(m_disconnectCommand->action())->setOverrideToolTip(QString());
        }
    });

    m_startCommand =
        Core::ActionManager::registerAction(m_startAction = new QAction(Icons::run(),
        Tr::tr("Start (run script)"), this), Utils::Id("OpenMV.Start"));
    m_startCommand->setDefaultKeySequence(QStringLiteral("Ctrl+R"));
    m_startAction->setEnabled(false);
    m_startAction->setVisible(true);
    connect(m_startAction, &QAction::triggered, this, &OpenMVPlugin::startClicked);
    connect(Core::EditorManager::instance(), &Core::EditorManager::currentEditorChanged, [this] (Core::IEditor *editor) {

        if(m_connected)
        {
            m_openDriveFolderAction->setEnabled(!m_portPath.isEmpty());
            m_editWifiDebugAction->setEnabled(!m_portPath.isEmpty());
            m_saveAction->setEnabled((!m_portPath.isEmpty()) && (editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false));
            m_startAction->setEnabled((!m_running) && (m_viewerMode || (editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false)));
            m_startAction->setVisible(!m_running);
            m_stopAction->setEnabled(m_running);
            m_stopAction->setVisible(m_running);
        }
    });

    m_stopCommand =
        Core::ActionManager::registerAction(m_stopAction = new QAction(Icons::stop(),
        Tr::tr("Stop (halt script)"), this), Utils::Id("OpenMV.Stop"));
    m_stopCommand->setDefaultKeySequence(QStringLiteral("Ctrl+R"));
    m_stopAction->setEnabled(false);
    m_stopAction->setVisible(false);
    connect(m_stopAction, &QAction::triggered, this, &OpenMVPlugin::stopClicked);

    // While a script runs (the stop button is showing), the stop button glows with a heartbeat.
    QTimer *heartbeatTimer = new QTimer(this);
    heartbeatTimer->setInterval(Icons::kFramePeriodMs);
    connect(heartbeatTimer, &QTimer::timeout, this, [this, frames = Icons::stopHeartbeat(), frame = 0]() mutable {
        frame = (frame + 1) % frames.size();
        // The buttons show the command's proxy action, which copies the icon only once.
        m_stopCommand->action()->setIcon(frames.at(frame));
    });
    connect(m_stopAction, &QAction::changed, this, [this, heartbeatTimer, still = Icons::stop()] {
        const bool beating = m_stopAction->isVisible() && m_stopAction->isEnabled();
        if(beating && (!heartbeatTimer->isActive())) {
            heartbeatTimer->start();
        } else if((!beating) && heartbeatTimer->isActive()) {
            heartbeatTimer->stop();
            m_stopCommand->action()->setIcon(still);
        }
    });
    connect(m_iodevice, &OpenMVPluginIO::scriptRunning, this, [this] (bool running) {

        if(m_connected)
        {
            Core::IEditor *editor = Core::EditorManager::currentEditor();
            m_openDriveFolderAction->setEnabled(!m_portPath.isEmpty());
            m_editWifiDebugAction->setEnabled(!m_portPath.isEmpty());
            m_saveAction->setEnabled((!m_portPath.isEmpty()) && (editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false));
            m_startAction->setEnabled((!running) && (m_viewerMode || (editor ? (editor->document() ? (!editor->document()->contents().isEmpty()) : false) : false)));
            m_startAction->setVisible(!running);
            m_stopAction->setEnabled(running);
            m_stopAction->setVisible(running);
            m_running = running;
        }
    });

    ///////////////////////////////////////////////////////////////////////////

    QMainWindow *mainWindow = q_check_ptr(qobject_cast<QMainWindow *>(Core::ICore::mainWindow()));
    Core::Internal::FancyTabWidget *widget = qobject_cast<Core::Internal::FancyTabWidget *>(mainWindow->centralWidget());
    if(!widget) widget = qobject_cast<Core::Internal::FancyTabWidget *>(mainWindow->centralWidget()->layout()->itemAt(1)->widget()); // for tabbededitor
    widget = q_check_ptr(widget);

    Core::Internal::FancyActionBar *actionBar2 = new Core::Internal::FancyActionBar(widget);
    widget->insertCornerWidget(0, actionBar2);

    actionBar2->insertAction(0, m_connectCommand->action());
    actionBar2->insertAction(1, m_disconnectCommand->action());
    actionBar2->insertAction(2, m_startCommand->action());
    actionBar2->insertAction(3, m_stopCommand->action());

    actionBar2->setProperty("no_separator", true);
    actionBar2->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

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
    m_beginRecordingButton = beginRecordingButton;
    beginRecordingButton->setText(Tr::tr("Record"));
    beginRecordingButton->setToolTip(Tr::tr("Record the Frame Buffer"));
    beginRecordingButton->setEnabled(false);
    styledBar0Layout->addWidget(beginRecordingButton);

    QToolButton *endRecordingButton = new QToolButton;
    m_endRecordingButton = endRecordingButton;
    endRecordingButton->setText(Tr::tr("Stop"));
    endRecordingButton->setToolTip(Tr::tr("Stop recording"));
    endRecordingButton->setVisible(false);
    styledBar0Layout->addWidget(endRecordingButton);

    QToolButton *zoomButton = new QToolButton;
    zoomButton->setText(Tr::tr("Zoom"));
    zoomButton->setToolTip(Tr::tr("Zoom to fit"));
    zoomButton->setCheckable(true);
    zoomButton->setChecked(true);
    styledBar0Layout->addWidget(zoomButton);

    m_frameBufferSource = new QComboBox;
    m_frameBufferSource->setProperty("hideborder", true);
    m_frameBufferSource->setProperty("drawleftborder", false);
    m_frameBufferSource->setProperty("compactwidth", true); // drop the panel style's extra 14px
    m_frameBufferSource->setToolTip(Tr::tr("Select the Frame Buffer source, or turn it off for maximum performance"));
    // Content width only (and re-fit when the sensor list changes at connect)
    // so the selector sits with the buttons instead of soaking the bar's slack.
    m_frameBufferSource->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_frameBufferSource->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    m_frameBufferSource->addItem(Tr::tr("Off"), -1);
    m_frameBufferSource->addItem(Tr::tr("On"), 0);
    m_frameBufferSource->setCurrentIndex(1);
    styledBar0Layout->addWidget(m_frameBufferSource);
    connect(m_frameBufferSource, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this, [this] {
        if(m_connected)
        {
            if(!m_working)
            {
                applyFrameBufferSource(true);
            }
            else
            {
                deferLatest(QStringLiteral("fbEnable"), [this] {
                    applyFrameBufferSource(true);
                });
            }
        }
    });

    // The streaming mode combo states the requested mode explicitly (JPEG
    // Mode / RAW Mode) and switches it - replacing the old JPG toggle plus
    // status label pair. The actual format of the arriving frames shows in
    // the Frame Buffer label. Only shown for the V2 protocol.
    m_jpgCompress = new QComboBox;
    m_jpgCompress->setProperty("hideborder", true);
    m_jpgCompress->setProperty("drawleftborder", false);
    m_jpgCompress->setProperty("compactwidth", true); // drop the panel style's extra 14px
    m_jpgCompress->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_jpgCompress->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    m_jpgCompress->addItem(Tr::tr("JPG Mode"), true); // data = jpegEnable
    m_jpgCompress->addItem(Tr::tr("RAW Mode"), false);
    m_jpgCompress->setCurrentIndex(0);
    m_jpgCompress->setToolTip(Tr::tr("Stream JPG-compressed images for higher performance"));
    m_jpgCompress->setVisible(false);
    styledBar0Layout->addWidget(m_jpgCompress);
    connect(m_jpgCompress, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this, [this] {
        const bool enableJpeg = jpgCompressEnabled();

        m_jpgCompress->setToolTip(enableJpeg
            ? Tr::tr("Stream JPG-compressed images for higher performance")
            : Tr::tr("Stream RAW (uncompressed) images at their true quality"));

        if(m_connected)
        {
            if(!m_working)
            {
                m_iodevice->jpegEnable(enableJpeg);
            }
            else
            {
                deferLatest(QStringLiteral("jpegEnable"), [this, enableJpeg] {
                    m_iodevice->jpegEnable(enableJpeg);
                });
            }
        }
    });

    connect(m_iodevice, &OpenMVPluginIO::frameBufferFormat, this, [this] (uint format) {
        // Remembered for the Frame Buffer label, which repaints on every frame.
        m_frameFormatName = omv::get_format_string(format);
    });

    Utils::ElidingLabel *disableLabel = new Utils::ElidingLabel(Tr::tr("Frame Buffer Off - select a source to enable it (top right)"));
    disableLabel->setSizePolicy(QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred, QSizePolicy::Label));
    disableLabel->setStyleSheet(QString(QStringLiteral("background-color:%1;color:%2;padding:4px;")).
                                arg(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorNormal).name()).
                                arg(Utils::creatorTheme()->color(Utils::Theme::TextColorNormal).name()));
    disableLabel->setAlignment(Qt::AlignCenter);
    disableLabel->setVisible(frameBufferDisabled());
    connect(m_frameBufferSource, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this, [this, disableLabel] {
        disableLabel->setVisible(frameBufferDisabled());

        // A change made by the user before the first connect (Off/On on the
        // placeholder list) supersedes the index restored from settings.
        if(!m_connected)
        {
            m_frameBufferSourceSavedIndex = -1;
        }
    });

    Utils::ElidingLabel *recordingLabel = new Utils::ElidingLabel(Tr::tr("Elapsed: 0h:00m:00s:000ms - Size: 0 B - FPS: 0"));
    recordingLabel->setSizePolicy(QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred, QSizePolicy::Label));
    recordingLabel->setStyleSheet(QString(QStringLiteral("background-color:%1;color:%2;padding:4px;")).
                                  arg(Utils::creatorTheme()->color(Utils::Theme::BackgroundColorNormal).name()).
                                  arg(Utils::creatorTheme()->color(Utils::Theme::TextColorNormal).name()));
    recordingLabel->setAlignment(Qt::AlignCenter);
    recordingLabel->setVisible(false);
    recordingLabel->setFont(TextEditor::TextEditorSettings::fontSettings().defaultFixedFontFamily());

    m_frameBuffer = new OpenMVPluginFB;
    QWidget *tempWidget0 = new QWidget;
    QVBoxLayout *tempLayout0 = new QVBoxLayout;
    tempLayout0->setContentsMargins(0, 0, 0, 0);
    tempLayout0->setSpacing(0);
    tempLayout0->addWidget(styledBar0);
    tempLayout0->addWidget(disableLabel);
    tempLayout0->addWidget(m_frameBuffer);
    tempLayout0->addWidget(recordingLabel);
    tempWidget0->setLayout(tempLayout0);

    connect(zoomButton, &QToolButton::toggled, m_frameBuffer, &OpenMVPluginFB::enableFitInView);
    connect(m_iodevice, &OpenMVPluginIO::frameBufferData, this, [this] (const QPixmap &data) { if(!frameBufferDisabled()) m_frameBuffer->frameBufferData(data); });
    connect(m_frameBuffer, &OpenMVPluginFB::saveImage, this, &OpenMVPlugin::saveImage);
    connect(m_frameBuffer, &OpenMVPluginFB::saveTemplate, this, &OpenMVPlugin::saveTemplate);
    connect(m_frameBuffer, &OpenMVPluginFB::saveDescriptor, this, &OpenMVPlugin::saveDescriptor);
    connect(m_frameBuffer, &OpenMVPluginFB::imageWriterTick, recordingLabel, &Utils::ElidingLabel::setText);

    connect(m_frameBuffer, &OpenMVPluginFB::pixmapUpdate, this, [beginRecordingButton] (const QPixmap &pixmap) {
        beginRecordingButton->setEnabled(!pixmap.isNull());
    });

    connect(beginRecordingButton, &QToolButton::clicked, this, [this, beginRecordingButton, endRecordingButton, recordingLabel] {
        if(m_frameBuffer->beginImageWriter())
        {
            beginRecordingButton->setVisible(false);
            endRecordingButton->setVisible(true);
            recordingLabel->setVisible(true);
        }
    });

    connect(endRecordingButton, &QToolButton::clicked, this, [this, beginRecordingButton, endRecordingButton, recordingLabel] {
        m_frameBuffer->endImageWriter();
        beginRecordingButton->setVisible(true);
        endRecordingButton->setVisible(false);
        recordingLabel->setVisible(false);
    });

    connect(m_frameBuffer, &OpenMVPluginFB::imageWriterShutdown, this, [ beginRecordingButton, endRecordingButton, recordingLabel] {
        beginRecordingButton->setVisible(true);
        endRecordingButton->setVisible(false);
        recordingLabel->setVisible(false);
    });

    Utils::StyledBar *styledBar1 = new Utils::StyledBar;
    QHBoxLayout *styledBar1Layout = new QHBoxLayout;
    styledBar1Layout->setContentsMargins(0, 0, 0, 0);
    styledBar1Layout->setSpacing(0);
    styledBar1Layout->addSpacing(4);
    // The pane title doubles as the view selector (the same pattern as the
    // navigation sidebar's header combo box).
    QComboBox *paneView = new QComboBox;
    paneView->setProperty("hideborder", true);
    paneView->setProperty("drawleftborder", false);
    paneView->insertItem(HISTOGRAM_VIEW, Tr::tr("Histogram"));
    paneView->insertItem(BOARD_INFO_VIEW, Tr::tr("Board Info"));
    paneView->insertItem(MEMORY_VIEW, Tr::tr("Memory"));
    paneView->insertItem(CHANNELS_VIEW, Tr::tr("Channels"));
    paneView->insertItem(STATISTICS_VIEW, Tr::tr("Statistics"));
    paneView->setCurrentIndex(HISTOGRAM_VIEW);
    paneView->setToolTip(Tr::tr("Select what this pane displays"));
    // Equal stretch with the selector stack below: the bar splits in half
    // between the view selector and the current view's controls.
    styledBar1Layout->addWidget(paneView, 1);
    styledBar1Layout->addSpacing(6);
    styledBar1->setLayout(styledBar1Layout);

    QComboBox *colorSpace = new QComboBox;
    colorSpace->setProperty("hideborder", true);
    colorSpace->setProperty("drawleftborder", false);
    colorSpace->insertItem(RGB_COLOR_SPACE, Tr::tr("RGB Color Space"));
    colorSpace->insertItem(GRAYSCALE_COLOR_SPACE, Tr::tr("Grayscale Color Space"));
    colorSpace->insertItem(LAB_COLOR_SPACE, Tr::tr("LAB Color Space"));
    colorSpace->insertItem(YUV_COLOR_SPACE, Tr::tr("YUV Color Space"));
    colorSpace->setCurrentIndex(RGB_COLOR_SPACE);
    colorSpace->setToolTip(Tr::tr("Use Grayscale/LAB for color tracking"));

    // The histogram-type selector rides in a stacked widget that mirrors
    // paneStack below: the bar shows the color-space combo for the Histogram
    // view and an empty page for the Memory view, so the selector swaps with
    // whatever the pane is displaying rather than just being hidden.
    QStackedWidget *selectorStack = new QStackedWidget;
    selectorStack->addWidget(colorSpace);  // HISTOGRAM_VIEW
    selectorStack->addWidget(new QWidget); // BOARD_INFO_VIEW (no controls)
    selectorStack->addWidget(new QWidget); // MEMORY_VIEW (no controls)
    selectorStack->addWidget(new QWidget); // CHANNELS_VIEW (no controls)
    selectorStack->addWidget(new QWidget); // STATISTICS_VIEW (no controls)
    // Preferred (not the QStackedWidget default of Expanding) plus the same
    // stretch as the view selector above -> each takes half the bar.
    selectorStack->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    styledBar1Layout->addWidget(selectorStack, 1);

    m_histogram = new OpenMVPluginHistogram;
    m_boardInfoView = new OpenMVBoardInfoView;
    m_memoryView = new OpenMVMemoryView;
    m_channelsView = new OpenMVChannelsView;
    m_statisticsView = new OpenMVStatisticsView;
    QStackedWidget *paneStack = new QStackedWidget;
    paneStack->addWidget(m_histogram);
    paneStack->addWidget(m_boardInfoView);
    paneStack->addWidget(m_memoryView);
    paneStack->addWidget(m_channelsView);
    paneStack->addWidget(m_statisticsView);
    QWidget *tempWidget1 = new QWidget;
    QVBoxLayout *tempLayout1 = new QVBoxLayout;
    tempLayout1->setContentsMargins(0, 0, 0, 0);
    tempLayout1->setSpacing(0);
    tempLayout1->addWidget(styledBar1);
    tempLayout1->addWidget(paneStack);
    tempWidget1->setLayout(tempLayout1);

    connect(colorSpace, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), m_histogram, &OpenMVPluginHistogram::colorSpaceChanged);
    // Feed the histogram every frame so switching to it always shows current
    // data rather than a stale plot from when it was last visible.
    connect(m_frameBuffer, &OpenMVPluginFB::pixmapUpdate, m_histogram, &OpenMVPluginHistogram::pixmapUpdate);

    connect(m_histogram, &OpenMVPluginHistogram::focusMetric, m_frameBuffer, &OpenMVPluginFB::focusMetric);

    // Pane view updates. processEvents() polls while connected (and
    // disconnectClicked drains in-flight commands before tearing down), so
    // these consumers just render whatever arrives -- when disconnected no
    // new data comes and the views keep their last state.
    connect(m_iodevice, &OpenMVPluginIO::memoryStats,
            m_memoryView, &OpenMVMemoryView::memoryStats);

    connect(m_iodevice, &OpenMVPluginIO::systemInfo, this, [this] (const QVariantMap &info) {
        m_boardInfoView->systemInfo(info, m_fullBoardType, m_boardId, m_sensorType, m_portName, m_iodevice->getProfileEnabled());
    });

    connect(m_iodevice, &OpenMVPluginIO::protocolStats,
            m_statisticsView, &OpenMVStatisticsView::protocolStats);

    connect(m_iodevice, &OpenMVPluginIO::channelsData,
            m_channelsView, &OpenMVChannelsView::channelsData);

    // Track whether the script is publishing any channels; the poll loop
    // drops to a slow discovery rate while there are none (the camera layer
    // sends nothing on the wire for an empty read, so discovery is free).
    connect(m_iodevice, &OpenMVPluginIO::channelsData, this, [this] (const QVariantList &channels) {
        m_userChannelsPresent = !channels.isEmpty();

        // Recording names the board in its files, and this is the one place
        // that runs while channels are live.
        m_channelsView->setDevice(m_boardType, m_boardId);
    });

    // Control changes in the Channels view write back to the script's
    // channel; coalesce per channel while a firmware operation is running.
    connect(m_channelsView, &OpenMVChannelsView::writeChannel, this, [this] (const QString &name, const QByteArray &data) {
        if(m_connected)
        {
            if(!m_working)
            {
                m_iodevice->writeChannel(name, data);
            }
            else
            {
                deferLatest(QStringLiteral("writeChannel:") + name, [this, name, data] {
                    m_iodevice->writeChannel(name, data);
                });
            }
        }
    });

    connect(paneView, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this, [paneStack, selectorStack] (int index) {
        paneStack->setCurrentIndex(index);
        selectorStack->setCurrentIndex(index);
    });

    connect(m_frameBuffer, &OpenMVPluginFB::resolutionAndROIUpdate, this, [this, frameBufferLabel] (const QSize &res, const QRect &roi, int focus) {
        m_mcpFbResolution = res;
        m_mcpFbRoi = roi;
        m_mcpFbFocus = focus;
        // The actual format of the arriving frames (from the V2 protocol)
        // rides in the title next to the resolution.
        QString name = m_frameFormatName.isEmpty()
            ? Tr::tr("Frame Buffer")
            : Tr::tr("Frame Buffer (%1)").arg(m_frameFormatName);

        if(res.isValid())
        {
            if(roi.isValid())
            {
                if((roi.width() > 1)
                || (roi.height() > 1))
                {
                    frameBufferLabel->setText(name + Tr::tr(" - Res (w:%1, h:%2) - ROI (x:%3, y:%4, w:%5, h:%6) - Pixels (%7) - Focus (%8)").arg(res.width()).arg(res.height()).arg(roi.x()).arg(roi.y()).arg(roi.width()).arg(roi.height()).arg(roi.width() * roi.height()).arg(focus));
                }
                else
                {
                    frameBufferLabel->setText(name + Tr::tr(" - Res (w:%1, h:%2) - Point (x:%3, y:%4)").arg(res.width()).arg(res.height()).arg(roi.x()).arg(roi.y()));
                }
            }
            else
            {
                frameBufferLabel->setText(name + Tr::tr(" - Res (w:%1, h:%2) - Focus (%3)").arg(res.width()).arg(res.height()).arg(focus));
            }
        }
        else
        {
            frameBufferLabel->setText(name);
        }
    });

    Core::MiniSplitter *msplitter = widget->m_msplitter;
    Core::MiniSplitter *hsplitter = widget->m_hsplitter;
    Core::MiniSplitter *vsplitter = widget->m_vsplitter;
    vsplitter->insertWidget(0, tempWidget0);
    vsplitter->insertWidget(1, tempWidget1);
    vsplitter->setStretchFactor(0, 0);
    vsplitter->setStretchFactor(1, 1);
    vsplitter->setCollapsible(0, true);
    vsplitter->setCollapsible(1, true);

    connect(widget->m_leftDrawer, &QToolButton::clicked, this, [widget, hsplitter] {
        hsplitter->setSizes(QList<int>() << 1 << hsplitter->sizes().at(1));
        widget->m_leftDrawer->parentWidget()->hide();
    });

    connect(hsplitter, &Core::MiniSplitter::splitterMoved, this, [widget, hsplitter] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) widget->m_leftDrawer->parentWidget()->setVisible(!hsplitter->sizes().at(0));
    });

    connect(widget->m_rightDrawer, &QToolButton::clicked, this, [widget, hsplitter] {
        hsplitter->setSizes(QList<int>() << hsplitter->sizes().at(0) << 1);
        widget->m_rightDrawer->parentWidget()->hide();
    });

    connect(hsplitter, &Core::MiniSplitter::splitterMoved, this, [widget, hsplitter] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) widget->m_rightDrawer->parentWidget()->setVisible(!hsplitter->sizes().at(1));
    });

    connect(widget->m_topDrawer, &QToolButton::clicked, this, [widget, vsplitter] {
        vsplitter->setSizes(QList<int>() << 1 <<  vsplitter->sizes().at(1));
        widget->m_topDrawer->parentWidget()->hide();
        // Handle Special Case to fix 1px Graphical issue.
        vsplitter->setProperty("NoDrawToolBarBorders", false);
    });

    connect(vsplitter, &Core::MiniSplitter::splitterMoved, this, [widget, vsplitter] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) widget->m_topDrawer->parentWidget()->setVisible(!vsplitter->sizes().at(0));
        // Handle Special Case to fix 1px Graphical issue.
        vsplitter->setProperty("NoDrawToolBarBorders", widget->m_topDrawer->parentWidget()->isVisible());
    });

    connect(widget->m_bottomDrawer, &QToolButton::clicked, this, [widget, vsplitter] {
        vsplitter->setSizes(QList<int>() << vsplitter->sizes().at(0) << 1);
        widget->m_bottomDrawer->parentWidget()->hide();
    });

    connect(vsplitter, &Core::MiniSplitter::splitterMoved, this, [widget, vsplitter] (int pos, int index) {
        Q_UNUSED(pos) Q_UNUSED(index) widget->m_bottomDrawer->parentWidget()->setVisible(!vsplitter->sizes().at(1));
    });

    connect(m_iodevice, &OpenMVPluginIO::printData, this, [] (const QByteArray &data) { Core::MessageManager::printData(data); });
    connect(m_iodevice, &OpenMVPluginIO::printData, this, &OpenMVPlugin::errorFilter);
    connect(m_iodevice, &OpenMVPluginIO::printData, this, &OpenMVPlugin::mcpTerminalData);

    connect(m_iodevice, &OpenMVPluginIO::frameBufferData, this, [this] {
        m_queue.push_back(m_timer.restart());

        if(m_queue.size() > FPS_AVERAGE_BUFFER_DEPTH)
        {
            m_queue.pop_front();
        }

        qint64 average = 0;

        for(int i = 0; i < m_queue.size(); i++)
        {
            average += m_queue.at(i);
        }

        average /= m_queue.size();

        m_fpsIde = average ? (1000.0 / double(average)) : 0.0;
        refreshFpsButton();
    });

    // v5.0.0 cameras report their true FPS in each frame's stream header. Cache it (the frame
    // handler above fires right after and renders both values). The seed is the camera's own
    // number, not a PC-side time diff -- but it still zeroes on the same frame timeout below.
    connect(m_iodevice, &OpenMVPluginIO::cameraFrameRate, this, [this] (double fps) {
        if(!m_fpsCameraValid)
        {
            m_fpsCameraValid = true;
            // Two values need more room than the single-value width reserved at creation.
            m_fpsButton->setMinimumWidth(m_fpsButton->fontMetrics().horizontalAdvance(QStringLiteral("FPS: 000.0 Cam - 000.0 IDE")));
        }

        // Smooth the on-camera rate with the same sliding-window average as the IDE counter,
        // seeded by the camera's reported FPS instead of a PC-side time diff.
        m_cameraQueue.push_back(fps);

        if(m_cameraQueue.size() > FPS_AVERAGE_BUFFER_DEPTH)
        {
            m_cameraQueue.pop_front();
        }

        double sum = 0.0;

        for(int i = 0; i < m_cameraQueue.size(); i++)
        {
            sum += m_cameraQueue.at(i);
        }

        m_fpsCamera = m_cameraQueue.size() ? (sum / m_cameraQueue.size()) : 0.0;
        refreshFpsButton();
    });

    ///////////////////////////////////////////////////////////////////////////

    m_datasetEditor = new OpenMVDatasetEditor;
    connect(m_frameBuffer, &OpenMVPluginFB::pixmapUpdate, m_datasetEditor, &OpenMVDatasetEditor::frameBufferData);

    QLabel *dataSetEditorLabel = new QLabel(Tr::tr("Dataset Editor"));
    connect(m_datasetEditor, &OpenMVDatasetEditor::rootPathSet, this, [dataSetEditorLabel] (const QString &path) { dataSetEditorLabel->setToolTip(path); });

    Utils::StyledBar *datasetEditorStyledBar0 = new Utils::StyledBar;
    QHBoxLayout *datasetEditorStyledBarLayout0 = new QHBoxLayout;
    datasetEditorStyledBarLayout0->setContentsMargins(0, 0, 0, 0);
    datasetEditorStyledBarLayout0->setSpacing(0);
    datasetEditorStyledBarLayout0->addSpacing(4);
    datasetEditorStyledBarLayout0->addWidget(dataSetEditorLabel);
    datasetEditorStyledBarLayout0->addSpacing(6);
    datasetEditorStyledBar0->setLayout(datasetEditorStyledBarLayout0);

    QToolButton *datasetEditorCloseButton = new QToolButton;
    datasetEditorCloseButton->setIcon(Utils::Icons::CLOSE_TOOLBAR.icon());
    datasetEditorCloseButton->setToolTip(Tr::tr("Close"));
    datasetEditorStyledBarLayout0->addWidget(datasetEditorCloseButton);

    Utils::StyledBar *datasetEditorStyledBar1 = new Utils::StyledBar;
    QHBoxLayout *datasetEditorStyledBarLayout1 = new QHBoxLayout;
    datasetEditorStyledBarLayout1->setContentsMargins(0, 0, 0, 0);
    datasetEditorStyledBarLayout1->setSpacing(0);
    datasetEditorStyledBarLayout1->addSpacing(4);
    datasetEditorStyledBarLayout1->addWidget(new QLabel(Tr::tr("Image Preview")));
    datasetEditorStyledBarLayout1->addSpacing(6);
    datasetEditorStyledBar1->setLayout(datasetEditorStyledBarLayout1);

    OpenMVPluginFB *datasetEditorFB = new OpenMVPluginFB;
    datasetEditorFB->enableInteraction(false);
    datasetEditorFB->enableFitInView(true);
    connect(m_datasetEditor, &OpenMVDatasetEditor::pixmapUpdate, datasetEditorFB, &OpenMVPluginFB::frameBufferData);

    QAction *datasetEditorNewFolderAction = new QAction(QIcon(QStringLiteral(NEW_FOLDER_PATH)), Tr::tr("New Class Folder"), this);
    Core::Command *datasetEditorNewFolder = Core::ActionManager::registerAction(datasetEditorNewFolderAction, Utils::Id("OpenMV.NewClassFolder"));
    datasetEditorNewFolder->setDefaultKeySequence(QStringLiteral("Ctrl+Shift+N"));
    datasetEditorNewFolderAction->setEnabled(false);
    datasetEditorNewFolderAction->setVisible(false);
    connect(m_datasetEditor, &OpenMVDatasetEditor::visibilityChanged, datasetEditorNewFolderAction, &QAction::setEnabled);
    connect(datasetEditorNewFolderAction, &QAction::triggered, m_datasetEditor, &OpenMVDatasetEditor::newClassFolder);

    QAction *datasetEditorSnapshotAction = new QAction(QIcon(QStringLiteral(SNAPSHOT_PATH)), Tr::tr("Capture Data"), this);
    Core::Command *datasetEditorSnapshot = Core::ActionManager::registerAction(datasetEditorSnapshotAction, Utils::Id("OpenMV.CaptureData"));
    datasetEditorSnapshot->setDefaultKeySequence(QStringLiteral("Ctrl+Shift+S"));
    datasetEditorSnapshotAction->setEnabled(false);
    datasetEditorSnapshotAction->setVisible(false);
    connect(m_datasetEditor, &OpenMVDatasetEditor::snapshotEnable, datasetEditorSnapshotAction, &QAction::setEnabled);
    connect(datasetEditorSnapshotAction, &QAction::triggered, m_datasetEditor, &OpenMVDatasetEditor::snapshot);

    Core::Internal::FancyActionBar *datasetEditorActionBar = new Core::Internal::FancyActionBar(widget);
    widget->insertCornerWidget(2, datasetEditorActionBar);

    datasetEditorActionBar->insertAction(0, datasetEditorNewFolder->action());
    datasetEditorActionBar->insertAction(1, datasetEditorSnapshot->action());

    datasetEditorActionBar->setProperty("no_separator", true);
    datasetEditorActionBar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

    Core::MiniSplitter *datasetEditorWidget = new Core::MiniSplitter(Qt::Vertical);

    QWidget *datasetEditorWidgetTop = new QWidget;
    QVBoxLayout *datasetEditorLayoutTop = new QVBoxLayout;
    datasetEditorLayoutTop->setContentsMargins(0, 0, 0, 0);
    datasetEditorLayoutTop->setSpacing(0);
    datasetEditorLayoutTop->addWidget(datasetEditorStyledBar0);
    datasetEditorLayoutTop->addWidget(m_datasetEditor);
    datasetEditorWidgetTop->setLayout(datasetEditorLayoutTop);
    datasetEditorWidget->insertWidget(0, datasetEditorWidgetTop);

    QWidget *datasetEditorWidgetBottom = new QWidget;
    QVBoxLayout *datasetEditorLayoutBottom = new QVBoxLayout;
    datasetEditorLayoutBottom->setContentsMargins(0, 0, 0, 0);
    datasetEditorLayoutBottom->setSpacing(0);
    datasetEditorLayoutBottom->addWidget(datasetEditorStyledBar1);
    datasetEditorLayoutBottom->addWidget(datasetEditorFB);
    datasetEditorWidgetBottom->setLayout(datasetEditorLayoutBottom);
    datasetEditorWidget->insertWidget(1, datasetEditorWidgetBottom);

    connect(closeDatasetAction, &QAction::triggered, this, [this, datasetEditorWidget] { m_datasetEditor->setRootPath(QString()); datasetEditorWidget->hide(); });
    connect(datasetEditorCloseButton, &QToolButton::clicked, this, [this, datasetEditorWidget] { m_datasetEditor->setRootPath(QString()); datasetEditorWidget->hide(); });
    connect(m_datasetEditor, &OpenMVDatasetEditor::rootPathClosed, this, [] (const QString &path) { Core::EditorManager::closeEditors(Core::DocumentModel::editorsForFilePath(Utils::FilePath::fromString(path).pathAppended(QStringLiteral("/dataset_capture_script.py")))); });
    connect(m_datasetEditor, &OpenMVDatasetEditor::rootPathSet, datasetEditorWidget, &QWidget::show);
    connect(m_datasetEditor, &OpenMVDatasetEditor::visibilityChanged, this, [exportDataseFlatAction, uploadToEdgeImpulseProjectAction, uploadToEdgeImpulseByAPIKeyAction, closeDatasetAction, datasetEditorNewFolderAction, datasetEditorSnapshotAction, datasetEditorActionBar] (bool visible) {
        exportDataseFlatAction->setEnabled(visible);
        uploadToEdgeImpulseProjectAction->setEnabled(visible && (!loggedIntoEdgeImpulse().isEmpty()));
        uploadToEdgeImpulseByAPIKeyAction->setEnabled(visible);
        closeDatasetAction->setEnabled(visible);
        datasetEditorNewFolderAction->setVisible(visible);
        datasetEditorSnapshotAction->setVisible(visible);
        datasetEditorActionBar->setVisible(visible);
    });

    exportDataseFlatAction->setDisabled(true);
    uploadToEdgeImpulseProjectAction->setDisabled(true);
    uploadToEdgeImpulseByAPIKeyAction->setDisabled(true);
    closeDatasetAction->setDisabled(true);
    datasetEditorActionBar->hide();
    datasetEditorWidget->hide();

    msplitter->insertWidget(0, datasetEditorWidget);
    msplitter->setStretchFactor(0, 0);
    msplitter->setCollapsible(0, false);

    ///////////////////////////////////////////////////////////////////////////

    m_boardLabel = new Utils::ElidingLabel(Tr::tr("Board:"));
    m_boardLabel->setToolTip(Tr::tr("Camera board type"));
    m_boardLabel->setDisabled(true);
    Core::ICore::statusBar()->addPermanentWidget(m_boardLabel);
    Core::ICore::statusBar()->addPermanentWidget(new QLabel());

    m_registerButton = new Utils::ElidingToolButton();
    m_registerButton->setVisible(false);
    m_registerButtonSpacer = new QLabel();
    m_registerButtonSpacer->setVisible(false);
    Core::ICore::statusBar()->addPermanentWidget(m_registerButton);
    Core::ICore::statusBar()->addPermanentWidget(m_registerButtonSpacer);
    connect(m_registerButton, &QToolButton::clicked, this, [this] {
        if (m_connected) registerOpenMVCam(m_boardType, m_boardId, m_boardVendor);
    });

    m_sensorLabel = new Utils::ElidingLabel(Tr::tr("Sensor:"));
    m_sensorLabel->setToolTip(Tr::tr("Camera sensor module"));
    m_sensorLabel->setDisabled(true);
    Core::ICore::statusBar()->addPermanentWidget(m_sensorLabel);
    Core::ICore::statusBar()->addPermanentWidget(new QLabel());

    m_versionButton = new Utils::ElidingToolButton;
    m_versionButton->setText(Tr::tr("Firmware Version:"));
    m_versionButton->setToolTip(Tr::tr("Camera firmware version"));
    m_versionButton->setDisabled(true);
    Core::ICore::statusBar()->addPermanentWidget(m_versionButton);
    Core::ICore::statusBar()->addPermanentWidget(new QLabel());
    connect(m_versionButton, &QToolButton::clicked, this, &OpenMVPlugin::updateCam);

    m_portLabel = new Utils::ElidingToolButton;
    m_portLabel->setText(Tr::tr("Serial Port:"));
    m_portLabel->setToolTip(Tr::tr("Camera serial port -- click to give this camera a friendly name"));
    m_portLabel->setDisabled(true);
    Core::ICore::statusBar()->addPermanentWidget(m_portLabel);
    Core::ICore::statusBar()->addPermanentWidget(new QLabel());
    connect(m_portLabel, &QToolButton::clicked, this, &OpenMVPlugin::setPortAlias);

    m_pathButton = new Utils::ElidingToolButton;
    m_pathButton->setText(Tr::tr("No Drive"));
    m_pathButton->setToolTip(Tr::tr("Drive associated with port"));
    m_pathButton->setDisabled(true);
    Core::ICore::statusBar()->addPermanentWidget(m_pathButton);
    Core::ICore::statusBar()->addPermanentWidget(new QLabel());
    connect(m_pathButton, &QToolButton::clicked, this, &OpenMVPlugin::setPortPath);

    m_fpsButton = new Utils::ElidingToolButton;
    m_fpsButton->setText(Tr::tr("FPS:"));
    m_fpsButton->setToolTip(Tr::tr("May be different from camera FPS"));
    m_fpsButton->setDisabled(true);
    m_fpsButton->setMinimumWidth(m_fpsButton->fontMetrics().horizontalAdvance(QStringLiteral("FPS: 000.000")));
    Core::ICore::statusBar()->addPermanentWidget(m_fpsButton);
    connect(m_fpsButton, &QToolButton::clicked, this, &OpenMVPlugin::setSpacing);

    // The Memory view's labels track the status bar's font so its text renders
    // at the same size as the rest of the IDE chrome.
    m_memoryView->setFont(m_boardLabel->font());

#ifdef Q_OS_MAC
    QApplication::setFont(m_boardLabel->font(), "QToolButton");
#endif

    ///////////////////////////////////////////////////////////////////////////

    Utils::QtcSettings *settings = Core::ICore::settings();
    // Viewer mode starts with a clean editor. The editor is hidden, so restoring the
    // previous session's open documents would silently feed a leftover script to the
    // Run button / auto-run. The only script present should be one passed on the
    // command line (auto-run runs it) or chosen from disk.
    if(!m_viewerMode)
    {
        Core::EditorManager::restoreState(
            settings->value(SETTINGS_GROUP "/" EDITOR_MANAGER_STATE).toByteArray());
    }
    m_autoReconnectAction->setChecked(
        m_autoConnect || settings->value(SETTINGS_GROUP "/" AUTO_RECONNECT_STATE, m_autoReconnectAction->isChecked()).toBool());
    // Viewer mode persists this independently (its own key) so its default-off
    // state isn't inherited from / leaked to the normal IDE.
    m_stopOnConnectDiconnectionAction->setChecked(
        (!m_disableStop) && settings->value(QByteArray(m_viewerMode
            ? (SETTINGS_GROUP "/" VIEWER_STOP_SCRIPT_CONNECT_DISCONNECT_STATE)
            : (SETTINGS_GROUP "/" STOP_SCRIPT_CONNECT_DISCONNECT_STATE)),
            m_stopOnConnectDiconnectionAction->isChecked()).toBool());
    m_enableSyncingImportsAction->setChecked(
        settings->value(SETTINGS_GROUP "/" ENABLE_SYNCING_IMPORTS_STATE,
                       m_enableSyncingImportsAction->isChecked()).toBool());
    m_enableFilteringExamplesAction->setChecked(
        settings->value(SETTINGS_GROUP "/" ENABLE_FILTERING_EXAMPLES_STATE,
                       m_enableFilteringExamplesAction->isChecked()).toBool());
    m_connectAction->setEnabled(!m_autoReconnectAction->isChecked());
    m_disconnectAction->setEnabled(!m_autoReconnectAction->isChecked());
    if(m_autoReconnectAction->isChecked()) {
        static_cast<Utils::ProxyAction *>(m_connectCommand->action())->setOverrideToolTip(m_autoReconnectAction->toolTip());
        static_cast<Utils::ProxyAction *>(m_disconnectCommand->action())->setOverrideToolTip(m_autoReconnectAction->toolTip());
    } else {
        static_cast<Utils::ProxyAction *>(m_connectCommand->action())->setOverrideToolTip(QString());
        static_cast<Utils::ProxyAction *>(m_disconnectCommand->action())->setOverrideToolTip(QString());
    }
    zoomButton->setChecked(
        settings->value(SETTINGS_GROUP "/" ZOOM_STATE, zoomButton->isChecked()).toBool());
    setJpgCompressEnabled(
        settings->value(SETTINGS_GROUP "/" JPG_COMPRESS_STATE, jpgCompressEnabled()).toBool());
    {
        // The combo only holds Off/On until a camera connects, so a saved
        // sensor index (2+) can't be applied yet: keep the raw value for
        // updateFrameBufferSources() to clamp against the real list.
        int sourceIndex = settings->value(SETTINGS_GROUP "/" FRAME_BUFFER_SOURCE_STATE, m_frameBufferSource->currentIndex()).toInt();

        // Pre-5.0.1 stored the frame buffer switch as a bool under its own key.
        if((!settings->contains(SETTINGS_GROUP "/" FRAME_BUFFER_SOURCE_STATE))
        && settings->value(SETTINGS_GROUP "/" DISABLE_FRAME_BUFFER_STATE_LEGACY).toBool())
        {
            sourceIndex = 0;
        }

        m_frameBufferSource->setCurrentIndex(qBound(0, sourceIndex, m_frameBufferSource->count() - 1));
        m_frameBufferSourceSavedIndex = sourceIndex;
    }
    colorSpace->setCurrentIndex(
        settings->value(SETTINGS_GROUP "/" HISTOGRAM_COLOR_SPACE_STATE, colorSpace->currentIndex()).toInt());
    paneView->setCurrentIndex(
        settings->value(SETTINGS_GROUP "/" HISTOGRAM_PANE_VIEW_STATE, paneView->currentIndex()).toInt());
    QFont font = TextEditor::TextEditorSettings::fontSettings().defaultFixedFontFamily();
    font.setPointSize(TextEditor::TextEditorSettings::fontSettings().defaultFontSize());
    Core::MessageManager::outputWindow()->setBaseFont(font);
    Core::MessageManager::outputWindow()->setWheelZoomEnabled(true);
    Core::MessageManager::outputWindow()->setFontZoom(
        settings->value(SETTINGS_GROUP "/" OUTPUT_WINDOW_FONT_ZOOM_STATE).toFloat());
    // In viewer mode the Text Editor settings page is hidden, so the serial terminal
    // tab width comes from the Core setting (Environment > Interface) instead.
    if(m_viewerMode)
    {
        Core::MessageManager::outputWindow()->setTabSettings(Core::ICore::serialTerminalTabSize());
        connect(Core::ICore::instance(), &Core::ICore::serialTerminalTabSizeChanged, this, [] (int tabSize) {
            Core::MessageManager::outputWindow()->setTabSettings(tabSize);
        });
    }
    else
    {
        Core::MessageManager::outputWindow()->setTabSettings(TextEditor::TextEditorSettings::codeStyle()->tabSettings().m_serialTerminalTabSize);
        connect(TextEditor::TextEditorSettings::codeStyle(), &TextEditor::ICodeStylePreferences::tabSettingsChanged, this, [] (const TextEditor::TabSettings &settings) {
            Core::MessageManager::outputWindow()->setTabSettings(settings.m_serialTerminalTabSize);
        });
    }
    m_useGetState = settings->value(SETTINGS_GROUP "/" LAST_USE_GET_STATE, true).toBool();
    m_frameSizeDumpSpacing = settings->value(SETTINGS_GROUP "/" LAST_FRAME_DUMP_SPACING, FRAME_SIZE_DUMP_SPACING).toInt();
    m_getScriptRunningSpacing = settings->value(SETTINGS_GROUP "/" LAST_GET_SCRIPT_RUNNING_SPACING, GET_SCRIPT_RUNNING_SPACING).toInt();
    m_getTxBufferSpacing = settings->value(SETTINGS_GROUP "/" LAST_GET_TX_BUFFER_SPACING, GET_TX_BUFFER_SPACING).toInt();
    m_getStateSpacing = settings->value(SETTINGS_GROUP "/" LAST_GET_STATE_SPACING, GET_STATE_SPACING).toInt();
    m_readProfileSpacing = settings->value(SETTINGS_GROUP "/" LAST_READ_PROFILE_SPACING, READ_PROFILE_SPACING).toInt();
    m_readChannelsSpacing = settings->value(SETTINGS_GROUP "/" LAST_READ_CHANNELS_SPACING, READ_CHANNELS_SPACING).toInt();
    m_dynamicFrameReading = settings->value(SETTINGS_GROUP "/" LAST_DYNAMIC_FRAME_READING, true).toBool();

    connect(m_ioport, &OpenMVPluginSerialPort::frameReady, this, [this] (bool ready) {
        m_dynamicFrameReadingPending = ready;
        m_dynamicFrameReadingLock = false;
    });

    connect(Core::MessageManager::outputWindow(), &Core::OutputWindow::writeBytes, m_iodevice, &OpenMVPluginIO::mainTerminalInput);

    // Route protocol debug lines into the Serial Terminal (same path as the camera's
    // serial output) instead of the default Qt handler / system console. Called from
    // the protocol/IO worker thread, so marshal to the GUI thread first.
    omv::OMVDebug::setSink([this] (const QString &line) {
        QMetaObject::invokeMethod(this, [line] {
            // ensureLineStart=true: never glue a debug line onto a dangling partial
            // line (e.g. the ">>> " prompt) left by the camera's serial output.
            Core::MessageManager::outputWindow()->appendText(line, true);
        }, Qt::QueuedConnection);
    });

    // Serial Terminal debug-logging button -> protocol debug flags. Levels:
    // 0 off, 1 commands (omvDebug), 2 + packets (transport log), 3 + fragments.
    auto applySerialDebugLevel = [] (int level) {
        // v2 protocol flags
        omv::OMVDebug::setEnabled(level >= 1);
        omv::OMVTransport::setLoggingEnabled(level >= 2);
        omv::OMVTransport::setFragmentLoggingEnabled(level >= 3);
        // v1 protocol (logs on the serial thread; shares the omvDebug sink)
        OpenMVPluginSerialPort::setDebugLevel(level);
    };
    connect(Core::MessageManager::outputWindow(), &Core::OutputWindow::serialDebugLevelChanged, this, applySerialDebugLevel);
    applySerialDebugLevel(Core::MessageManager::outputWindow()->serialDebugLevel());
    connect(Core::MessageManager::outputWindow()->getParser(), &Core::OpenMVPluginEscapeCodeParser::dataSetEditorSaveImage, datasetEditorSnapshotAction, &QAction::trigger);
    connect(Core::MessageManager::outputWindow()->getParser(), &Core::OpenMVPluginEscapeCodeParser::fbMessage, m_frameBuffer, &OpenMVPluginFB::fbMessage);
    connect(Core::MessageManager::outputWindow()->getParser(), &Core::OpenMVPluginEscapeCodeParser::fbBufferError, m_frameBuffer, &OpenMVPluginFB::fbBufferError);

    connect(Core::ICore::instance(), &Core::ICore::showEventSignal, this, [this, widget, settings, msplitter, hsplitter, vsplitter] {
        // Couple the frame-buffer/histogram divider with the editor/serial-terminal divider so Ctrl
        // (Cmd on macOS) + dragging either one moves both to the same height. Done here (on show),
        // not at construction, because the Edit mode's output pane is only realized in the widget
        // tree by now, so findChild can locate it. coupleSplitterDividers() is idempotent.
        if (QWidget *outputPane = Core::ICore::mainWindow()->findChild<QWidget *>(QStringLiteral("EditModeOutputPanePlaceHolder")))
        {
            if (QSplitter *editSplitter = qobject_cast<QSplitter *>(outputPane->parentWidget()))
                Core::coupleSplitterDividers(vsplitter, editSplitter);
        }

        const bool haveH = settings->contains(SETTINGS_GROUP "/" HSPLITTER_STATE);
        const bool haveV = settings->contains(SETTINGS_GROUP "/" VSPLITTER_STATE);
        if(settings->contains(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_PATH) && settings->value(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_LOADED).toBool()) m_datasetEditor->setRootPath(settings->value(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_PATH).toString());
        if(settings->contains(SETTINGS_GROUP "/" MSPLITTER_STATE)) msplitter->restoreState(settings->value(SETTINGS_GROUP "/" MSPLITTER_STATE).toByteArray());
        if(haveH) vsplitter->restoreState(settings->value(SETTINGS_GROUP "/" VSPLITTER_STATE).toByteArray()); // restore before HSPLITTER
        if(haveV) hsplitter->restoreState(settings->value(SETTINGS_GROUP "/" HSPLITTER_STATE).toByteArray()); // restore after VSPLITTER

        widget->m_leftDrawer->parentWidget()->setVisible(haveH ? (!hsplitter->sizes().at(0)) : false);
        widget->m_rightDrawer->parentWidget()->setVisible(haveH ? (!hsplitter->sizes().at(1)) : false);
        widget->m_topDrawer->parentWidget()->setVisible(haveV ? (!vsplitter->sizes().at(0)) : false);
        widget->m_bottomDrawer->parentWidget()->setVisible(haveV ? (!vsplitter->sizes().at(1)) : false);

        // Handle Special Case to fix 1px Graphical issue.
        vsplitter->setProperty("NoDrawToolBarBorders", widget->m_topDrawer->parentWidget()->isVisible());

        if (!haveH || !haveV) {
            QTimer::singleShot(0, this, [widget, haveH, haveV, hsplitter, vsplitter] {
                if (!haveH) {
                    const int w = qMax(1, hsplitter->width());
                    hsplitter->setSizes(QList<int>() << (w * 60 / 100) << (w * 40 / 100));
                }

                if (!haveV) {
                    const int h = qMax(1, vsplitter->height());
                    vsplitter->setSizes(QList<int>() << (h * 60 / 100) << (h * 40 / 100));
                }

                widget->m_leftDrawer->parentWidget()->setVisible(haveH ? (!hsplitter->sizes().at(0)) : false);
                widget->m_rightDrawer->parentWidget()->setVisible(haveH ? (!hsplitter->sizes().at(1)) : false);
                widget->m_topDrawer->parentWidget()->setVisible(haveV ? (!vsplitter->sizes().at(0)) : false);
                widget->m_bottomDrawer->parentWidget()->setVisible(haveV ? (!vsplitter->sizes().at(1)) : false);

                // Handle Special Case to fix 1px Graphical issue.
                vsplitter->setProperty("NoDrawToolBarBorders", widget->m_topDrawer->parentWidget()->isVisible());
            });
        }
    });

    connect(Core::ICore::instance(), &Core::ICore::hideEventSignal, this, [this, settings, msplitter, hsplitter, vsplitter] {
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_LOADED,
            !m_datasetEditor->rootPath().isEmpty());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" MSPLITTER_STATE,
            msplitter->saveState());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" HSPLITTER_STATE,
            hsplitter->saveState());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" VSPLITTER_STATE,
            vsplitter->saveState());
    });

    m_openTerminalMenuData = QList<openTerminalMenuData_t>();

    for(int i = 0, j = settings->beginReadArray(OPEN_TERMINAL_SETTINGS_GROUP); i < j; i++)
    {
        settings->setArrayIndex(i);
        openTerminalMenuData_t data;
        data.displayName = settings->value(OPEN_TERMINAL_DISPLAY_NAME).toString();
        data.optionIndex = settings->value(OPEN_TERMINAL_OPTION_INDEX).toInt();
        data.commandStr = settings->value(OPEN_TERMINAL_COMMAND_STR).toString();
        data.commandVal = settings->value(OPEN_TERMINAL_COMMAND_VAL).toInt();
        m_openTerminalMenuData.append(data);
    }

    settings->endArray();

    connect(Core::ICore::instance(), &Core::ICore::saveSettingsRequested, this, [this, zoomButton, colorSpace, paneView, msplitter, hsplitter, vsplitter] {
        Utils::QtcSettings *settings = Core::ICore::settings();
        // Don't let viewer mode clobber the normal IDE's remembered open documents --
        // it starts clean and never restores them anyway.
        if(!m_viewerMode) settings->setValue(SETTINGS_GROUP "/" EDITOR_MANAGER_STATE,
            Core::EditorManager::saveState());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" LAST_DATASET_EDITOR_LOADED,
            !m_datasetEditor->rootPath().isEmpty());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" MSPLITTER_STATE,
            msplitter->saveState());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" HSPLITTER_STATE,
            hsplitter->saveState());
        if(!isNoShow()) settings->setValue(SETTINGS_GROUP "/" VSPLITTER_STATE,
            vsplitter->saveState());
        if(!m_autoConnect) settings->setValue(SETTINGS_GROUP "/" AUTO_RECONNECT_STATE,
            m_autoReconnectAction->isChecked());
        if(!m_disableStop) settings->setValue(QByteArray(m_viewerMode
            ? (SETTINGS_GROUP "/" VIEWER_STOP_SCRIPT_CONNECT_DISCONNECT_STATE)
            : (SETTINGS_GROUP "/" STOP_SCRIPT_CONNECT_DISCONNECT_STATE)),
            m_stopOnConnectDiconnectionAction->isChecked());
        settings->setValue(SETTINGS_GROUP "/" ENABLE_SYNCING_IMPORTS_STATE,
            m_enableSyncingImportsAction->isChecked());
        settings->setValue(SETTINGS_GROUP "/" ENABLE_FILTERING_EXAMPLES_STATE,
            m_enableFilteringExamplesAction->isChecked());
        settings->setValue(SETTINGS_GROUP "/" ZOOM_STATE,
            zoomButton->isChecked());
        settings->setValue(SETTINGS_GROUP "/" JPG_COMPRESS_STATE,
            jpgCompressEnabled());
        settings->setValue(SETTINGS_GROUP "/" FRAME_BUFFER_SOURCE_STATE,
            (m_frameBufferSourceSavedIndex >= 0) ? m_frameBufferSourceSavedIndex : m_frameBufferSource->currentIndex());
        settings->setValue(SETTINGS_GROUP "/" HISTOGRAM_COLOR_SPACE_STATE,
            colorSpace->currentIndex());
        settings->setValue(SETTINGS_GROUP "/" HISTOGRAM_PANE_VIEW_STATE,
            paneView->currentIndex());
        settings->setValue(SETTINGS_GROUP "/" OUTPUT_WINDOW_FONT_ZOOM_STATE,
            Core::MessageManager::outputWindow()->fontZoom());

        settings->beginWriteArray(OPEN_TERMINAL_SETTINGS_GROUP);

        for(int i = 0, j = m_openTerminalMenuData.size(); i < j; i++)
        {
            settings->setArrayIndex(i);
            settings->setValue(OPEN_TERMINAL_DISPLAY_NAME, m_openTerminalMenuData.at(i).displayName);
            settings->setValue(OPEN_TERMINAL_OPTION_INDEX, m_openTerminalMenuData.at(i).optionIndex);
            settings->setValue(OPEN_TERMINAL_COMMAND_STR, m_openTerminalMenuData.at(i).commandStr);
            settings->setValue(OPEN_TERMINAL_COMMAND_VAL, m_openTerminalMenuData.at(i).commandVal);
        }

        settings->endArray();
    });

    ///////////////////////////////////////////////////////////////////////////

    Core::IEditor *editor = Core::EditorManager::currentEditor();

    if(!editor)
    {
        QList<Core::IEditor *> editors = Core::EditorManager::visibleEditors();

        if(!editors.isEmpty())
        {
            editor = editors.first();
        }
    }

#ifdef OPENMV_FACTORY_IDE
    QString filePath = Core::ICore::allUsersResourcePath(QStringLiteral("firmware/scripts/self_test.py")).toString();

    QFile file(filePath);

    if(file.open(QIODevice::ReadOnly))
    {
        QByteArray data = file.readAll();

        if((file.error() == QFile::NoError) && (!data.isEmpty()))
        {
            Core::EditorManager::cutForwardNavigationHistory();
            Core::EditorManager::addCurrentPositionToNavigationHistory();

            QString titlePattern = QFileInfo(filePath).baseName().simplified() + QStringLiteral("_$.") + QFileInfo(filePath).completeSuffix();

            TextEditor::BaseTextEditor *self_test_editor = qobject_cast<TextEditor::BaseTextEditor *>(
                Core::EditorManager::openEditorWithContents("PythonEditor.PythonEditor", &titlePattern, data));

            if(self_test_editor)
            {
                self_test_editor->document()->setProperty("diffFilePath", QFileInfo(file).canonicalFilePath());
                Core::EditorManager::addCurrentPositionToNavigationHistory();
                self_test_editor->editorWidget()->configureGenericHighlighter();
                Core::EditorManager::activateEditor(self_test_editor);
                editor = self_test_editor;

                QTimer::singleShot(0, this, [this, self_test_editor, data] () {
                    QString filePath = tempFileForPythonEditor(data, self_test_editor->document()->displayName());

                    if(!filePath.isEmpty())
                    {
                        self_test_editor->document()->setTemporary(true);
                        self_test_editor->document()->setFilePath(Utils::FilePath::fromString(filePath));
                        emit qobject_cast<TextEditor::TextDocument *>(self_test_editor->document())->openFinishedSuccessfully();
                    }
                });
            }
        }
    }
#endif

    // Don't seed the default Hello World example in viewer mode -- the editor is
    // hidden and must stay clean, or the Run button / auto-run would pick up Hello
    // World instead of the command-line script (or the disk picker).
    if((!m_viewerMode) && (editor ? (editor->document() ? editor->document()->contents().isEmpty() : true) : true))
    {
        QString filePath = Core::ICore::allUsersResourcePath(QStringLiteral("examples/00-HelloWorld/helloworld.py")).toFSPathString();

        QFile file(filePath);

        if(file.open(QIODevice::ReadOnly))
        {
            QByteArray data = file.readAll();

            if((file.error() == QFile::NoError) && (!data.isEmpty()))
            {
                Core::EditorManager::cutForwardNavigationHistory();
                Core::EditorManager::addCurrentPositionToNavigationHistory();

                QString titlePattern = QFileInfo(filePath).baseName().simplified() + QStringLiteral("_$.") + QFileInfo(filePath).completeSuffix();
                data = fixScriptForSensor(data, false, true);

                TextEditor::BaseTextEditor *editor = qobject_cast<TextEditor::BaseTextEditor *>(
                    Core::EditorManager::openEditorWithContents("PythonEditor.PythonEditor", &titlePattern, data));

                if(editor)
                {
                    editor->document()->setProperty("diffFilePath", QFileInfo(file).canonicalFilePath());
                    // Snapshot the exact pristine contents so the connect-time
                    // "Fix Hello World" sync can tell "user never touched it"
                    // from "user typed something" without trusting isModified().
                    editor->document()->setProperty("OpenMVPristineHelloWorld", data);
                    Core::EditorManager::addCurrentPositionToNavigationHistory();
                    editor->editorWidget()->configureGenericHighlighter();
                    Core::EditorManager::activateEditor(editor);

                    QTimer::singleShot(0, this, [this, editor, data] () {
                        QString filePath = tempFileForPythonEditor(data, editor->document()->displayName());

                        if(!filePath.isEmpty())
                        {
                            editor->document()->setTemporary(true);
                            editor->document()->setFilePath(Utils::FilePath::fromString(filePath));
                            emit qobject_cast<TextEditor::TextDocument *>(editor->document())->openFinishedSuccessfully();
                        }
                    });
                }
            }
        }
    }

    ///////////////////////////////////////////////////////////////////////////

    QLoggingCategory::setFilterRules(QStringLiteral("qt.network.ssl.warning=false")); // https://stackoverflow.com/questions/26361145/qsslsocket-error-when-ssl-is-not-used

    if(!isNoShow()) connect(Core::ICore::instance(), &Core::ICore::coreOpened, this, [this] {

        QNetworkAccessManager *manager = new QNetworkAccessManager(this);

        connect(manager, &QNetworkAccessManager::finished, this, [this, manager] (QNetworkReply *reply) {

            QByteArray data = reply->readAll();

            if((reply->error() == QNetworkReply::NoError) && (!data.isEmpty()))
            {
                QRegularExpressionMatch match = QRegularExpression(QStringLiteral("^(\\d+)\\.(\\d+)\\.(\\d+)$")).match(QString::fromUtf8(data).trimmed());

                int major = match.captured(1).toInt();
                int minor = match.captured(2).toInt();
                int patch = match.captured(3).toInt();

                if((IDE_VERSION_MAJOR < major)
                || ((IDE_VERSION_MAJOR == major) && (IDE_VERSION_MINOR < minor))
                || ((IDE_VERSION_MAJOR == major) && (IDE_VERSION_MINOR == minor) && (IDE_VERSION_RELEASE < patch)))
                {
                    const QString updateMessage =
                        Tr::tr("A new version of %5 (%L1.%L2.%L3) is available for download. See the <a href=\"%L4\">release notes</a>.")
                            .arg(major).arg(minor).arg(patch)
                            .arg(webChangelogUrl(QStringLiteral("ide"), major, minor, patch).toString())
                            .arg(QGuiApplication::applicationDisplayName());
                    int boxChoice = OMVUI::choiceBox(QMessageBox::Information, Core::ICore::dialogParent(), Tr::tr("Update Available"), updateMessage,
                        QStringList() << Tr::tr("Download"), 0, true);

                    if(boxChoice == 0)
                    {
                        QUrl url = QUrl(QStringLiteral("https://openmv.io/pages/download"));

                        if(!QDesktopServices::openUrl(url))
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                                  QString(),
                                                  Tr::tr("Failed to open: \"%L1\"").arg(url.toString()));
                        }
                    }
                    else
                    {
                        QTimer::singleShot(0, this, &OpenMVPlugin::packageUpdate);
                    }
                }
                else
                {
                    QTimer::singleShot(0, this, &OpenMVPlugin::packageUpdate);
                }
            }
            else
            {
                QTimer::singleShot(0, this, &OpenMVPlugin::packageUpdate);
            }

            connect(reply, &QNetworkReply::destroyed, manager, &QNetworkAccessManager::deleteLater); reply->deleteLater();
        });

        QNetworkRequest request = QNetworkRequest(QUrl(QStringLiteral("https://raw.githubusercontent.com/openmv/openmv-ide-version/main/openmv-ide-version.txt")));
        QNetworkReply *reply = manager->get(request);

        if(reply)
        {
            connect(reply, &QNetworkReply::sslErrors, reply, static_cast<void (QNetworkReply::*)(void)>(&QNetworkReply::ignoreSslErrors));
        }
        else
        {
            QTimer::singleShot(0, this, &OpenMVPlugin::packageUpdate);
        }
    });

    //////////////////////////////////////////////////////////////////////////

    if(m_viewerMode)
    {
        m_enableSyncingImportsAction->setVisible(false);
        m_enableFilteringExamplesAction->setVisible(false);
        m_saveAction->setVisible(false);
        datasetEditorMenu->menu()->menuAction()->setVisible(false);

        // Hide the Diff submenu (contributed by the DiffEditor plugin) -- diffing
        // files is an authoring feature. Deferred so it runs after that plugin has
        // built the menu regardless of plugin init order.
        QTimer::singleShot(0, this, [] {
            if(Core::ActionContainer *diffMenu = Core::ActionManager::actionContainer(Utils::Id("Diff")))
                diffMenu->menu()->menuAction()->setVisible(false);
        });

        // Hide TabbedEditor
        QMainWindow *mainWindow = qobject_cast<QMainWindow *>(Core::ICore::mainWindow());
        mainWindow->centralWidget()->layout()->itemAt(0)->widget()->setVisible(false);

        // Hide the whole left sidebar (the corner-widget action bars) and put
        // Connect/Disconnect in the bottom-left of the status bar instead, so
        // the lone Connect button isn't orphaned on an otherwise empty strip.
        // Deferred: Core's ModeManager re-shows the mode-selection strip from
        // settings in its extensionsInitialized(), which runs AFTER this plugin's
        // (extensionsInitialized is invoked in reverse dependency order), so a
        // direct call here gets clobbered. A queued call lands after it.
        QTimer::singleShot(0, this, [widget] { widget->setSelectionWidgetVisible(false); });

        // Text-only (no icon): the connect/disconnect icons scale poorly at the
        // small status-bar button size, so show the action's text label instead.
        // The label still reflects state — Connect/Disconnect swap visibility
        // below, and enabled/tooltip track the action via setDefaultAction.
        QToolButton *connectButton = new QToolButton;
        connectButton->setAutoRaise(true);
        connectButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        connectButton->setDefaultAction(m_connectCommand->action());
        QToolButton *disconnectButton = new QToolButton;
        disconnectButton->setAutoRaise(true);
        disconnectButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        disconnectButton->setDefaultAction(m_disconnectCommand->action());

        // Add to the status bar (which reparents) BEFORE any setVisible() below --
        // otherwise the still-parentless buttons briefly show as transient top-level
        // windows (a flash on startup). Use Second (not First): OpenMV hides the
        // First/Third/RightCorner status bar containers; Second is the visible
        // bottom-left area (where the now-hidden output-pane buttons lived).
        Core::StatusBarManager::addStatusBarWidget(connectButton, Core::StatusBarManager::Second);
        Core::StatusBarManager::addStatusBarWidget(disconnectButton, Core::StatusBarManager::Second);

        // A standalone QToolButton tracks its action's enabled state but not its
        // visibility, so sync the Connect/Disconnect show/hide manually (they swap).
        auto syncConnect = [this, connectButton] { connectButton->setVisible(m_connectCommand->action()->isVisible()); };
        auto syncDisconnect = [this, disconnectButton] { disconnectButton->setVisible(m_disconnectCommand->action()->isVisible()); };
        connect(m_connectCommand->action(), &QAction::changed, connectButton, syncConnect);
        connect(m_disconnectCommand->action(), &QAction::changed, disconnectButton, syncDisconnect);
        syncConnect();
        syncDisconnect();

        // The Connect action's icon reflects the available transport (USB /
        // network / both; the "wifi" ports are really any IP connection). Since we
        // show text instead of the icon, mirror that in the label. The device poll
        // updates m_boardPresent/m_availableWifiPorts then calls setIcon(), which
        // emits the action's changed() signal, so we recompute the label off that
        // same signal (connected after setDefaultAction's own sync, so our text wins).
        auto syncConnectLabel = [this, connectButton] {
            QString label;
            if(!m_boardPresent)
                label = m_availableWifiPorts.isEmpty() ? Tr::tr("Connect") : Tr::tr("Connect (Network available)");
            else
                label = m_availableWifiPorts.isEmpty() ? Tr::tr("Connect (USB available)") : Tr::tr("Connect (USB & Network available)");
            connectButton->setText(label);
        };
        connect(m_connectCommand->action(), &QAction::changed, connectButton, syncConnectLabel);
        syncConnectLabel();

        // Same treatment for Run/Stop: surface those actions in the status bar to
        // the right of Connect/Disconnect (the sidebar that held them is hidden).
        // They swap visibility and are disabled when not connected, exactly as the
        // sidebar buttons did. In viewer mode the Run action runs a script from disk
        // (handled in startClicked), so nothing extra is needed here.
        QToolButton *startButton = new QToolButton;
        startButton->setAutoRaise(true);
        startButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        startButton->setDefaultAction(m_startCommand->action());
        QToolButton *stopButton = new QToolButton;
        stopButton->setAutoRaise(true);
        stopButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        stopButton->setDefaultAction(m_stopCommand->action());

        // Reparent before setVisible() (see Connect/Disconnect above).
        Core::StatusBarManager::addStatusBarWidget(startButton, Core::StatusBarManager::Second);
        Core::StatusBarManager::addStatusBarWidget(stopButton, Core::StatusBarManager::Second);

        auto syncStart = [this, startButton] { startButton->setVisible(m_startCommand->action()->isVisible()); };
        auto syncStop = [this, stopButton] { stopButton->setVisible(m_stopCommand->action()->isVisible()); };
        connect(m_startCommand->action(), &QAction::changed, startButton, syncStart);
        connect(m_stopCommand->action(), &QAction::changed, stopButton, syncStop);
        syncStart();
        syncStop();
    }
}

void OpenMVPlugin::updateConnectIcon()
{
    // Connect, badged with the transports a camera is available on (the "wifi" ports are
    // really any IP connection). Built once: the device poll calls this every scan.
    static const QIcon icons[4] = {Icons::connect(false, false), Icons::connect(false, true),
                                   Icons::connect(true, false), Icons::connect(true, true)};
    m_connectCommand->action()->setIcon(icons[(m_boardPresent ? 2 : 0) + (m_availableWifiPorts.isEmpty() ? 0 : 1)]);
}

bool OpenMVPlugin::delayedInitialize()
{
    // Keep the dev examples/docs caches current on launch -- but only once a dev cam
    // has established them. Users who never touch dev firmware never download these,
    // and the viewer never shows those menus, so it never caches them either.
    if((!m_viewerMode)
    && (Core::ICore::allUsersResourcePath(QStringLiteral("examples-dev")).exists()
    || Core::ICore::allUsersResourcePath(QStringLiteral("html-dev")).exists()))
    {
        backgroundSyncDevResources(DevExamples | DevDocs);
    }

    // Third Party Repositories update check (also in viewer mode - vendor
    // fleets updating through the viewer are the primary customer). Fetches
    // each repo's configUrl in the background; if anything is newer, ONE
    // aggregated prompt is shown once no other modal dialog is open.
    OpenMVThirdParty::checkAndPrompt(this,
        OpenMVThirdParty::FirmwarePart | (m_viewerMode ? 0 : (OpenMVThirdParty::ExamplesPart | OpenMVThirdParty::ModelsPart | OpenMVThirdParty::StubsPart)), false);

    // -auto_run in viewer mode runs the open script -- a file passed on the command
    // line that the IDE opens, after which auto-run runs the open document. The IDE
    // only opens a file as a runnable script in its text editor when its MIME type is
    // text (an image or binary opens in a non-text viewer with nothing to run). Detect
    // a misconfiguration here -- at startup, before connecting -- rather than erroring
    // on every connect. This runs in delayedInitialize() so the MIME database (only
    // safe to query from this phase onward) is fully populated.
    if(m_viewerMode && m_autoRun)
    {
        bool haveScriptFile = false;

        for(const QString &fileArg : ExtensionSystem::PluginManager::arguments())
        {
            QFileInfo info(fileArg);

            if(info.exists() && info.isFile() && info.isReadable()
            && Utils::mimeTypeForFile(fileArg).inherits(QStringLiteral("text/plain")))
            {
                haveScriptFile = true;
                break;
            }
        }

        if(!haveScriptFile)
        {
            displayError(Tr::tr("-auto_run in viewer mode requires a readable text script file argument on the command line."));
            exit(-1);
        }
    }

    // mDNS multicast listener: discover OpenMV cams advertising "openmv*.local" via an A record.
    {
        const quint16 mdnsPort = MDNS_PORT;
        const QHostAddress mdnsGroup(QStringLiteral(MDNS_MULTICAST_ADDRESS));

        QUdpSocket *mdnsSocket = new QUdpSocket(this);

        if(mdnsSocket->bind(QHostAddress::AnyIPv4, mdnsPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
        {
            // Join the group on every up, multicast-capable, non-loopback interface.
            for(const QNetworkInterface &iface : QNetworkInterface::allInterfaces())
            {
                const auto flags = iface.flags();
                if(flags.testFlag(QNetworkInterface::IsUp) &&
                   flags.testFlag(QNetworkInterface::IsRunning) &&
                   flags.testFlag(QNetworkInterface::CanMulticast) &&
                   !flags.testFlag(QNetworkInterface::IsLoopBack))
                {
                    mdnsSocket->joinMulticastGroup(mdnsGroup, iface);
                }
            }

            connect(mdnsSocket, &QUdpSocket::readyRead, this, [this, mdnsSocket] {
                const quint16 deviceDebugPort = OPENMVCAM_BROADCAST_PORT;   // 0xABD1, the wifi-debug port
                const QString hostPrefix = QStringLiteral(MDNS_HOST_PREFIX);
                const QString hostSuffix = QStringLiteral(MDNS_HOST_SUFFIX);

                while(mdnsSocket->hasPendingDatagrams())
                {
                    QByteArray data(mdnsSocket->pendingDatagramSize(), 0);
                    mdnsSocket->readDatagram(data.data(), data.size());

                    for(const QPair<QString, QHostAddress> &record : parseMdnsARecords(data))
                    {
                        const QString &host = record.first;

                        if(!host.startsWith(hostPrefix, Qt::CaseInsensitive) ||
                           !host.endsWith(hostSuffix, Qt::CaseInsensitive))
                        {
                            continue;
                        }

                        wifiPort_t wifiPort;
                        wifiPort.name = host.chopped(hostSuffix.size());            // drop ".local" -> "omv-<serial>"
                        wifiPort.serialNumber = wifiPort.name.mid(hostPrefix.size()); // strip "omv-" -> "<serial>"
                        wifiPort.addressAndPort = QStringLiteral("%1:%2").arg(record.second.toString()).arg(deviceDebugPort);
                        wifiPort.time = QTime::currentTime();

                        const int existing = m_availableWifiPorts.indexOf(wifiPort);
                        if(existing < 0)
                        {
                            m_availableWifiPorts.append(wifiPort);
                            updateConnectIcon();
                        }
                        else
                        {
                            // Same camera re-announcing -- refresh the whole entry, not just the
                            // timestamp, so an address change (LAN <-> WiFi switch) takes effect on
                            // the first announcement from the new interface.
                            m_availableWifiPorts[existing] = wifiPort;
                        }
                    }
                }
            });
        }
        else
        {
            delete mdnsSocket;
        }
    }

    m_hardwareMonitor = new HardwareMonitor(this);
    m_serialScanTimer = nullptr;
    m_driveScanTimer = nullptr;

    // Scan Serial Ports
    {
        QThread *thread = new QThread;
        ScanSerialPortsThread *scanSerialPortsThread = new ScanSerialPortsThread(QJsonDocument(m_firmwareSettings), QString(m_serialNumberFilter));
        scanSerialPortsThread->moveToThread(thread);
        m_serialScanTimer = new QTimer(this);

        connect(m_serialScanTimer, &QTimer::timeout, scanSerialPortsThread, [this, scanSerialPortsThread] () {
            if (!m_connected) {
                scanSerialPortsThread->scanSerialPortsSlot();
            }
        });

        connect(scanSerialPortsThread, &ScanSerialPortsThread::serialPorts, this, [this] (const QPair<QStringList, QStringList> &output) {
            QTime currentTime = QTime::currentTime();

            for(QList<wifiPort_t>::iterator it = m_availableWifiPorts.begin(); it != m_availableWifiPorts.end(); )
            {
                if(qAbs(it->time.secsTo(currentTime)) >= WIFI_PORT_RETIRE)
                {
                    it = m_availableWifiPorts.erase(it);
                }
                else
                {
                    it++;
                }
            }

            m_boardPresentStringListHistory.append(!output.first.isEmpty());
            while (m_boardPresentStringListHistory.size() > 1) m_boardPresentStringListHistory.removeFirst();
            int stringListHistoryCount = 0;

            for (const bool present : qAsConst(m_boardPresentStringListHistory)) {
                if (present) stringListHistoryCount++;
            }

            m_boardPresentDFUDevicesHistory.append(!output.second.isEmpty());
            while (m_boardPresentDFUDevicesHistory.size() > 3) m_boardPresentDFUDevicesHistory.removeFirst();
            int dfuDevicesHistoryCount = 0;

            for (const bool present : qAsConst(m_boardPresentDFUDevicesHistory)) {
                if (present) dfuDevicesHistoryCount++;
            }

            m_nonDFUBoardPresent = stringListHistoryCount >= 1;
            m_boardPresent = m_nonDFUBoardPresent || (dfuDevicesHistoryCount >= 3);

            updateConnectIcon();

            // (m_romfsSessionActive: the ROMFS editor is mid-session - its
            // read ends with a reset that re-enumerates the cam, and an
            // auto-reconnect would then connect underneath the modal editor.)
            if(m_nonDFUBoardPresent && m_autoReconnectAction->isChecked() && (!m_working) && (!m_connected) && (!m_firmwareUpdateInProgress) && (!loaderDialogActive()) && (!m_romfsSessionActive))
            {
                QTimer::singleShot(1000, this, [this] { if(m_autoReconnectAction->isChecked() && (!m_working) && (!m_connected) && (!m_firmwareUpdateInProgress) && (!loaderDialogActive()) && (!m_romfsSessionActive)) emit m_connectAction->triggered(); });
            }
        });

        connect(this, &OpenMVPlugin::destroyed,
                scanSerialPortsThread, &ScanSerialPortsThread::deleteLater);

        connect(scanSerialPortsThread, &ScanSerialPortsThread::destroyed,
                thread, &QThread::quit);

        connect(thread, &QThread::finished,
                thread, &QThread::deleteLater);

        thread->start();
        m_serialScanTimer->start(1000);
        QTimer::singleShot(0, scanSerialPortsThread, &ScanSerialPortsThread::scanSerialPortsSlot);
    }

    // 10 s hardware-event scan window, shared by the drive-scan and scan-window blocks below.
    QTimer *scanWindowTimer = new QTimer(this);

    // Scan Drives
    {
        QThread *thread = new QThread;
        m_scanDriveThread = new ScanDriveThread();
        m_scanDriveThread->moveToThread(thread);
        m_driveScanTimer = new QTimer(this);

        // Runs on the GUI thread (receiver is `this`) so the predicate reads
        // m_availableDrives/version state safely; the actual scan (which spawns
        // PowerShell) is queued onto the scan thread. Keep scanning while
        // disconnected or driveless, and -- once connected -- until the cam
        // drive serial-matches or the bounded retry window elapses. This lets a
        // later scan supersede an early one taken before the cam's USB drive (or
        // its serial) had populated, without spawning PowerShell forever.
        connect(m_driveScanTimer, &QTimer::timeout, this, [this, scanWindowTimer] () {
            const bool resolved = camDriveResolved();
            const bool retrying = m_connected && (!resolved) && (m_driveRescanAttempts < DRIVE_RESCAN_MAX_ATTEMPTS);

            // Past the hardware-event window the timer only lives for the
            // bounded connected-but-unresolved retries; anything else
            // (disconnected, no volumes at all) would otherwise spawn a
            // PowerShell scan every second for the whole session.
            if ((!scanWindowTimer->isActive()) && (!retrying)) {
                m_driveScanTimer->stop();
                return;
            }

            const bool needRescan = (!m_connected)
                                 || m_availableDrives.isEmpty()
                                 || retrying;

            if (needRescan) {
                if (m_connected && (!resolved)) {
                    m_driveRescanAttempts++;
                }

                QMetaObject::invokeMethod(m_scanDriveThread, "scanDrivesSlot", Qt::QueuedConnection);
            }
        });

        connect(m_scanDriveThread, &ScanDriveThread::driveScanned, this, [this] (const QList<QPair<QString, QString> > &output) {
            m_availableDrives = output;
        });

        connect(this, &OpenMVPlugin::destroyed,
                m_scanDriveThread, &ScanDriveThread::deleteLater);

        connect(m_scanDriveThread, &ScanDriveThread::destroyed,
                thread, &QThread::quit);

        connect(thread, &QThread::finished,
                thread, &QThread::deleteLater);

        thread->start();
        m_driveScanTimer->start(1000);
        QTimer::singleShot(0, m_scanDriveThread, &ScanDriveThread::scanDrivesSlot);
    }

    // Scan Window (hardware-event-driven, macOS, Windows, and Linux)
    {
#if defined(Q_OS_MAC) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        scanWindowTimer->setSingleShot(true);

        // Stop both scan timers when the window expires
        connect(scanWindowTimer, &QTimer::timeout, this, [this]() {
            m_serialScanTimer->stop();

            // Leave the drive scan running while a connected cam's drive is
            // still unresolved and retries remain - the retry counter only
            // advances on these ticks, so stopping here made the bounded
            // single-drive fallback unreachable whenever the cam was plugged
            // in more than ~10 s before it connected.
            if (!(m_connected && (!camDriveResolved()) && (m_driveRescanAttempts < DRIVE_RESCAN_MAX_ATTEMPTS))) {
                m_driveScanTimer->stop();
            }
        });

        // Restart window on any hardware event (USB plug/unplug, disk mount/dismount)
        connect(m_hardwareMonitor, &HardwareMonitor::hardwareEventDetected, this, [this, scanWindowTimer]() {
            if (!m_serialScanTimer->isActive()) m_serialScanTimer->start(1000);
            if (!m_driveScanTimer->isActive()) m_driveScanTimer->start(1000);
            scanWindowTimer->start(10000); // restart/extend 10-second window
        });

        // Initial 10-second startup window (timers already running from blocks above)
        scanWindowTimer->start(10000);
#endif
    }

    if(!m_viewerMode)
    {
        if(!QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/OpenMV")))
        {
            OMVUI::warning(Core::ICore::dialogParent(),
                        Tr::tr("Documents Folder Error"),
                        Tr::tr("Failed to create the documents folder!"));
        }

        QTimer::singleShot(2000, this, &OpenMVPlugin::showCopilotDialog);

        // Reopen in the mode the IDE was closed in. Once startup is done: restoring
        // the last session (when all plugins are initialized) switches to Edit, as
        // does opening a file, so a zero-delay timer after that.
        const auto restoreMode = [this] {
            QTimer::singleShot(0, this, [this] {
                if(m_startupMode.isValid() && (Core::ModeManager::currentModeId() != m_startupMode))
                    Core::ModeManager::activateMode(m_startupMode);
                m_modeRestored = true;
                Core::ICore::settings()->setValue(SETTINGS_GROUP "/" LAST_MODE, Core::ModeManager::currentModeId().toSetting());
            });
        };
        if(ExtensionSystem::PluginManager::isInitializationDone())
            restoreMode();
        else
            connect(ExtensionSystem::PluginManager::instance(), &ExtensionSystem::PluginManager::initializationDone,
                    this, restoreMode, Qt::SingleShotConnection);

        if(Core::EditorManager::currentEditor()
            ? Core::EditorManager::currentEditor()->document()
                ? Core::EditorManager::currentEditor()->document()->displayName() == QStringLiteral("helloworld_1.py")
                : false
            : false)
        {
            QTimer::singleShot(2000, this, &OpenMVPlugin::showLEDStatesDialog);
        }
    }

    return true;
}

void OpenMVPlugin::showCopilotDialog()
{
    if ((!QApplication::activeModalWidget()) && (!m_working)) {
        if (OMVUI::questionCheckable(
            Tr::tr("GitHub Copilot"),
            Tr::tr("Would you like to enable GitHub Copilot?"),
            Utils::CheckableDecider(DONT_SHOW_COPILOT_AGAIN),
            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
            QMessageBox::Yes, QMessageBox::No, {}, {}, QMessageBox::Yes) == QMessageBox::Yes)
        {
            Core::ICore::showSettings(Utils::Id("AI.Copilot")); // Copilot's COPILOT_GENERAL_OPTIONS_ID
        }
    } else {
        QTimer::singleShot(2000, this, &OpenMVPlugin::showCopilotDialog); // try again
    }
}

void OpenMVPlugin::showLEDStatesDialog()
{
    if ((!QApplication::activeModalWidget()) && (!m_working)) {
        OMVUI::informationCheckable(
                Tr::tr("OpenMV Cam LED Colors"),
                Tr::tr("Thanks for using the OpenMV Cam and %1!\n\n"
                   "Your OpenMV Cam's onboard LED blinks with diffent colors to indicate its state:\n\n"
                   "Blinking Green:\n\nYour OpenMV Cam's onboard bootloader is running. "
                   "The onboard bootloader runs for a few seconds when your OpenMV Cam is powered via USB to allow %1 to reprogram your OpenMV Cam.\n\n"
                   "Blinking Blue:\n\nYour OpenMV Cam is running the default main.py script onboard.\n\n"
                   "If you have an SD card installed or overwrote the main.py script on your OpenMV Cam then it will run whatever code you loaded on it instead.\n\n"
                   "If the LED is blinking blue but %1 can't connect to your OpenMV Cam "
                   "please make sure you are connecting your OpenMV Cam to your PC with a USB cable that supplies both data and power.\n\n"
                   "Blinking White:\n\nYour OpenMV Cam's firmware is panicking because of a hardware failure. "
                   "Please check that your OpenMV Cam's camera module is installed securely.\n\n").arg(QGuiApplication::applicationDisplayName()),
                Utils::CheckableDecider(DONT_SHOW_LED_STATES_AGAIN),
                QMessageBox::Ok,
                QMessageBox::Ok);
    } else {
        QTimer::singleShot(2000, this, &OpenMVPlugin::showLEDStatesDialog); // try again
    }
}

ExtensionSystem::IPlugin::ShutdownFlag OpenMVPlugin::aboutToShutdown()
{
    // Per-process firmware staging dirs (getTheLatestDevelopmentFirmware,
    // bootloaderClicked's custom zip); nothing else cleans them up.
    QDir(QDir::tempPath() + QStringLiteral("/openmv-fw-staging-") + QString::number(QCoreApplication::applicationPid())).removeRecursively();
    QDir(QDir::tempPath() + QStringLiteral("/openmv-custom-fw-") + QString::number(QCoreApplication::applicationPid())).removeRecursively();

    if(!m_connected)
    {
        if(!m_working)
        {
            return ExtensionSystem::IPlugin::SynchronousShutdown;
        }
        else
        {
            connect(this, &OpenMVPlugin::workingDone, this, [this] { disconnectClicked(); });
            connect(this, &OpenMVPlugin::disconnectDone, this, &OpenMVPlugin::asynchronousShutdownFinished);
            QTimer::singleShot(FORCE_SHUTDOWN_TIMEOUT, this, [this] {
                // 1. Force shutdown without cleaning up - so we can exit... since we haven't yet after a while.
                emit asynchronousShutdownFinished();
                // 2. Kill blocking threads if not exited yet - corrupts state - last resort.
                QTimer::singleShot(1000, this, [this] { m_ioport->terminate(); });
            });
            return ExtensionSystem::IPlugin::AsynchronousShutdown;
        }
    }
    else
    {
        if(!m_working)
        {
            connect(this, &OpenMVPlugin::disconnectDone, this, &OpenMVPlugin::asynchronousShutdownFinished);
            QTimer::singleShot(0, this, [this] { disconnectClicked(); });
            QTimer::singleShot(FORCE_SHUTDOWN_TIMEOUT, this, [this] {
                // 1. Force shutdown without cleaning up - so we can exit... since we haven't yet after a while.
                emit asynchronousShutdownFinished();
                // 2. Kill blocking threads if not exited yet - corrupts state - last resort.
                QTimer::singleShot(1000, this, [this] { m_ioport->terminate(); });
            });
            return ExtensionSystem::IPlugin::AsynchronousShutdown;
        }
        else
        {
            connect(this, &OpenMVPlugin::workingDone, this, [this] { disconnectClicked(); });
            connect(this, &OpenMVPlugin::disconnectDone, this, &OpenMVPlugin::asynchronousShutdownFinished);
            QTimer::singleShot(FORCE_SHUTDOWN_TIMEOUT, this, [this] {
                // 1. Force shutdown without cleaning up - so we can exit... since we haven't yet after a while.
                emit asynchronousShutdownFinished();
                // 2. Kill blocking threads if not exited yet - corrupts state - last resort.
                QTimer::singleShot(1000, this, [this] { m_ioport->terminate(); });
            });
            return ExtensionSystem::IPlugin::AsynchronousShutdown;
        }
    }
}

QObject *OpenMVPlugin::remoteCommand(const QStringList &options, const QString &workingDirectory, const QStringList &arguments)
{
    Q_UNUSED(workingDirectory)
    Q_UNUSED(arguments)

    ///////////////////////////////////////////////////////////////////////////

    for(int i = 0; i < options.size(); i++)
    {
        if(options.at(i) == QStringLiteral("-open_serial_terminal"))
        {
            i += 1;

            if(options.size() > i)
            {
                QStringList list = options.at(i).split(QLatin1Char(':'));

                if(list.size() == 2)
                {
                    bool ok;
                    QString portNameValue = list.at(0);
                    int baudRateValue = list.at(1).toInt(&ok);

                    if(ok)
                    {
                        QString displayName = Tr::tr("Serial Port - %L1 - %L2 BPS").arg(portNameValue).arg(baudRateValue);
                        OpenMVTerminal *terminal = new OpenMVTerminal(displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(displayName)), true);
                        OpenMVTerminalSerialPort *terminalDevice = new OpenMVTerminalSerialPort(terminal);

                        connect(terminal, &OpenMVTerminal::writeBytes,
                                terminalDevice, &OpenMVTerminalPort::writeBytes);

                        connect(terminal, &OpenMVTerminal::execScript,
                                terminalDevice, &OpenMVTerminalPort::execScript);

                        connect(terminal, &OpenMVTerminal::interruptScript,
                                terminalDevice, &OpenMVTerminalPort::interruptScript);

                        connect(terminal, &OpenMVTerminal::reloadScript,
                                terminalDevice, &OpenMVTerminalPort::reloadScript);

                        connect(terminal, &OpenMVTerminal::paste,
                                terminalDevice, &OpenMVTerminalPort::paste);

                        connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                terminal, &OpenMVTerminal::readBytes);

                        QString errorMessage2 = QString();
                        QString *errorMessage2Ptr = &errorMessage2;

                        QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                            this, [errorMessage2Ptr] (const QString &errorMessage) {
                            *errorMessage2Ptr = errorMessage;
                        });

                        // QProgressDialog scoping...
                        {
                            OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Q_NULLPTR,
                                Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                            dialog.setWindowModality(Qt::ApplicationModal);
                            dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                            dialog.setCancelButton(Q_NULLPTR);
                            QTimer::singleShot(1000, &dialog, &QWidget::show);

                            QEventLoop loop;

                            connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                    &loop, &QEventLoop::quit);

                            terminalDevice->open(portNameValue, baudRateValue);

                            loop.exec();
                            dialog.close();
                        }

                        disconnect(conn);

                        if(!errorMessage2.isEmpty())
                        {
                            QString errorMessage = Tr::tr("Error: %L1!").arg(errorMessage2);

                            if(Utils::HostOsInfo::isLinuxHost() && errorMessage2.contains(QStringLiteral("Permission Denied"), Qt::CaseInsensitive))
                            {
                                errorMessage += Tr::tr("\n\nTry doing:\n\nsudo adduser %L1 dialout\n\n...in a terminal and then restart your computer.").arg(Utils::Environment::systemEnvironment().toDictionary().userName());
                            }

                            delete terminalDevice;
                            delete terminal;

                            displayError(errorMessage);
                        }
                        else
                        {
                            terminal->show();
                        }
                    }
                    else
                    {
                        displayError(Tr::tr("Invalid baud rate argument (%1) for -open_serial_terminal").arg(list.at(1)));
                    }
                }
                else
                {
                    displayError(Tr::tr("-open_serial_terminal requires two arguments <port_name:baud_rate>"));
                }
            }
            else
            {
                displayError(Tr::tr("Missing arguments for -open_serial_terminal"));
            }
        }

        ///////////////////////////////////////////////////////////////////////

        if(options.at(i) == QStringLiteral("-open_udp_client_terminal"))
        {
            i += 1;

            if(options.size() > i)
            {
                QStringList list = options.at(i).split(QLatin1Char(':'));

                if(list.size() == 2)
                {
                    bool ok;
                    QString hostNameValue = list.at(0);
                    int portValue = list.at(1).toInt(&ok);

                    if(ok)
                    {
                        QString displayName = Tr::tr("UDP Client Connection - %1:%2").arg(hostNameValue).arg(portValue);
                        OpenMVTerminal *terminal = new OpenMVTerminal(displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(displayName)), true);
                        OpenMVTerminalUDPPort *terminalDevice = new OpenMVTerminalUDPPort(terminal);

                        connect(terminal, &OpenMVTerminal::writeBytes,
                                terminalDevice, &OpenMVTerminalPort::writeBytes);

                        connect(terminal, &OpenMVTerminal::execScript,
                                terminalDevice, &OpenMVTerminalPort::execScript);

                        connect(terminal, &OpenMVTerminal::interruptScript,
                                terminalDevice, &OpenMVTerminalPort::interruptScript);

                        connect(terminal, &OpenMVTerminal::reloadScript,
                                terminalDevice, &OpenMVTerminalPort::reloadScript);

                        connect(terminal, &OpenMVTerminal::paste,
                                terminalDevice, &OpenMVTerminalPort::paste);

                        connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                terminal, &OpenMVTerminal::readBytes);

                        QString errorMessage2 = QString();
                        QString *errorMessage2Ptr = &errorMessage2;

                        QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                            this, [errorMessage2Ptr] (const QString &errorMessage) {
                            *errorMessage2Ptr = errorMessage;
                        });

                        // QProgressDialog scoping...
                        {
                            OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Q_NULLPTR,
                                Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                            dialog.setWindowModality(Qt::ApplicationModal);
                            dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                            dialog.setCancelButton(Q_NULLPTR);
                            QTimer::singleShot(1000, &dialog, &QWidget::show);

                            QEventLoop loop;

                            connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                    &loop, &QEventLoop::quit);

                            terminalDevice->open(hostNameValue, portValue);

                            loop.exec();
                            dialog.close();
                        }

                        disconnect(conn);

                        if(!errorMessage2.isEmpty())
                        {
                            QString errorMessage = Tr::tr("Error: %L1!").arg(errorMessage2);

                            delete terminalDevice;
                            delete terminal;

                            displayError(errorMessage);
                        }
                        else
                        {
                            terminal->show();
                        }
                    }
                    else
                    {
                        displayError(Tr::tr("Invalid port argument (%1) for -open_udp_client_terminal").arg(list.at(1)));
                    }
                }
                else
                {
                    displayError(Tr::tr("-open_udp_client_terminal requires two arguments <host_name:port>"));
                }
            }
            else
            {
                displayError(Tr::tr("Missing arguments for -open_udp_client_terminal"));
            }
        }

        ///////////////////////////////////////////////////////////////////////

        if(options.at(i) == QStringLiteral("-open_udp_server_terminal"))
        {
            i += 1;

            if(options.size() > i)
            {
                bool ok;
                int portValue = options.at(i).toInt(&ok);

                if(ok)
                {
                    QString displayName = Tr::tr("UDP Server Connection - %1").arg(portValue);
                    OpenMVTerminal *terminal = new OpenMVTerminal(displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(displayName)), true);
                    OpenMVTerminalUDPPort *terminalDevice = new OpenMVTerminalUDPPort(terminal);

                    connect(terminal, &OpenMVTerminal::writeBytes,
                            terminalDevice, &OpenMVTerminalPort::writeBytes);

                    connect(terminal, &OpenMVTerminal::execScript,
                            terminalDevice, &OpenMVTerminalPort::execScript);

                    connect(terminal, &OpenMVTerminal::interruptScript,
                            terminalDevice, &OpenMVTerminalPort::interruptScript);

                    connect(terminal, &OpenMVTerminal::reloadScript,
                            terminalDevice, &OpenMVTerminalPort::reloadScript);

                    connect(terminal, &OpenMVTerminal::paste,
                            terminalDevice, &OpenMVTerminalPort::paste);

                    connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                            terminal, &OpenMVTerminal::readBytes);

                    QString errorMessage2 = QString();
                    QString *errorMessage2Ptr = &errorMessage2;

                    QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                        this, [errorMessage2Ptr] (const QString &errorMessage) {
                        *errorMessage2Ptr = errorMessage;
                    });

                    // QProgressDialog scoping...
                    {
                        OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Q_NULLPTR,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                            (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                        dialog.setWindowModality(Qt::ApplicationModal);
                        dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                        dialog.setCancelButton(Q_NULLPTR);
                        QTimer::singleShot(1000, &dialog, &QWidget::show);

                        QEventLoop loop;

                        connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                &loop, &QEventLoop::quit);

                        terminalDevice->open(QString(), portValue);

                        loop.exec();
                        dialog.close();
                    }

                    disconnect(conn);

                    if((!errorMessage2.isEmpty()) && (!errorMessage2.startsWith(QStringLiteral("OPENMV::"))))
                    {
                        QString errorMessage = Tr::tr("Error: %L1!").arg(errorMessage2);

                        delete terminalDevice;
                        delete terminal;

                        displayError(errorMessage);
                    }
                    else
                    {
                        if(!errorMessage2.isEmpty())
                        {
                            terminal->setWindowTitle(terminal->windowTitle().remove(QRegularExpression(QStringLiteral(" - \\d+"))) + QString(QStringLiteral(" - %1")).arg(errorMessage2.remove(0, 8)));
                        }

                        terminal->show();
                    }
                }
                else
                {
                    displayError(Tr::tr("Invalid port argument (%1) for -open_udp_server_terminal").arg(options.at(i)));
                }
            }
            else
            {
                displayError(Tr::tr("Missing arguments for -open_udp_server_terminal"));
            }
        }

        ///////////////////////////////////////////////////////////////////////

        if(options.at(i) == QStringLiteral("-open_tcp_client_terminal"))
        {
            i += 1;

            if(options.size() > i)
            {
                QStringList list = options.at(i).split(QLatin1Char(':'));

                if(list.size() == 2)
                {
                    bool ok;
                    QString hostNameValue = list.at(0);
                    int portValue = list.at(1).toInt(&ok);

                    if(ok)
                    {
                        QString displayName = Tr::tr("TCP Client Connection - %1:%2").arg(hostNameValue).arg(portValue);
                        OpenMVTerminal *terminal = new OpenMVTerminal(displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(displayName)), true);
                        OpenMVTerminalTCPPort *terminalDevice = new OpenMVTerminalTCPPort(terminal);

                        connect(terminal, &OpenMVTerminal::writeBytes,
                                terminalDevice, &OpenMVTerminalPort::writeBytes);

                        connect(terminal, &OpenMVTerminal::execScript,
                                terminalDevice, &OpenMVTerminalPort::execScript);

                        connect(terminal, &OpenMVTerminal::interruptScript,
                                terminalDevice, &OpenMVTerminalPort::interruptScript);

                        connect(terminal, &OpenMVTerminal::reloadScript,
                                terminalDevice, &OpenMVTerminalPort::reloadScript);

                        connect(terminal, &OpenMVTerminal::paste,
                                terminalDevice, &OpenMVTerminalPort::paste);

                        connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                terminal, &OpenMVTerminal::readBytes);

                        QString errorMessage2 = QString();
                        QString *errorMessage2Ptr = &errorMessage2;

                        QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                            this, [errorMessage2Ptr] (const QString &errorMessage) {
                            *errorMessage2Ptr = errorMessage;
                        });

                        // QProgressDialog scoping...
                        {
                            OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Q_NULLPTR,
                                Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                            dialog.setWindowModality(Qt::ApplicationModal);
                            dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                            dialog.setCancelButton(Q_NULLPTR);
                            QTimer::singleShot(1000, &dialog, &QWidget::show);

                            QEventLoop loop;

                            connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                    &loop, &QEventLoop::quit);

                            terminalDevice->open(hostNameValue, portValue);

                            loop.exec();
                            dialog.close();
                        }

                        disconnect(conn);

                        if(!errorMessage2.isEmpty())
                        {
                            QString errorMessage = Tr::tr("Error: %L1!").arg(errorMessage2);

                            delete terminalDevice;
                            delete terminal;

                            displayError(errorMessage);
                        }
                        else
                        {
                            terminal->show();
                        }
                    }
                    else
                    {
                        displayError(Tr::tr("Invalid port argument (%1) for -open_tcp_client_terminal").arg(list.at(1)));
                    }
                }
                else
                {
                    displayError(Tr::tr("-open_tcp_client_terminal requires two arguments <host_name:port>"));
                }
            }
            else
            {
                displayError(Tr::tr("Missing arguments for -open_tcp_client_terminal"));
            }
        }

        ///////////////////////////////////////////////////////////////////////

        if(options.at(i) == QStringLiteral("-open_tcp_server_terminal"))
        {
            i += 1;

            if(options.size() > i)
            {
                bool ok;
                int portValue = options.at(i).toInt(&ok);

                if(ok)
                {
                    QString displayName = Tr::tr("TCP Server Connection - %1").arg(portValue);
                    OpenMVTerminal *terminal = new OpenMVTerminal(displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(displayName)), true);
                    OpenMVTerminalTCPPort *terminalDevice = new OpenMVTerminalTCPPort(terminal);

                    connect(terminal, &OpenMVTerminal::writeBytes,
                            terminalDevice, &OpenMVTerminalPort::writeBytes);

                    connect(terminal, &OpenMVTerminal::execScript,
                            terminalDevice, &OpenMVTerminalPort::execScript);

                    connect(terminal, &OpenMVTerminal::interruptScript,
                            terminalDevice, &OpenMVTerminalPort::interruptScript);

                    connect(terminal, &OpenMVTerminal::reloadScript,
                            terminalDevice, &OpenMVTerminalPort::reloadScript);

                    connect(terminal, &OpenMVTerminal::paste,
                            terminalDevice, &OpenMVTerminalPort::paste);

                    connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                            terminal, &OpenMVTerminal::readBytes);

                    QString errorMessage2 = QString();
                    QString *errorMessage2Ptr = &errorMessage2;

                    QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                        this, [errorMessage2Ptr] (const QString &errorMessage) {
                        *errorMessage2Ptr = errorMessage;
                    });

                    // QProgressDialog scoping...
                    {
                        OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Q_NULLPTR,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                            (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                        dialog.setWindowModality(Qt::ApplicationModal);
                        dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                        dialog.setCancelButton(Q_NULLPTR);
                        QTimer::singleShot(1000, &dialog, &QWidget::show);

                        QEventLoop loop;

                        connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                &loop, &QEventLoop::quit);

                        terminalDevice->open(QString(), portValue);

                        loop.exec();
                        dialog.close();
                    }

                    disconnect(conn);

                    if((!errorMessage2.isEmpty()) && (!errorMessage2.startsWith(QStringLiteral("OPENMV::"))))
                    {
                        QString errorMessage = Tr::tr("Error: %L1!").arg(errorMessage2);

                        delete terminalDevice;
                        delete terminal;

                        displayError(errorMessage);
                    }
                    else
                    {
                        if(!errorMessage2.isEmpty())
                        {
                            terminal->setWindowTitle(terminal->windowTitle().remove(QRegularExpression(QStringLiteral(" - \\d+"))) + QString(QStringLiteral(" - %1")).arg(errorMessage2.remove(0, 8)));
                        }

                        terminal->show();
                    }
                }
                else
                {
                    displayError(Tr::tr("Invalid port argument (%1) for -open_tcp_server_terminal").arg(options.at(i)));
                }
            }
            else
            {
                displayError(Tr::tr("Missing arguments for -open_tcp_server_terminal"));
            }
        }
    }

    ///////////////////////////////////////////////////////////////////////////

    bool needToExit = true;

    for(QWindow *window : QApplication::allWindows())
    {
        if(window->isVisible())
        {
            needToExit = false;
        }
    }

    if(needToExit)
    {
        QTimer::singleShot(0, this, [] { QApplication::exit(-1); });
    }

    return Q_NULLPTR;
}

void OpenMVPlugin::applyFrameBufferSource(bool selectSource)
{
    // Chip ids are 32-bit unsigned (GENX320 is 0xB0602003) and would read as
    // negative through toInt(), so the item data is kept as qlonglong.
    qlonglong source = m_frameBufferSource->currentData().toLongLong();

    // The stream source is only sent when the user picks a sensor. Scripts
    // choose their own source (CSI(stream=...)) and the firmware clears it on
    // soft reset, so re-sending it on connect or run would race the script
    // and override it - e.g. a script streaming a canvas with
    // CSI(stream=False) would show the canvas and the sensor's frames in
    // turn. Set the source before enabling so the first frames already come
    // from the selected sensor. -1 = off, 0 = on with no source selection.
    if(selectSource && (source > 0))
    {
        m_iodevice->setStreamSource(uint32_t(source));
    }

    m_iodevice->fbEnable(source != -1);
}

void OpenMVPlugin::updateFrameBufferSources(const QList<QPair<uint32_t, QString> > &sources)
{
    // Rebuilt at connect: cameras differ in sensor count, so the previous
    // selection is clamped to the new list. The clamp works on item INDEXES
    // ("Off" is always index 0, so Off stays Off; an out-of-range sensor
    // choice falls back to the last sensor) -- the -1/0/chip-id values live
    // in the items' data, not their indexes. This runs before m_connected is
    // set, so the change handler stays quiet and the connect flow's
    // applyFrameBufferSource() sends the on/off state once (the source itself
    // is left to the running script until the user picks one).
    int previousIndex = (m_frameBufferSourceSavedIndex >= 0) ? m_frameBufferSourceSavedIndex : m_frameBufferSource->currentIndex();
    m_frameBufferSourceSavedIndex = -1;

    m_frameBufferSource->clear();
    m_frameBufferSource->addItem(Tr::tr("Off"), -1);

    if(sources.isEmpty())
    {
        m_frameBufferSource->addItem(Tr::tr("On"), 0);
    }
    else if(sources.size() == 1)
    {
        // A single source is just the stream switch - "On" reads better
        // than the sensor's name. It carries no chip id: with nothing to
        // choose between, turning the stream on must not override the
        // script's source (CSI(stream=False) streaming a canvas instead).
        m_frameBufferSource->addItem(Tr::tr("On"), 0);
    }
    else
    {
        for(const QPair<uint32_t, QString> &source : sources)
        {
            m_frameBufferSource->addItem(source.second, qlonglong(source.first));
        }
    }

    m_frameBufferSource->setCurrentIndex(qBound(0, previousIndex, m_frameBufferSource->count() - 1));
}

void OpenMVPlugin::registerOpenMVCam(const QString board, const QString id, const QString vendor)
{
    if(!m_formKey.isEmpty())
    {
        QNetworkAccessManager manager(this);
        QEventLoop loop;

        connect(&manager, &QNetworkAccessManager::finished, &loop, &QEventLoop::quit);

        QNetworkRequest request = QNetworkRequest(QUrl(QStringLiteral("https://upload.openmv.io/insert.php")));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
        request.setHeader(QNetworkRequest::UserAgentHeader, openmvServerUserAgent());
        QByteArray postData = QStringLiteral("board=%1&id=%2&form_key=%3").arg(board).arg(id).arg(m_formKey).toUtf8();
        if(!vendor.isEmpty()) postData += QStringLiteral("&vendor=%1").arg(vendor).toUtf8();
        QNetworkReply *reply = manager.post(request, postData);

        if(reply)
        {
            connect(reply, &QNetworkReply::sslErrors, reply, static_cast<void (QNetworkReply::*)(void)>(&QNetworkReply::ignoreSslErrors));

            loop.exec();

            QByteArray data = reply->readAll();

            QTimer::singleShot(0, reply, &QNetworkReply::deleteLater);

            if((reply->error() == QNetworkReply::NoError) && (!data.isEmpty()))
            {
                QString text = QString::fromUtf8(data);
                QRegularExpressionMatch match = QRegularExpression(QStringLiteral("Remaining\\s+(\\d+)")).match(text);

                if(match.hasMatch())
                {
                    if((m_autoUpdate.isEmpty()) && (!m_autoErase)) OMVUI::information(Core::ICore::dialogParent(),
                        Tr::tr("Register OpenMV Cam"),
                        Tr::tr("OpenMV Cam automatically registered!\n\nBoard: %1\nID: %2\n\n%3 Board Keys remaining for registering board type: %1\n\n"
                               "Please run Examples->HelloWorld->helloworld.py to test the vision quality and focus the camera (if applicable).").arg(board).arg(id).arg(match.captured(1)));

                    m_registerButton->setProperty("statusColor",
                        Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ?
                                                    QStringLiteral("lightgreen") :
                                                    QStringLiteral("green"));
                    m_registerButton->setText(Tr::tr("Registered"));
                    m_registerButton->update();
                    m_registerButton->setVisible(true);
                    m_registerButtonSpacer->setVisible(true);

                    return;
                }
                else if(text.contains(QStringLiteral("<p>Error: Board type not available for this form key!</p>")))
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Register OpenMV Cam"),
                        Tr::tr("Board type not available for this form key!"));
                }
                else if(text.contains(QStringLiteral("<p>Error: Registration limit reached for this board type!</p>")))
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Register OpenMV Cam"),
                        Tr::tr("Registration limit reached for this board type!"));
                }
                else if(text.contains(QStringLiteral("Done")))
                {
                    if((m_autoUpdate.isEmpty()) && (!m_autoErase)) OMVUI::information(Core::ICore::dialogParent(),
                        Tr::tr("Register OpenMV Cam"),
                        Tr::tr("OpenMV Cam automatically registered!\n\nBoard: %1\nID: %2\n\nPlease run Examples->HelloWorld->helloworld.py to test the vision quality and focus the camera (if applicable).").arg(board).arg(id));

                    m_registerButton->setProperty("statusColor",
                        Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ?
                                                    QStringLiteral("lightgreen") :
                                                    QStringLiteral("green"));
                    m_registerButton->setText(Tr::tr("Registered"));
                    m_registerButton->update();
                    m_registerButton->setVisible(true);
                    m_registerButtonSpacer->setVisible(true);

                    return;
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Register OpenMV Cam"),
                        Tr::tr("Database Error!"));

                    return;
                }
            }
            else if(reply->error() != QNetworkReply::NoError)
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Register OpenMV Cam"),
                    Tr::tr("Error: %L1!").arg(reply->error()));

                return;
            }
            else
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Register OpenMV Cam"),
                    Tr::tr("GET Network error!"));

                return;
            }
        }
        else
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                Tr::tr("Register OpenMV Cam"),
                Tr::tr("GET network error!"));

            return;
        }
    }

    if(OMVUI::warning(Core::ICore::dialogParent(),
        Tr::tr("Unregistered OpenMV Cam Detected"),
        Tr::tr("Your OpenMV Cam isn't registered. You need to register your OpenMV Cam with OpenMV for unlimited use with %1 without any interruptions.\n\n"
           "Would you like to register your OpenMV Cam now?").arg(QGuiApplication::applicationDisplayName()),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes)
    == QMessageBox::Yes)
    {
        if(registerOpenMVCamDialog(board, id, vendor)) return;
    }

    if(OMVUI::warning(Core::ICore::dialogParent(),
        Tr::tr("Unregistered OpenMV Cam Detected"),
        Tr::tr("Unregistered OpenMV Cams hurt the open-source OpenMV ecosystem by undercutting offical OpenMV Cam sales which help fund OpenMV Cam software development.\n\n"
           "Would you like to register your OpenMV Cam now?"),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes)
    == QMessageBox::Yes)
    {
        if(registerOpenMVCamDialog(board, id, vendor)) return;
    }

    if(OMVUI::warning(Core::ICore::dialogParent(),
        Tr::tr("Unregistered OpenMV Cam Detected"),
        Tr::tr("%1 will display these three messages boxes each time you connect until you register your OpenMV Cam...\n\n"
           "Would you like to register your OpenMV Cam now?").arg(QGuiApplication::applicationDisplayName()),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes)
    == QMessageBox::Yes)
    {
        if(registerOpenMVCamDialog(board, id, vendor)) return;
    }
}

bool OpenMVPlugin::registerOpenMVCamDialog(const QString board, const QString id, const QString vendor)
{
    forever
    {
        QDialog *dialog = new QDialog(Core::ICore::dialogParent(),
            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint));
        dialog->setWindowTitle(Tr::tr("Register OpenMV Cam"));
        QVBoxLayout *layout = new QVBoxLayout(dialog);

        QLabel *label = new QLabel(Tr::tr("Please enter a board key to register your OpenMV Cam.<br/><br/>If you do not have a board key you may purchase one from OpenMV <a href=\"https://openmv.io/products/openmv-cam-board-key\">here</a>."));
        label->setOpenExternalLinks(true);
        layout->addWidget(label);

        QLineEdit *edit = new QLineEdit(QStringLiteral("#####-#####-#####-#####-#####"));
        layout->addWidget(edit);

        QLabel *info1 = new QLabel(QStringLiteral("Email <a href=\"mailto:openmv@openmv.io\">openmv@openmv.io</a> with your license key and the below info if you have trouble registering."));
        info1->setTextInteractionFlags(Qt::TextBrowserInteraction);
        layout->addWidget(info1);

        QLabel *info2 = new QLabel(QString(QStringLiteral("Board: %1 - ID: %2")).arg(board).arg(id));
        info2->setTextInteractionFlags(Qt::TextBrowserInteraction);
        layout->addWidget(info2);

        QDialogButtonBox *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        connect(box, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
        connect(box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        layout->addWidget(box);

        bool boardKeyOk = OMVUI::exec(dialog) == QDialog::Accepted;
        QString boardKey = edit->text().replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(""));

        delete dialog;

        if(boardKeyOk)
        {
            QString chars, chars2;

            for(int i = 0; i < boardKey.size(); i++)
            {
                if(boardKey.at(i).isLetterOrNumber())
                {
                    if(chars2.size() && (!(chars2.size() % 5)))
                    {
                        chars.append(QLatin1Char('-'));
                    }

                    QChar chr = boardKey.at(i).toUpper();
                    chars.append(chr);
                    chars2.append(chr);
                }
            }

            if(QRegularExpression(QStringLiteral("^[0-9A-Z]{5}-[0-9A-Z]{5}-[0-9A-Z]{5}-[0-9A-Z]{5}-[0-9A-Z]{5}$")).match(chars).hasMatch())
            {
                QNetworkAccessManager manager(this);
                OMVUI::Progress dialog(Tr::tr("Registering OpenMV Cam..."), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                    Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                    (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowType(0)));

                connect(&dialog, &QProgressDialog::canceled, &dialog, &QProgressDialog::reject);
                connect(&manager, &QNetworkAccessManager::finished, &dialog, &QProgressDialog::accept);

                QNetworkRequest request = QNetworkRequest(QUrl(QStringLiteral("https://upload.openmv.io/register.php")));
                request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
                request.setHeader(QNetworkRequest::UserAgentHeader, openmvServerUserAgent());
                QByteArray postData = QStringLiteral("board=%1&id=%2&id_key=%3").arg(board).arg(id).arg(boardKey).toUtf8();
                if(!vendor.isEmpty()) postData += QStringLiteral("&vendor=%1").arg(vendor).toUtf8();
                QNetworkReply *reply = manager.post(request, postData);

                if(reply)
                {
                    connect(reply, &QNetworkReply::sslErrors, reply, static_cast<void (QNetworkReply::*)(void)>(&QNetworkReply::ignoreSslErrors));

                    bool wasCanceled = OMVUI::exec(dialog) != QDialog::Accepted;

                    QByteArray data = reply->readAll();

                    QTimer::singleShot(0, reply, &QNetworkReply::deleteLater);

                    if(!wasCanceled)
                    {
                        if((reply->error() == QNetworkReply::NoError) && (!data.isEmpty()))
                        {
                            QString text = QString::fromUtf8(data);

                            if(text.contains(QStringLiteral("<p>Done</p>")))
                            {
                                OMVUI::information(Core::ICore::dialogParent(),
                                    Tr::tr("Register OpenMV Cam"),
                                    Tr::tr("Thank you for registering your OpenMV Cam!"));

                                if (!m_formKey.isEmpty())
                                {
                                    m_registerButton->setProperty("statusColor",
                                        Utils::creatorTheme()->flag(Utils::Theme::DarkUserInterface) ?
                                                                    QStringLiteral("lightgreen") :
                                                                    QStringLiteral("green"));
                                    m_registerButton->setText(Tr::tr("Registered"));
                                    m_registerButton->update();
                                    m_registerButton->setVisible(true);
                                    m_registerButtonSpacer->setVisible(true);
                                }
                                else
                                {
                                    m_registerButton->setText(QString());
                                    m_registerButton->update();
                                    m_registerButton->setVisible(false);
                                    m_registerButtonSpacer->setVisible(false);
                                }

                                return true;
                            }
                            else if(text.contains(QStringLiteral("<p>Error: Invalid ID Key for board type!</p>")))
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("Register OpenMV Cam"),
                                    Tr::tr("Invalid Board Key for Board Type!"));
                            }
                            else if(text.contains(QStringLiteral("<p>Error: Invalid ID Key!</p>")))
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("Register OpenMV Cam"),
                                    Tr::tr("Invalid Board Key!"));
                            }
                            else if(text.contains(QStringLiteral("<p>Error: ID Key already used!</p>")))
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("Register OpenMV Cam"),
                                    Tr::tr("Board Key already used!"));
                            }
                            else if(text.contains(QStringLiteral("<p>Error: Board and ID already registered!</p>")))
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("Register OpenMV Cam"),
                                    Tr::tr("Board and ID already registered!"));
                            }
                            else
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("Register OpenMV Cam"),
                                    Tr::tr("Database Error!"));
                            }
                        }
                        else if(reply->error() != QNetworkReply::NoError)
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                Tr::tr("Register OpenMV Cam"),
                                Tr::tr("Error: %L1!").arg(reply->error()));
                        }
                        else
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                Tr::tr("Register OpenMV Cam"),
                                Tr::tr("GET Network error!"));
                        }
                    }
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Register OpenMV Cam"),
                        Tr::tr("GET network error!"));
                }
            }
            else
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Register OpenMV Cam"),
                    Tr::tr("Invalidly formatted Board Key!"));
            }
        }
        else
        {
            return false;
        }
    }
}

void OpenMVPlugin::clearErrorMark()
{
    if(m_errorMark)
    {
        // The TextMark destructor removes it from its document; when the
        // document itself is going away (destroyed signal) the mark has
        // already been detached, so plain delete is right in both cases.
        delete m_errorMark;
        m_errorMark = Q_NULLPTR;
    }
}

void OpenMVPlugin::errorFilter(const QByteArray &data)
{
    m_errorFilterString.append(QString::fromUtf8(data).replace(QStringLiteral("\r\n"), QStringLiteral("\n")));

    QRegularExpressionMatch match;
    int index = m_errorFilterString.indexOf(m_errorFilterRegex, 0, &match);

    if(index != -1)
    {
        QString fileName = match.captured(1);
        int lineNumber = match.captured(2).toInt();
        QString errorMessage = Tr::tr(match.captured(3).toUtf8().data());

        bool builtinModule = false;
        QString builtinModuleName = QFileInfo(fileName).baseName();

        for(const documentation_t &d : m_modules)
        {
            if(d.name == builtinModuleName)
            {
                builtinModule = true;
                break;
            }
        }

        TextEditor::BaseTextEditor *editor = Q_NULLPTR;

        // A script the agent sent is not the editor's: <stdin> is not the current
        // editor's script, and the agent gets the error (lastError) and the chat
        // shows it, so neither the editor nor a dialog is touched.
        if(!builtinModule && !m_agentScript)
        {
            Core::EditorManager::cutForwardNavigationHistory();
            Core::EditorManager::addCurrentPositionToNavigationHistory();

            if(fileName == QStringLiteral("<stdin>"))
            {
                editor = qobject_cast<TextEditor::BaseTextEditor *>(Core::EditorManager::currentEditor());
            }
            else if(!m_portPath.isEmpty())
            {
                Utils::FilePath path = Utils::FilePath::fromString(m_portPath).pathAppended(fileName);

                if(path.exists())
                {
                    editor = qobject_cast<TextEditor::BaseTextEditor *>(Core::EditorManager::openEditor(Utils::FilePath::fromString(m_portPath).pathAppended(fileName), "PythonEditor.PythonEditor"));
                }
            }
        }

        if(editor)
        {
            Core::EditorManager::addCurrentPositionToNavigationHistory();
            editor->gotoLine(lineNumber);
            editor->editorWidget()->gotoLineEndWithSelection();
            Core::EditorManager::activateEditor(editor);

            // Mark the line in red with the error text inline, the way the
            // code model shows diagnostics. It stays until the document is
            // edited, the script is run again, or the cam disconnects.
            clearErrorMark();

            static const TextEditor::TextMarkCategory category{Tr::tr("OpenMV Cam Error"), Utils::Id("OpenMV.ScriptError")};
            m_errorMark = new TextEditor::TextMark(editor->textDocument(), lineNumber, category);
            m_errorMark->setColor(Utils::Theme::CodeModel_Error_TextMarkColor);
            m_errorMark->setIcon(Utils::Icons::CRITICAL.icon());
            m_errorMark->setPriority(TextEditor::TextMark::HighPriority);
            m_errorMark->setLineAnnotation(errorMessage);
            m_errorMark->setToolTip(errorMessage);

            connect(editor->textDocument()->document(), &QTextDocument::contentsChanged, this, &OpenMVPlugin::clearErrorMark, Qt::UniqueConnection);
            connect(editor->textDocument(), &QObject::destroyed, this, &OpenMVPlugin::clearErrorMark, Qt::UniqueConnection);
        }

        if(!m_agentScript)
        {
            OMVUI::asyncBox(QMessageBox::Critical, Core::ICore::dialogParent(), QString(), errorMessage);
        }

        const QString errorFile = (m_agentScript && (fileName == QStringLiteral("<stdin>")) && !m_agentScriptName.isEmpty())
            ? m_agentScriptName : fileName;
        m_lastScriptError = QStringLiteral("%1:%2: %3").arg(errorFile).arg(lineNumber).arg(errorMessage);

        m_errorFilterString = m_errorFilterString.mid(index + match.capturedLength(0));
    }

    m_errorFilterString = m_errorFilterString.right(ERROR_FILTER_MAX_SIZE);
}

void OpenMVPlugin::saveImage(const QPixmap &data)
{
    Utils::QtcSettings *settings = Core::ICore::settings();

    QString path;

    forever
    {
        path =
        OMVUI::getSaveFileName(Core::ICore::dialogParent(), Tr::tr("Save Image"),
            settings->value(SETTINGS_GROUP "/" LAST_SAVE_IMAGE_PATH, QDir::homePath()).toString(),
            Tr::tr("Image Files (*.bmp *.jpg *.jpeg *.png *.ppm)"),
            Q_NULLPTR, QFileDialog::Options(), OMV_UI_SITE("fb.save_image_path"));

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
            settings->setValue(SETTINGS_GROUP "/" LAST_SAVE_IMAGE_PATH, path);
        }
        else
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                Tr::tr("Save Image"),
                Tr::tr("Failed to save the image file for an unknown reason!"));
        }
    }

}

void OpenMVPlugin::loadExampleFilters(const QString &examplesFolder)
{
    m_exampleFilters = QList<exampleFilter_t>();

    // The released (or dev) examples folder's filters...
    appendExampleFilters(Core::ICore::allUsersResourcePath(examplesFolder + QStringLiteral("/index.csv")),
                         Core::ICore::allUsersResourcePath(examplesFolder));

    // ...then each third-party repo that ships examples, so vendor examples
    // filter to their own boards (matched by path regex, which targets each
    // vendor's own example paths).
    for(const OpenMVThirdParty::Repo &repo : m_thirdPartyRepos)
    {
        Utils::FilePath indexCsv = repo.writablePath.pathAppended(QStringLiteral("examples/index.csv"));

        if(indexCsv.exists())
        {
            appendExampleFilters(indexCsv, repo.writablePath.pathAppended(QStringLiteral("examples")));
        }
    }
}

void OpenMVPlugin::appendExampleFilters(const Utils::FilePath &indexCsv, const Utils::FilePath &root)
{
    // Same normalization as matchExample()'s file path, so prefix tests line up.
    const QString cleanRoot = QDir::cleanPath(QDir::fromNativeSeparators(root.toFSPathString())) + QLatin1Char('/');

    QFile filters(indexCsv.toFSPathString());

    if(filters.open(QIODevice::ReadOnly))
    {
        forever
        {
            QByteArray data = filters.readLine();

            if((filters.error() == QFile::NoError) && (!data.isEmpty()))
            {
                if (QRegularExpression(QStringLiteral("^\\s*#")).match(QString::fromUtf8(data)).hasMatch()) continue;
                QRegularExpressionMatch regexes = QRegularExpression(QStringLiteral("\"(.*?)\"\\s*,\\s*\"(.*?)\"\\s*,\\s*\"(.*?)\"\\s*,\\s*\"(.*?)\"")).match(QString::fromUtf8(data));

                exampleFilter_t filter;
                filter.path = QRegularExpression(regexes.captured(1));
                filter.path.optimize();
                filter.boardType = QRegularExpression(regexes.captured(2));
                filter.boardType.optimize();
                filter.boardType.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
                filter.sensorType = QRegularExpression(regexes.captured(3));
                filter.sensorType.optimize();
                filter.sensorType.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
                filter.flatten = regexes.captured(4);
                filter.root = cleanRoot;

                m_exampleFilters.append(filter);
            }
            else
            {
                filters.close();
                break;
            }
        }
    }
}

// Overlay a higher-priority source's top-level example actions (`fromActions`)
// onto the accumulated menu (`into`). Submenus with the same title merge
// recursively; a leaf whose text already exists in `into` is overridden in
// place (keeping its position) and the old leaf deleted; anything new is
// appended. Called with sources in ascending priority (OpenMV base first,
// highest-priority vendor last) so the highest-priority version of a colliding
// example wins. All example actions are QObject-parented (hierarchically) under
// the persistent Examples menu and reclaimed by its clear() on the next open;
// the overridden leaf deleted here is the one exception clear() would miss. The
// single-root example building is untouched -- this only runs when a third-party
// repo ships examples.
static void mergeExampleActions(QMenu *into, const QList<QAction *> &fromActions)
{
    for(QAction *fromAction : fromActions)
    {
        QAction *match = Q_NULLPTR;

        for(QAction *intoAction : into->actions())
        {
            if(intoAction->text() == fromAction->text())
            {
                match = intoAction;
                break;
            }
        }

        if(fromAction->menu() && match && match->menu())
        {
            QMenu *container = fromAction->menu();
            mergeExampleActions(match->menu(), container->actions());

            // The vendor's examples have been moved into the existing submenu but
            // are still QObject-parented to this now-redundant container. When the
            // container holds only leaves (the common case), reparent them onto the
            // target menu and delete the emptied container so it isn't leaked. A
            // container with nested sub-categories is left as-is (rare) rather than
            // reparent a menu widget (which is error-prone). Reparenting a leaf
            // QAction is safe -- it moves the object without touching menu widgets.
            bool onlyLeaves = true;

            for(QAction *child : container->actions())
            {
                if(child->menu())
                {
                    onlyLeaves = false;
                    break;
                }
            }

            if(onlyLeaves)
            {
                for(QAction *child : container->actions())
                {
                    child->setParent(match->menu());
                }

                delete container;
            }
        }
        else if(match && (!fromAction->menu()) && (!match->menu()))
        {
            into->insertAction(match, fromAction);
            into->removeAction(match);
            delete match;
        }
        else
        {
            into->addAction(fromAction);
        }
    }
}

QMultiMap<QString, QAction *> OpenMVPlugin::aboutToShowExamplesRecursive(const QString &path, QMenu *parent, bool notExamples)
{
    QMultiMap<QString, QAction *> actions;
    QDirIterator it(path, QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);

    while(it.hasNext())
    {
        QString flattenRegex;
        QString filePath = it.next();

        if(it.fileInfo().isDir())
        {
            QMenu *menu = new QMenu(notExamples ? it.fileName() : it.fileName().remove(QRegularExpression(QStringLiteral("^\\d+-"))).replace(QLatin1Char('-'), QLatin1Char(' ')), parent);
            QMultiMap<QString, QAction *> menuActions = aboutToShowExamplesRecursive(filePath, menu, notExamples);

            // Skip making this menu if it only has a sub-menu inside of it (only for menus).
            if(m_enableFilteringExamplesAction->isChecked() && (menuActions.size() == 1) && menuActions.first()->menu())
            {
                menuActions.first()->parent()->setParent(parent);
                delete menu;

                for(auto i = menuActions.begin(), end = menuActions.end(); i != end; i++)
                {
                    actions.insert(QDir::cleanPath(QDir::fromNativeSeparators(QString(i.key()).remove(it.fileName()))), i.value());
                }
            }
            else if(!menuActions.isEmpty())
            {
                QSet<QString> flattenRegexSet;

                for(QAction *action : menuActions.values())
                {
                    for(const QVariant &regex : action->data().toList())
                    {
                        flattenRegexSet.insert(regex.toString());
                    }
                }

                if((!notExamples) && matchFlatten(filePath, flattenRegexSet))
                {
                    for(QAction *action : menuActions.values())
                    {
                        if(action->menu())
                        {
                            action->parent()->setParent(parent);
                        }
                        else
                        {
                            action->setParent(parent);
                        }
                    }

                    delete menu;

                    for(auto i = menuActions.begin(), end = menuActions.end(); i != end; i++)
                    {
                        actions.insert(QDir::cleanPath(QDir::fromNativeSeparators(QString(i.key()).remove(it.fileName()))), i.value());
                    }
                }
                else
                {
                    menu->addActions(menuActions.values());
                    menu->setDisabled(menuActions.values().isEmpty());
                    QAction *menuAction = menu->menuAction();
                    menuAction->setData(flattenRegexSet.values());

                    QRegularExpressionMatch m = QRegularExpression(QStringLiteral("(\\d+)-(.+)")).match(it.fileName());

                    if(m.hasMatch())
                    {
                        actions.insert(QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(filePath).path() + QDir::separator() + QString(QStringLiteral("%1-%2")).arg(m.captured(1), 5, '0').arg(m.captured(2)))), menuAction);
                    }
                    else
                    {
                        actions.insert(QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(filePath).path() + QDir::separator() + QString(QStringLiteral("%1-")).arg(999999) + it.fileName())), menuAction);
                    }
                }
            }
            else
            {
                delete menu;
            }
        }
        else if(notExamples || matchExample(filePath, &flattenRegex))
        {
            QAction *action = new QAction(notExamples ? it.fileName() : it.fileName().remove(QRegularExpression(QStringLiteral("^\\d+-"))), parent);
            action->setData(QStringList() << flattenRegex);
            connect(action, &QAction::triggered, this, [this, filePath, notExamples]
            {
                QFile file(filePath);

                if(file.open(QIODevice::ReadOnly))
                {
                    QByteArray data = file.readAll();

                    if((file.error() == QFile::NoError) && (!data.isEmpty()))
                    {
                        Core::EditorManager::cutForwardNavigationHistory();
                        Core::EditorManager::addCurrentPositionToNavigationHistory();

                        QString titlePattern = QFileInfo(filePath).baseName().simplified() + QStringLiteral("_$.") + QFileInfo(filePath).completeSuffix();

                        TextEditor::BaseTextEditor *editor = Q_NULLPTR;

                        if(notExamples)
                        {
                            editor = qobject_cast<TextEditor::BaseTextEditor *>(
                                Core::EditorManager::openEditor(Utils::FilePath::fromString(filePath), "PythonEditor.PythonEditor"));
                        }
                        else
                        {
                            data = fixScriptForSensor(data, notExamples);
                            editor = qobject_cast<TextEditor::BaseTextEditor *>(
                                Core::EditorManager::openEditorWithContents("PythonEditor.PythonEditor", &titlePattern, data));
                        }

                        if(editor)
                        {
                            if(notExamples)
                            {
                                editor->document()->setProperty("diffFilePath", filePath);
                                Core::EditorManager::addCurrentPositionToNavigationHistory();
                                Core::EditorManager::activateEditor(editor);
                            }
                            else
                            {
                                editor->document()->setProperty("diffFilePath", filePath);
                                Core::EditorManager::addCurrentPositionToNavigationHistory();
                                editor->editorWidget()->configureGenericHighlighter();
                                Core::EditorManager::activateEditor(editor);

                                QTimer::singleShot(0, this, [this, editor, data] () {
                                    QString filePath = tempFileForPythonEditor(data, editor->document()->displayName());

                                    if(!filePath.isEmpty())
                                    {
                                        editor->document()->setTemporary(true);
                                        editor->document()->setFilePath(Utils::FilePath::fromString(filePath));
                                        emit qobject_cast<TextEditor::TextDocument *>(editor->document())->openFinishedSuccessfully();
                                    }
                                });
                            }
                        }
                        else
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                notExamples ? Tr::tr("Open File") : Tr::tr("Open Example"),
                                notExamples ? Tr::tr("Cannot open the file \"%L1\"!").arg(filePath) : Tr::tr("Cannot open the example file \"%L1\"!").arg(filePath));
                        }
                    }
                    else if(file.error() != QFile::NoError)
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            notExamples ? Tr::tr("Open File") : Tr::tr("Open Example"),
                            Tr::tr("Error: %L1!").arg(file.errorString()));
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            notExamples ? Tr::tr("Open File") : Tr::tr("Open Example"),
                            notExamples ? Tr::tr("Cannot open the file \"%L1\"!").arg(filePath) : Tr::tr("Cannot open the example file \"%L1\"!").arg(filePath));
                    }
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        notExamples ? Tr::tr("Open File") : Tr::tr("Open Example"),
                        Tr::tr("Error: %L1!").arg(file.errorString()));
                }
            });

            QRegularExpressionMatch m = QRegularExpression(QStringLiteral("^(\\d+)-(.+)")).match(it.fileName());

            if(m.hasMatch())
            {
                actions.insert(QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(filePath).path() + QDir::separator() + QString(QStringLiteral("%1-%2")).arg(m.captured(1), 5, '0').arg(m.captured(2)))), action);
            }
            else
            {
                actions.insert(QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(filePath).path() + QDir::separator() + QString(QStringLiteral("%1-")).arg(888888) + it.fileName())), action);
            }
        }
    }

    return actions;
}

const int connectToSerialPortIndex = 0;
const int connectToUDPPortIndex = 1;
const int connectToTCPPortIndex = 2;

void OpenMVPlugin::openTerminalAboutToShow()
{
    m_openTerminalMenu->menu()->clear();
    connect(m_openTerminalMenu->menu()->addAction(Tr::tr("New Terminal")), &QAction::triggered, this, [this] {
        Utils::QtcSettings *settings = Core::ICore::settings();

        QStringList optionList = QStringList()
            << Tr::tr("Connect to serial port")
            << Tr::tr("Connect to UDP port")
            << Tr::tr("Connect to TCP port");

        int optionListIndex = optionList.indexOf(settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SELECT).toString());

        bool optionNameOk;
        QString optionName = OMVUI::getItem(Core::ICore::dialogParent(),
            Tr::tr("New Terminal"), Tr::tr("Please select an option"),
            optionList, (optionListIndex != -1) ? optionListIndex : 0, false, &optionNameOk,
            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), Qt::ImhNone, OMV_UI_SITE("terminal.kind"));

        if(optionNameOk)
        {
            switch(optionList.indexOf(optionName))
            {
                case connectToSerialPortIndex:
                {
                    QStringList stringList;

                    for(QSerialPortInfo raw_port : QSerialPortInfo::availablePorts())
                    {
                        MyQSerialPortInfo port(raw_port);

                        stringList.append(port.portName());
                    }

                    if(Utils::HostOsInfo::isMacHost())
                    {
                        stringList = stringList.filter(QStringLiteral("cu"), Qt::CaseInsensitive);
                    }

                    if(!stringList.isEmpty())
                    {
                        int index = stringList.indexOf(settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SERIAL_PORT).toString());

                        bool portNameValueOk;
                        QString portNameValue = OMVUI::getItem(Core::ICore::dialogParent(),
                            Tr::tr("New Terminal"), Tr::tr("Please select a serial port"),
                            stringList, (index != -1) ? index : 0, false, &portNameValueOk,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), Qt::ImhNone, OMV_UI_SITE("terminal.port"));

                        if(portNameValueOk)
                        {
                            bool baudRateOk;
                            QString baudRate = OMVUI::getText(Core::ICore::dialogParent(),
                                Tr::tr("New Terminal"), Tr::tr("Please enter a baud rate"),
                                QLineEdit::Normal, settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SERIAL_PORT_BAUD_RATE, QStringLiteral("115200")).toString(), &baudRateOk,
                                Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                                (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), Qt::ImhNone, OMV_UI_SITE("terminal.baud"));

                            if(baudRateOk && (!baudRate.isEmpty()))
                            {
                                bool buadRateValueOk;
                                int baudRateValue = baudRate.toInt(&buadRateValueOk);

                                if(buadRateValueOk)
                                {
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SELECT, optionName);
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SERIAL_PORT,
                                                      portNameValue);
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SERIAL_PORT_BAUD_RATE,
                                                      baudRateValue);

                                    openTerminalMenuData_t data;
                                    data.displayName = Tr::tr("Serial Port - %L1 - %L2 BPS").arg(portNameValue).arg(baudRateValue);
                                    data.optionIndex = connectToSerialPortIndex;
                                    data.commandStr = portNameValue;
                                    data.commandVal = baudRateValue;

                                    if(!openTerminalMenuDataContains(data.displayName))
                                    {
                                        m_openTerminalMenuData.append(data);

                                        if(m_openTerminalMenuData.size() > 10)
                                        {
                                            m_openTerminalMenuData.removeFirst();
                                        }
                                    }

                                    OpenMVTerminal *terminal = new OpenMVTerminal(data.displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(data.displayName)));
                                    OpenMVTerminalSerialPort *terminalDevice = new OpenMVTerminalSerialPort(terminal);

                                    connect(terminal, &OpenMVTerminal::writeBytes,
                                            terminalDevice, &OpenMVTerminalPort::writeBytes);

                                    connect(terminal, &OpenMVTerminal::execScript,
                                            terminalDevice, &OpenMVTerminalPort::execScript);

                                    connect(terminal, &OpenMVTerminal::interruptScript,
                                            terminalDevice, &OpenMVTerminalPort::interruptScript);

                                    connect(terminal, &OpenMVTerminal::reloadScript,
                                            terminalDevice, &OpenMVTerminalPort::reloadScript);

                                    connect(terminal, &OpenMVTerminal::paste,
                                            terminalDevice, &OpenMVTerminalPort::paste);

                                    connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                            terminal, &OpenMVTerminal::readBytes);

                                    QString errorMessage2 = QString();
                                    QString *errorMessage2Ptr = &errorMessage2;

                                    QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                        this, [errorMessage2Ptr] (const QString &errorMessage) {
                                        *errorMessage2Ptr = errorMessage;
                                    });

                                    // QProgressDialog scoping...
                                    {
                                        OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                            (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                                        dialog.setWindowModality(Qt::ApplicationModal);
                                        dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                                        dialog.setCancelButton(Q_NULLPTR);
                                        QTimer::singleShot(1000, &dialog, &QWidget::show);

                                        QEventLoop loop;

                                        connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                                &loop, &QEventLoop::quit);

                                        terminalDevice->open(data.commandStr, data.commandVal);

                                        loop.exec();
                                        dialog.close();
                                    }

                                    disconnect(conn);

                                    if(!errorMessage2.isEmpty())
                                    {
                                        OMVUI::critical(Core::ICore::dialogParent(),
                                            Tr::tr("New Terminal"),
                                            Tr::tr("Error: %L1!").arg(errorMessage2));

                                        if(Utils::HostOsInfo::isLinuxHost() && errorMessage2.contains(QStringLiteral("Permission Denied"), Qt::CaseInsensitive))
                                        {
                                            OMVUI::information(Core::ICore::dialogParent(),
                                                Tr::tr("New Terminal"),
                                                Tr::tr("Try doing:\n\n") + QStringLiteral("sudo adduser %L1 dialout\n\n").arg(Utils::Environment::systemEnvironment().toDictionary().userName()) + Tr::tr("...in a terminal and then restart your computer."));
                                        }

                                        delete terminalDevice;
                                        delete terminal;
                                    }
                                    else
                                    {
                                        terminal->show();
                                        connect(Core::ICore::instance(), &Core::ICore::coreAboutToClose,
                                                terminal, &OpenMVTerminal::close);
                                    }
                                }
                                else
                                {
                                    OMVUI::critical(Core::ICore::dialogParent(),
                                        Tr::tr("New Terminal"),
                                        Tr::tr("Invalid string: \"%L1\"!").arg(baudRate));
                                }
                            }
                        }
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("New Terminal"),
                            Tr::tr("No serial ports found!"));
                    }

                    break;
                }
                case connectToUDPPortIndex:
                {
                    int boxChoice = OMVUI::choiceBox(QMessageBox::Question, Core::ICore::dialogParent(), Tr::tr("New Terminal"), Tr::tr("Connect to a UDP server as a client or start a UDP Server?"),
                        QStringList() << Tr::tr(" Connect to a Server ") << Tr::tr(" Start a Server "),
                        settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_TYPE_SELECT, 0).toInt() ? 1 : 0, false, OMV_UI_SITE("terminal.udp_mode"));

                    if(boxChoice == 0)
                    {
                        bool hostNameOk;
                        QString hostName = OMVUI::getText(Core::ICore::dialogParent(),
                            Tr::tr("New Terminal"), Tr::tr("Please enter a IP address (or domain name) and port (e.g. xxx.xxx.xxx.xxx:xxxx)"),
                            QLineEdit::Normal, settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_PORT, QStringLiteral("xxx.xxx.xxx.xxx:xxxx")).toString(), &hostNameOk,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), Qt::ImhNone, OMV_UI_SITE("terminal.host"));

                        if(hostNameOk && (!hostName.isEmpty()))
                        {
                            QStringList hostNameList = hostName.split(QLatin1Char(':'), Qt::SkipEmptyParts);

                            if(hostNameList.size() == 2)
                            {
                                bool portValueOk;
                                QString hostNameValue = hostNameList.at(0);
                                int portValue = hostNameList.at(1).toInt(&portValueOk);

                                if(portValueOk)
                                {
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SELECT, optionName);
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_TYPE_SELECT, 0);
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_PORT, hostName);

                                    openTerminalMenuData_t data;
                                    data.displayName = Tr::tr("UDP Client Connection - %1").arg(hostName);
                                    data.optionIndex = connectToUDPPortIndex;
                                    data.commandStr = hostNameValue;
                                    data.commandVal = portValue;

                                    if(!openTerminalMenuDataContains(data.displayName))
                                    {
                                        m_openTerminalMenuData.append(data);

                                        if(m_openTerminalMenuData.size() > 10)
                                        {
                                            m_openTerminalMenuData.removeFirst();
                                        }
                                    }

                                    OpenMVTerminal *terminal = new OpenMVTerminal(data.displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(data.displayName)));
                                    OpenMVTerminalUDPPort *terminalDevice = new OpenMVTerminalUDPPort(terminal);

                                    connect(terminal, &OpenMVTerminal::writeBytes,
                                            terminalDevice, &OpenMVTerminalPort::writeBytes);

                                    connect(terminal, &OpenMVTerminal::execScript,
                                            terminalDevice, &OpenMVTerminalPort::execScript);

                                    connect(terminal, &OpenMVTerminal::interruptScript,
                                            terminalDevice, &OpenMVTerminalPort::interruptScript);

                                    connect(terminal, &OpenMVTerminal::reloadScript,
                                            terminalDevice, &OpenMVTerminalPort::reloadScript);

                                    connect(terminal, &OpenMVTerminal::paste,
                                            terminalDevice, &OpenMVTerminalPort::paste);

                                    connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                            terminal, &OpenMVTerminal::readBytes);

                                    QString errorMessage2 = QString();
                                    QString *errorMessage2Ptr = &errorMessage2;

                                    QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                        this, [errorMessage2Ptr] (const QString &errorMessage) {
                                        *errorMessage2Ptr = errorMessage;
                                    });

                                    // QProgressDialog scoping...
                                    {
                                        OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                            (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                                        dialog.setWindowModality(Qt::ApplicationModal);
                                        dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                                        dialog.setCancelButton(Q_NULLPTR);
                                        QTimer::singleShot(1000, &dialog, &QWidget::show);

                                        QEventLoop loop;

                                        connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                                &loop, &QEventLoop::quit);

                                        terminalDevice->open(data.commandStr, data.commandVal);

                                        loop.exec();
                                        dialog.close();
                                    }

                                    disconnect(conn);

                                    if(!errorMessage2.isEmpty())
                                    {
                                        OMVUI::critical(Core::ICore::dialogParent(),
                                            Tr::tr("New Terminal"),
                                            Tr::tr("Error: %L1!").arg(errorMessage2));

                                        delete terminalDevice;
                                        delete terminal;
                                    }
                                    else
                                    {
                                        terminal->show();
                                        connect(Core::ICore::instance(), &Core::ICore::coreAboutToClose,
                                                terminal, &OpenMVTerminal::close);
                                    }
                                }
                                else
                                {
                                    OMVUI::critical(Core::ICore::dialogParent(),
                                        Tr::tr("New Terminal"),
                                        Tr::tr("Invalid string: \"%L1\"!").arg(hostName));
                                }
                            }
                            else
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("New Terminal"),
                                    Tr::tr("Invalid string: \"%L1\"!").arg(hostName));
                            }
                        }
                    }
                    else if(boxChoice == 1)
                    {
                        bool portValueOk;
                        int portValue = OMVUI::getInt(Core::ICore::dialogParent(),
                            Tr::tr("New Terminal"), Tr::tr("Please enter a port number (enter 0 for any random free port)"),
                            settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_SERVER_PORT, 0).toInt(), 0, 65535, 1, &portValueOk,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), OMV_UI_SITE("terminal.listen_port"));

                        if(portValueOk)
                        {
                            settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SELECT, optionName);
                            settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_TYPE_SELECT, 1);
                            settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_UDP_SERVER_PORT, portValue);

                            openTerminalMenuData_t data;
                            data.displayName = Tr::tr("UDP Server Connection - %1").arg(portValue);
                            data.optionIndex = connectToUDPPortIndex;
                            data.commandStr = QString();
                            data.commandVal = portValue;

                            if(!openTerminalMenuDataContains(data.displayName))
                            {
                                m_openTerminalMenuData.append(data);

                                if(m_openTerminalMenuData.size() > 10)
                                {
                                    m_openTerminalMenuData.removeFirst();
                                }
                            }

                            OpenMVTerminal *terminal = new OpenMVTerminal(data.displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(data.displayName)));
                            OpenMVTerminalUDPPort *terminalDevice = new OpenMVTerminalUDPPort(terminal);

                            connect(terminal, &OpenMVTerminal::writeBytes,
                                    terminalDevice, &OpenMVTerminalPort::writeBytes);

                            connect(terminal, &OpenMVTerminal::execScript,
                                    terminalDevice, &OpenMVTerminalPort::execScript);

                            connect(terminal, &OpenMVTerminal::interruptScript,
                                    terminalDevice, &OpenMVTerminalPort::interruptScript);

                            connect(terminal, &OpenMVTerminal::reloadScript,
                                    terminalDevice, &OpenMVTerminalPort::reloadScript);

                            connect(terminal, &OpenMVTerminal::paste,
                                    terminalDevice, &OpenMVTerminalPort::paste);

                            connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                    terminal, &OpenMVTerminal::readBytes);

                            QString errorMessage2 = QString();
                            QString *errorMessage2Ptr = &errorMessage2;

                            QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                this, [errorMessage2Ptr] (const QString &errorMessage) {
                                *errorMessage2Ptr = errorMessage;
                            });

                            // QProgressDialog scoping...
                            {
                                OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                                    Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                    (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                                dialog.setWindowModality(Qt::ApplicationModal);
                                dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                                dialog.setCancelButton(Q_NULLPTR);
                                QTimer::singleShot(1000, &dialog, &QWidget::show);

                                QEventLoop loop;

                                connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                        &loop, &QEventLoop::quit);

                                terminalDevice->open(data.commandStr, data.commandVal);

                                loop.exec();
                                dialog.close();
                            }

                            disconnect(conn);

                            if((!errorMessage2.isEmpty()) && (!errorMessage2.startsWith(QStringLiteral("OPENMV::"))))
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("New Terminal"),
                                    Tr::tr("Error: %L1!").arg(errorMessage2));

                                delete terminalDevice;
                                delete terminal;
                            }
                            else
                            {
                                if(!errorMessage2.isEmpty())
                                {
                                    terminal->setWindowTitle(terminal->windowTitle().remove(QRegularExpression(QStringLiteral(" - \\d+"))) + QString(QStringLiteral(" - %1")).arg(errorMessage2.remove(0, 8)));
                                }

                                terminal->show();
                                connect(Core::ICore::instance(), &Core::ICore::coreAboutToClose,
                                        terminal, &OpenMVTerminal::close);
                            }
                        }
                    }

                    break;
                }
                case connectToTCPPortIndex:
                {
                    int boxChoice = OMVUI::choiceBox(QMessageBox::Question, Core::ICore::dialogParent(), Tr::tr("New Terminal"), Tr::tr("Connect to a TCP server as a client or start a TCP Server?"),
                        QStringList() << Tr::tr(" Connect to a Server ") << Tr::tr(" Start a Server "),
                        settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_TYPE_SELECT, 0).toInt() ? 1 : 0, false, OMV_UI_SITE("terminal.tcp_mode"));

                    if(boxChoice == 0)
                    {
                        bool hostNameOk;
                        QString hostName = OMVUI::getText(Core::ICore::dialogParent(),
                            Tr::tr("New Terminal"), Tr::tr("Please enter a IP address (or domain name) and port (e.g. xxx.xxx.xxx.xxx:xxxx)"),
                            QLineEdit::Normal, settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_PORT, QStringLiteral("xxx.xxx.xxx.xxx:xxxx")).toString(), &hostNameOk,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), Qt::ImhNone, OMV_UI_SITE("terminal.host"));

                        if(hostNameOk && (!hostName.isEmpty()))
                        {
                            QStringList hostNameList = hostName.split(QLatin1Char(':'), Qt::SkipEmptyParts);

                            if(hostNameList.size() == 2)
                            {
                                bool portValueOk;
                                QString hostNameValue = hostNameList.at(0);
                                int portValue = hostNameList.at(1).toInt(&portValueOk);

                                if(portValueOk)
                                {
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SELECT, optionName);
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_TYPE_SELECT, 0);
                                    settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_PORT, hostName);

                                    openTerminalMenuData_t data;
                                    data.displayName = Tr::tr("TCP Client Connection - %1").arg(hostName);
                                    data.optionIndex = connectToTCPPortIndex;
                                    data.commandStr = hostNameValue;
                                    data.commandVal = portValue;

                                    if(!openTerminalMenuDataContains(data.displayName))
                                    {
                                        m_openTerminalMenuData.append(data);

                                        if(m_openTerminalMenuData.size() > 10)
                                        {
                                            m_openTerminalMenuData.removeFirst();
                                        }
                                    }

                                    OpenMVTerminal *terminal = new OpenMVTerminal(data.displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(data.displayName)));
                                    OpenMVTerminalTCPPort *terminalDevice = new OpenMVTerminalTCPPort(terminal);

                                    connect(terminal, &OpenMVTerminal::writeBytes,
                                            terminalDevice, &OpenMVTerminalPort::writeBytes);

                                    connect(terminal, &OpenMVTerminal::execScript,
                                            terminalDevice, &OpenMVTerminalPort::execScript);

                                    connect(terminal, &OpenMVTerminal::interruptScript,
                                            terminalDevice, &OpenMVTerminalPort::interruptScript);

                                    connect(terminal, &OpenMVTerminal::reloadScript,
                                            terminalDevice, &OpenMVTerminalPort::reloadScript);

                                    connect(terminal, &OpenMVTerminal::paste,
                                            terminalDevice, &OpenMVTerminalPort::paste);

                                    connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                            terminal, &OpenMVTerminal::readBytes);

                                    QString errorMessage2 = QString();
                                    QString *errorMessage2Ptr = &errorMessage2;

                                    QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                        this, [errorMessage2Ptr] (const QString &errorMessage) {
                                        *errorMessage2Ptr = errorMessage;
                                    });

                                    // QProgressDialog scoping...
                                    {
                                        OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                            (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                                        dialog.setWindowModality(Qt::ApplicationModal);
                                        dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                                        dialog.setCancelButton(Q_NULLPTR);
                                        QTimer::singleShot(1000, &dialog, &QWidget::show);

                                        QEventLoop loop;

                                        connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                                &loop, &QEventLoop::quit);

                                        terminalDevice->open(data.commandStr, data.commandVal);

                                        loop.exec();
                                        dialog.close();
                                    }

                                    disconnect(conn);

                                    if(!errorMessage2.isEmpty())
                                    {
                                        OMVUI::critical(Core::ICore::dialogParent(),
                                            Tr::tr("New Terminal"),
                                            Tr::tr("Error: %L1!").arg(errorMessage2));

                                        delete terminalDevice;
                                        delete terminal;
                                    }
                                    else
                                    {
                                        terminal->show();
                                        connect(Core::ICore::instance(), &Core::ICore::coreAboutToClose,
                                                terminal, &OpenMVTerminal::close);
                                    }
                                }
                                else
                                {
                                    OMVUI::critical(Core::ICore::dialogParent(),
                                        Tr::tr("New Terminal"),
                                        Tr::tr("Invalid string: \"%L1\"!").arg(hostName));
                                }
                            }
                            else
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("New Terminal"),
                                    Tr::tr("Invalid string: \"%L1\"!").arg(hostName));
                            }
                        }
                    }
                    else if(boxChoice == 1)
                    {
                        bool portValueOk;
                        int portValue = OMVUI::getInt(Core::ICore::dialogParent(),
                            Tr::tr("New Terminal"), Tr::tr("Please enter a port number (enter 0 for any random free port)"),
                            settings->value(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_SERVER_PORT, 0).toInt(), 0, 65535, 1, &portValueOk,
                            Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                            (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint), OMV_UI_SITE("terminal.listen_port"));

                        if(portValueOk)
                        {
                            settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_SELECT, optionName);
                            settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_TYPE_SELECT, 1);
                            settings->setValue(SETTINGS_GROUP "/" LAST_OPEN_TERMINAL_TCP_SERVER_PORT, portValue);

                            openTerminalMenuData_t data;
                            data.displayName = Tr::tr("TCP Server Connection - %1").arg(portValue);
                            data.optionIndex = connectToTCPPortIndex;
                            data.commandStr = QString();
                            data.commandVal = portValue;

                            if(!openTerminalMenuDataContains(data.displayName))
                            {
                                m_openTerminalMenuData.append(data);

                                if(m_openTerminalMenuData.size() > 10)
                                {
                                    m_openTerminalMenuData.removeFirst();
                                }
                            }

                            OpenMVTerminal *terminal = new OpenMVTerminal(data.displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(data.displayName)));
                            OpenMVTerminalTCPPort *terminalDevice = new OpenMVTerminalTCPPort(terminal);

                            connect(terminal, &OpenMVTerminal::writeBytes,
                                    terminalDevice, &OpenMVTerminalPort::writeBytes);

                            connect(terminal, &OpenMVTerminal::execScript,
                                    terminalDevice, &OpenMVTerminalPort::execScript);

                            connect(terminal, &OpenMVTerminal::interruptScript,
                                    terminalDevice, &OpenMVTerminalPort::interruptScript);

                            connect(terminal, &OpenMVTerminal::reloadScript,
                                    terminalDevice, &OpenMVTerminalPort::reloadScript);

                            connect(terminal, &OpenMVTerminal::paste,
                                    terminalDevice, &OpenMVTerminalPort::paste);

                            connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                                    terminal, &OpenMVTerminal::readBytes);

                            QString errorMessage2 = QString();
                            QString *errorMessage2Ptr = &errorMessage2;

                            QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                this, [errorMessage2Ptr] (const QString &errorMessage) {
                                *errorMessage2Ptr = errorMessage;
                            });

                            // QProgressDialog scoping...
                            {
                                OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                                    Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                                    (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                                dialog.setWindowModality(Qt::ApplicationModal);
                                dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                                dialog.setCancelButton(Q_NULLPTR);
                                QTimer::singleShot(1000, &dialog, &QWidget::show);

                                QEventLoop loop;

                                connect(terminalDevice, &OpenMVTerminalPort::openResult,
                                        &loop, &QEventLoop::quit);

                                terminalDevice->open(data.commandStr, data.commandVal);

                                loop.exec();
                                dialog.close();
                            }

                            disconnect(conn);

                            if((!errorMessage2.isEmpty()) && (!errorMessage2.startsWith(QStringLiteral("OPENMV::"))))
                            {
                                OMVUI::critical(Core::ICore::dialogParent(),
                                    Tr::tr("New Terminal"),
                                    Tr::tr("Error: %L1!").arg(errorMessage2));

                                delete terminalDevice;
                                delete terminal;
                            }
                            else
                            {
                                if(!errorMessage2.isEmpty())
                                {
                                    terminal->setWindowTitle(terminal->windowTitle().remove(QRegularExpression(QStringLiteral(" - \\d+"))) + QString(QStringLiteral(" - %1")).arg(errorMessage2.remove(0, 8)));
                                }

                                terminal->show();
                                connect(Core::ICore::instance(), &Core::ICore::coreAboutToClose,
                                        terminal, &OpenMVTerminal::close);
                            }
                        }
                    }

                    break;
                }
            }
        }

    });

    m_openTerminalMenu->menu()->addSeparator();

    for(int i = 0, j = m_openTerminalMenuData.size(); i < j; i++)
    {
        openTerminalMenuData_t data = m_openTerminalMenuData.at(i);
        connect(m_openTerminalMenu->menu()->addAction(data.displayName), &QAction::triggered, this, [this, data] {
            OpenMVTerminal *terminal = new OpenMVTerminal(data.displayName, Core::ICore::settings(), Core::Context(Utils::Id::fromString(data.displayName)));
            OpenMVTerminalPort *terminalDevice;

            switch(data.optionIndex)
            {
                case connectToSerialPortIndex:
                {
                    terminalDevice = new OpenMVTerminalSerialPort(terminal);
                    break;
                }
                case connectToUDPPortIndex:
                {
                    terminalDevice = new OpenMVTerminalUDPPort(terminal);
                    break;
                }
                case connectToTCPPortIndex:
                {
                    terminalDevice = new OpenMVTerminalTCPPort(terminal);
                    break;
                }
                default:
                {
                    delete terminal;

                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Open Terminal"),
                        Tr::tr("Error: Option Index!"));

                    return;
                }
            }

            connect(terminal, &OpenMVTerminal::writeBytes,
                    terminalDevice, &OpenMVTerminalPort::writeBytes);

            connect(terminal, &OpenMVTerminal::execScript,
                    terminalDevice, &OpenMVTerminalPort::execScript);

            connect(terminal, &OpenMVTerminal::interruptScript,
                    terminalDevice, &OpenMVTerminalPort::interruptScript);

            connect(terminal, &OpenMVTerminal::reloadScript,
                    terminalDevice, &OpenMVTerminalPort::reloadScript);

            connect(terminal, &OpenMVTerminal::paste,
                    terminalDevice, &OpenMVTerminalPort::paste);

            connect(terminalDevice, &OpenMVTerminalPort::readBytes,
                    terminal, &OpenMVTerminal::readBytes);

            QString errorMessage2 = QString();
            QString *errorMessage2Ptr = &errorMessage2;

            QMetaObject::Connection conn = connect(terminalDevice, &OpenMVTerminalPort::openResult,
                this, [errorMessage2Ptr] (const QString &errorMessage) {
                *errorMessage2Ptr = errorMessage;
            });

            // QProgressDialog scoping...
            {
                OMVUI::Progress dialog(Tr::tr("Connecting... (30 second timeout)"), Tr::tr("Cancel"), 0, 0, Core::ICore::dialogParent(),
                    Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                    (Utils::HostOsInfo::isLinuxHost() ? Qt::WindowDoesNotAcceptFocus : Qt::WindowType(0)));
                dialog.setWindowModality(Qt::ApplicationModal);
                dialog.setAttribute(Qt::WA_ShowWithoutActivating);
                dialog.setCancelButton(Q_NULLPTR);
                QTimer::singleShot(1000, &dialog, &QWidget::show);

                QEventLoop loop;

                connect(terminalDevice, &OpenMVTerminalPort::openResult,
                        &loop, &QEventLoop::quit);

                terminalDevice->open(data.commandStr, data.commandVal);

                loop.exec();
                dialog.close();
            }

            disconnect(conn);

            if((!errorMessage2.isEmpty()) && (!errorMessage2.startsWith(QStringLiteral("OPENMV::"))))
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Open Terminal"),
                    Tr::tr("Error: %L1!").arg(errorMessage2));

                delete terminalDevice;
                delete terminal;
            }
            else
            {
                if(!errorMessage2.isEmpty())
                {
                    terminal->setWindowTitle(terminal->windowTitle().remove(QRegularExpression(QStringLiteral(" - \\d+"))) + QString(QStringLiteral(" - %1")).arg(errorMessage2.remove(0, 8)));
                }

                terminal->show();
                connect(Core::ICore::instance(), &Core::ICore::coreAboutToClose,
                        terminal, &OpenMVTerminal::close);
            }
        });
    }

    if(m_openTerminalMenuData.size())
    {
        m_openTerminalMenu->menu()->addSeparator();
        connect(m_openTerminalMenu->menu()->addAction(Tr::tr("Clear Menu")), &QAction::triggered, this, [this] {
            m_openTerminalMenuData.clear();
        });
    }
}

QList<int> OpenMVPlugin::openThresholdEditor(const QVariant parameters)
{
    int boxChoice = OMVUI::choiceBox(QMessageBox::Question, Core::ICore::dialogParent(), Tr::tr("Threshold Editor"), Tr::tr("Source image location?"),
        QStringList() << Tr::tr(" Frame Buffer ") << Tr::tr(" Image File "));

    QString drivePath = QDir::cleanPath(QDir::fromNativeSeparators(m_portPath));

    Utils::QtcSettings *settings = Core::ICore::settings();

    QList<int> result;

    if(boxChoice == 0)
    {
        if(m_frameBuffer->pixmapValid())
        {
            ThresholdEditor editor(m_frameBuffer->pixmap(), settings->value(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE).toByteArray(), Core::ICore::dialogParent(),
                Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint),
                ((!parameters.toList().isEmpty()) && ((parameters.toList().size() == 2) || (parameters.toList().size() == 6)))
                ? Tr::tr("The selected threshold tuple will be updated on close.")
                : QString());

            if(settings->contains(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE "_2"))
            {
                editor.setState(settings->value(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE "_2").toList());
            }

            if(!parameters.toList().isEmpty())
            {
                QList<QVariant> list = parameters.toList();

                if(list.size() == 2) // Grayscale
                {
                    editor.setCombo(0);
                    editor.setInvert(false);
                    editor.setGMin(list.takeFirst().toInt());
                    editor.setGMax(list.takeFirst().toInt());
                }

                if(list.size() == 6) // LAB
                {
                    editor.setCombo(1);
                    editor.setInvert(false);
                    editor.setLMin(list.takeFirst().toInt());
                    editor.setLMax(list.takeFirst().toInt());
                    editor.setAMin(list.takeFirst().toInt());
                    editor.setAMax(list.takeFirst().toInt());
                    editor.setBMin(list.takeFirst().toInt());
                    editor.setBMax(list.takeFirst().toInt());
                }
            }

            // In normal mode exec always return rejected... the second statement below lets the if pass in this case.
            if((OMVUI::exec(editor) == QDialog::Accepted) || parameters.toList().isEmpty())
            {
                settings->setValue(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE, editor.saveGeometry());
                settings->setValue(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE "_2", editor.getState());
                result = QList<int>()
                << editor.getGMin()
                << editor.getGMax()
                << editor.getLMin()
                << editor.getLMax()
                << editor.getAMin()
                << editor.getAMax()
                << editor.getBMin()
                << editor.getBMax();
            }
        }
        else
        {
            OMVUI::critical(Core::ICore::dialogParent(),
                Tr::tr("Threshold Editor"),
                Tr::tr("No image loaded!"));
        }
    }
    else if(boxChoice == 1)
    {
        QString path =
            OMVUI::getOpenFileName(Core::ICore::dialogParent(), Tr::tr("Image File"),
                settings->value(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_PATH, drivePath.isEmpty() ? QDir::homePath() : drivePath).toString(),
                Tr::tr("Image Files (*.bmp *.jpg *.jpeg *.png *.ppm)"));

        if(!path.isEmpty())
        {
            QPixmap pixmap = QPixmap(path);

            ThresholdEditor editor(pixmap, settings->value(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE).toByteArray(), Core::ICore::dialogParent(),
                Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint),
                ((!parameters.toList().isEmpty()) && ((parameters.toList().size() == 2) || (parameters.toList().size() == 6)))
                ? Tr::tr("The selected threshold tuple will be updated on close.")
                : QString());

            if(settings->contains(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE "_2"))
            {
                editor.setState(settings->value(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE "_2").toList());
            }

            if(!parameters.toList().isEmpty())
            {
                QList<QVariant> list = parameters.toList();

                if(list.size() == 2) // Grayscale
                {
                    editor.setCombo(0);
                    editor.setInvert(false);
                    editor.setGMin(list.takeFirst().toInt());
                    editor.setGMax(list.takeFirst().toInt());
                }

                if(list.size() == 6) // LAB
                {
                    editor.setCombo(1);
                    editor.setInvert(false);
                    editor.setLMin(list.takeFirst().toInt());
                    editor.setLMax(list.takeFirst().toInt());
                    editor.setAMin(list.takeFirst().toInt());
                    editor.setAMax(list.takeFirst().toInt());
                    editor.setBMin(list.takeFirst().toInt());
                    editor.setBMax(list.takeFirst().toInt());
                }
            }

            // In normal mode exec always return rejected... the second statement below lets the if pass in this case.
            if((OMVUI::exec(editor) == QDialog::Accepted) || parameters.toList().isEmpty())
            {
                settings->setValue(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE, editor.saveGeometry());
                settings->setValue(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_STATE "_2", editor.getState());
                settings->setValue(SETTINGS_GROUP "/" LAST_THRESHOLD_EDITOR_PATH, path);
                result = QList<int>()
                << editor.getGMin()
                << editor.getGMax()
                << editor.getLMin()
                << editor.getLMax()
                << editor.getAMin()
                << editor.getAMax()
                << editor.getBMin()
                << editor.getBMax();
            }
        }
    }


    return result;
}

void OpenMVPlugin::openKeypointsEditor()
{
    int boxChoice = OMVUI::choiceBox(QMessageBox::Question, Core::ICore::dialogParent(), Tr::tr("Keypoints Editor"), Tr::tr("What would you like to do?"),
        QStringList() << Tr::tr(" Edit File ") << Tr::tr(" Merge Files "));

    QString drivePath = QDir::cleanPath(QDir::fromNativeSeparators(m_portPath));

    Utils::QtcSettings *settings = Core::ICore::settings();

    if(boxChoice == 0)
    {
        QString path =
            OMVUI::getOpenFileName(Core::ICore::dialogParent(), Tr::tr("Edit Keypoints"),
                settings->value(SETTINGS_GROUP "/" LAST_EDIT_KEYPOINTS_PATH, drivePath.isEmpty() ? QDir::homePath() : drivePath).toString(),
                Tr::tr("Keypoints Files (*.lbp *.orb)"));

        if(!path.isEmpty())
        {
            QScopedPointer<Keypoints> ks(Keypoints::newKeypoints(path));

            if(ks)
            {
                QString name = QFileInfo(path).completeBaseName();
                QStringList list = QDir(QFileInfo(path).path()).entryList(QStringList()
                    << (name + QStringLiteral(".bmp"))
                    << (name + QStringLiteral(".jpg"))
                    << (name + QStringLiteral(".jpeg"))
                    << (name + QStringLiteral(".ppm"))
                    << (name + QStringLiteral(".pgm"))
                    << (name + QStringLiteral(".pbm")),
                    QDir::Files,
                    QDir::Name);

                if(!list.isEmpty())
                {
                    QString pixmapPath = QFileInfo(path).path() + QDir::separator() + list.first();
                    QPixmap pixmap = QPixmap(pixmapPath);

                    KeypointsEditor editor(ks.data(), pixmap, settings->value(SETTINGS_GROUP "/" LAST_EDIT_KEYPOINTS_STATE).toByteArray(), Core::ICore::dialogParent(),
                        Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                        (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint));

                    if(OMVUI::exec(editor) == QDialog::Accepted)
                    {
                        if(QFile::exists(path + QStringLiteral(".bak")))
                        {
                            QFile::remove(path + QStringLiteral(".bak"));
                        }

                        if(QFile::exists(pixmapPath + QStringLiteral(".bak")))
                        {
                            QFile::remove(pixmapPath + QStringLiteral(".bak"));
                        }

                        if(QFile::copy(path, path + QStringLiteral(".bak"))
                        && QFile::copy(pixmapPath, pixmapPath + QStringLiteral(".bak"))
                        && ks->saveKeypoints(path))
                        {
                            settings->setValue(SETTINGS_GROUP "/" LAST_EDIT_KEYPOINTS_STATE, editor.saveGeometry());
                            settings->setValue(SETTINGS_GROUP "/" LAST_EDIT_KEYPOINTS_PATH, path);
                        }
                        else
                        {
                            OMVUI::critical(Core::ICore::dialogParent(),
                                Tr::tr("Save Edited Keypoints"),
                                Tr::tr("Failed to save the edited keypoints for an unknown reason!"));
                        }
                    }
                    else
                    {
                        settings->setValue(SETTINGS_GROUP "/" LAST_EDIT_KEYPOINTS_STATE, editor.saveGeometry());
                        settings->setValue(SETTINGS_GROUP "/" LAST_EDIT_KEYPOINTS_PATH, path);
                    }
                }
                else
                {
                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("Edit Keypoints"),
                        Tr::tr("Failed to find the keypoints image file!"));
                }
            }
            else
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Edit Keypoints"),
                    Tr::tr("Failed to load the keypoints file for an unknown reason!"));
            }
        }
    }
    else if(boxChoice == 1)
    {
        QStringList paths =
            OMVUI::getOpenFileNames(Core::ICore::dialogParent(), Tr::tr("Merge Keypoints"),
                settings->value(SETTINGS_GROUP "/" LAST_MERGE_KEYPOINTS_OPEN_PATH, drivePath.isEmpty() ? QDir::homePath() : drivePath).toString(),
                Tr::tr("Keypoints Files (*.lbp *.orb)"));

        if(!paths.isEmpty())
        {
            QString first = paths.takeFirst();
            QScopedPointer<Keypoints> ks(Keypoints::newKeypoints(first));

            if(ks)
            {
                for(const QString &path : paths)
                {
                    ks->mergeKeypoints(path);
                }

                QString path;

                forever
                {
                    path =
                    OMVUI::getSaveFileName(Core::ICore::dialogParent(), Tr::tr("Save Merged Keypoints"),
                        settings->value(SETTINGS_GROUP "/" LAST_MERGE_KEYPOINTS_SAVE_PATH, drivePath).toString(),
                        Tr::tr("Keypoints Files (*.lbp *.orb)"));

                    if((!path.isEmpty()) && QFileInfo(path).completeSuffix().isEmpty())
                    {
                        OMVUI::warning(Core::ICore::dialogParent(),
                            Tr::tr("Save Merged Keypoints"),
                            Tr::tr("Please add a file extension!"));

                        continue;
                    }

                    break;
                }

                if(!path.isEmpty())
                {
                    if(ks->saveKeypoints(path))
                    {
                        settings->setValue(SETTINGS_GROUP "/" LAST_MERGE_KEYPOINTS_OPEN_PATH, first);
                        settings->setValue(SETTINGS_GROUP "/" LAST_MERGE_KEYPOINTS_SAVE_PATH, path);
                    }
                    else
                    {
                        OMVUI::critical(Core::ICore::dialogParent(),
                            Tr::tr("Save Merged Keypoints"),
                            Tr::tr("Failed to save the merged keypoints for an unknown reason!"));
                    }
                }
            }
            else
            {
                OMVUI::critical(Core::ICore::dialogParent(),
                    Tr::tr("Merge Keypoints"),
                    Tr::tr("Failed to load the first keypoints file for an unknown reason!"));
            }
        }
    }

}

void OpenMVPlugin::openAprilTagGenerator(apriltag_family_t *family)
{
    QDialog *dialog = new QDialog(Core::ICore::dialogParent(),
        Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
        (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint));
    dialog->setWindowTitle(Tr::tr("AprilTag Generator"));
    QVBoxLayout *layout = new QVBoxLayout(dialog);
    layout->addWidget(new QLabel(Tr::tr("What tag images from the %L1 tag family do you want to generate?").arg(QString::fromUtf8(family->name).toUpper())));

    Utils::QtcSettings *settings = Core::ICore::settings();

    QWidget *temp = new QWidget();
    QHBoxLayout *tempLayout = new QHBoxLayout(temp);
    tempLayout->setContentsMargins(0, 0, 0, 0);

    QWidget *minTemp = new QWidget();
    QFormLayout *minTempLayout = new QFormLayout(minTemp);
    minTempLayout->setContentsMargins(0, 0, 0, 0);
    QSpinBox *minRange = new QSpinBox();
    minRange->setMinimum(0);
    minRange->setMaximum(family->ncodes - 1);
    minRange->setValue(settings->value(SETTINGS_GROUP "/" LAST_APRILTAG_RANGE_MIN, 0).toInt());
    minRange->setAccelerated(true);
    minTempLayout->addRow(Tr::tr("Min (%1)").arg(0), minRange); // don't use %L1 here
    tempLayout->addWidget(minTemp);

    QWidget *maxTemp = new QWidget();
    QFormLayout *maxTempLayout = new QFormLayout(maxTemp);
    maxTempLayout->setContentsMargins(0, 0, 0, 0);
    QSpinBox *maxRange = new QSpinBox();
    maxRange->setMinimum(0);
    maxRange->setMaximum(family->ncodes - 1);
    maxRange->setValue(settings->value(SETTINGS_GROUP "/" LAST_APRILTAG_RANGE_MAX, family->ncodes - 1).toInt());
    maxRange->setAccelerated(true);
    maxTempLayout->addRow(Tr::tr("Max (%1)").arg(family->ncodes - 1), maxRange); // don't use %L1 here
    tempLayout->addWidget(maxTemp);

    layout->addWidget(temp);

    QCheckBox *checkBox = new QCheckBox(Tr::tr("Inlcude tag family and ID number in the image"));
    checkBox->setCheckable(true);
    checkBox->setChecked(settings->value(SETTINGS_GROUP "/" LAST_APRILTAG_INCLUDE, true).toBool());
    layout->addWidget(checkBox);

    QDialogButtonBox *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(box, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(box);

    if(OMVUI::exec(dialog) == QDialog::Accepted)
    {
        int min = qMin(minRange->value(), maxRange->value());
        int max = qMax(minRange->value(), maxRange->value());
        int number = max - min + 1;
        bool include = checkBox->isChecked();

        QString path =
            OMVUI::getExistingDirectory(Core::ICore::dialogParent(), Tr::tr("AprilTag Generator - Where do you want to save %n tag image(s) to?", "", number),
                settings->value(SETTINGS_GROUP "/" LAST_APRILTAG_PATH, QDir::homePath()).toString());

        if(!path.isEmpty())
        {
            OMVUI::Progress progress(Tr::tr("Generating images..."), Tr::tr("Cancel"), 0, number - 1, Core::ICore::dialogParent(),
                Qt::MSWindowsFixedSizeDialogHint | Qt::WindowTitleHint | Qt::CustomizeWindowHint |
                (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowType(0)));
            progress.setWindowModality(Qt::ApplicationModal);

            for(int i = 0; i < number; i++)
            {
                progress.setValue(i);

                QImage image(family->d + 4, family->d + 4, QImage::Format_Grayscale8);

                for(uint32_t y = 0; y < (family->d + 4); y++)
                {
                    for(uint32_t x = 0; x < (family->d + 4); x++)
                    {
                        if((x == 0) || (x == (family->d + 3)) || (y == 0) || (y == (family->d + 3)))
                        {
                            image.setPixel(x, y, -1);
                        }
                        else if((x == 1) || (x == (family->d + 2)) || (y == 1) || (y == (family->d + 2)))
                        {
                            image.setPixel(x, y, family->black_border ? 0 : -1);
                        }
                        else
                        {
                            image.setPixel(x, y, ((family->codes[min + i] >> (((family->d + 1 - y) * family->d) + (family->d + 1 - x))) & 1) ? -1 : 0);
                        }
                    }
                }

                QPixmap pixmap(816, include ? 1056 : 816); // 8" x 11" (96 DPI)
                pixmap.fill();

                QPainter painter;

                if(!painter.begin(&pixmap))
                {
                    progress.cancel();

                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("AprilTag Generator"),
                        Tr::tr("Painting - begin failed!"));

                    break;
                }

                QFont font = painter.font();
                font.setPointSize(40);
                painter.setFont(font);

                painter.setBrush(QBrush(Qt::black, Qt::SolidPattern));
                painter.drawRect(0, 0, 816, 816);
                painter.drawImage(68, 68, image.scaled(680, 680, Qt::KeepAspectRatio, Qt::FastTransformation));

                if(include)
                {
                    painter.drawText(0 + 8, 8 + 800 + 8 + 80, 800, 80, Qt::AlignHCenter | Qt::AlignVCenter, QString::fromUtf8(family->name).toUpper() + QString(QStringLiteral(" - %1")).arg(min + i));
                }

                if(!painter.end())
                {
                    progress.cancel();

                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("AprilTag Generator"),
                        Tr::tr("Painting - end failed!"));

                    break;
                }

                if(!pixmap.save(path + QDir::separator() + QString::fromUtf8(family->name).toLower() + QString(QStringLiteral("_%1.png")).arg(min + i)))
                {
                    progress.cancel();

                    OMVUI::critical(Core::ICore::dialogParent(),
                        Tr::tr("AprilTag Generator"),
                        Tr::tr("Failed to save the image file for an unknown reason!"));
                }

                if(progress.wasCanceled())
                {
                    break;
                }
            }

            if(!progress.wasCanceled())
            {
                settings->setValue(SETTINGS_GROUP "/" LAST_APRILTAG_RANGE_MIN, min);
                settings->setValue(SETTINGS_GROUP "/" LAST_APRILTAG_RANGE_MAX, max);
                settings->setValue(SETTINGS_GROUP "/" LAST_APRILTAG_INCLUDE, include);
                settings->setValue(SETTINGS_GROUP "/" LAST_APRILTAG_PATH, path);

                OMVUI::information(Core::ICore::dialogParent(),
                    Tr::tr("AprilTag Generator"),
                    Tr::tr("Generation complete!"));
            }
        }
    }

    delete dialog;
    free(family->name);
    free(family->codes);
    free(family);
}

bool OpenMVPlugin::matchFlatten(const QString &filePath, const QSet<QString> &flattenSet)
{
    bool flatten = true;

    for(const QString &regex : flattenSet.values())
    {
        if(regex.isEmpty() || (!QRegularExpression(regex).match(filePath).hasMatch()))
        {
            flatten = false;
            break;
        }
    }

    return flatten;
}

bool OpenMVPlugin::matchExample(const QString &filePath, QString *flattenRegex)
{
    QString cleanFilePath = QDir::cleanPath(QDir::fromNativeSeparators(filePath));

    // Don't include the filter list file...
    if (cleanFilePath.endsWith(QStringLiteral("index.csv"))) return false;

    // ...nor the examples manifest.
    if (cleanFilePath.endsWith(QStringLiteral("index.json"))) return false;

    // No Filtering if there are no filters...
    if ((!m_enableFilteringExamplesAction->isChecked()) || m_exampleFilters.isEmpty()) return true;

    bool match = false;

    // A third-party board may set "boardFirmwareFolderAlias" to a firmware-
    // compatible OpenMV board's folder (e.g. "OPENMV4") so it inherits that
    // board's stock examples; when set it replaces m_boardTypeFolder for matching.
    const QString exampleBoardType = m_boardFirmwareFolderAlias.isEmpty() ? m_boardTypeFolder : m_boardFirmwareFolderAlias;

    for(const exampleFilter_t &filter : m_exampleFilters)
    {
        // The path regexes are unanchored ("examples/00-HelloWorld/...") and
        // the base rows are listed first, so without this a base row would
        // capture a vendor's same-named example and its own rows (which may
        // restrict it to the vendor's boards) would never be consulted.
        if(!cleanFilePath.startsWith(filter.root, Utils::HostOsInfo::fileNameCaseSensitivity()))
        {
            continue;
        }

        if(filter.path.match(cleanFilePath).hasMatch() && filter.boardType.match(exampleBoardType).hasMatch() && filter.sensorType.match(m_sensorType).hasMatch())
        {
            *flattenRegex = filter.flatten;
            match = true;
            break;
        }
    }

    return match;
}

QString OpenMVPlugin::tempFileForPythonEditor(const QByteArray &data, const QString &titlePattern)
{
    if (m_tempDir.isValid())
    {
        QFile tempFile(m_tempDir.path() + QDir::separator() + titlePattern);

        if (tempFile.open(QIODevice::WriteOnly))
        {
            bool ok = tempFile.write(data) == data.size();
            tempFile.close();
            return ok ? tempFile.fileName() : QString();
        }
    }

    return QString();
}

void OpenMVPlugin::postDrain()
{
    if (m_deferredDrainPosted) {
        return;
    }

    m_deferredDrainPosted = true;

    QMetaObject::invokeMethod(this, [this]() {
        m_deferredDrainPosted = false;
        drainDeferred();
    }, Qt::QueuedConnection);
}

void OpenMVPlugin::deferNormal(DeferredFn fn)
{
    m_deferredNormal.enqueue(std::move(fn));
    postDrain();
}

void OpenMVPlugin::deferHigh(DeferredFn fn)
{
    m_deferredHigh.enqueue(std::move(fn));
    postDrain();
}

void OpenMVPlugin::deferLatest(const QString &key, DeferredFn fn)
{
    // Keep key order stable the first time we see it.
    if (!m_deferredLatest.contains(key)) {
        m_latestOrder.append(key);
    }

    m_deferredLatest.insert(key, std::move(fn));
    postDrain();
}

void OpenMVPlugin::clearDeferred()
{
    m_deferredHigh.clear();
    m_deferredNormal.clear();
    m_deferredLatest.clear();
    m_latestOrder.clear();

    m_deferredDrainPosted = false;
}

void OpenMVPlugin::drainDeferred()
{
    // Hold queued continuations while an external tool's LoaderDialog is up:
    // it pumps a nested all-events loop, so a queued-connection drain here
    // would re-enter a device op behind the tool. workingDone re-kicks the
    // drain once the enclosing operation (and its dialog) finishes.
    if (!m_connected || m_working || loaderDialogActive()) {
        return;
    }

    // High priority first, then normal. Each fn may set m_working=true.
    while (m_connected && !m_working) {
        if (!m_deferredHigh.isEmpty()) {
            auto fn = std::move(m_deferredHigh.head());
            m_deferredHigh.dequeue();
            fn();
            continue;
        }

        if (!m_deferredNormal.isEmpty()) {
            auto fn = std::move(m_deferredNormal.head());
            m_deferredNormal.dequeue();
            fn();
            continue;
        }

        break;
    }

    // Apply latest-wins states when idle (often best after queued ops),
    // but only if we’re still idle.
    if (!m_connected || m_working || m_deferredLatest.isEmpty()) {
        return;
    }

    // Drain latest-wins in stable key order, removing drained/stale keys in-place.
    for (int i = 0; i < m_latestOrder.size(); /* increment inside */) {
        if (!m_connected || m_working) {
            // If we became busy, stop; remaining latest calls stay deferred.
            break;
        }

        const QString &key = m_latestOrder.at(i);
        auto it = m_deferredLatest.find(key);

        if (it == m_deferredLatest.end()) {
            // No longer pending; drop the key to prevent growth.
            m_latestOrder.removeAt(i);
            continue;
        }

        // Extract and erase only once we know we can run now.
        DeferredFn fn = std::move(*it);
        m_deferredLatest.erase(it);

        // This key has been drained; remove it from the stable-order list.
        m_latestOrder.removeAt(i);

        fn(); // may set m_working=true
    }
}

} // namespace Internal
} // namespace OpenMV
