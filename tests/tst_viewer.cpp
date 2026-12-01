// Automated checks for parser, formatting, WaveView interactions and sessions.
// Run with QT_QPA_PLATFORM=offscreen from the sample/ directory.
#include "MainWindow.h"
#include "ValueFormat.h"
#include "VcdData.h"
#include "WaveView.h"

#include <QFile>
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
    QCOMPARE(int(win2.wave()->rows().size()), 8);  // spacer, pc, irq, state + 3 bits, empty spacer
    QVERIFY(win2.wave()->rows()[0].isSpacer());
    QCOMPARE(win2.wave()->rows()[0].label, QString("Control path"));
    QVERIFY(win2.wave()->rows()[7].isSpacer());
    QCOMPARE(win2.wave()->rows()[1].radix, Radix::Signed);
    QCOMPARE(win2.wave()->cursorTime(), 333.0);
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

QTEST_MAIN(TestViewer)
#include "tst_viewer.moc"
