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

#include "launch_monitor_standin.h"

namespace pinpoint::lm {

namespace {
StandInLaunchMonitor *g_current = nullptr;   // GUI thread only, as every connector
}

StandInLaunchMonitor::StandInLaunchMonitor(QObject *parent) : LaunchMonitorBase(parent)
{
    g_current = this;
}

StandInLaunchMonitor::~StandInLaunchMonitor()
{
    if (g_current == this)
        g_current = nullptr;
}

StandInLaunchMonitor *StandInLaunchMonitor::current()
{
    return g_current;
}

} // namespace pinpoint::lm
