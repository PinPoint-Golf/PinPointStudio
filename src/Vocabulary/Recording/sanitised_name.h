/*
 * Copyright (C) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#pragma once

// THE FILESYSTEM-SAFE NAME TOKEN (the shot-ownership plan's phase 2b): trim, whitespace and path-hostile characters
// become '-', separators collapsed, truncated to 64, "unknown" when nothing survives, and a Windows-reserved stem
// ("CON", "COM1" …) given a trailing '_'. Idempotent. A pure string function, no file and no path on disk: capture names
// a camera's files with it, and SwingPaths::sanitise (Stores/swing_paths.h) is it, for the library's folder names.

#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace pinpoint {

inline QString sanitisedName(const QString &raw)
{
    QString s = raw.trimmed();
    // Whitespace and path-hostile characters become '-'.
    static const QRegularExpression hostile(QStringLiteral("[^A-Za-z0-9._-]+"));
    s.replace(hostile, QStringLiteral("-"));
    // Collapse runs of separators and strip them from the ends.
    static const QRegularExpression runs(QStringLiteral("-{2,}"));
    s.replace(runs, QStringLiteral("-"));
    while (s.startsWith(QLatin1Char('-')) || s.startsWith(QLatin1Char('.')))
        s.removeFirst();
    // ⚠ TRUNCATE FIRST, THEN STRIP THE TAIL — in that order, and it used to be
    // the other way round.  Cutting a long name at 64 can land the cut on a
    // separator, and Windows silently drops a trailing '.' from a directory
    // name: the folder the app then computes and the folder that exists are
    // different strings, and every later lookup misses one it created itself.
    s.truncate(64);
    while (s.endsWith(QLatin1Char('-')) || s.endsWith(QLatin1Char('.')))
        s.removeLast();
    if (s.isEmpty())
        return QStringLiteral("unknown");

    // ⚠ AND A NAME CAN BE LEGAL EVERYWHERE AND IMPOSSIBLE ON WINDOWS.  "Con" is
    // an ordinary surname and a reserved device; so are Prn, Aux, Nul, Com1-9
    // and Lpt1-9, with or without an extension ("CON.txt" is reserved too), so
    // the test is on the stem.  mkpath fails for such a folder on that platform
    // and nowhere else, which is the worst shape a bug can have.  A trailing
    // '_' is enough to clear it, is inside the allowed character class, and
    // survives a second pass through here unchanged (sanitise is idempotent).
    static const QStringList reserved = {
        QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"),
        QStringLiteral("NUL"),
        QStringLiteral("COM1"), QStringLiteral("COM2"), QStringLiteral("COM3"),
        QStringLiteral("COM4"), QStringLiteral("COM5"), QStringLiteral("COM6"),
        QStringLiteral("COM7"), QStringLiteral("COM8"), QStringLiteral("COM9"),
        QStringLiteral("LPT1"), QStringLiteral("LPT2"), QStringLiteral("LPT3"),
        QStringLiteral("LPT4"), QStringLiteral("LPT5"), QStringLiteral("LPT6"),
        QStringLiteral("LPT7"), QStringLiteral("LPT8"), QStringLiteral("LPT9"),
    };
    const QString stem = s.left(s.indexOf(QLatin1Char('.')) < 0 ? s.size()
                                                                : s.indexOf(QLatin1Char('.')));
    for (const QString& r : reserved) {
        if (stem.compare(r, Qt::CaseInsensitive) == 0) {
            s.append(QLatin1Char('_'));
            break;
        }
    }
    return s;
}

} // namespace pinpoint
