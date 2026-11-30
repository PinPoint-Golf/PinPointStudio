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

import QtQuick
import QtTest
import PinPointStudio
import "data/diag_session.js" as Real

// THE DESIGN-SYSTEM COMPONENTS THAT MEASURE TEXT DO NOT DEPEND ON THE HOST'S UI FONT (#420's follow-up).
//
// A width taken with FontMetrics.advanceWidth() is a call, which a binding cannot track: a binding that measures before
// its FontMetrics has been handed the component's face measures in the APPLICATION font, and keeps that answer. The
// application font is the host's (the system face on macOS, Segoe UI on Windows, a fallback under the offscreen
// plugin), so the layout then differs by machine — the session report lost a page on Windows that way.
//
// So each component that measures with a FontMetrics is built FRESH under the host's application font and again under a
// deliberately unlike one (a monospace at 20 px), and what its measures feed — its named widths, and every Text's box —
// must be the same. The real 4 July session (data/diag_session.js) feeds the diagnostics figures. Silent, no window.
Item {
    id: probe
    width: 900; height: 1200

    PpTypeset { id: ts; medium: "print" }
    PpDiagRoles { id: dr }

    readonly property var readout: Real.readout()
    readonly property var cards: Real.cards()
    readonly property var source: Real.source()

    Component { id: chMatrixC
        PpChMatrix {
            width: 640; roles: ts
            columns: [{ text: "Address", short: "A" }, { text: "Top of the backswing", short: "T" }, { text: "Impact", short: "I" }]
            rows: [{ name: "Pelvis turn", cells: [{ text: "steady" }, { text: "drifts late", heavy: true }, { text: "steady", mark: "+2" }] },
                   { name: "Chest turn",  cells: [{ text: "early" }, { text: "steady" }, { text: "opens up", heavy: true, mark: "−1" }] }]
        }
    }
    Component { id: boxPlotC
        PpBoxPlot {
            width: 300; height: 18; roles: ts
            map: function (v) { return (v - 90) / 120 * width }
            stats: ({ lo: 150, q1: 168, med: 188, q3: 208, hi: 226 })
            bodyW: 10; examined: true
            texts: ({ med: "188 yd", lo: "150", hi: "226", q1: "168", q3: "208" })
        }
    }
    Component { id: barcodeC
        PpBarcode { width: 860; roles: dr; rows: probe.readout.conditions.slice(0, 12); readout: probe.readout; source: probe.source }
    }
    Component { id: dotPlotC
        PpDotPlot { width: 860; roles: dr; readout: probe.readout }
    }
    Component { id: smallMultiplesC
        PpSmallMultiples { width: 860; roles: dr; cards: probe.cards; readout: probe.readout; source: probe.source }
    }
    Component { id: tabsC
        PpTabs { width: 860; roles: ts; size: "title"; current: "session"; note: "Reviewing shot 8 of 15"
                 tabs: [{ key: "shot", label: "This shot" }, { key: "session", label: "Session", count: 8 }, { key: "watching", label: "Watching", end: true }] }
    }

    TestCase {
        id: tc
        name: "DesignSystemApplicationFont"
        when: windowShown

        // what each component's measures feed, beyond its Text boxes
        readonly property var cases: ({
            PpChMatrix:       { c: chMatrixC,       measures: ["wordW", "shortForm", "nameW", "cellW"] },
            PpBoxPlot:        { c: boxPlotC,        measures: ["valueLabels"] },
            PpBarcode:        { c: barcodeC,        measures: ["nameNeed", "inline", "nameW", "cellW"] },
            PpDotPlot:        { c: dotPlotC,        measures: ["valueW", "lay", "maxH"] },
            PpSmallMultiples: { c: smallMultiplesC, measures: ["implicitHeight"] },
            PpTabs:           { c: tabsC,           measures: ["implicitWidth", "implicitHeight"] }
        })

        property var hostFont
        function cleanup() { if (hostFont !== undefined) applicationFont.setFont(hostFont) }

        function texts(item, root, out) {
            const kids = item.children || []
            for (let i = 0; i < kids.length; ++i) {
                const c = kids[i]
                if (!c || !c.visible) continue
                if (c.text !== undefined && c.contentWidth !== undefined && c.font !== undefined && String(c.text) !== "") {
                    const p = c.mapToItem(root, 0, 0)
                    out.push(String(c.text).slice(0, 32) + " @" + p.x.toFixed(2) + "," + p.y.toFixed(2) + " " + c.width.toFixed(2) + "x" + c.height.toFixed(2))
                }
                texts(c, root, out)
            }
            return out
        }
        function layout(name) {
            const k = cases[name]
            const it = k.c.createObject(probe)
            verify(it !== null, name + " was built")
            wait(150)
            waitForRendering(probe, 200)
            const m = {}
            for (const p of k.measures) m[p] = JSON.stringify(it[p])
            const boxes = texts(it, it, [])
            it.destroy()
            wait(30)
            return { measures: m, boxes: boxes }
        }

        function test_ignoresTheApplicationFont_data() { return Object.keys(cases).map(n => ({ tag: n, name: n })) }
        function test_ignoresTheApplicationFont(row) {
            hostFont = applicationFont.font()
            const a = layout(row.name)
            verify(a.boxes.length > 0, row.name + " draws some text")
            applicationFont.setFont(Qt.font({ family: "DM Mono", pixelSize: 20 }))
            const b = layout(row.name)
            applicationFont.setFont(hostFont)
            for (const p of cases[row.name].measures)
                compare(b.measures[p], a.measures[p], row.name + "." + p + " changed with the application font")
            compare(b.boxes.length, a.boxes.length, row.name + ": the same Texts")
            for (let i = 0; i < a.boxes.length; ++i) compare(b.boxes[i], a.boxes[i], row.name + ": a Text moved or resized with the application font")
        }
    }
}
