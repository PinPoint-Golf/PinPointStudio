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

#include "library_converter.h"

#include "../app/app_settings.h"
#include "../../Core/pp_debug.h"
#include "../../DomainModel/library_conversion.h"   // the library's conversion door (phase 5, Q1)

#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>

LibraryConverter::LibraryConverter(AppSettings *settings, QObject *parent)
    : QObject(parent), m_settings(settings)
{
}

LibraryConverter::~LibraryConverter()
{
    if (m_abort) m_abort->store(true);
    // Bounded by one swing: the worker checks the flag between swings.
    m_watcher.disconnect();
    if (m_watcher.isRunning())
        m_watcher.waitForFinished();
}

void LibraryConverter::count()
{
    if (m_running || !m_settings || !m_conversion) return;
    const QString root = m_settings->athleteLibraryPath();
    if (root.isEmpty()) return;

    m_watcher.disconnect();
    connect(&m_watcher, &QFutureWatcher<int>::finished, this, [this] {
        m_pending = m_watcher.result();
        emit changed();
    });
    const pinpoint::LibraryConversion *conversion = m_conversion;
    m_watcher.setFuture(QtConcurrent::run([conversion, root]() -> int { return conversion->pendingSwings(root); }));
}

void LibraryConverter::progress(int done, int failed, const QString &lastError)
{
    m_done   = done;
    m_failed = failed;
    m_status = lastError.isEmpty()
                   ? tr("Converting… %1 of %2").arg(done).arg(m_total)
                   : tr("Converting… %1 of %2 — %3 left as JSON").arg(done).arg(m_total).arg(failed);
    emit changed();
}

void LibraryConverter::convert()
{
    if (m_running || !m_settings || !m_conversion) return;
    const QString root = m_settings->athleteLibraryPath();
    if (root.isEmpty()) return;

    m_running = true;
    m_done = m_failed = m_total = 0;
    m_status = tr("Finding swings…");
    emit changed();

    auto abort = std::make_shared<std::atomic_bool>(false);
    m_abort = abort;
    QPointer<LibraryConverter> self(this);

    m_watcher.disconnect();
    connect(&m_watcher, &QFutureWatcher<int>::finished, this, [this] {
        const int converted = m_watcher.result();
        m_running = false;
        m_pending = m_failed;   // what is still JSON: exactly the swings that failed (or were not reached)
        if (m_abort && m_abort->load())
            m_pending = -1;     // stopped part-way — the next count says how many remain
        m_status = m_failed == 0
                       ? tr("%1 swings converted to the new format.").arg(converted)
                       : tr("%1 converted; %2 could not be and were left as they were — see the log.")
                             .arg(converted).arg(m_failed);
        ppInfo() << "[LibraryConverter]" << converted << "converted," << m_failed << "failed";
        emit changed();
        if (m_pending < 0) count();
    });

    const pinpoint::LibraryConversion *conversion = m_conversion;
    m_watcher.setFuture(QtConcurrent::run([conversion, root, abort, self]() -> int {
        // The progress posted to this object on its own thread, as each swing is done.
        pinpoint::LibraryConversion::Progress progress;
        progress.started = [self](int n) {
            QMetaObject::invokeMethod(self, [self, n] {
                if (self) { self->m_total = n; self->progress(0, 0, {}); }
            }, Qt::QueuedConnection);
        };
        progress.step = [self](int done, int failed, const QString &err) {
            QMetaObject::invokeMethod(self, [self, done, failed, err] {
                if (self) self->progress(done, failed, err);
            }, Qt::QueuedConnection);
        };
        return conversion->convertAll(root, *abort, progress).converted;
    }));
}

void LibraryConverter::cancel()
{
    if (m_abort) m_abort->store(true);
}
