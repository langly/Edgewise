#include "MainWindow.h"

#include "MarkerPanel.h"
#include "SignalTree.h"
#include "WaveView.h"

#include <QAction>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QToolBar>

MainWindow::MainWindow() {
    wave_ = new WaveView;
    wave_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setCentralWidget(wave_);

    tree_ = new SignalTree;
    auto* treeDock = new QDockWidget("Signals", this);
    treeDock->setObjectName("signals");
    treeDock->setWidget(tree_);
    addDockWidget(Qt::LeftDockWidgetArea, treeDock);

    markerPanel_ = new MarkerPanel(wave_);
    auto* markerDock = new QDockWidget("Markers", this);
    markerDock->setObjectName("markers");
    markerDock->setWidget(markerPanel_);
    addDockWidget(Qt::BottomDockWidgetArea, markerDock);
    resizeDocks({treeDock}, {280}, Qt::Horizontal);
    resizeDocks({markerDock}, {150}, Qt::Vertical);

    statusInfo_ = new QLabel;  // normal widget: temporary messages cover it, then it reappears
    statusBar()->addWidget(statusInfo_, 1);
    statusCursor_ = new QLabel;
    statusBar()->addPermanentWidget(statusCursor_);

    connect(tree_, &SignalTree::addRequested, wave_, [this](const QList<int>& s) { wave_->addSignals(s); });
    connect(wave_, &WaveView::cursorChanged, this, &MainWindow::updateStatus);
    connect(wave_, &WaveView::markersChanged, this, &MainWindow::updateStatus);

    createActions();
    setWindowTitle("Edgewise");
    updateStatus();
}

void MainWindow::createActions() {
    // Single-key shortcuts only fire while the wave view has focus, so they
    // don't steal keys from the filter box or the marker table.
    auto waveAction = [this](QMenu* menu, const QString& text, const QKeySequence& key, auto fn) {
        QAction* a = menu->addAction(text, this, fn);
        a->setShortcut(key);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        wave_->addAction(a);
        return a;
    };

    QMenu* file = menuBar()->addMenu("&File");
    QAction* openVcdA = file->addAction("&Open VCD...", this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Open VCD", {}, "VCD files (*.vcd);;All files (*)");
        if (!p.isEmpty()) openVcd(p);
    });
    openVcdA->setShortcut(QKeySequence::Open);
    recentMenu_ = file->addMenu("Open &Recent");
    recentMenu_->setObjectName("recentMenu");
    connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentMenu);
    rebuildRecentMenu();  // so the submenu starts out enabled/disabled correctly
    QAction* reloadA = file->addAction("&Reload VCD", this, [this] {
        if (!wave_->data()) return;
        const QJsonObject state = sessionJson({});
        openVcd(wave_->data()->path, [this, state] { applySession(state); });
    });
    reloadA->setShortcut(QKeySequence::Refresh);
    file->addSeparator();
    QAction* openSessA = file->addAction("Open &Session...", this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Open session", {}, "VCD sessions (*.vcdsession);;All files (*)");
        if (!p.isEmpty()) openSession(p);
    });
    openSessA->setShortcut(QKeySequence("Ctrl+Shift+O"));
    auto saveAs = [this] {
        if (!wave_->data()) return;
        QString p = QFileDialog::getSaveFileName(this, "Save session", sessionPath_, "VCD sessions (*.vcdsession)");
        if (p.isEmpty()) return;
        if (!p.endsWith(".vcdsession")) p += ".vcdsession";
        saveSession(p);
    };
    QAction* saveA = file->addAction("&Save Session", this, [this, saveAs] {
        if (sessionPath_.isEmpty()) saveAs();
        else saveSession(sessionPath_);
    });
    saveA->setShortcut(QKeySequence::Save);
    file->addAction("Save Session &As...", this, saveAs)->setShortcut(QKeySequence("Ctrl+Shift+S"));
    file->addSeparator();
    file->addAction("&Quit", this, &QWidget::close)->setShortcut(QKeySequence::Quit);

    QMenu* view = menuBar()->addMenu("&View");
    QAction* zin = waveAction(view, "Zoom &In", QKeySequence("+"), [this] { wave_->zoom(0.5); });
    QAction* zin2 = new QAction(this);  // '=' as an unshifted alias for '+'
    zin2->setShortcut(QKeySequence("="));
    zin2->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(zin2, &QAction::triggered, zin, &QAction::trigger);
    wave_->addAction(zin2);
    QAction* zout = waveAction(view, "Zoom &Out", QKeySequence("-"), [this] { wave_->zoom(2.0); });
    QAction* zfit = waveAction(view, "Zoom to &Fit", QKeySequence("F"), [this] { wave_->fit(); });
    view->addSeparator();
    QMenu* radix = view->addMenu("&Radix (selected rows)");
    radix->addAction("Hex", this, [this] { wave_->setRadixForSelected(Radix::Hex); });
    radix->addAction("Unsigned decimal", this, [this] { wave_->setRadixForSelected(Radix::Dec); });
    radix->addAction("Signed decimal", this, [this] { wave_->setRadixForSelected(Radix::Signed); });
    radix->addAction("Binary", this, [this] { wave_->setRadixForSelected(Radix::Bin); });
    waveAction(view, "&Expand / Collapse Bits", QKeySequence("E"), [this] { wave_->toggleExpandSelected(); });
    waveAction(view, "Re&move Selected Rows", QKeySequence::Delete, [this] { wave_->removeSelected(); });
    waveAction(view, "Select &All Rows", QKeySequence::SelectAll, [this] { wave_->selectAll(); });

    QMenu* nav = menuBar()->addMenu("&Navigate");
    QAction* prev = waveAction(nav, "&Previous Edge", QKeySequence(Qt::Key_Left), [this] { wave_->jumpEdge(false); });
    QAction* next = waveAction(nav, "&Next Edge", QKeySequence(Qt::Key_Right), [this] { wave_->jumpEdge(true); });
    QAction* mark = waveAction(nav, "Add &Marker at Cursor", QKeySequence("M"), [this] { wave_->addMarkerAtCursor(); });
    nav->addAction("&Go to Time...", this, [this] {
        if (!wave_->data()) return;
        bool ok = false;
        const QString s = QInputDialog::getText(this, "Go to time", "Time:", QLineEdit::Normal,
                                                QString::number(std::max(0.0, wave_->cursorTime()), 'f', 0), &ok);
        const double t = s.toDouble(&ok);
        if (ok && t >= 0) wave_->setCursorTime(t, true);
    })->setShortcut(QKeySequence("Ctrl+G"));

    QToolBar* tb = addToolBar("Main");
    tb->setObjectName("toolbar");
    tb->addAction(openVcdA);
    tb->addAction(reloadA);
    tb->addSeparator();
    tb->addAction(openSessA);
    tb->addAction(saveA);
    tb->addSeparator();
    tb->addAction(zin);
    tb->addAction(zout);
    tb->addAction(zfit);
    tb->addSeparator();
    tb->addAction(prev);
    tb->addAction(next);
    tb->addAction(mark);
}

void MainWindow::updateStatus() {
    QString cur = "cursor: -";
    if (wave_->data() && wave_->cursorTime() >= 0) {
        cur = QString("cursor: %1 %2").arg(wave_->cursorTime(), 0, 'f', 0).arg(QString::fromStdString(wave_->data()->timescale));
        // delta to the nearest marker at or before the cursor
        const WaveView::Marker* near = nullptr;
        for (const auto& m : wave_->markers())
            if (m.time <= wave_->cursorTime() && (!near || m.time > near->time)) near = &m;
        if (near) cur += QString("   (%1 +%2)").arg(near->name).arg(wave_->cursorTime() - near->time, 0, 'f', 0);
    }
    statusCursor_->setText(cur);
    statusInfo_->setText(loadInfo_);
}

namespace {
const char* const kRecentKey = "recentVcds";
}

QStringList MainWindow::recentVcds() const {
    return QSettings().value(kRecentKey).toStringList().mid(0, kMaxRecentVcds);
}

void MainWindow::addRecentVcd(const QString& path) {
    // Absolute but not canonical: keep the user's spelling (symlinks, case).
    const QString abs = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    QStringList list = recentVcds();
    list.removeAll(abs);
    list.prepend(abs);
    QSettings().setValue(kRecentKey, list.mid(0, kMaxRecentVcds));
    rebuildRecentMenu();
}

void MainWindow::clearRecentVcds() {
    QSettings().remove(kRecentKey);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    recentMenu_->clear();
    const QStringList list = recentVcds();
    recentMenu_->setEnabled(!list.isEmpty());
    for (int i = 0; i < list.size(); ++i) {
        const QString path = list[i];
        // &1..&5 give keyboard accelerators; escape '&' in file names
        const QString name = QFileInfo(path).fileName().replace('&', "&&");
        QAction* a = recentMenu_->addAction(QString("&%1  %2").arg(i + 1).arg(name), this, [this, path] {
            if (!QFileInfo::exists(path)) {
                QMessageBox::warning(this, "File not found", path + "\n\nIt has been removed from the recent files list.");
                QStringList l = recentVcds();
                l.removeAll(path);
                QSettings().setValue(kRecentKey, l);
                rebuildRecentMenu();
                return;
            }
            openVcd(path);
        });
        a->setToolTip(path);
        a->setStatusTip(path);
    }
    if (!list.isEmpty()) {
        recentMenu_->addSeparator();
        recentMenu_->addAction("&Clear Recent", this, &MainWindow::clearRecentVcds);
    }
    recentMenu_->setToolTipsVisible(true);
}

void MainWindow::openPath(const QString& path, std::function<void()> then) {
    if (path.endsWith(".vcdsession", Qt::CaseInsensitive)) openSession(path, std::move(then));
    else openVcd(path, std::move(then));
}

void MainWindow::openVcd(const QString& path, std::function<void()> then) {
    if (loading_) return;
    loading_ = true;
    auto progress = std::make_shared<vcd::Progress>();
    auto result = std::make_shared<std::shared_ptr<vcd::Data>>();
    auto error = std::make_shared<QString>();
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();

    QThread* worker = QThread::create([=] { *result = vcd::parse(path, progress.get(), error.get()); });
    auto* dlg = new QProgressDialog("Loading " + QFileInfo(path).fileName() + "...", "Cancel", 0, 1000, this);
    dlg->setWindowModality(Qt::WindowModal);
    dlg->setMinimumDuration(400);
    dlg->setAutoClose(false);
    dlg->setAutoReset(false);
    auto* poll = new QTimer(dlg);
    connect(poll, &QTimer::timeout, dlg, [=] { dlg->setValue(progress->permille.load()); });
    poll->start(50);
    connect(dlg, &QProgressDialog::canceled, this, [progress] { progress->cancel = true; });

    connect(worker, &QThread::finished, this, [=] {
        dlg->deleteLater();
        worker->deleteLater();
        loading_ = false;
        if (!*result) {
            if (!progress->cancel) QMessageBox::warning(this, "Load failed", *error);
            return;
        }
        const qint64 ms = clock->elapsed();
        std::shared_ptr<const vcd::Data> d = std::move(*result);
        wave_->setData(d);
        tree_->setData(d.get());
        if (d->sigs.size() <= 64) {  // small dumps: show everything
            std::vector<WaveView::Row> all;
            for (int i = 0; i < int(d->sigs.size()); ++i) all.push_back({i, -1, Radix::Hex, false, false, {}});
            wave_->setRows(std::move(all));
        }
        size_t changes = 0;
        for (const auto& s : d->sigs) changes += s.count();
        loadInfo_ = QString("%1 signals, %2 changes, end #%3 | parsed in %4 s, %5 MB")
                        .arg(d->sigs.size())
                        .arg(changes)
                        .arg(d->endTime)
                        .arg(ms / 1000.0, 0, 'f', 2)
                        .arg(d->memoryBytes() / 1048576.0, 0, 'f', 1);
        qInfo("%s: %s", qPrintable(QFileInfo(path).fileName()), qPrintable(loadInfo_));
        setWindowTitle("Edgewise - " + QFileInfo(path).fileName());
        if (recordRecent_) addRecentVcd(path);
        updateStatus();
        if (then) then();
    });
    worker->start();
}

QJsonObject MainWindow::sessionJson(const QString& relativeTo) const {
    QJsonObject o;
    const vcd::Data* d = wave_->data();
    if (!d) return o;
    o["version"] = 1;
    o["vcd"] = relativeTo.isEmpty() ? d->path : QDir(relativeTo).relativeFilePath(d->path);
    o["view"] = QJsonObject{{"start", wave_->viewStart()}, {"end", wave_->viewEnd()}};
    o["cursor"] = wave_->cursorTime();
    o["nameWidth"] = wave_->nameWidth();
    QJsonArray markers;
    for (const auto& m : wave_->markers()) markers.append(QJsonObject{{"name", m.name}, {"time", m.time}});
    o["markers"] = markers;
    QJsonArray rows;
    for (const auto& r : wave_->rows()) {
        if (r.isSpacer()) {
            rows.append(QJsonObject{{"spacer", r.label}});
            continue;
        }
        rows.append(QJsonObject{{"signal", QString::fromStdString(d->sigs[size_t(r.sig)].name)},
                                {"bit", r.bit},
                                {"radix", radixName(r.radix)},
                                {"expanded", r.expanded}});
    }
    o["rows"] = rows;
    return o;
}

void MainWindow::applySession(const QJsonObject& o) {
    const vcd::Data* d = wave_->data();
    if (!d) return;
    QHash<QString, int> byName;
    for (int i = 0; i < int(d->sigs.size()); ++i) byName.insert(QString::fromStdString(d->sigs[size_t(i)].name), i);

    std::vector<WaveView::Row> rows;
    int missing = 0;
    for (const QJsonValue& v : o["rows"].toArray()) {
        const QJsonObject r = v.toObject();
        if (r.contains("spacer")) {
            rows.push_back({-1, -1, Radix::Hex, false, false, r["spacer"].toString()});
            continue;
        }
        auto it = byName.find(r["signal"].toString());
        if (it == byName.end()) { ++missing; continue; }
        rows.push_back({*it, r["bit"].toInt(-1), radixFromName(r["radix"].toString()), r["expanded"].toBool(), false, {}});
    }
    wave_->setRows(std::move(rows));

    std::vector<WaveView::Marker> markers;
    for (const QJsonValue& v : o["markers"].toArray())
        markers.push_back({v["name"].toString(), v["time"].toDouble()});
    wave_->setMarkers(std::move(markers));
    if (o.contains("nameWidth")) wave_->setNameWidth(o["nameWidth"].toInt());
    const QJsonObject view = o["view"].toObject();
    if (view["end"].toDouble() > view["start"].toDouble()) wave_->setView(view["start"].toDouble(), view["end"].toDouble());
    wave_->setCursorTime(o["cursor"].toDouble(-1));
    if (missing) statusBar()->showMessage(QString("%1 signal(s) from the session were not found in the VCD").arg(missing), 8000);
}

bool MainWindow::openSession(const QString& path, std::function<void()> then) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "Open session", "Cannot open " + path);
        return false;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (!doc.isObject()) {
        QMessageBox::warning(this, "Open session", "Invalid session file: " + err.errorString());
        return false;
    }
    const QJsonObject o = doc.object();
    QString vcdPath = o["vcd"].toString();
    if (QFileInfo(vcdPath).isRelative()) vcdPath = QFileInfo(path).dir().filePath(vcdPath);
    openVcd(vcdPath, [this, o, path, then] {
        applySession(o);
        sessionPath_ = path;
        if (then) then();
    });
    return true;
}

bool MainWindow::saveSession(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, "Save session", "Cannot write " + path);
        return false;
    }
    f.write(QJsonDocument(sessionJson(QFileInfo(path).absolutePath())).toJson());
    sessionPath_ = path;
    statusBar()->showMessage("Saved " + path, 4000);
    return true;
}
