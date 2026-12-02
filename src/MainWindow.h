#pragma once
#include "Expr.h"
#include "VcdData.h"
#include "SettingsDialog.h"
#include "WaveView.h"

#include <QJsonObject>
#include <QMainWindow>
#include <QPointer>

#include <functional>
#include <memory>

class ExpressionDialog;
class MarkerPanel;
class QLabel;
class QMenu;
class SignalTree;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();

    // Opens a .vcd or a .vcdsession; `then` runs after a successful load.
    void openPath(const QString& path, std::function<void()> then = {});
    void openVcd(const QString& path, std::function<void()> then = {});
    bool openSession(const QString& path, std::function<void()> then = {});
    bool saveSession(const QString& path);
    // Compiles and evaluates (in the background) a custom expression and adds
    // it as a row; returns false if it doesn't compile. `then` runs once added.
    bool addExpression(const QString& name, const QString& text, int insertAt = -1, std::function<void()> then = {});
    WaveView* wave() const { return wave_; }

    // Keyboard shortcuts: every rebindable action plus fixed ones (editable = false).
    std::vector<ShortcutEntry> shortcutEntries() const;
    void setShortcuts(const std::vector<ShortcutEntry>& entries);  // applies and saves overrides in QSettings

    // Recently opened VCD files (absolute paths, newest first), kept in QSettings.
    static constexpr int kMaxRecentVcds = 5;
    QStringList recentVcds() const;
    void addRecentVcd(const QString& path);
    void clearRecentVcds();
    // Off for throwaway runs (--screenshot) so they don't touch the recent list.
    void setRecordRecent(bool on) { recordRecent_ = on; }

private:
    void createActions();
    struct Binding {
        QString id, label, scope;
        QAction* action;
        QList<QKeySequence> defaults;
    };
    QAction* bind(QAction* a, const QString& id, QList<QKeySequence> defaults, const QString& scope = "Window");
    void applySavedShortcuts();
    void openSettings();
    void updateStatus();
    void rebuildRecentMenu();
    QJsonObject sessionJson(const QString& relativeTo) const;
    void applySession(const QJsonObject& o, std::function<void()> then = {});
    void finishApplySession(const QJsonObject& o, std::vector<WaveView::Expression> exprs);

    // Runs `work` on a worker thread behind a cancellable progress dialog.
    void runWithProgress(const QString& label, std::function<void(vcd::Progress*)> work,
                         std::function<void(bool cancelled)> done);
    using ExprJob = std::pair<std::shared_ptr<const vcd::Expr>, QString>;  // compiled (may be null), label
    // Evaluates in the background; `done` gets one signal per job (null if it
    // didn't compile or was cancelled). Dropped if the VCD changes meanwhile.
    void evaluateExpressions(std::vector<ExprJob> jobs,
                             std::function<void(std::vector<std::shared_ptr<const vcd::Signal>>)> done);
    // The expression dialog is non-modal so signals can be dragged into it from
    // the tree. Only one is open at a time; it closes when the VCD changes.
    ExpressionDialog* newExpressionDialog(const QString& title);
    void addExpressionDialog(int insertAt, const QString& prefill);
    void editExpressionDialog(int expr);

    WaveView* wave_;
    SignalTree* tree_;
    MarkerPanel* markerPanel_;
    QLabel* statusInfo_;
    QLabel* statusCursor_;
    QMenu* recentMenu_;
    QString sessionPath_;
    QString loadInfo_;
    bool loading_ = false;
    QPointer<ExpressionDialog> exprDialog_;
    std::vector<Binding> bindings_;
    bool recordRecent_ = true;
};
