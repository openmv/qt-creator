// Copyright (C) 2026 OpenMV, LLC.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#pragma once

#include <QIcon>
#include <QList>

// Flat, outlined icons for the connect / disconnect / run / stop buttons, drawn in the theme's
// colors so they match the mode bar icons at any size and scale.
namespace OpenMV::Internal::Icons {

// Connect, with badges for the transports a camera is available on.
QIcon connect(bool usb, bool network);
QIcon disconnect();
QIcon run();
QIcon stop();

// One heartbeat of the running stop button: frames to show in turn, kFramePeriodMs apart.
QList<QIcon> stopHeartbeat();
constexpr int kFramePeriodMs = 40;

} // namespace OpenMV::Internal::Icons
