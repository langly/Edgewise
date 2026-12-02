// Settings window. Currently one tab: keyboard shortcuts, two per action
// (main + alternate), with conflict detection and "Restore Defaults".
#pragma once
#include <QDialog>
#include <QKeySequence>
#include <QList>

#include <vector>

class QKeySequenceEdit;
class QLabel;
class QPushButton;
class QTableWidget;

struct ShortcutEntry {
    QString id;     // stable key for QSettings, e.g. "nextEdge"
    QString label;  // "Next Edge"
    QString scope;  // "Window", "Wave view" or another widget name; shortcuts only clash when scopes overlap
    QList<QKeySequence> current;
    QList<QKeySequence> defaults;
    bool editable = true;  // false: fixed binding, shown for reference
};

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(std::vector<ShortcutEntry> entries, QWidget* parent = nullptr);

    std::vector<ShortcutEntry> entries() const;  // with the edited shortcuts
    void restoreDefaults();

    // for tests
    void setShortcut(int row, int slot, const QKeySequence& key);
    QString conflictText() const;
    bool canAccept() const;

    static constexpr int kSlots = 2;

private:
    void edited(int row, int slot);
    void checkConflicts();
    void setRow(int row, const QList<QKeySequence>& keys);

    std::vector<ShortcutEntry> entries_;
    std::vector<bool> touched_;  // untouched rows keep their full list (may hold more than kSlots)
    std::vector<std::vector<QKeySequenceEdit*>> edits_;
    QTableWidget* table_;
    QLabel* conflicts_;
    QPushButton* ok_;
    bool updating_ = false;
};
