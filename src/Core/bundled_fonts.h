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

// bundledFontFaces — THE APP'S BUNDLED FONT FACES (EXT-13: a bundled resource, not domain), listed from the resource
// folder, Platform's (the shot-ownership plan's phase 5: the composition root registers them and lists no folder
// itself). Every *.ttf under `dir`, by name, variable files first and statics after — the order the hand-written list
// always had, so a family carrying both resolves a weight exactly as it did before the list was enumerated. Full paths.

#include <QDir>
#include <QString>
#include <QStringList>

#include <algorithm>

namespace pinpoint {

inline QStringList bundledFontFaces(const QString &dir = QStringLiteral(":/fonts"))
{
    const QDir  fontDir(dir);
    QStringList faces = fontDir.entryList({ QStringLiteral("*.ttf") }, QDir::Files, QDir::Name);
    std::stable_partition(faces.begin(), faces.end(), [](const QString &f) { return f.contains(QLatin1String("Variable")); });
    for (QString &f : faces)
        f = fontDir.filePath(f);
    return faces;
}

} // namespace pinpoint
