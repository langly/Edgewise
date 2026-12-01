// Table of markers: editable name/time, delta to cursor and to the previous marker.
#pragma once
#include <QWidget>

class QTableWidget;
class WaveView;

class MarkerPanel : public QWidget {
    Q_OBJECT
public:
    explicit MarkerPanel(WaveView* wave, QWidget* parent = nullptr);

private:
    void refresh();
    WaveView* wave_;
    QTableWidget* table_;
    bool updating_ = false;
};
