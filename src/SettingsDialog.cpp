#include "SettingsDialog.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
bool scopesOverlap(const QString& a, const QString& b) { return a == b || a == "Window" || b == "Window"; }
}

SettingsDialog::SettingsDialog(std::vector<ShortcutEntry> entries, QWidget* parent)
    : QDialog(parent), entries_(std::move(entries)), touched_(entries_.size(), false) {
    setWindowTitle("Settings");
    resize(640, 560);

    table_ = new QTableWidget(int(entries_.size()), 2 + kSlots);
    table_->setHorizontalHeaderLabels({"Action", "Active in", "Shortcut", "Alternate"});
    table_->verticalHeader()->hide();
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    for (int c = 2; c < 2 + kSlots; ++c) table_->setColumnWidth(c, 150);

    edits_.resize(entries_.size());
    for (int r = 0; r < int(entries_.size()); ++r) {
        const ShortcutEntry& e = entries_[size_t(r)];
        auto* name = new QTableWidgetItem(e.label);
        auto* scope = new QTableWidgetItem(e.scope);
        if (!e.editable) {
            name->setToolTip("Fixed shortcut");
            name->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
        }
        table_->setItem(r, 0, name);
        table_->setItem(r, 1, scope);
        for (int s = 0; s < kSlots; ++s) {
            auto* edit = new QKeySequenceEdit;
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
            edit->setClearButtonEnabled(e.editable);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
            edit->setMaximumSequenceLength(1);
#endif
            edit->setEnabled(e.editable);
            connect(edit, &QKeySequenceEdit::keySequenceChanged, this, [this, r, s] { edited(r, s); });
            edits_[size_t(r)].push_back(edit);
            table_->setCellWidget(r, 2 + s, edit);
        }
        setRow(r, e.current);
    }

    conflicts_ = new QLabel;
    conflicts_->setWordWrap(true);
    conflicts_->setStyleSheet("color: #e06c6c");
    auto* hint = new QLabel("Click a shortcut field and press the new key. Single-key shortcuts in the wave view "
                            "only work while it has focus.");
    hint->setWordWrap(true);
    hint->setEnabled(false);

    auto* keysTab = new QWidget;
    auto* keysLay = new QVBoxLayout(keysTab);
    keysLay->addWidget(table_);
    keysLay->addWidget(conflicts_);
    keysLay->addWidget(hint);
    auto* tabs = new QTabWidget;
    tabs->addTab(keysTab, "Keyboard Shortcuts");

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, &SettingsDialog::restoreDefaults);

    auto* lay = new QVBoxLayout(this);
    lay->addWidget(tabs);
    lay->addWidget(buttons);
    checkConflicts();
}

void SettingsDialog::setRow(int row, const QList<QKeySequence>& keys) {
    updating_ = true;
    for (int s = 0; s < kSlots; ++s) edits_[size_t(row)][size_t(s)]->setKeySequence(s < keys.size() ? keys[s] : QKeySequence());
    updating_ = false;
}

void SettingsDialog::edited(int row, int slot) {
    if (updating_) return;
    QKeySequenceEdit* edit = edits_[size_t(row)][size_t(slot)];
    const QKeySequence seq = edit->keySequence();
    if (seq.count() > 1) {  // only single-chord shortcuts (older Qt can't limit the length)
        updating_ = true;
        edit->setKeySequence(QKeySequence(seq[0]));
        updating_ = false;
    }
    touched_[size_t(row)] = true;
    checkConflicts();
}

void SettingsDialog::setShortcut(int row, int slot, const QKeySequence& key) {
    edits_[size_t(row)][size_t(slot)]->setKeySequence(key);  // emits keySequenceChanged -> edited()
}

void SettingsDialog::restoreDefaults() {
    for (int r = 0; r < int(entries_.size()); ++r) {
        if (!entries_[size_t(r)].editable) continue;
        entries_[size_t(r)].current = entries_[size_t(r)].defaults;
        touched_[size_t(r)] = false;
        setRow(r, entries_[size_t(r)].defaults);
    }
    checkConflicts();
}

std::vector<ShortcutEntry> SettingsDialog::entries() const {
    std::vector<ShortcutEntry> out = entries_;
    for (size_t r = 0; r < out.size(); ++r) {
        if (!touched_[r] || !out[r].editable) continue;
        out[r].current.clear();
        for (QKeySequenceEdit* e : edits_[r])
            if (!e->keySequence().isEmpty() && !out[r].current.contains(e->keySequence())) out[r].current << e->keySequence();
    }
    return out;
}

void SettingsDialog::checkConflicts() {
    const std::vector<ShortcutEntry> now = entries();
    QStringList problems;
    std::vector<std::vector<bool>> bad(now.size(), std::vector<bool>(kSlots, false));
    for (size_t a = 0; a < now.size(); ++a)
        for (size_t b = a + 1; b < now.size(); ++b) {
            if (!scopesOverlap(now[a].scope, now[b].scope)) continue;
            for (const QKeySequence& k : now[a].current) {
                if (!now[b].current.contains(k)) continue;
                problems << QString("%1 is used by both \"%2\" and \"%3\".")
                                .arg(k.toString(QKeySequence::NativeText), now[a].label, now[b].label);
                for (size_t r : {a, b})
                    for (int s = 0; s < kSlots; ++s)
                        if (edits_[r][size_t(s)]->keySequence() == k) bad[r][size_t(s)] = true;
            }
        }
    for (size_t r = 0; r < now.size(); ++r)
        for (int s = 0; s < kSlots; ++s)
            edits_[r][size_t(s)]->setStyleSheet(bad[r][size_t(s)] ? "QKeySequenceEdit, QLineEdit { border: 1px solid #e06c6c; }" : "");
    conflicts_->setText(problems.join("\n"));
    conflicts_->setVisible(!problems.isEmpty());
    ok_->setEnabled(problems.isEmpty());
}

QString SettingsDialog::conflictText() const { return conflicts_->text(); }
bool SettingsDialog::canAccept() const { return ok_->isEnabled(); }
