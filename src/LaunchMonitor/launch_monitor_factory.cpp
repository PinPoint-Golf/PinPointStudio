/*
 * Copyright (c) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "launch_monitor_factory.h"
#include "../Vocabulary/LaunchMonitor/lm_device.h"

#include "gcquad_monitor.h"
#include "gspro_monitor.h"
#include "premier_monitor.h"
// The stand-in connector exists only in the capture test rig's build: its generated header says so, and nothing else has it.
#if __has_include("pp_capture_rig.h")
#  include "pp_capture_rig.h"
#endif
#ifndef PP_STANDIN_LAUNCH_MONITOR
#  define PP_STANDIN_LAUNCH_MONITOR 0
#endif
#if PP_STANDIN_LAUNCH_MONITOR
#  include "launch_monitor_standin.h"
#endif

#include <QCoreApplication>

namespace pinpoint::lm {

LaunchMonitorBase *makeLaunchMonitor(Kind kind, QObject *parent)
{
    switch (kind) {
    case Kind::GcQuad:
        return new GcQuadMonitor(parent);
    case Kind::GsPro:
        return new GsProMonitor(parent);
    case Kind::Premier:
        return new ForesightPremierMonitor(parent);
    case Kind::None:
        break;
    }
#if PP_STANDIN_LAUNCH_MONITOR
    return new StandInLaunchMonitor(parent);   // the capture test rig's: it hands on what the rig gives it
#else
    return new InertLaunchMonitor(parent);
#endif
}

QList<Kind> availableKinds()
{
    return { Kind::None, Kind::GcQuad, Kind::Premier, Kind::GsPro };
}

QString kindLabel(Kind kind)
{
    switch (kind) {
    case Kind::None:
        return QCoreApplication::translate("LaunchMonitor", "None");
    case Kind::GcQuad:
        // Named for the PROGRAM holding the device: one GC Quad, two connectors, and only one
        // program can hold the Quad at a time — so the user picks the one they are running.
        return QCoreApplication::translate("LaunchMonitor", "GC Quad — FSX2020");
    case Kind::Premier:
        return QCoreApplication::translate("LaunchMonitor", "GC Quad — Foresight Premier");
    case Kind::GsPro:
        // Named for the PROTOCOL, not for a device: one connector receives from
        // everything that has an Open Connect bridge, so naming any single device
        // would send everyone else looking for their own. The three in brackets are
        // the best-evidenced bridges rather than an exhaustive list — and
        // deliberately not Uneekor or Bushnell, which ship no such client at all.
        return QCoreApplication::translate("LaunchMonitor", "GSPro Connect (R10, MLM2PRO, SkyTrak+, …)");
    }
    return QCoreApplication::translate("LaunchMonitor", "None");
}

QString kindShortLabel(Kind kind)
{
    // The DEVICE, not the program: panels name what measured the shot, and lm_device.h is the one
    // place a connector is mapped onto the device it reads ("premier" → GC Quad; "gspro", whose
    // clients name themselves, → "Launch monitor (GSPro)" until one does).
    return kind == Kind::None ? QString() : deviceName(kindKey(kind));
}

} // namespace pinpoint::lm
