// The waveform widget: name/value column, ruler, traces, cursor, markers.
// Handles selection, drag-reorder, drops from the signal tree, radix,
// bus expansion and edge navigation.
#pragma once
#include "ValueFormat.h"
#include "VcdData.h"

#include <QList>
#include <QWidget>

#include <map>
#include <memory>
#include <vector>

class QMimeData;
class QScrollBar;
class QFontMetricsF;

// Drag-and-drop format for signal indices ("3,17,42").
inline constexpr const char* kSignalMime = "application/x-edgewise-signals";
QByteArray encodeSignalList(const QList<int>& sigs);
QList<int> decodeSignalList(const QByteArray& bytes);

class WaveView : public QWidget {
    Q_OBJECT
public:
    struct Row {
        int sig = -1;    // index into Data::sigs; -1 makes the row a named spacer
        int bit = -1;    // >= 0: this row shows one bit of the bus `sig`
        Radix radix = Radix::Hex;
        bool expanded = false;
        bool selected = false;
        QString label;   // spacer text (only used for spacers)
        int expr = -1;   // >= 0: row shows expressions()[expr] (sig is then -1)
        bool isSpacer() const { return sig < 0 && expr < 0; }
        bool isExpr() const { return expr >= 0; }
        bool sameSource(const Row& o) const { return sig == o.sig && expr == o.expr; }
    };
    // A custom expression, evaluated into a signal (null if it failed, e.g.
    // a signal it uses is missing after a reload).
    struct Expression {
        QString name;  // optional display name
        QString text;
        std::shared_ptr<const vcd::Signal> sig;
        QString label() const { return name.isEmpty() ? text : name; }
    };
    struct Marker {
        QString name;
        double time = 0;
    };

    explicit WaveView(QWidget* parent = nullptr);

    void setData(std::shared_ptr<const vcd::Data> d);
    const vcd::Data* data() const { return data_.get(); }
    std::shared_ptr<const vcd::Data> sharedData() const { return data_; }

    // rows
    const std::vector<Row>& rows() const { return rows_; }
    void setRows(std::vector<Row> rows);
    void addSignals(const QList<int>& sigs, int insertAt = -1);
    void insertSpacer(int index, const QString& label);  // index < 0 or past the end appends
    void setSpacerLabel(int row, const QString& label);
    void removeSelected();
    void setRadixForSelected(Radix r);
    void toggleExpandSelected();
    void selectAll();
    void moveSelection(int delta);  // select the row delta steps from the current one (Up/Down)
    bool hasSelection() const;

    // expressions
    const std::vector<Expression>& expressions() const { return exprs_; }
    void setExpressions(std::vector<Expression> e);  // call before setRows that reference them
    int addExpression(Expression e, int insertAt = -1);  // appends a selected row; returns the index
    void updateExpression(int i, Expression e);
    QString selectionAsExpression() const;  // selected signals joined by " & "
    int rowAfterSelection() const;          // insertion index below the last selected row, or the end
    // Drag payload when selected rows are dragged out of the view: the rows as
    // expression text (text/plain), e.g. for the expression dialog.
    QMimeData* selectionMimeData() const;

    // time view / cursor
    double viewStart() const { return t0_; }
    double viewEnd() const { return t1_; }
    void setView(double t0, double t1);
    void fit();
    void zoom(double factor);  // around the cursor if visible, else the center
    double cursorTime() const { return cursor_; }
    void setCursorTime(double t, bool ensureVisible = false);
    void centerOn(double t);
    void jumpEdge(bool forward);  // on selected rows, or all rows if none selected

    // markers
    const std::vector<Marker>& markers() const { return markers_; }
    void setMarkers(std::vector<Marker> m);
    void addMarker(double t);
    void addMarkerAtCursor();
    void removeMarker(int i);
    void setMarker(int i, const Marker& m);

    int nameWidth() const { return nameW_; }
    void setNameWidth(int w);

Q_SIGNALS:
    void cursorChanged(double t);
    void markersChanged();
    void rowsChanged();
    void addExpressionRequested(int insertAt, const QString& prefill);
    void editExpressionRequested(int expr);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    struct Batch;
    enum class Drag { None, Pending, Reorder, PanPending, Pan, ZoomPending, Zoom, ResizeNames };

    const vcd::Signal& baseSignal(const Row& r) const;  // the signal or expression, ignoring r.bit
    const vcd::Signal& rowSignal(const Row& r) const;
    void drawTrace(Batch& b, const vcd::Signal& s, const Row& row, float yTop, const QFontMetricsF& fm) const;
    float toX(double t) const;
    double toT(float x) const;
    float waveX0() const;
    float waveX1() const;
    int contentHeight() const;
    int rowAt(int y) const;
    int insertionIndexAt(int y) const;
    int markerAt(int x) const;
    void clampView();
    void zoomAround(double center, double factor);
    void panPixels(float dx);
    void moveSelectedTo(int index);
    void toggleExpand(int row);
    void clearSelection();
    void layoutChildren();
    void syncScrollBars();
    QString rowLabel(const Row& r) const;
    void rowsEdited();
    void startExternalDrag();
    void promptInsertSpacer(int index);
    void promptRenameSpacer(int row);

    std::shared_ptr<const vcd::Data> data_;
    mutable std::map<std::pair<int, int>, std::unique_ptr<vcd::Signal>> bitCache_;
    std::vector<Row> rows_;
    std::vector<Expression> exprs_;
    std::vector<Marker> markers_;
    double t0_ = 0, t1_ = 1, cursor_ = -1;
    int scrollY_ = 0;
    int nameW_ = 300;
    QScrollBar* vbar_;
    QScrollBar* hbar_;
    int vbarW_ = 16, hbarH_ = 16;
    bool syncing_ = false;

    Drag drag_ = Drag::None;
    QPoint pressPos_;
    float lastX_ = 0;
    int pressRow_ = -1, anchorRow_ = -1, dropIndex_ = -1;
    Qt::MouseButton dragButton_ = Qt::NoButton;
};
