#include "MainWindow.h"

#include "ExpressionDialog.h"
#include "SettingsDialog.h"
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
    connect(wave_, &WaveView::addExpressionRequested, this, &MainWindow::addExpressionDialog);
    connect(wave_, &WaveView::editExpressionRequested, this, &MainWindow::editExpressionDialog);

    createActions();
    setWindowTitle("Edgewise");
    updateStatus();
}

void MainWindow::createActions() {
    // Single-key shortcuts only fire while the wave view has focus, so they
    // don't steal keys from the filter box or the marker table.
    // Every shortcut goes through bind() so the Settings window can list and change it.
    auto waveAction = [this](QMenu* menu, const QString& id, const QString& text, QList<QKeySequence> keys, auto fn) {
        QAction* a = menu ? menu->addAction(text, this, fn) : new QAction(text, this);
        if (!menu) connect(a, &QAction::triggered, this, fn);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        wave_->addAction(a);
        return bind(a, id, std::move(keys), "Wave view");
    };
    auto stdKeys = [](QKeySequence::StandardKey k) {
        QList<QKeySequence> keys;
        for (const QKeySequence& seq : QKeySequence::keyBindings(k))
            if (seq[0].key() < Qt::Key_Back) keys << seq;  // skip dedicated media/launch keys (Open, Save, Refresh...)
        return keys;
    };

    QMenu* file = menuBar()->addMenu("&File");
    QAction* openVcdA = file->addAction("&Open VCD...", this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Open VCD", {}, "VCD files (*.vcd);;All files (*)");
        if (!p.isEmpty()) openVcd(p);
    });
    bind(openVcdA, "openVcd", stdKeys(QKeySequence::Open));
    recentMenu_ = file->addMenu("Open &Recent");
    recentMenu_->setObjectName("recentMenu");
    connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentMenu);
    rebuildRecentMenu();  // so the submenu starts out enabled/disabled correctly
    QAction* reloadA = file->addAction("&Reload VCD", this, [this] {
        if (!wave_->data()) return;
        const QJsonObject state = sessionJson({});
        openVcd(wave_->data()->path, [this, state] { applySession(state); });
    });
    bind(reloadA, "reloadVcd", stdKeys(QKeySequence::Refresh));
    file->addSeparator();
    QAction* openSessA = file->addAction("Open &Session...", this, [this] {
        const QString p = QFileDialog::getOpenFileName(this, "Open session", {}, "VCD sessions (*.vcdsession);;All files (*)");
        if (!p.isEmpty()) openSession(p);
    });
    bind(openSessA, "openSession", {QKeySequence("Ctrl+Shift+O")});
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
    bind(saveA, "saveSession", stdKeys(QKeySequence::Save));
    bind(file->addAction("Save Session &As...", this, saveAs), "saveSessionAs", {QKeySequence("Ctrl+Shift+S")});
    file->addSeparator();
    QAction* settingsA = file->addAction("Se&ttings...", this, &MainWindow::openSettings);
    settingsA->setMenuRole(QAction::PreferencesRole);  // macOS: application menu > Settings...
    QList<QKeySequence> prefKeys = stdKeys(QKeySequence::Preferences);  // Cmd+, on macOS
    if (prefKeys.isEmpty()) prefKeys << QKeySequence("Ctrl+,");           // no platform default elsewhere
    bind(settingsA, "settings", prefKeys);
    file->addSeparator();
    bind(file->addAction("&Quit", this, &QWidget::close), "quit", stdKeys(QKeySequence::Quit));

    QMenu* view = menuBar()->addMenu("&View");
    // '=' is an unshifted alias for '+'
    QAction* zin = waveAction(view, "zoomIn", "Zoom &In", {QKeySequence("+"), QKeySequence("=")}, [this] { wave_->zoom(0.5); });
    QAction* zout = waveAction(view, "zoomOut", "Zoom &Out", {QKeySequence("-")}, [this] { wave_->zoom(2.0); });
    QAction* zfit = waveAction(view, "zoomFit", "Zoom to &Fit", {QKeySequence("F")}, [this] { wave_->fit(); });
    view->addSeparator();
    QMenu* radix = view->addMenu("&Radix (selected rows)");
    radix->addAction("Hex", this, [this] { wave_->setRadixForSelected(Radix::Hex); });
    radix->addAction("Unsigned decimal", this, [this] { wave_->setRadixForSelected(Radix::Dec); });
    radix->addAction("Signed decimal", this, [this] { wave_->setRadixForSelected(Radix::Signed); });
    radix->addAction("Binary", this, [this] { wave_->setRadixForSelected(Radix::Bin); });
    waveAction(view, "expand", "&Expand / Collapse Bits", {QKeySequence("E")}, [this] { wave_->toggleExpandSelected(); });
    waveAction(view, "removeRows", "Re&move Selected Rows", stdKeys(QKeySequence::Delete), [this] { wave_->removeSelected(); });
    waveAction(view, "selectAll", "Select &All Rows", stdKeys(QKeySequence::SelectAll), [this] { wave_->selectAll(); });
    // not in a menu: only reachable by key (and listed in Settings)
    waveAction(nullptr, "selectPrevRow", "Select Previous Row", {QKeySequence(Qt::Key_Up)}, [this] { wave_->moveSelection(-1); });
    waveAction(nullptr, "selectNextRow", "Select Next Row", {QKeySequence(Qt::Key_Down)}, [this] { wave_->moveSelection(1); });
    view->addSeparator();
    bind(view->addAction("Add E&xpression...", this,
                         [this] { addExpressionDialog(wave_->rowAfterSelection(), wave_->selectionAsExpression()); }),
         "addExpression", {QKeySequence("Ctrl+Shift+E")});

    QMenu* nav = menuBar()->addMenu("&Navigate");
    QAction* prev = waveAction(nav, "prevEdge", "&Previous Edge", {QKeySequence(Qt::Key_Left), QKeySequence("<")},
                               [this] { wave_->jumpEdge(false); });
    QAction* next = waveAction(nav, "nextEdge", "&Next Edge", {QKeySequence(Qt::Key_Right), QKeySequence(">")},
                               [this] { wave_->jumpEdge(true); });
    QAction* mark = waveAction(nav, "addMarker", "Add &Marker at Cursor", {QKeySequence("M")}, [this] { wave_->addMarkerAtCursor(); });
    QAction* gotoA = nav->addAction("&Go to Time...", this, [this] {
        if (!wave_->data()) return;
        bool ok = false;
        const QString s = QInputDialog::getText(this, "Go to time", "Time:", QLineEdit::Normal,
                                                QString::number(std::max(0.0, wave_->cursorTime()), 'f', 0), &ok);
        const double t = s.toDouble(&ok);
        if (ok && t >= 0) wave_->setCursorTime(t, true);
    });
    bind(gotoA, "gotoTime", {QKeySequence("Ctrl+G")});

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

    applySavedShortcuts();
}

// ---------------------------------------------------------------- shortcuts

namespace {
const char* const kShortcutGroup = "shortcuts";
QStringList toStrings(const QList<QKeySequence>& keys) {
    QStringList out;
    for (const auto& k : keys) out << k.toString(QKeySequence::PortableText);
    return out;
}
QList<QKeySequence> fromStrings(const QStringList& strings) {
    QList<QKeySequence> out;
    for (const auto& s : strings)
        if (QKeySequence k(s, QKeySequence::PortableText); !k.isEmpty()) out << k;
    return out;
}
}  // namespace

QAction* MainWindow::bind(QAction* a, const QString& id, QList<QKeySequence> defaults, const QString& scope) {
    a->setObjectName(id);
    a->setShortcuts(defaults);
    QString label = a->text();
    label.remove('&');
    if (label.endsWith("...")) label.chop(3);
    bindings_.push_back({id, label, scope, a, std::move(defaults)});
    return a;
}

void MainWindow::applySavedShortcuts() {
    QSettings st;
    st.beginGroup(kShortcutGroup);
    for (const Binding& b : bindings_)
        if (st.contains(b.id)) b.action->setShortcuts(fromStrings(st.value(b.id).toStringList()));
}

std::vector<ShortcutEntry> MainWindow::shortcutEntries() const {
    std::vector<ShortcutEntry> out;
    for (const Binding& b : bindings_) out.push_back({b.id, b.label, b.scope, b.action->shortcuts(), b.defaults, true});
    // fixed keys handled inside widgets, listed for reference
    out.push_back({"cancelZoom", "Cancel zoom box (while dragging)", "Wave view", {QKeySequence(Qt::Key_Escape)}, {}, false});
    out.push_back({"removeMarker", "Remove selected marker", "Marker table", QKeySequence::keyBindings(QKeySequence::Delete), {}, false});
    return out;
}

void MainWindow::setShortcuts(const std::vector<ShortcutEntry>& entries) {
    QSettings st;
    st.beginGroup(kShortcutGroup);
    for (const ShortcutEntry& e : entries) {
        auto it = std::find_if(bindings_.begin(), bindings_.end(), [&](const Binding& b) { return b.id == e.id; });
        if (it == bindings_.end()) continue;  // fixed entry
        it->action->setShortcuts(e.current);
        if (e.current == it->defaults) st.remove(e.id);  // only overrides are stored
        else st.setValue(e.id, toStrings(e.current));
    }
}

void MainWindow::openSettings() {
    SettingsDialog dlg(shortcutEntries(), this);
    if (dlg.exec() == QDialog::Accepted) setShortcuts(dlg.entries());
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

void MainWindow::runWithProgress(const QString& label, std::function<void(vcd::Progress*)> work,
                                 std::function<void(bool cancelled)> done) {
    loading_ = true;
    auto progress = std::make_shared<vcd::Progress>();
    QThread* worker = QThread::create([progress, work = std::move(work)] { work(progress.get()); });
    auto* dlg = new QProgressDialog(label, "Cancel", 0, 1000, this);
    dlg->setWindowModality(Qt::WindowModal);
    dlg->setMinimumDuration(400);
    dlg->setAutoClose(false);
    dlg->setAutoReset(false);
    auto* poll = new QTimer(dlg);
    connect(poll, &QTimer::timeout, dlg, [=] { dlg->setValue(progress->permille.load()); });
    poll->start(50);
    connect(dlg, &QProgressDialog::canceled, this, [progress] { progress->cancel = true; });

    connect(worker, &QThread::finished, this, [=, done = std::move(done)] {
        dlg->deleteLater();
        worker->deleteLater();
        loading_ = false;
        done(progress->cancel);
    });
    worker->start();
}

void MainWindow::openVcd(const QString& path, std::function<void()> then) {
    if (loading_) return;
    auto result = std::make_shared<std::shared_ptr<vcd::Data>>();
    auto error = std::make_shared<QString>();
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();

    runWithProgress(
        "Loading " + QFileInfo(path).fileName() + "...",
        [=](vcd::Progress* progress) { *result = vcd::parse(path, progress, error.get()); },
        [=](bool cancelled) {
            if (!*result) {
                if (!cancelled) QMessageBox::warning(this, "Load failed", *error);
                return;
            }
            const qint64 ms = clock->elapsed();
            std::shared_ptr<const vcd::Data> d = std::move(*result);
            if (exprDialog_) exprDialog_->close();  // it was built against the old data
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
}

void MainWindow::evaluateExpressions(std::vector<ExprJob> jobs,
                                     std::function<void(std::vector<std::shared_ptr<const vcd::Signal>>)> done) {
    std::shared_ptr<const vcd::Data> data = wave_->sharedData();
    if (!data || loading_) return;
    auto results = std::make_shared<std::vector<std::shared_ptr<const vcd::Signal>>>(jobs.size());
    runWithProgress(
        jobs.size() == 1 ? "Evaluating " + jobs[0].second + "..." : QString("Evaluating %1 expressions...").arg(jobs.size()),
        [=](vcd::Progress* progress) {
            for (size_t i = 0; i < jobs.size() && !progress->cancel; ++i)
                if (jobs[i].first) (*results)[i] = vcd::evaluateExpr(*jobs[i].first, *data, jobs[i].second.toStdString(), progress);
        },
        [=](bool cancelled) {
            if (wave_->sharedData() != data) return;  // VCD was reloaded meanwhile
            if (cancelled) std::fill(results->begin(), results->end(), nullptr);
            done(*results);
        });
}

bool MainWindow::addExpression(const QString& name, const QString& text, int insertAt, std::function<void()> then) {
    const vcd::Data* d = wave_->data();
    if (!d) return false;
    auto compiled = vcd::compileExpr(text, *d, nullptr);
    if (!compiled) return false;
    WaveView::Expression e{name, text, nullptr};
    evaluateExpressions({{compiled, e.label()}}, [this, e, insertAt, then](auto sigs) mutable {
        if (!sigs[0]) return;
        e.sig = sigs[0];
        wave_->addExpression(e, insertAt);
        if (then) then();
    });
    return true;
}

ExpressionDialog* MainWindow::newExpressionDialog(const QString& title) {
    if (exprDialog_) {  // already open: bring it forward instead of stacking another
        exprDialog_->raise();
        exprDialog_->activateWindow();
        return nullptr;
    }
    auto* dlg = new ExpressionDialog(wave_->sharedData(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(title);
    exprDialog_ = dlg;
    return dlg;
}

void MainWindow::addExpressionDialog(int insertAt, const QString& prefill) {
    if (!wave_->data() || loading_) return;
    ExpressionDialog* dlg = newExpressionDialog("Add expression");
    if (!dlg) return;
    dlg->setText(prefill);
    connect(dlg, &QDialog::accepted, this, [this, dlg, insertAt] { addExpression(dlg->name(), dlg->text(), insertAt); });
    dlg->show();
}

void MainWindow::editExpressionDialog(int i) {
    if (!wave_->data() || loading_ || i < 0 || i >= int(wave_->expressions().size())) return;
    ExpressionDialog* dlg = newExpressionDialog("Edit expression");
    if (!dlg) return;
    const WaveView::Expression& old = wave_->expressions()[size_t(i)];
    dlg->setName(old.name);
    dlg->setText(old.text);
    connect(dlg, &QDialog::accepted, this, [this, dlg, i] {
        if (!dlg->compiled() || i >= int(wave_->expressions().size())) return;
        WaveView::Expression e{dlg->name(), dlg->text(), nullptr};
        evaluateExpressions({{dlg->compiled(), e.label()}}, [this, e, i](auto sigs) mutable {
            if (!sigs[0]) return;
            e.sig = sigs[0];
            wave_->updateExpression(i, e);
        });
    });
    dlg->show();
}

QJsonObject MainWindow::sessionJson(const QString& relativeTo) const {
    QJsonObject o;
    const vcd::Data* d = wave_->data();
    if (!d) return o;
    o["version"] = 2;
    o["vcd"] = relativeTo.isEmpty() ? d->path : QDir(relativeTo).relativeFilePath(d->path);
    o["view"] = QJsonObject{{"start", wave_->viewStart()}, {"end", wave_->viewEnd()}};
    o["cursor"] = wave_->cursorTime();
    o["nameWidth"] = wave_->nameWidth();
    QJsonArray markers;
    for (const auto& m : wave_->markers()) markers.append(QJsonObject{{"name", m.name}, {"time", m.time}});
    o["markers"] = markers;
    QJsonArray rows, exprs;
    QHash<int, int> exprIndex;  // view expression index -> saved index (only referenced ones are saved)
    for (const auto& r : wave_->rows()) {
        if (r.isSpacer()) {
            rows.append(QJsonObject{{"spacer", r.label}});
            continue;
        }
        if (r.isExpr()) {
            if (!exprIndex.contains(r.expr)) {
                const auto& e = wave_->expressions()[size_t(r.expr)];
                exprIndex.insert(r.expr, int(exprs.size()));
                exprs.append(QJsonObject{{"name", e.name}, {"expr", e.text}});
            }
            rows.append(QJsonObject{{"expression", exprIndex[r.expr]},
                                    {"bit", r.bit},
                                    {"radix", radixName(r.radix)},
                                    {"expanded", r.expanded}});
            continue;
        }
        rows.append(QJsonObject{{"signal", QString::fromStdString(d->sigs[size_t(r.sig)].name)},
                                {"bit", r.bit},
                                {"radix", radixName(r.radix)},
                                {"expanded", r.expanded}});
    }
    o["rows"] = rows;
    if (!exprs.isEmpty()) o["expressions"] = exprs;
    return o;
}

void MainWindow::applySession(const QJsonObject& o, std::function<void()> then) {
    const vcd::Data* d = wave_->data();
    if (!d) return;
    const QJsonArray saved = o["expressions"].toArray();
    if (saved.isEmpty()) {
        finishApplySession(o, {});
        if (then) then();
        return;
    }
    // Expressions are re-evaluated against the (possibly re-simulated) dump.
    std::vector<WaveView::Expression> exprs;
    std::vector<ExprJob> jobs;
    for (const QJsonValue& v : saved) {
        WaveView::Expression e{v["name"].toString(), v["expr"].toString(), nullptr};
        jobs.push_back({vcd::compileExpr(e.text, *d, nullptr), e.label()});
        exprs.push_back(e);
    }
    evaluateExpressions(std::move(jobs), [this, o, exprs, then](auto sigs) mutable {
        for (size_t i = 0; i < exprs.size(); ++i) exprs[i].sig = sigs[i];
        finishApplySession(o, std::move(exprs));
        if (then) then();
    });
}

void MainWindow::finishApplySession(const QJsonObject& o, std::vector<WaveView::Expression> exprs) {
    const vcd::Data* d = wave_->data();
    if (!d) return;
    int failedExprs = int(std::count_if(exprs.begin(), exprs.end(), [](const auto& e) { return !e.sig; }));
    wave_->setExpressions(exprs);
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
        if (r.contains("expression")) {
            const int ex = r["expression"].toInt(-1);
            if (ex < 0 || ex >= int(exprs.size()) || !exprs[size_t(ex)].sig) continue;  // counted in failedExprs
            rows.push_back({-1, r["bit"].toInt(-1), radixFromName(r["radix"].toString()), r["expanded"].toBool(), false, {}, ex});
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
    QStringList problems;
    if (missing) problems << QString("%1 signal(s) from the session were not found in the VCD").arg(missing);
    if (failedExprs) problems << QString("%1 expression(s) could not be evaluated").arg(failedExprs);
    if (!problems.isEmpty()) statusBar()->showMessage(problems.join("; "), 8000);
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
        sessionPath_ = path;
        applySession(o, then);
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
