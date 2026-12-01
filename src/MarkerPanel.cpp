#include "MarkerPanel.h"
#include "WaveView.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QShortcut>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
enum Col { Name, Time, DeltaCursor, DeltaPrev, NCols };
QString signedNum(double v) { return (v > 0 ? "+" : "") + QString::number(v, 'f', 0); }
}  // namespace

MarkerPanel::MarkerPanel(WaveView* wave, QWidget* parent) : QWidget(parent), wave_(wave) {
    table_ = new QTableWidget(0, NCols);
    table_->setHorizontalHeaderLabels({"Marker", "Time", "Cursor - marker", "Delta from previous"});
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->verticalHeader()->hide();
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setToolTip("Double-click a delta cell to jump the cursor to that marker");

    auto* add = new QPushButton("Add at cursor (M)");
    auto* remove = new QPushButton("Remove");
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    auto* top = new QVBoxLayout(this);
    top->setContentsMargins(4, 4, 4, 4);
    top->addWidget(table_, 1);
    top->addLayout(buttons);

    auto removeSelected = [this] {
        const int r = table_->currentRow();
        if (r >= 0) wave_->removeMarker(r);
    };
    connect(add, &QPushButton::clicked, wave_, &WaveView::addMarkerAtCursor);
    connect(remove, &QPushButton::clicked, this, removeSelected);
    auto* del = new QShortcut(QKeySequence::Delete, table_, nullptr, nullptr, Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, removeSelected);

    connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* it) {
        if (updating_) return;
        const int r = it->row();
        if (r < 0 || r >= int(wave_->markers().size())) return;
        WaveView::Marker m = wave_->markers()[size_t(r)];
        if (it->column() == Name && !it->text().trimmed().isEmpty()) m.name = it->text().trimmed();
        if (it->column() == Time) {
            bool ok = false;
            const double t = it->text().toDouble(&ok);
            if (ok && t >= 0) m.time = t;
        }
        wave_->setMarker(r, m);  // re-renders the table (also reverting bad input)
    });
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int r, int c) {
        if (c >= DeltaCursor && r < int(wave_->markers().size()))
            wave_->setCursorTime(wave_->markers()[size_t(r)].time, true);
    });
    connect(wave_, &WaveView::markersChanged, this, &MarkerPanel::refresh);
    connect(wave_, &WaveView::cursorChanged, this, &MarkerPanel::refresh);
    refresh();
}

void MarkerPanel::refresh() {
    updating_ = true;
    const auto& ms = wave_->markers();
    const double cursor = wave_->cursorTime();
    table_->setRowCount(int(ms.size()));
    for (int i = 0; i < int(ms.size()); ++i) {
        auto set = [&](int c, const QString& text, bool editable) {
            auto* it = new QTableWidgetItem(text);
            if (!editable) it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            table_->setItem(i, c, it);
        };
        set(Name, ms[size_t(i)].name, true);
        set(Time, QString::number(ms[size_t(i)].time, 'f', 0), true);
        set(DeltaCursor, cursor >= 0 ? signedNum(cursor - ms[size_t(i)].time) : QString("-"), false);
        set(DeltaPrev, i > 0 ? signedNum(ms[size_t(i)].time - ms[size_t(i - 1)].time) : QString("-"), false);
    }
    updating_ = false;
}
