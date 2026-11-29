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

// pps_truth (tools/swingdoc/pps_truth.cpp; the shot-ownership plan's phase 3, audit N6), run as the lab scripts run it, on
// a temporary library:
//   P1 the truth is written through the Shot: truth.json holds what was handed in
//   P2 --view dtl writes truth_dtl.json, and truth.json is left alone
//   P3 a hand truth (another source, or none) is not replaced under --only-replace-source instrumented: exit 3, untouched
//   P4 an instrumented truth is replaced under it
//   P5 while another writer holds the session's lock, the write is refused (exit 1) and the truth is untouched; the old
//      in-place write (open(path, "w")) would have written through it
//   P6 a folder that is not a shot is refused (exit 2)
//   P7 THE CHECK AND THE WRITE ARE ONE (atomic): a second writer that lands a hand truth while an --only-replace-source
//      write stands between its check and its write (PINPOINT_TEST_TRUTH_HOLD holds it there) is either refused, or its
//      hand truth is kept; it is never written and then silently replaced.
//
//   cmake --build build/tests --target pps_truth_test -j 6
//   ctest --test-dir build/tests -R '^pps_truth_test$' --output-on-failure

#include "../../../src/Core/folder_lock.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>

static int g_fail = 0;
static void check(bool c, const char *label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", label);
    if (!c) ++g_fail;
}

namespace {

void put(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(bytes);
}

QByteArray get(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

bool waitFor(const QString &path, int ms)
{
    for (int t = 0; t < ms && !QFileInfo::exists(path); t += 50) {
        QCoreApplication::processEvents();
        QThread::msleep(50);
    }
    return QFileInfo::exists(path);
}

int truth(const QStringList &args, const QByteArray &in, QString *err = nullptr)
{
    QProcess p;
    p.start(QStringLiteral(PP_TRUTH_BIN), args);
    p.waitForStarted();
    p.write(in);
    p.closeWriteChannel();
    p.waitForFinished(60000);
    if (err) *err = QString::fromUtf8(p.readAllStandardError());
    return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
}

QString sourceOf(const QString &path)
{
    return QJsonDocument::fromJson(get(path)).object().value(QStringLiteral("meta")).toObject().value(QStringLiteral("source")).toString();
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    const QString session = tmp.path() + QStringLiteral("/lib/Golfer/2026-01-01_Golfer_Wrist_01");
    const QString swing   = session + QStringLiteral("/swing_0001");
    const QString fo      = swing + QStringLiteral("/truth.json");
    const QString dtl     = swing + QStringLiteral("/truth_dtl.json");
    put(swing + QStringLiteral("/swing.json"), R"({"schema":"pinpoint.swing/2","streams":[],"clock":{"t0_us":0}})");
    const QByteArray instrumented = R"({"meta":{"source":"instrumented","tool":"stripe_annotate"},"shaft":[{"t_us":1}]})";
    const QByteArray instrumented2 = R"({"meta":{"source":"instrumented","tool":"club_track_v3"},"shaft":[{"t_us":2}]})";

    std::printf("pps_truth\n");
    QString err;
    check(truth({ swing }, instrumented, &err) == 0 && sourceOf(fo) == QLatin1String("instrumented")
              && QJsonDocument::fromJson(get(fo)).object().value(QStringLiteral("shaft")).toArray().size() == 1,
          "P1 the truth is written through the Shot: truth.json holds what was handed in");
    check(truth({ swing, QStringLiteral("--view"), QStringLiteral("dtl") }, instrumented2) == 0
              && QJsonDocument::fromJson(get(dtl)).object().value(QStringLiteral("meta")).toObject().value(QStringLiteral("tool")).toString()
                     == QLatin1String("club_track_v3")
              && sourceOf(fo) == QLatin1String("instrumented")
              && QJsonDocument::fromJson(get(fo)).object().value(QStringLiteral("meta")).toObject().value(QStringLiteral("tool")).toString()
                     == QLatin1String("stripe_annotate"),
          "P2 --view dtl writes truth_dtl.json, and truth.json is left alone");

    const QByteArray hand = R"({"events":{"p7_s":1.25},"shaft":[{"t_us":9,"grip":[1,2]}]})";   // label.py's: no meta.source
    put(fo, hand);
    check(truth({ swing, QStringLiteral("--only-replace-source"), QStringLiteral("instrumented") }, instrumented, &err) == 3
              && get(fo) == hand && err.contains(QLatin1String("refusing")),
          "P3 a hand truth is not replaced under --only-replace-source instrumented: exit 3, untouched, and it says why");
    put(fo, instrumented2);
    check(truth({ swing, QStringLiteral("--only-replace-source"), QStringLiteral("instrumented") }, instrumented) == 0
              && QJsonDocument::fromJson(get(fo)).object().value(QStringLiteral("meta")).toObject().value(QStringLiteral("tool")).toString()
                     == QLatin1String("stripe_annotate"),
          "P4 an instrumented truth is replaced under it");

    {
        put(fo, hand);
        pinpoint::FolderLock lock(session);
        const bool held = lock.lock() == pinpoint::FolderLock::Result::Acquired;
        check(held && truth({ swing }, instrumented, &err) == 1 && get(fo) == hand,
              "P5 while another writer holds the session's lock the write is refused (exit 1) and the truth is untouched");
    }
    check(truth({ session }, instrumented, &err) == 2 && err.contains(QLatin1String("not a swing folder")),
          "P6 a folder that is not a shot is refused (exit 2)");

    {
        // Writer A: --only-replace-source instrumented over an instrumented truth, held between its check and its write.
        put(fo, instrumented2);
        const QString hold = tmp.path() + QStringLiteral("/hold");
        QProcess a;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("PINPOINT_TEST_TRUTH_HOLD"), hold);
        a.setProcessEnvironment(env);
        a.start(QStringLiteral(PP_TRUTH_BIN), { swing, QStringLiteral("--only-replace-source"), QStringLiteral("instrumented") });
        a.waitForStarted();
        a.write(instrumented);
        a.waitForBytesWritten(10000);   // QProcess hands stdin over only while it is pumped
        a.closeWriteChannel();
        a.waitForBytesWritten(1000);
        const bool held = waitFor(hold + QStringLiteral(".held"), 30000);
        // Writer B: a hand truth (no source), while A stands between its check and its write.
        const QByteArray handB = R"({"events":{"p7_s":2.5},"shaft":[{"t_us":7}]})";
        const int rcB = truth({ swing }, handB, &err);
        put(hold, "go");
        a.waitForFinished(60000);
        const bool handKept = get(fo) == handB;
        check(held && (rcB != 0 || handKept),
              "P7 a hand truth landed between the check and the write is refused or kept, never silently replaced");
        if (held && rcB == 0 && !handKept)
            std::printf("      (B wrote its hand truth, exit 0; A then replaced it: the hand truth is lost)\n");
    }

    std::printf("\n%s (%d failure%s)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
