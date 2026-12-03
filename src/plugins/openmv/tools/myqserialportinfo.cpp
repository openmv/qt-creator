/* Copyright (C) 2023-2026 OpenMV, LLC.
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

#include <QtCore>

#include <utils/qtcprocess.h>

#include "omv_serial_port_info.h"

namespace OpenMV {
namespace Internal {

extern QMutex dfu_util_working;

// MyQSerialPortInfo itself now lives in the openmv-qt library (src/session). What stays here are
// the two parts of its Linux constructor that belong to the IDE: the dfu-util mutex it must not
// work under, and running lsusb through Qt Creator's process runner. They're installed from a
// static initializer, so they are in place before any MyQSerialPortInfo is constructed.
static QString runLsusb(quint16 vendorIdentifier, quint16 productIdentifier)
{
        Utils::Process process;
        std::chrono::seconds timeout(10);
        process.setTextChannelMode(Utils::Channel::Output, Utils::TextChannelMode::MultiLine);
        process.setTextChannelMode(Utils::Channel::Error, Utils::TextChannelMode::MultiLine);
        process.setCommand(Utils::CommandLine(Utils::FilePath::fromString(QStringLiteral("lsusb")), QStringList()
                                              << QStringLiteral("-v")
                                              << QStringLiteral("-d")
                                              << QString(QStringLiteral("%1:%2")).arg(vendorIdentifier, 4, 16, QLatin1Char('0')).arg(productIdentifier, 4, 16, QLatin1Char('0'))));
        process.runBlocking(timeout, Utils::EventLoopMode::On);

        if(process.result() == Utils::ProcessResult::FinishedWithSuccess)
        {
            QString bytes = process.stdOut();
            return bytes.isNull() ? QString(QLatin1String("")) : bytes; // null means "failed"
        }

        return QString();
}

static const struct MyQSerialPortInfoHooks
{
    MyQSerialPortInfoHooks() { MyQSerialPortInfo::setLinuxHooks(&dfu_util_working, runLsusb); }
} myQSerialPortInfoHooks;

} // namespace Internal
} // namespace OpenMV
