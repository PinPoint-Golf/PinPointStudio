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

// pps_truth — A SHOT'S MARKUP TRUTH, WRITTEN THROUGH ITS SHOT (the shot-ownership plan's phase 3; FILE-SHOT-12, audit N6).
// The lab scripts (shaftlab, swinglab's label.py) used to write truth.json in place with open(path, "w"): no lock, and
// emptied before it was rewritten, so a script that failed half way lost a hand-marked truth that cannot be made again.
// They now hand it here, through pp_swingdoc.set_truth, and this writes it with Shot::setMarkupTruth: whole, atomically,
// under the session's lock, refused while another writer holds it.
//
//   pps_truth <swing folder> [--view faceon|dtl] [--only-replace-source <s>[,<s>…]] [--allow-in-progress] < truth.json
//
// The truth is read from stdin (a JSON object). --view dtl writes truth_dtl.json; faceon (the default) truth.json.
// --only-replace-source: a truth already there is replaced only when its meta.source is one of these ("instrumented" for
// the trackers; "instrumented,synthetic" for a merge); any other — a hand label, or one with no source — is refused and
// left as it is. The rule is checked inside the write, under the session's lock (Shot::setMarkupTruth's
// TruthReplaceRule), so a writer that lands between a check and the write cannot be replaced. A session in progress is refused (D11) unless --allow-in-progress.
//
// Exit: 0 written; 1 the write failed or was refused by the store (its lock, a newer build); 2 usage or not a shot;
// 3 refused: the truth there is not one --only-replace-source allows.

#include "../entry/tool_entry.h"
#include "../../src/Core/tests/isolated_stores.h"

#include "../../src/DomainModel/shot.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>

using namespace pinpoint;

int main(int argc, char **argv)
{
    pinpoint::test::IsolatedStores isolated;   // this tool reads no settings, so it runs isolated (owner, 29 Nov)
    QCoreApplication app(argc, argv);
    QString     swing, view = QStringLiteral("faceon");
    QStringList replaceable;
    bool        onlyReplace = false, allowInProgress = false;
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        auto next = [&]() { return i + 1 < argc ? QString::fromLocal8Bit(argv[++i]) : QString(); };
        if (a == QLatin1String("--view")) view = next();
        else if (a == QLatin1String("--only-replace-source")) { onlyReplace = true; replaceable = next().split(QLatin1Char(','), Qt::SkipEmptyParts); }
        else if (a == QLatin1String("--allow-in-progress")) allowInProgress = true;
        else if (a == QLatin1String("--in")) { if (next() != QLatin1String("-")) { std::fprintf(stderr, "pps_truth: --in takes only - (stdin)\n"); return 2; } }
        else if (a.startsWith(QLatin1String("--"))) { std::fprintf(stderr, "pps_truth: unknown option %s\n", argv[i]); return 2; }
        else if (swing.isEmpty()) swing = a;
        else { std::fprintf(stderr, "pps_truth: one swing folder only\n"); return 2; }
    }
    if (swing.isEmpty() || (view != QLatin1String("faceon") && view != QLatin1String("dtl"))) {
        std::fprintf(stderr, "usage: pps_truth <swing folder> [--view faceon|dtl] [--only-replace-source s[,s…]] "
                             "[--allow-in-progress] < truth.json\n");
        return 2;
    }
    const std::string in((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(in), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        std::fprintf(stderr, "pps_truth: stdin is not a JSON object (%s)\n", qPrintable(pe.errorString()));
        return 2;
    }

    tools::ToolEntryOptions o;
    o.write           = true;
    o.allowInProgress = allowInProgress;
    tools::ToolEntry entry(o);
    QString why;
    Shot *shot = entry.shot(swing, &why);
    if (!shot) {
        std::fprintf(stderr, "pps_truth: %s\n", qPrintable(why));
        return 2;
    }
    const TruthView tv = view == QLatin1String("dtl") ? TruthView::DownTheLine : TruthView::FaceOn;
    // The replace rule goes into the write itself (Shot::setMarkupTruth checks it under the session's lock): no read of
    // the truth here, so no other writer can land between a check and the write.
    TruthReplaceRule rule;
    rule.onlySources = onlyReplace;
    rule.sources     = replaceable;
    bool kept = false;
    const WriteResult w = shot->setMarkupTruth(tv, doc.object(), rule, &kept);
    if (kept) {
        std::fprintf(stderr, "pps_truth: %s\n", qPrintable(w.error));
        return 3;
    }
    if (!w.ok()) {
        std::fprintf(stderr, "pps_truth: not written: %s\n", qPrintable(w.error));
        return 1;
    }
    return 0;
}
