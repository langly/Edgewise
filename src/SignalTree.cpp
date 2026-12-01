#include "SignalTree.h"
#include "WaveView.h"  // kSignalMime, encodeSignalList

#include <QHBoxLayout>
#include <QHash>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QTreeView>
#include <QVBoxLayout>

namespace {
constexpr int kSigRole = Qt::UserRole + 1;  // signal index, -1 for scopes

void dedupe(QList<int>& v) {
    QSet<int> seen;
    QList<int> out;
    for (int s : v)
        if (!seen.contains(s)) { seen.insert(s); out << s; }
    v = out;
}
}  // namespace

class SignalTree::Model : public QStandardItemModel {
public:
    using QStandardItemModel::QStandardItemModel;
    QStringList mimeTypes() const override { return {kSignalMime}; }
    QMimeData* mimeData(const QModelIndexList& indexes) const override {
        QList<int> sigs;
        for (const QModelIndex& i : indexes)
            if (i.column() == 0) collect(itemFromIndex(i), sigs);
        dedupe(sigs);
        auto* md = new QMimeData;
        md->setData(kSignalMime, encodeSignalList(sigs));
        return md;
    }

private:
    static void collect(const QStandardItem* it, QList<int>& out) {
        if (!it) return;
        if (int s = it->data(kSigRole).toInt(); s >= 0) out << s;
        for (int r = 0; r < it->rowCount(); ++r) collect(it->child(r), out);
    }
};

SignalTree::SignalTree(QWidget* parent) : QWidget(parent) {
    model_ = new Model(this);
    proxy_ = new QSortFilterProxyModel(this);
    proxy_->setSourceModel(model_);
    proxy_->setRecursiveFilteringEnabled(true);
    proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);

    filter_ = new QLineEdit;
    filter_->setPlaceholderText("Filter signals (wildcards * ?)");
    filter_->setClearButtonEnabled(true);

    view_ = new QTreeView;
    view_->setModel(proxy_);
    view_->setHeaderHidden(true);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setDragEnabled(true);
    view_->setDragDropMode(QAbstractItemView::DragOnly);
    view_->setUniformRowHeights(true);

    auto* add = new QPushButton("Add to view");
    auto* top = new QVBoxLayout(this);
    top->setContentsMargins(4, 4, 4, 4);
    top->addWidget(filter_);
    top->addWidget(view_, 1);
    top->addWidget(add);

    connect(filter_, &QLineEdit::textChanged, this, [this](const QString& text) {
        QString pattern = text.trimmed();
        if (pattern.contains('*') || pattern.contains('?'))
            pattern = QRegularExpression::wildcardToRegularExpression(pattern, QRegularExpression::UnanchoredWildcardConversion);
        else
            pattern = QRegularExpression::escape(pattern);
        proxy_->setFilterRegularExpression(QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption));
        if (!text.isEmpty() && proxy_->rowCount() < 2000) view_->expandAll();
    });
    connect(view_, &QTreeView::doubleClicked, this, [this](const QModelIndex& idx) {
        if (int s = idx.data(kSigRole).toInt(); s >= 0) Q_EMIT addRequested({s});  // scopes just expand
    });
    connect(add, &QPushButton::clicked, this, [this] {
        if (auto s = selectedSignals(); !s.isEmpty()) Q_EMIT addRequested(s);
    });
}

void SignalTree::setData(const vcd::Data* d) {
    model_->clear();
    filter_->clear();
    if (!d) return;
    QHash<QString, QStandardItem*> scopes;
    QFont bold = font();
    bold.setBold(true);

    std::function<QStandardItem*(const QString&)> scopeItem = [&](const QString& path) -> QStandardItem* {
        if (path.isEmpty()) return model_->invisibleRootItem();
        if (auto it = scopes.find(path); it != scopes.end()) return *it;
        const int dot = path.lastIndexOf('.');
        QStandardItem* parent = scopeItem(dot < 0 ? QString() : path.left(dot));
        auto* item = new QStandardItem(dot < 0 ? path : path.mid(dot + 1));
        item->setData(-1, kSigRole);
        item->setEditable(false);
        item->setFont(bold);
        parent->appendRow(item);
        scopes.insert(path, item);
        return item;
    };

    for (size_t i = 0; i < d->sigs.size(); ++i) {
        const vcd::Signal& s = d->sigs[i];
        auto* item = new QStandardItem(QString::fromStdString(s.leaf));
        item->setData(int(i), kSigRole);
        item->setEditable(false);
        item->setToolTip(QString("%1\n%2").arg(QString::fromStdString(s.name),
                                              s.kind == vcd::Kind::Real ? QString("real")
                                                                        : QString("%1 bit(s)").arg(s.width)));
        scopeItem(QString::fromStdString(s.scope))->appendRow(item);
    }
    view_->expandToDepth(d->sigs.size() < 500 ? 2 : 0);
}

void SignalTree::collectVisible(const QModelIndex& idx, QList<int>& out) const {
    if (int s = idx.data(kSigRole).toInt(); s >= 0) out << s;
    for (int r = 0; r < proxy_->rowCount(idx); ++r) collectVisible(proxy_->index(r, 0, idx), out);
}

QList<int> SignalTree::selectedSignals() const {
    QList<int> out;
    for (const QModelIndex& idx : view_->selectionModel()->selectedRows()) collectVisible(idx, out);
    dedupe(out);
    return out;
}
