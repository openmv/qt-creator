add_qtc_plugin(OpenMV
  DEPENDS Qt::PrintSupport Qt::SerialPort Qt::Svg
  PLUGIN_DEPENDS Core TextEditor Python Copilot AcpClient LanguageClient
  SOURCES
    openmvplugin.cpp openmvplugin.h openmvtr.h
    openmvaimode.cpp openmvaimode.h
    openmvicons.cpp openmvicons.h
    openmvpluginconnect.cpp openmvpluginconnect.h
    views/openmvboardinfoview.cpp views/openmvboardinfoview.h
    views/openmvchannelrecorder.cpp views/openmvchannelrecorder.h
    views/openmvchannelsview.cpp views/openmvchannelsview.h
    views/openmvmemoryview.cpp views/openmvmemoryview.h
    views/openmvstatisticsview.cpp views/openmvstatisticsview.h
    views/openmvviewstyle.cpp views/openmvviewstyle.h
    openmvmodelzoo.cpp openmvmodelzoo.h
    openmvromfs.cpp openmvromfs.h
    openmvthirdparty.cpp openmvthirdparty.h
    openmvthirdpartysettings.cpp openmvthirdpartysettings.h
    bootloaders/openmvpluginbootloader.cpp
    bootloaders/openmvplugindfubootloader.cpp
    bootloaders/openmvpluginimxbootloader.cpp
    bootloaders/openmvpluginalifbootloader.cpp
    bootloaders/openmvpluginarduinodfubootloader.cpp
    bootloaders/openmvpluginbossacbootloader.cpp
    bootloaders/openmvpluginpicotoolbootloader.cpp
    openmvpluginprotocol.cpp
    openmvpluginparse.cpp
    openmvplugindoc.cpp
    openmveject.cpp openmveject.h
    openmvsharedaccess.cpp openmvsharedaccess.h
    openmvpluginserialport.cpp openmvpluginserialport.h
    openmvpluginio.cpp openmvpluginio.h
    views/openmvpluginfb.cpp views/openmvpluginfb.h
    openmvprofile.cpp openmvprofile.h
    openmvterminal.cpp openmvterminal.h
    openmvdataseteditor.cpp openmvdataseteditor.h
    elfio/elfio/elfio.hpp
    views/openmvpluginhistogram.cpp views/openmvpluginhistogram.h
    views/rgb2rgb_tab.c
    views/lab_tab.c
    views/palette_tab.c
    views/yuv_tab.c
    tools/driveserialnumber.cpp tools/driveserialnumber.h
    tools/myqserialportinfo.cpp tools/myqserialportinfo.h
    tools/loaderdialog.cpp tools/loaderdialog.h
    tools/mergedfilesystemmodel.cpp tools/mergedfilesystemmodel.h
    tools/alif.cpp tools/alif.h
    tools/bossac.cpp tools/bossac.h
    tools/dfu-util.cpp tools/dfu-util.h
    tools/edgeimpulse.cpp tools/edgeimpulse.h
    tools/hardwaremonitor.cpp tools/hardwaremonitor.h
    tools/imx.cpp tools/imx.h
    tools/keypointseditor.cpp tools/keypointseditor.h
    tools/mpy-cross.cpp tools/mpy-cross.h
    tools/picotool.cpp tools/picotool.h
    tools/romfs.cpp tools/romfs.h
    tools/settingseditor.cpp tools/settingseditor.h
    tools/wifidebug.cpp tools/wifidebug.h
    tools/wifiscan.cpp tools/wifiscan.h
    tools/stcubeprogrammer.cpp tools/stcubeprogrammer.h
    tools/stedgeai.cpp tools/stedgeai.h
    tools/tag16h5.c tools/tag16h5.h
    tools/tag25h7.c tools/tag25h7.h
    tools/tag25h9.c tools/tag25h9.h
    tools/tag36h10.c tools/tag36h10.h
    tools/tag36h11.c tools/tag36h11.h
    tools/tag36artoolkit.c tools/tag36artoolkit.h
    tools/thresholdeditor.cpp  tools/thresholdeditor.h
    tools/usbproblems.cpp tools/usbproblems.h
    tools/videotools.cpp tools/videotools.h
    tools/vela.cpp tools/vela.h
    qcustomplot/qcustomplot.cpp qcustomplot/qcustomplot.h
    qzip/qzip.cpp qzip/qzipreader.h qzip/qzipwriter.h
    openmv.qrc
    views/openmvpluginhistogram.ui
)

target_sources(OpenMV
  PRIVATE
    protocol/omv_buffer.cpp
    protocol/omv_buffer.h
    protocol/omv_camera.cpp
    protocol/omv_camera.h
    protocol/omv_constants.cpp
    protocol/omv_constants.h
    protocol/omv_crc.cpp
    protocol/omv_crc.h
    protocol/omv_exceptions.h
    protocol/omv_image.cpp
    protocol/omv_image.h
    protocol/omv_port.cpp
    protocol/omv_port.h
    protocol/omv_transport.cpp
    protocol/omv_transport.h
    protocol/omv_debug.cpp
    protocol/omv_debug.h
)

target_link_libraries(OpenMV PRIVATE Qt${QT_VERSION_MAJOR}::GuiPrivate)

if (WIN32)
    target_link_libraries(OpenMV PRIVATE setupapi cfgmgr32 user32 advapi32)
    # The precompiled header undefines CALLBACK and DELETE after including windows.h,
    # which breaks the COM headers aclapi.h pulls in.
    set_source_files_properties(openmvsharedaccess.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

# Qt 6.12 no longer provides a zlib target to link against. Qt 6.5 exported
# Qt::ZlibPrivate on Windows (other platforms already built the bundled copy
# below), but 6.12 ships no zlib target on any platform, so build the bundled
# zlib from source everywhere.
extend_qtc_plugin(OpenMV
  SOURCES
    zlib/zconf.h
    zlib/zlib.h
    zlib/crc32.h
    zlib/deflate.h
    zlib/gzguts.h
    zlib/inffast.h
    zlib/inffixed.h
    zlib/inflate.h
    zlib/inftrees.h
    zlib/trees.h
    zlib/zutil.h
    zlib/adler32.c
    zlib/compress.c
    zlib/crc32.c
    zlib/deflate.c
    zlib/gzclose.c
    zlib/gzlib.c
    zlib/gzread.c
    zlib/gzwrite.c
    zlib/inflate.c
    zlib/infback.c
    zlib/inftrees.c
    zlib/inffast.c
    zlib/trees.c
    zlib/uncompr.c
    zlib/zutil.c
)

# MCP tool surface. OmvUi is the drop-in replacement for the QMessageBox /
# QInputDialog / QFileDialog / QProgressDialog call sites: identical signatures,
# interactive behaviour unchanged, but inside an MCP tool call (McpUi::Scope) it
# returns structured results to the agent instead of blocking on a modal.
# McpServerLib always builds (src/libs/mcp), so no CONDITION is needed; the
# tools sit unused if the mcpserver plugin is not loaded.
extend_qtc_plugin(OpenMV
  SOURCES
    mcp/omvmcpcontext.cpp mcp/omvmcpcontext.h
    mcp/omvui.cpp mcp/omvui.h
    mcp/openmvpluginmcp.cpp
  DEPENDS McpServerLib
)

if (APPLE)
    target_link_libraries(OpenMV PRIVATE
        "-framework IOKit"
        "-framework CoreFoundation"
        "-framework DiskArbitration"
        "-framework Security"
    )
endif()

