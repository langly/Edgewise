// Automated checks for parser, formatting, WaveView interactions and sessions.
// Run with QT_QPA_PLATFORM=offscreen from the sample/ directory.
#include "Expr.h"
#include "ExpressionDialog.h"
#include "MainWindow.h"
#include "SettingsDialog.h"
#include "ValueFormat.h"
#include "VcdData.h"
#include "WaveView.h"

#include <QAction>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

namespace {
QString samplePath() { return QFINDTESTDATA("../sample/sample.vcd"); }

vcd::Signal makeBus(int width, const char* bits) {  // single value, MSB-first string
    vcd::Signal s;
    s.width = width;
    s.stride = uint32_t((width + 3) / 4);
    s.times = {0};
    s.data.assign(s.stride, 0);
    const int len = int(strlen(bits));
    for (int k = 0; k < width; ++k) {
        const char c = bits[len - 1 - k];
        const uint8_t v = c == '1' ? 1 : c == 'x' ? 2 : c == 'z' ? 3 : 0;
        s.data[size_t(k >> 2)] |= uint8_t(v << ((k & 3) * 2));
    }
    return s;
}

void sendMouse(QWidget* w, QEvent::Type type, QPoint pos, Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = {}) {
    const Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent e(type, pos, w->mapToGlobal(pos), button, buttons, mods);
    QApplication::sendEvent(w, &e);
}

// Signal with several changes; values are MSB-first strings of 0/1/x/z.
vcd::Signal makeSig(const std::string& scope, const std::string& leaf, int width,
                    const std::vector<std::pair<uint64_t, const char*>>& changes) {
    vcd::Signal s;
    s.scope = scope;
    s.leaf = leaf;
    s.name = scope.empty() ? leaf : scope + "." + leaf;
    s.width = width;
    s.stride = uint32_t((width + 3) / 4);
    for (const auto& [t, bits] : changes) {
        s.times.push_back(t);
        const vcd::Signal one = makeBus(width, bits);
        s.data.insert(s.data.end(), one.data.begin(), one.data.end());
    }
    return s;
}

// Value of s at time t as an MSB-first 0/1/x/z string ("-" before the first change).
std::string valueAt(const vcd::Signal& s, uint64_t t) {
    const size_t i = s.indexAt(t);
    if (i == vcd::npos) return "-";
    std::string out;
    for (int k = s.width - 1; k >= 0; --k) out += "01xz"[s.bit(i, k)];
    return out;
}

// a, b, c: 1 bit; bus: 8 bits; two signals with leaf "v"; a real.
std::shared_ptr<vcd::Data> exprData() {
    auto d = std::make_shared<vcd::Data>();
    d->endTime = 40;
    d->sigs.push_back(makeSig("top", "a", 1, {{0, "0"}, {10, "1"}, {20, "x"}, {30, "z"}}));
    d->sigs.push_back(makeSig("top", "b", 1, {{0, "1"}, {15, "0"}, {25, "1"}}));
    d->sigs.push_back(makeSig("top.u", "bus [7:0]", 8, {{0, "00001111"}, {10, "11111111"}, {20, "000000x1"}}));
    d->sigs.push_back(makeSig("top.x", "v", 1, {{0, "0"}}));
    d->sigs.push_back(makeSig("top.y", "v", 1, {{0, "1"}}));
    vcd::Signal r;
    r.scope = "top";
    r.leaf = r.name = "r";
    r.name = "top.r";
    r.kind = vcd::Kind::Real;
    r.width = 64;
    r.stride = 8;
    d->sigs.push_back(r);
    return d;
}

std::shared_ptr<vcd::Signal> evalExpr(const vcd::Data& d, const QString& text) {
    vcd::ExprError err;
    auto e = vcd::compileExpr(text, d, &err);
    if (!e) {
        qWarning("compile '%s': %s", qPrintable(text), qPrintable(err.message));
        return nullptr;
    }
    return vcd::evaluateExpr(*e, d, text.toStdString(), nullptr);
}

int rowY(int row) { return 26 + row * 24 + 12; }  // kRulerH + row * kRowH + half a row
}  // namespace

class TestViewer : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void initTestCase();
    void parseSample();
    void leftExtension();
    void radixFormatting();
    void reorderByDrag();
    void dropFromTree();
    void edgeNavigationAndMarkers();
    void expandCollapse();
    void sessionRoundTrip();
    void viewClampAndZoomBox();
    void spacers();
    void recentFiles();
    void exprParse();
    void exprEval();
    void exprOnSample();
    void exprDialog();
    void edgeKeys();
    void shortcutSettings();

private:
    QTemporaryDir settingsDir_;
};

void TestViewer::initTestCase() {
    // Keep QSettings away from the user's real preferences (recent files etc.).
    QVERIFY(settingsDir_.isValid());
    QCoreApplication::setOrganizationName("EdgewiseTest");
    QCoreApplication::setApplicationName("tst_viewer");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir_.path());
}

void TestViewer::parseSample() {
    QString err;
    auto d = vcd::parse(samplePath(), nullptr, &err);
    QVERIFY2(d, qPrintable(err));
    QCOMPARE(int(d->sigs.size()), 9);
    QCOMPARE(d->endTime, uint64_t(200000));
    QCOMPARE(QString::fromStdString(d->timescale), QString("1ns"));
    QCOMPARE(QString::fromStdString(d->sigs[2].name), QString("top.cpu.pc [15:0]"));
    QCOMPARE(QString::fromStdString(d->sigs[2].scope), QString("top.cpu"));
    const auto& pc = d->sigs[2];
    QCOMPARE(formatValue(pc, pc.indexAt(0), Radix::Hex), QString("x"));
    QCOMPARE(formatValue(pc, pc.indexAt(125), Radix::Dec), QString("18"));
    const auto& clk = d->sigs[0];
    QCOMPARE(clk.times[1], uint64_t(5));
    QCOMPARE(int(clk.bit(1, 0)), 1);
    QVERIFY(d->sigs[8].kind == vcd::Kind::Real);
}

void TestViewer::leftExtension() {
    QTemporaryDir dir;
    const QString path = dir.filePath("t.vcd");
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("$timescale 1ps $end $scope module m $end\n"
            "$var wire 4 ! a [3:0] $end $var wire 4 ! alias [3:0] $end $var wire 6 abcd long [5:0] $end\n"
            "$upscope $end $enddefinitions $end\n"
            "#0 b1 ! bx abcd\n#10 bz1 ! b101 abcd\n#10 b11 abcd\n#20 b0011 !\n");
    f.close();
    QString err;
    auto d = vcd::parse(path, nullptr, &err);
    QVERIFY2(d, qPrintable(err));
    const auto& a = d->sigs[0];
    QCOMPARE(formatValue(a, 0, Radix::Bin), QString("0001"));
    QCOMPARE(formatValue(a, 1, Radix::Bin), QString("zzz1"));
    QCOMPARE(formatValue(a, 2, Radix::Bin), QString("0011"));
    QCOMPARE(formatValue(d->sigs[1], 1, Radix::Bin), QString("zzz1"));  // aliased id
    const auto& l = d->sigs[2];                                         // 4-char id -> hash path
    QCOMPARE(int(l.count()), 2);                                        // same-time change overwrote
    QCOMPARE(formatValue(l, 0, Radix::Hex), QString("x"));
    QCOMPARE(formatValue(l, 1, Radix::Bin), QString("000011"));
}

void TestViewer::radixFormatting() {
    auto s = makeBus(8, "11110000");
    QCOMPARE(formatValue(s, 0, Radix::Hex), QString("f0"));
    QCOMPARE(formatValue(s, 0, Radix::Dec), QString("240"));
    QCOMPARE(formatValue(s, 0, Radix::Signed), QString("-16"));
    QCOMPARE(formatValue(s, 0, Radix::Bin), QString("11110000"));
    auto odd = makeBus(6, "100001");
    QCOMPARE(formatValue(odd, 0, Radix::Hex), QString("21"));
    QCOMPARE(formatValue(odd, 0, Radix::Signed), QString("-31"));
    auto mixed = makeBus(8, "1x01zzzz");
    QCOMPARE(formatValue(mixed, 0, Radix::Hex), QString("xz"));
    QCOMPARE(formatValue(mixed, 0, Radix::Dec), QString("xz"));  // x/z values fall back to hex
    QCOMPARE(formatValue(mixed, 0, Radix::Bin), QString("1x01zzzz"));
    QVERIFY(classify(mixed, 0) == ValueClass::SomeXZ);
}

void TestViewer::reorderByDrag() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    WaveView w;
    w.resize(1000, 500);
    w.show();
    w.setData(d);
    w.addSignals({0, 1, 2, 3});
    // newly added rows are all selected; a plain click narrows that to one row
    sendMouse(&w, QEvent::MouseButtonPress, {50, rowY(0)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {50, rowY(0)}, Qt::NoButton);
    QVERIFY(w.rows()[0].selected && !w.rows()[1].selected);
    // drag row 0 (clk) to after row 2
    sendMouse(&w, QEvent::MouseButtonPress, {50, rowY(0)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {50, rowY(1)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {50, 26 + 3 * 24}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {50, 26 + 3 * 24}, Qt::NoButton);
    QCOMPARE(w.rows()[0].sig, 1);
    QCOMPARE(w.rows()[1].sig, 2);
    QCOMPARE(w.rows()[2].sig, 0);
    QCOMPARE(w.rows()[3].sig, 3);
    // ctrl-click to multi-select rows 0 and 3, then delete them
    sendMouse(&w, QEvent::MouseButtonPress, {50, rowY(0)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {50, rowY(0)}, Qt::NoButton);
    sendMouse(&w, QEvent::MouseButtonPress, {50, rowY(3)}, Qt::LeftButton, Qt::ControlModifier);
    sendMouse(&w, QEvent::MouseButtonRelease, {50, rowY(3)}, Qt::NoButton, Qt::ControlModifier);
    w.removeSelected();
    QCOMPARE(int(w.rows().size()), 2);
    QCOMPARE(w.rows()[0].sig, 2);
    QCOMPARE(w.rows()[1].sig, 0);
}

void TestViewer::dropFromTree() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    WaveView w;
    w.resize(1000, 500);
    w.show();
    w.setData(d);
    w.addSignals({0, 1});
    QMimeData md;
    md.setData(kSignalMime, encodeSignalList({5, 6}));
    const QPoint at(500, 26 + 24);  // between row 0 and row 1
    QDragEnterEvent enter(at, Qt::CopyAction, &md, Qt::LeftButton, {});
    QApplication::sendEvent(&w, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(at, Qt::CopyAction, &md, Qt::LeftButton, {});
    QApplication::sendEvent(&w, &drop);
    QCOMPARE(int(w.rows().size()), 4);
    QCOMPARE(w.rows()[1].sig, 5);
    QCOMPARE(w.rows()[2].sig, 6);
    QCOMPARE(w.rows()[3].sig, 1);
}

void TestViewer::edgeNavigationAndMarkers() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    WaveView w;
    w.resize(1000, 500);
    w.setData(d);
    w.addSignals({1});  // rst_n: 0 at #0, 1 at #35
    w.setCursorTime(0);
    w.jumpEdge(true);
    QCOMPARE(w.cursorTime(), 35.0);
    w.jumpEdge(true);  // no more edges: stays
    QCOMPARE(w.cursorTime(), 35.0);
    w.jumpEdge(false);
    QCOMPARE(w.cursorTime(), 0.0);
    w.addSignals({0});  // clk is now selected; edges every 5
    w.setCursorTime(12);
    w.jumpEdge(true);
    QCOMPARE(w.cursorTime(), 15.0);
    w.jumpEdge(false);
    QCOMPARE(w.cursorTime(), 10.0);
    w.addMarkerAtCursor();
    w.addMarker(50);
    QCOMPARE(int(w.markers().size()), 2);
    QCOMPARE(w.markers()[0].name, QString("A"));
    QCOMPARE(w.markers()[1].name, QString("B"));
    w.removeMarker(0);
    w.addMarker(70);  // reuses the free letter
    QCOMPARE(w.markers()[1].name, QString("A"));
}

void TestViewer::expandCollapse() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    WaveView w;
    w.resize(1000, 500);
    w.setData(d);
    w.addSignals({3});  // state [2:0], selected
    w.toggleExpandSelected();
    QCOMPARE(int(w.rows().size()), 4);
    QCOMPARE(w.rows()[1].bit, 2);
    QCOMPARE(w.rows()[3].bit, 0);
    w.toggleExpandSelected();
    QCOMPARE(int(w.rows().size()), 1);
}

void TestViewer::sessionRoundTrip() {
    QTemporaryDir dir;
    const QString vcdCopy = dir.filePath("s.vcd");
    QVERIFY(QFile::copy(samplePath(), vcdCopy));
    MainWindow win;
    win.openVcd(vcdCopy);
    QTRY_VERIFY(win.wave()->data() != nullptr);
    WaveView* w = win.wave();
    QCOMPARE(int(w->rows().size()), 9);  // small dump: all signals added, none selected
    QVERIFY(!w->hasSelection());
    w->selectAll();
    w->removeSelected();
    w->addSignals({2, 4});
    w->setRadixForSelected(Radix::Signed);
    w->addSignals({3});
    w->toggleExpandSelected();
    w->insertSpacer(0, "Control path");
    w->insertSpacer(-1, "");
    w->setView(100, 900);
    w->setCursorTime(333);
    w->addMarker(250);
    bool added = false;
    QVERIFY(!win.addExpression("bad", "valid &"));
    QVERIFY(win.addExpression("flags", "{valid, irq}", -1, [&] { added = true; }));
    QTRY_VERIFY(added);  // the new expression row is the only selected row
    w->setRadixForSelected(Radix::Bin);
    w->toggleExpandSelected();
    QCOMPARE(int(w->rows().size()), 11);  // + expression row and its 2 bits
    const QString s1 = dir.filePath("a.vcdsession"), s2 = dir.filePath("b.vcdsession");
    QVERIFY(win.saveSession(s1));

    MainWindow win2;
    bool done = false;
    QVERIFY(win2.openSession(s1, [&] { done = true; }));
    QTRY_VERIFY(done);
    QVERIFY(win2.saveSession(s2));
    QFile a(s1), b(s2);
    QVERIFY(a.open(QIODevice::ReadOnly) && b.open(QIODevice::ReadOnly));
    QCOMPARE(b.readAll(), a.readAll());
    QCOMPARE(int(win2.wave()->rows().size()), 11);  // spacer, pc, irq, state + 3 bits, empty spacer, flags + 2 bits
    QVERIFY(win2.wave()->rows()[0].isSpacer());
    QCOMPARE(win2.wave()->rows()[0].label, QString("Control path"));
    QVERIFY(win2.wave()->rows()[7].isSpacer());
    QCOMPARE(win2.wave()->rows()[1].radix, Radix::Signed);
    QCOMPARE(win2.wave()->cursorTime(), 333.0);
    // expression row: name, text, radix and expansion survive the round trip
    const WaveView* w2 = win2.wave();
    QCOMPARE(int(w2->expressions().size()), 1);
    QCOMPARE(w2->expressions()[0].name, QString("flags"));
    QCOMPARE(w2->expressions()[0].text, QString("{valid, irq}"));
    QVERIFY(w2->expressions()[0].sig);
    QVERIFY(w2->rows()[8].isExpr());
    QCOMPARE(w2->rows()[8].radix, Radix::Bin);
    QVERIFY(w2->rows()[8].expanded);
    QCOMPARE(w2->rows()[9].bit, 1);
    QCOMPARE(w2->rows()[9].expr, 0);

    // Reload (F5) re-evaluates expressions against the re-read dump
    const std::shared_ptr<const vcd::Signal> before = w2->expressions()[0].sig;  // keep alive: compare identity
    QAction* reload = nullptr;
    for (QAction* a : win2.findChildren<QAction*>())
        if (a->text() == "&Reload VCD") reload = a;
    QVERIFY(reload);
    reload->trigger();
    QTRY_VERIFY(!w2->expressions().empty() && w2->expressions()[0].sig && w2->expressions()[0].sig != before);
    QCOMPARE(int(w2->rows().size()), 11);
    QCOMPARE(w2->expressions()[0].sig->times, before->times);
}

void TestViewer::viewClampAndZoomBox() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    WaveView w;
    w.resize(1000, 500);
    w.show();
    w.setData(d);
    w.addSignals({0, 1});
    const int y = rowY(0);
    // the view never starts before 0 or ends after the dump
    w.setView(-500, 500);
    QCOMPARE(w.viewStart(), 0.0);
    QCOMPARE(w.viewEnd(), 1000.0);
    w.setView(199000, 201000);
    QCOMPARE(w.viewEnd(), 200000.0);
    QCOMPARE(w.viewStart(), 198000.0);
    // left-drag pans, and dragging right from time 0 stays at 0
    w.setView(0, 1000);
    sendMouse(&w, QEvent::MouseButtonPress, {400, y}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {700, y}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {900, y}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {900, y}, Qt::NoButton);
    QCOMPARE(w.viewStart(), 0.0);
    QCOMPARE(w.viewEnd(), 1000.0);
    const double cursorBefore = w.cursorTime();
    sendMouse(&w, QEvent::MouseButtonPress, {900, y}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {600, y}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {600, y}, Qt::NoButton);
    QVERIFY(w.viewStart() > 0);
    QCOMPARE(w.viewEnd() - w.viewStart(), 1000.0);
    QCOMPARE(w.cursorTime(), cursorBefore);  // a drag doesn't move the cursor
    // middle-drag zooms into the dragged span (here 100 px after x=300 and 200 px wide)
    auto middle = [&](QEvent::Type type, int x, Qt::MouseButtons buttons) {
        QMouseEvent e(type, QPointF(x, y), w.mapToGlobal(QPointF(x, y)),
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::MiddleButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(&w, &e);
    };
    w.setView(1000, 2000);
    middle(QEvent::MouseButtonPress, 600, Qt::MiddleButton);
    middle(QEvent::MouseMove, 500, Qt::MiddleButton);
    middle(QEvent::MouseMove, 400, Qt::MiddleButton);
    QCOMPARE(w.viewStart(), 1000.0);  // nothing changes until release
    middle(QEvent::MouseButtonRelease, 400, Qt::NoButton);
    QVERIFY(w.viewStart() > 1000 && w.viewEnd() < 2000);
    QVERIFY(qAbs((w.viewEnd() - w.viewStart()) - 2 * (w.viewStart() - 1000)) < 1e-6);
    QCOMPARE(w.cursorTime(), cursorBefore);
    // a middle click without dragging does nothing
    w.setView(1000, 2000);
    middle(QEvent::MouseButtonPress, 500, Qt::MiddleButton);
    middle(QEvent::MouseButtonRelease, 500, Qt::NoButton);
    QCOMPARE(w.viewStart(), 1000.0);
    QCOMPARE(w.cursorTime(), cursorBefore);
    // Shift+left-drag zooms as well
    sendMouse(&w, QEvent::MouseButtonPress, {400, y}, Qt::LeftButton, Qt::ShiftModifier);
    sendMouse(&w, QEvent::MouseMove, {500, y}, Qt::LeftButton, Qt::ShiftModifier);
    sendMouse(&w, QEvent::MouseMove, {600, y}, Qt::LeftButton, Qt::ShiftModifier);
    sendMouse(&w, QEvent::MouseButtonRelease, {600, y}, Qt::NoButton, Qt::ShiftModifier);
    QVERIFY(w.viewStart() > 1000 && w.viewEnd() < 2000);
    // Escape cancels a zoom drag; a click without dragging still places the cursor
    w.setView(1000, 2000);
    middle(QEvent::MouseButtonPress, 400, Qt::MiddleButton);
    middle(QEvent::MouseMove, 600, Qt::MiddleButton);
    QTest::keyClick(&w, Qt::Key_Escape);
    middle(QEvent::MouseButtonRelease, 600, Qt::NoButton);
    QCOMPARE(w.viewStart(), 1000.0);
    QCOMPARE(w.viewEnd(), 2000.0);
    sendMouse(&w, QEvent::MouseButtonPress, {400, y}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {400, y}, Qt::NoButton);
    QVERIFY(w.cursorTime() > 1000 && w.cursorTime() < 2000);
    QCOMPARE(w.viewStart(), 1000.0);
}

void TestViewer::spacers() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    WaveView w;
    w.resize(1000, 500);
    w.show();
    w.setData(d);
    w.addSignals({0, 3});
    w.insertSpacer(1, "Group A");
    QCOMPARE(int(w.rows().size()), 3);
    QVERIFY(w.rows()[1].isSpacer());
    QCOMPARE(w.rows()[1].label, QString("Group A"));
    QVERIFY(w.rows()[1].selected && !w.rows()[0].selected);
    w.setSpacerLabel(1, "Renamed");
    QCOMPARE(w.rows()[1].label, QString("Renamed"));
    w.setSpacerLabel(0, "ignored");  // not a spacer
    QVERIFY(w.rows()[0].label.isEmpty());
    // a spacer in the selection doesn't break expand, edge jumps or painting
    w.selectAll();
    w.toggleExpandSelected();
    QCOMPARE(int(w.rows().size()), 3 + 3);  // state [2:0] expanded
    w.setCursorTime(0);
    w.jumpEdge(true);
    QVERIFY(w.cursorTime() > 0);
    QVERIFY(!w.grab().isNull());
    // spacers can be reordered like signals and removed
    sendMouse(&w, QEvent::MouseButtonPress, {50, rowY(1)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {50, rowY(1)}, Qt::NoButton);
    sendMouse(&w, QEvent::MouseButtonPress, {50, rowY(1)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {50, rowY(0)}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseMove, {50, 26 + 2}, Qt::LeftButton);
    sendMouse(&w, QEvent::MouseButtonRelease, {50, 26 + 2}, Qt::NoButton);
    QVERIFY(w.rows()[0].isSpacer());
    w.removeSelected();
    QVERIFY(std::none_of(w.rows().begin(), w.rows().end(), [](const WaveView::Row& r) { return r.isSpacer(); }));
}

void TestViewer::recentFiles() {
    MainWindow win;
    win.clearRecentVcds();
    QVERIFY(win.recentVcds().isEmpty());
    auto* menu = win.findChild<QMenu*>("recentMenu");
    QVERIFY(menu);
    QVERIFY(!menu->isEnabled());

    // a successful load records the absolute path
    QTemporaryDir dir;
    const QString vcd = dir.filePath("a.vcd");
    QVERIFY(QFile::copy(samplePath(), vcd));
    bool done = false;
    win.openVcd(vcd, [&] { done = true; });
    QTRY_VERIFY(done);
    QCOMPARE(win.recentVcds(), QStringList{vcd});
    QVERIFY(menu->isEnabled());

    // newest first, no duplicates, capped
    for (int i = 0; i < 7; ++i) win.addRecentVcd(dir.filePath(QString("f%1.vcd").arg(i)));
    win.addRecentVcd(dir.filePath("f4.vcd"));
    const QStringList list = win.recentVcds();
    QCOMPARE(list.size(), MainWindow::kMaxRecentVcds);
    QCOMPARE(list.first(), dir.filePath("f4.vcd"));
    QCOMPARE(list.count(dir.filePath("f4.vcd")), 1);
    QCOMPARE(list[1], dir.filePath("f6.vcd"));

    // relative paths are stored absolute; list persists across windows
    win.addRecentVcd("rel.vcd");
    QCOMPARE(MainWindow().recentVcds().first(), QDir::current().filePath("rel.vcd"));

    // menu: 5 files + separator + Clear Recent
    QCOMPARE(menu->actions().size(), MainWindow::kMaxRecentVcds + 2);
    menu->actions().last()->trigger();
    QVERIFY(win.recentVcds().isEmpty());
    QVERIFY(!menu->isEnabled());

    // no recording when disabled
    win.setRecordRecent(false);
    done = false;
    win.openVcd(vcd, [&] { done = true; });
    QTRY_VERIFY(done);
    QVERIFY(win.recentVcds().isEmpty());
}

void TestViewer::exprParse() {
    const auto d = exprData();
    auto width = [&](const char* text) {
        auto e = vcd::compileExpr(text, *d, nullptr);
        return e ? vcd::exprWidth(*e) : -1;
    };
    QCOMPARE(width("a & bus"), 8);
    QCOMPARE(width("bus + bus"), 9);
    QCOMPARE(width("bus * bus"), 16);
    QCOMPARE(width("bus == 3"), 1);
    QCOMPARE(width("{a, bus}"), 9);
    QCOMPARE(width("bus[7:4]"), 4);
    QCOMPARE(width("a ? bus : 'z"), 8);
    QCOMPARE(width("&bus"), 1);
    QCOMPARE(width("8'h3c"), 8);
    QCOMPARE(width("'hff"), 8);
    QCOMPARE(width("42"), 6);
    QCOMPARE(width("top.x.v ^ top.u.bus"), 8);       // full names
    QCOMPARE(width("\"top.u.bus [7:0]\"[0]"), 1);  // quoted exact name

    // precedence, checked on constant expressions (evaluated at time 0)
    auto constant = [&](const char* text) {
        auto s = evalExpr(*d, text);
        return s ? valueAt(*s, 0) : std::string("?");
    };
    QCOMPARE(constant("1 | 0 & 0"), std::string("1"));
    QCOMPARE(constant("2 + 3 * 4 == 14"), std::string("1"));
    QCOMPARE(constant("4'd1 << 2 + 1 == 8"), std::string("1"));
    QCOMPARE(constant("1 ? 2 : 0 ? 3 : 1"), std::string("10"));
    QCOMPARE(constant("4'b10x1"), std::string("10x1"));
    QCOMPARE(constant("6'hx"), std::string("xxxxxx"));  // leftmost x digit extends
    QCOMPARE(constant("8'b1"), std::string("00000001"));
    QCOMPARE(constant("4'hff"), std::string("1111"));   // truncated to the size

    auto error = [&](const char* text, int* pos = nullptr) {
        vcd::ExprError err;
        auto e = vcd::compileExpr(text, *d, &err);
        if (pos) *pos = err.pos;
        return e ? QString() : err.message;
    };
    int pos = -1;
    QVERIFY(error("nope", &pos).contains("unknown signal"));
    QCOMPARE(pos, 0);
    QVERIFY(error("a & v", &pos).contains("ambiguous"));
    QCOMPARE(pos, 4);
    QVERIFY(error("r + 1").contains("real"));
    QVERIFY(error("a + #", &pos).contains("unexpected character"));
    QCOMPARE(pos, 4);
    QVERIFY(error("a &").contains("incomplete"));
    QVERIFY(error("bus[8]").contains("out of range"));
    QVERIFY(error("bus[3:5]").contains("[high:low]"));
    QVERIFY(error("(a").contains("expected ')'"));
    QVERIFY(error("a b").contains("unexpected"));
    QVERIFY(error("{a, 'z}").contains("fill"));

    // references: unique leaf, else the quoted exact name
    QCOMPARE(vcd::exprReference(*d, 0), QString("a"));
    QCOMPARE(vcd::exprReference(*d, 2), QString("bus"));
    QCOMPARE(vcd::exprReference(*d, 3), QString("top.x.v"));
    const QStringList comp = vcd::exprCompletions(*d);
    QVERIFY(comp.contains("bus") && comp.contains("top.u.bus") && comp.contains("top.y.v"));
    QVERIFY(!comp.contains("r") && !comp.contains("top.r"));  // reals can't be used
}

void TestViewer::exprEval() {
    const auto d = exprData();
    // a: 0@0 1@10 x@20 z@30    b: 1@0 0@15 1@25    bus: 0f@0 ff@10 000000x1@20
    struct Case {
        const char* expr;
        std::vector<std::pair<uint64_t, std::string>> want;  // exactly the recorded changes
    };
    const Case cases[] = {
        {"a & b", {{0, "0"}, {10, "1"}, {15, "0"}, {25, "x"}}},  // x & 0 = 0 at 20
        {"a | b", {{0, "1"}, {20, "x"}, {25, "1"}}},             // z | 1 = 1 at 30
        {"a ^ b", {{0, "1"}, {10, "0"}, {15, "1"}, {20, "x"}}},
        {"~a", {{0, "1"}, {10, "0"}, {20, "x"}}},
        {"!a || b", {{0, "1"}, {15, "0"}, {20, "x"}, {25, "1"}}},
        {"bus + 1", {{0, "000010000"}, {10, "100000000"}, {20, "xxxxxxxxx"}}},
        {"bus - 8'h10", {{0, "111111111"}, {10, "011101111"}, {20, "xxxxxxxxx"}}},
        {"-bus", {{0, "11110001"}, {10, "00000001"}, {20, "xxxxxxxx"}}},
        {"bus * 2", {{0, "0000011110"}, {10, "0111111110"}, {20, "xxxxxxxxxx"}}},
        {"bus >> 4", {{0, "00000000"}, {10, "00001111"}, {20, "00000000"}}},  // x shifted out
        {"bus >> 1", {{0, "00000111"}, {10, "01111111"}, {20, "0000000x"}}},
        {"bus << 1", {{0, "00011110"}, {10, "11111110"}, {20, "00000x10"}}},
        {"bus[3:0] == 4'hf", {{0, "1"}, {20, "x"}}},
        {"bus > 8'h0f", {{0, "0"}, {10, "1"}, {20, "x"}}},
        {"&bus", {{0, "0"}, {10, "1"}, {20, "0"}}},
        {"|bus", {{0, "1"}}},
        {"^bus", {{0, "0"}, {20, "x"}}},
        {"a ? bus : 8'h00", {{0, "00000000"}, {10, "11111111"}, {20, "000000xx"}}},
        {"b ? 'z : bus[3:0]", {{0, "zzzz"}, {15, "1111"}, {20, "00x1"}, {25, "zzzz"}}},
        {"{a, bus[1:0]}", {{0, "011"}, {10, "111"}, {20, "xx1"}, {30, "zx1"}}},
        {"bus[1]", {{0, "1"}, {20, "x"}}},
    };
    for (const Case& c : cases) {
        auto s = evalExpr(*d, c.expr);
        QVERIFY2(s, c.expr);
        std::vector<std::pair<uint64_t, std::string>> got;
        for (size_t i = 0; i < s->count(); ++i) got.push_back({s->times[i], valueAt(*s, s->times[i])});
        if (got != c.want) {
            QString g;
            for (const auto& [t, v] : got) g += QString(" %1@%2").arg(QString::fromStdString(v)).arg(t);
            QFAIL(qPrintable(QString("%1 gave%2").arg(c.expr, g)));
        }
    }
    // progress and cancel (checked every 65536 evaluation steps)
    vcd::Data big;
    vcd::Signal t = makeSig("", "t", 1, {});
    for (uint64_t i = 0; i < 200000; ++i) {
        t.times.push_back(i);
        t.data.push_back(uint8_t(i & 1));
    }
    big.sigs.push_back(t);
    auto e = vcd::compileExpr("~t", big, nullptr);
    vcd::Progress p;
    auto full = vcd::evaluateExpr(*e, big, "x", &p);
    QVERIFY(full);
    QCOMPARE(int(full->count()), 200000);
    QVERIFY(p.permille > 0);
    p.cancel = true;
    QVERIFY(!vcd::evaluateExpr(*e, big, "x", &p));
}

void TestViewer::exprOnSample() {
    QString err;
    auto d = vcd::parse(samplePath(), nullptr, &err);
    QVERIFY2(d, qPrintable(err));
    auto s = evalExpr(*d, "top.bus.valid & rst_n");
    QVERIFY(s);
    QCOMPARE(s->width, 1);
    const vcd::Signal& valid = d->sigs[7];
    const vcd::Signal& rst = d->sigs[1];
    QCOMPARE(QString::fromStdString(valid.name), QString("top.bus.valid"));
    std::vector<uint64_t> times(valid.times);
    times.insert(times.end(), rst.times.begin(), rst.times.end());
    QVERIFY(times.size() > 10);
    for (uint64_t t : times) {
        const std::string a = valueAt(valid, t), b = valueAt(rst, t);
        const std::string want = (a == "0" || b == "0") ? "0" : (a == "1" && b == "1") ? "1" : "x";
        QCOMPARE(valueAt(*s, t), want);
    }
    for (size_t i = 1; i < s->count(); ++i) QVERIFY(valueAt(*s, s->times[i]) != valueAt(*s, s->times[i - 1]));
}

void TestViewer::exprDialog() {
    QString err;
    std::shared_ptr<const vcd::Data> d = vcd::parse(samplePath(), nullptr, &err);
    ExpressionDialog dlg(d);
    QVERIFY(dlg.status().contains("Enter"));
    dlg.setText("valid &");
    QVERIFY(dlg.status().startsWith("Column 8"));
    QVERIFY(!dlg.compiled());
    dlg.setText("valid & rst_n");
    QCOMPARE(dlg.status(), QString("OK: 1 bit"));
    QVERIFY(dlg.compiled());
    dlg.setText("pc + 1");
    QCOMPARE(dlg.status(), QString("OK: 17 bits"));

    // dropping signals from the tree inserts their names
    dlg.setText("");
    QMimeData mime;
    mime.setData(kSignalMime, encodeSignalList({1, 7}));
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(dlg.textEdit(), &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(dlg.textEdit(), &drop);
    QCOMPARE(dlg.text(), QString("rst_n & valid"));

    // In the app the dialog is non-modal, so the signal tree stays usable for dragging
    {
        QTemporaryDir dir;
        const QString vcd = dir.filePath("d.vcd");
        QVERIFY(QFile::copy(samplePath(), vcd));
        MainWindow win;
        bool loaded = false;
        win.openVcd(vcd, [&] { loaded = true; });
        QTRY_VERIFY(loaded);
        QAction* addA = nullptr;
        for (QAction* a : win.findChildren<QAction*>())
            if (a->text() == "Add E&xpression...") addA = a;
        QVERIFY(addA);
        addA->trigger();
        auto* open = win.findChild<ExpressionDialog*>();
        QVERIFY(open && open->isVisible() && !open->isModal());
        addA->trigger();  // a second request reuses the open dialog
        QCOMPARE(int(win.findChildren<ExpressionDialog*>().size()), 1);
        open->setName("hs");
        open->setText("valid & rst_n");
        open->accept();
        QTRY_VERIFY(!win.wave()->expressions().empty());
        QCOMPARE(win.wave()->expressions()[0].name, QString("hs"));
        QTRY_VERIFY(win.findChild<ExpressionDialog*>() == nullptr);  // deleted on close
    }

    // WaveView: prefill from the selection, expression rows draw and expand
    WaveView w;
    w.resize(1000, 500);
    w.setData(d);
    w.addSignals({1, 7});
    QCOMPARE(w.selectionAsExpression(), QString("rst_n & valid"));
    // rows dragged out of the view carry that text, and the expression field accepts it
    std::unique_ptr<QMimeData> rowsMime(w.selectionMimeData());
    QVERIFY(rowsMime && rowsMime->text() == "rst_n & valid");
    dlg.setText("clk | ");
    dlg.textEdit()->setCursorPosition(dlg.textEdit()->text().size());
    const QPoint endPos(dlg.textEdit()->width() - 4, dlg.textEdit()->height() / 2);
    QDragEnterEvent enter2(endPos, Qt::CopyAction, rowsMime.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(dlg.textEdit(), &enter2);
    QVERIFY(enter2.isAccepted());
    QDropEvent drop2(QPointF(endPos), Qt::CopyAction, rowsMime.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(dlg.textEdit(), &drop2);
    QCOMPARE(dlg.text(), QString("clk | rst_n & valid"));
    QCOMPARE(dlg.status(), QString("OK: 1 bit"));
    QCOMPARE(w.rowAfterSelection(), 2);
    auto sig = evalExpr(*d, "pc[3:0]");
    QVERIFY(sig);
    QCOMPARE(w.addExpression({"", "pc[3:0]", sig}, 1), 0);
    QVERIFY(w.rows()[1].isExpr());
    w.toggleExpandSelected();
    QCOMPARE(int(w.rows().size()), 3 + 4);
    QCOMPARE(w.rows()[2].expr, 0);
    QCOMPARE(w.rows()[2].bit, 3);
    QVERIFY(!w.grab().isNull());
    w.setCursorTime(0);
    w.jumpEdge(true);  // works on expression rows like on signals
    QVERIFY(w.cursorTime() > 0);
    // editing to a different width collapses the bit rows
    w.updateExpression(0, {"low", "pc[1:0]", evalExpr(*d, "pc[1:0]")});
    QCOMPARE(int(w.rows().size()), 3);
    QVERIFY(!w.rows()[1].expanded);
}

void TestViewer::edgeKeys() {
    QTemporaryDir dir;
    const QString vcd = dir.filePath("k.vcd");
    QVERIFY(QFile::copy(samplePath(), vcd));
    MainWindow win;
    bool loaded = false;
    win.openVcd(vcd, [&] { loaded = true; });
    QTRY_VERIFY(loaded);
    auto* next = win.findChild<QAction*>("nextEdge");
    auto* prev = win.findChild<QAction*>("prevEdge");
    QVERIFY(next && prev);
    QVERIFY(next->shortcuts().contains(QKeySequence(">")) && next->shortcuts().contains(QKeySequence(Qt::Key_Right)));
    QVERIFY(prev->shortcuts().contains(QKeySequence("<")) && prev->shortcuts().contains(QKeySequence(Qt::Key_Left)));

    // real key presses on the focused wave view
    win.show();
    QVERIFY(QTest::qWaitForWindowActive(&win));
    WaveView* w = win.wave();
    w->setFocus();
    w->selectAll();
    w->removeSelected();
    w->addSignals({0});  // clk, selected
    w->setCursorTime(0);
    // Send '<' / '>' without Shift: on real platforms Qt's key mapper also tries the
    // unshifted combination (as it does for '+'), but the offscreen platform doesn't.
    QTest::keyClick(w, Qt::Key_Greater);
    const double first = w->cursorTime();
    QVERIFY(first > 0);
    QTest::keyClick(w, Qt::Key_Greater);
    QVERIFY(w->cursorTime() > first);
    QTest::keyClick(w, Qt::Key_Less);
    QCOMPARE(w->cursorTime(), first);
    // Up/Down move the selection (now rebindable actions)
    w->addSignals({1, 2});
    QTest::keyClick(w, Qt::Key_Up);  // from the first selected row (1) up to 0
    QVERIFY(w->rows()[0].selected && !w->rows()[1].selected && !w->rows()[2].selected);
    QTest::keyClick(w, Qt::Key_Down);
    QTest::keyClick(w, Qt::Key_Down);
    QVERIFY(w->rows()[2].selected && !w->rows()[0].selected);
}

void TestViewer::shortcutSettings() {
    QSettings().remove("shortcuts");
    {
        MainWindow win;
        std::vector<ShortcutEntry> entries = win.shortcutEntries();
        auto row = [&](const char* id) {
            for (int i = 0; i < int(entries.size()); ++i)
                if (entries[size_t(i)].id == id) return i;
            return -1;
        };
        QVERIFY(row("nextEdge") >= 0 && row("settings") >= 0 && row("selectNextRow") >= 0);
        QVERIFY(row("cancelZoom") >= 0 && !entries[size_t(row("cancelZoom"))].editable);

        SettingsDialog dlg(entries);
        QVERIFY2(dlg.canAccept(), qPrintable(dlg.conflictText()));  // defaults don't clash
        dlg.setShortcut(row("zoomFit"), 0, QKeySequence("M"));      // clashes with Add Marker
        QVERIFY(!dlg.canAccept());
        QVERIFY(dlg.conflictText().contains("Add Marker at Cursor"));
        dlg.setShortcut(row("addMarker"), 0, QKeySequence("N"));
        QVERIFY(dlg.canAccept());
        dlg.setShortcut(row("removeRows"), 1, QKeySequence("X"));  // a second key for an action
        // Delete in the marker table and in the wave view don't clash (different widgets)
        QVERIFY(dlg.canAccept());
        win.setShortcuts(dlg.entries());
        QCOMPARE(win.findChild<QAction*>("addMarker")->shortcuts(), QList<QKeySequence>{QKeySequence("N")});
        QVERIFY(win.findChild<QAction*>("removeRows")->shortcuts().contains(QKeySequence("X")));
        QVERIFY(QSettings().contains("shortcuts/addMarker"));
        QVERIFY(!QSettings().contains("shortcuts/nextEdge"));  // unchanged: not stored

        dlg.restoreDefaults();
        QCOMPARE(dlg.entries()[size_t(row("zoomFit"))].current, QList<QKeySequence>{QKeySequence("F")});
    }
    {
        MainWindow win;  // overrides are loaded at startup
        QCOMPARE(win.findChild<QAction*>("zoomFit")->shortcuts(), QList<QKeySequence>{QKeySequence("M")});
        SettingsDialog dlg(win.shortcutEntries());
        dlg.restoreDefaults();
        win.setShortcuts(dlg.entries());
        QVERIFY(!QSettings().contains("shortcuts/zoomFit"));  // back to defaults: override removed
        QCOMPARE(win.findChild<QAction*>("zoomFit")->shortcuts(), QList<QKeySequence>{QKeySequence("F")});
    }
}

QTEST_MAIN(TestViewer)
#include "tst_viewer.moc"
