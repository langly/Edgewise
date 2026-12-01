// Scope/signal hierarchy with a filter box. Drag items (or whole scopes)
// into the wave view, or double-click / "Add" to append them.
#pragma once
#include "VcdData.h"

#include <QList>
#include <QWidget>

class QLineEdit;
class QModelIndex;
class QSortFilterProxyModel;
class QTreeView;

class SignalTree : public QWidget {
    Q_OBJECT
public:
    explicit SignalTree(QWidget* parent = nullptr);
    void setData(const vcd::Data* d);
    QList<int> selectedSignals() const;  // leaves under the selection that pass the filter

Q_SIGNALS:
    void addRequested(const QList<int>& sigs);

private:
    class Model;
    void collectVisible(const QModelIndex& proxyIndex, QList<int>& out) const;

    Model* model_;
    QSortFilterProxyModel* proxy_;
    QTreeView* view_;
    QLineEdit* filter_;
};
