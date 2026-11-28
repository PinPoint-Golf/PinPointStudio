/*
 * Copyright (c) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#pragma once

// THE STAND-IN LAUNCH MONITOR (#396 step 92): a connector that reads nothing and listens to nothing. It hands on the
// readings a test gives it (deliver), as a real connector hands on what it read, so the capture test rig can drive a
// reading before, after or instead of a shot's document.
//
// ⚠ BUILT INTO THE CAPTURE TEST RIG ONLY. Its source is compiled into capture_rig_test and nowhere else
// (cmake/PinPointCaptureRig.cmake), and makeLaunchMonitor creates one, in place of the inert connector, only in that
// build (PP_STANDIN_LAUNCH_MONITOR, from the rig's own generated header). The app, a Release build and an installer
// never hold one. Its kind is None, so the controller treats it as no connector configured: nothing is started, no
// standalone shot is made from it, and the rebuild rule (a change of kind) never replaces it.

#include "launch_monitor_base.h"

namespace pinpoint::lm {

class StandInLaunchMonitor : public LaunchMonitorBase
{
    Q_OBJECT
public:
    explicit StandInLaunchMonitor(QObject *parent = nullptr);
    ~StandInLaunchMonitor() override;

    Kind kind() const override { return Kind::None; }
    void start() override { setState(State::Ready); }
    void stop()  override {}

    // The one the rig's controller holds now (the last made), or null.
    static StandInLaunchMonitor *current();
    // A reading, handed on now (readingAvailable), as a connector does when its source changes.
    void deliver(const LaunchMonitorReading &reading) { emit readingAvailable(reading); }
};

} // namespace pinpoint::lm
