#include "WaveView.h"

#include "Expr.h"

#include <QContextMenuEvent>
#include <QDrag>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr int kRulerH = 26, kRowH = 24, kPad = 4, kHScale = 1000000;

namespace col {
const QColor bg(24, 26, 30), rowAlt(29, 32, 37), nameBg(20, 22, 26), selName(44, 68, 108),
    selWave(34, 42, 56), text(222, 224, 230), dim(140, 146, 158), wave(80, 220, 120),
    bus(100, 180, 255), x(240, 80, 80), xfill(105, 32, 32), z(240, 200, 60), busy(60, 140, 95),
    cursor(255, 255, 255), ruler(38, 42, 50), grid(44, 48, 58), drop(255, 170, 0), spacer(150, 175, 215),
    zoom(120, 190, 255), zoomFill(120, 190, 255, 40);
}
const QColor kMarkerColors[] = {{255, 140, 0}, {255, 90, 200}, {0, 220, 220}, {180, 140, 255}, {255, 255, 110}};

QColor markerColor(int i) { return kMarkerColors[i % 5]; }

double niceStep(double raw) {
    double p = std::pow(10.0, std::floor(std::log10(raw)));
    double m = raw / p;
    return (m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10) * p;
}

QString fmtTime(double t) { return QString::number(t, 'f', 0); }

// Last index j >= i with v[j] <= t (or i if none). Galloping search from i:
// cheap and cache-friendly when consecutive lookups move forward a little.
size_t gallop(const std::vector<uint64_t>& v, size_t i, uint64_t t) {
    size_t lo = i, step = 1, hi = i + 1;
    while (hi < v.size() && v[hi] <= t) {
        lo = hi;
        step *= 2;
        hi = lo + step;
    }
    hi = std::min(hi, v.size());
    return size_t(std::upper_bound(v.begin() + lo + 1, v.begin() + hi, t) - v.begin()) - 1;
}
}  // namespace

QByteArray encodeSignalList(const QList<int>& sigs) {
    QStringList parts;
    for (int s : sigs) parts << QString::number(s);
    return parts.join(',').toLatin1();
}

QList<int> decodeSignalList(const QByteArray& bytes) {
    QList<int> out;
    for (const QByteArray& p : bytes.split(',')) {
        bool ok = false;
        const int v = p.toInt(&ok);
        if (ok) out << v;
    }
    return out;
}

struct WaveView::Batch {
    QVector<QLineF> wave, bus, x, z, spacer;
    QVector<QRectF> busy, xfill;
    struct Label { QPointF pos; QString text; };
    QVector<Label> labels;
};

WaveView::WaveView(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setAcceptDrops(true);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(500, 200);
    vbar_ = new QScrollBar(Qt::Vertical, this);
    hbar_ = new QScrollBar(Qt::Horizontal, this);
    layoutChildren();
    connect(vbar_, &QScrollBar::valueChanged, this, [this](int v) {
        if (syncing_) return;
        scrollY_ = v;
        update();
    });
    connect(hbar_, &QScrollBar::valueChanged, this, [this](int v) {
        if (syncing_ || !data_) return;
        const double end = std::max<double>(double(data_->endTime), 1.0), span = t1_ - t0_;
        t0_ = v / double(kHScale) * end;
        t1_ = t0_ + span;
        clampView();
        update();
    });
}

// ---------------------------------------------------------------- data/rows

void WaveView::setData(std::shared_ptr<const vcd::Data> d) {
    data_ = std::move(d);
    bitCache_.clear();
    rows_.clear();
    exprs_.clear();
    markers_.clear();
    cursor_ = -1;
    scrollY_ = 0;
    fit();
    Q_EMIT markersChanged();
    Q_EMIT cursorChanged(cursor_);
    rowsEdited();
}

const vcd::Signal& WaveView::baseSignal(const Row& r) const {
    if (r.isExpr()) return *exprs_[size_t(r.expr)].sig;
    return data_->sigs[size_t(r.sig)];
}

const vcd::Signal& WaveView::rowSignal(const Row& r) const {
    const vcd::Signal& s = baseSignal(r);
    if (r.bit < 0) return s;
    auto& slot = bitCache_[{r.isExpr() ? -(r.expr + 2) : r.sig, r.bit}];  // expressions use negative keys
    if (!slot) slot = std::make_unique<vcd::Signal>(vcd::extractBit(s, r.bit));
    return *slot;
}

void WaveView::rowsEdited() {
    Q_EMIT rowsChanged();
    update();
}

void WaveView::setRows(std::vector<Row> rows) {
    if (!data_) return;
    rows_.clear();
    for (auto& r : rows) {
        if (r.isSpacer()) {
            rows_.push_back(Row{-1, -1, Radix::Hex, false, r.selected, r.label});
            continue;
        }
        if (r.isExpr() ? (size_t(r.expr) >= exprs_.size() || !exprs_[size_t(r.expr)].sig)
                       : size_t(r.sig) >= data_->sigs.size())
            continue;
        if (r.bit >= baseSignal(r).width) continue;
        rows_.push_back(r);
    }
    rowsEdited();
}

void WaveView::addSignals(const QList<int>& sigs, int insertAt) {
    if (!data_) return;
    clearSelection();
    std::vector<Row> add;
    for (int s : sigs)
        if (s >= 0 && size_t(s) < data_->sigs.size()) add.push_back(Row{s, -1, Radix::Hex, false, true, {}});
    if (insertAt < 0 || insertAt > int(rows_.size())) insertAt = int(rows_.size());
    rows_.insert(rows_.begin() + insertAt, add.begin(), add.end());
    rowsEdited();
}

void WaveView::setExpressions(std::vector<Expression> e) {
    exprs_ = std::move(e);
    bitCache_.clear();
}

int WaveView::addExpression(Expression e, int insertAt) {
    if (!data_ || !e.sig) return -1;
    exprs_.push_back(std::move(e));
    const int idx = int(exprs_.size()) - 1;
    clearSelection();
    if (insertAt < 0 || insertAt > int(rows_.size())) insertAt = int(rows_.size());
    Row r;
    r.expr = idx;
    r.selected = true;
    rows_.insert(rows_.begin() + insertAt, r);
    anchorRow_ = insertAt;
    rowsEdited();
    return idx;
}

void WaveView::updateExpression(int i, Expression e) {
    if (i < 0 || i >= int(exprs_.size()) || !e.sig) return;
    const bool widthChanged = !exprs_[size_t(i)].sig || exprs_[size_t(i)].sig->width != e.sig->width;
    exprs_[size_t(i)] = std::move(e);
    bitCache_.clear();
    if (widthChanged) {  // bit rows no longer match: collapse
        rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [i](const Row& r) { return r.expr == i && r.bit >= 0; }),
                    rows_.end());
        for (auto& r : rows_)
            if (r.expr == i) r.expanded = false;
    }
    rowsEdited();
}

QString WaveView::selectionAsExpression() const {
    QStringList parts;
    if (!data_) return {};
    for (const auto& r : rows_) {
        if (!r.selected || r.isSpacer()) continue;
        QString ref = r.isExpr() ? "(" + exprs_[size_t(r.expr)].text + ")" : vcd::exprReference(*data_, r.sig);
        if (r.bit >= 0) ref += QString("[%1]").arg(r.bit);
        parts << ref;
    }
    return parts.join(" & ");
}

QMimeData* WaveView::selectionMimeData() const {
    const QString text = selectionAsExpression();
    if (text.isEmpty()) return nullptr;
    auto* mime = new QMimeData;
    mime->setText(text);
    return mime;
}

void WaveView::startExternalDrag() {
    drag_ = Drag::None;  // QDrag::exec swallows the release, so end the reorder now
    dropIndex_ = -1;
    update();
    QMimeData* mime = selectionMimeData();
    if (!mime) return;  // only spacers selected
    // small label under the pointer showing what will be dropped
    const QFontMetrics fm(font());
    const QString label = fm.elidedText(mime->text(), Qt::ElideRight, 400);
    const qreal dpr = devicePixelRatioF();
    QPixmap pix(QSize(fm.horizontalAdvance(label) + 12, fm.height() + 6) * dpr);
    pix.setDevicePixelRatio(dpr);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(palette().color(QPalette::Highlight));
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(0, 0, pix.width() / dpr, pix.height() / dpr), 4, 4);
    p.setPen(palette().color(QPalette::HighlightedText));
    p.setFont(font());
    p.drawText(QRectF(6, 3, fm.horizontalAdvance(label) + 1, fm.height()), label);
    p.end();
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(pix);
    drag->setHotSpot(QPoint(-8, -8));
    drag->exec(Qt::CopyAction);
}

int WaveView::rowAfterSelection() const {
    for (int i = int(rows_.size()) - 1; i >= 0; --i)
        if (rows_[size_t(i)].selected) return i + 1;
    return int(rows_.size());
}

void WaveView::insertSpacer(int index, const QString& label) {
    if (!data_) return;
    clearSelection();
    if (index < 0 || index > int(rows_.size())) index = int(rows_.size());
    rows_.insert(rows_.begin() + index, Row{-1, -1, Radix::Hex, false, true, label});
    anchorRow_ = index;
    rowsEdited();
}

void WaveView::setSpacerLabel(int row, const QString& label) {
    if (row < 0 || row >= int(rows_.size()) || !rows_[size_t(row)].isSpacer()) return;
    rows_[size_t(row)].label = label;
    rowsEdited();
}

void WaveView::promptInsertSpacer(int index) {
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Add spacer", "Spacer name:", QLineEdit::Normal, "", &ok);
    if (ok) insertSpacer(index, name.trimmed());
}

void WaveView::promptRenameSpacer(int row) {
    if (row < 0 || row >= int(rows_.size()) || !rows_[size_t(row)].isSpacer()) return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Rename spacer", "Spacer name:", QLineEdit::Normal,
                                               rows_[size_t(row)].label, &ok);
    if (ok) setSpacerLabel(row, name.trimmed());
}

void WaveView::removeSelected() {
    rows_.erase(std::remove_if(rows_.begin(), rows_.end(), [](const Row& r) { return r.selected; }), rows_.end());
    anchorRow_ = -1;
    rowsEdited();
}

void WaveView::setRadixForSelected(Radix r) {
    for (auto& row : rows_)
        if (row.selected) row.radix = r;
    rowsEdited();
}

void WaveView::toggleExpand(int row) {
    if (row < 0 || row >= int(rows_.size())) return;
    const Row r = rows_[size_t(row)];
    if (r.isSpacer()) return;
    const vcd::Signal& s = baseSignal(r);
    if (r.bit >= 0 || s.kind != vcd::Kind::Bits || s.width < 2) return;
    if (r.expanded) {
        rows_[size_t(row)].expanded = false;
        rows_.erase(std::remove_if(rows_.begin(), rows_.end(),
                                   [&](const Row& x) { return x.sameSource(r) && x.bit >= 0; }),
                    rows_.end());
    } else {
        rows_[size_t(row)].expanded = true;
        std::vector<Row> bits;
        for (int b = s.width - 1; b >= 0; --b) bits.push_back(Row{r.sig, b, Radix::Hex, false, false, {}, r.expr});
        rows_.insert(rows_.begin() + row + 1, bits.begin(), bits.end());
    }
}

void WaveView::toggleExpandSelected() {
    std::vector<Row> sources;
    for (const auto& r : rows_)
        if (r.selected && r.bit < 0 && !r.isSpacer()) sources.push_back(r);
    for (const Row& src : sources)
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].sameSource(src) && rows_[i].bit < 0) { toggleExpand(int(i)); break; }
    rowsEdited();
}

void WaveView::clearSelection() {
    for (auto& r : rows_) r.selected = false;
}

void WaveView::selectAll() {
    for (auto& r : rows_) r.selected = true;
    update();
}

bool WaveView::hasSelection() const {
    return std::any_of(rows_.begin(), rows_.end(), [](const Row& r) { return r.selected; });
}

void WaveView::moveSelectedTo(int index) {
    std::vector<Row> sel, rest;
    int before = 0;
    for (int i = 0; i < int(rows_.size()); ++i) {
        if (rows_[size_t(i)].selected) {
            sel.push_back(rows_[size_t(i)]);
            if (i < index) ++before;
        } else {
            rest.push_back(rows_[size_t(i)]);
        }
    }
    const int at = std::clamp(index - before, 0, int(rest.size()));
    rest.insert(rest.begin() + at, sel.begin(), sel.end());
    rows_ = std::move(rest);
    rowsEdited();
}

QString WaveView::rowLabel(const Row& r) const {
    if (r.isSpacer()) return r.label;
    if (r.isExpr() && r.bit >= 0) return QString("    %1[%2]").arg(exprs_[size_t(r.expr)].label()).arg(r.bit);
    if (r.bit >= 0) return "    " + QString::fromStdString(rowSignal(r).leaf);
    const vcd::Signal& s = baseSignal(r);
    QString name = r.isExpr() ? QString(QChar(0x0192)) + " " + exprs_[size_t(r.expr)].label() : QString::fromStdString(s.name);
    if (s.kind == vcd::Kind::Bits && s.width > 1) name.prepend(r.expanded ? "- " : "+ ");
    return name;
}

// ---------------------------------------------------------------- view

float WaveView::waveX0() const { return float(nameW_); }
// Scrollbar sizes are cached: sizeHint() goes through the style and toX() runs per pixel.
float WaveView::waveX1() const { return float(width() - vbarW_ - 6); }
int WaveView::contentHeight() const { return height() - hbarH_; }
float WaveView::toX(double t) const { return waveX0() + float((t - t0_) / (t1_ - t0_) * (waveX1() - waveX0())); }
double WaveView::toT(float x) const { return t0_ + (x - waveX0()) / double(waveX1() - waveX0()) * (t1_ - t0_); }

// Keeps the view inside the dump: never before time 0 and never past the end
// (a view wider than the whole dump starts at 0).
void WaveView::clampView() {
    if (!data_) return;
    const double span = t1_ - t0_;
    const double end = std::max<double>(double(data_->endTime), 2.0);
    t0_ = std::clamp(t0_, 0.0, std::max(0.0, end - span));
    t1_ = t0_ + span;
}

void WaveView::setView(double t0, double t1) {
    if (t1 - t0 < 2) t1 = t0 + 2;
    t0_ = t0;
    t1_ = t1;
    clampView();
    update();
}

void WaveView::fit() {
    t0_ = 0;
    t1_ = data_ ? std::max<double>(double(data_->endTime), 2.0) : 1.0;
    update();
}

void WaveView::zoomAround(double c, double factor) {
    if (!data_) return;
    const double frac = (c - t0_) / (t1_ - t0_);
    const double span = std::clamp((t1_ - t0_) * factor, 2.0, std::max<double>(double(data_->endTime), 2.0) * 1.5);
    t0_ = c - frac * span;
    t1_ = t0_ + span;
    clampView();
    update();
}

void WaveView::zoom(double factor) {
    const bool cursorVisible = cursor_ >= t0_ && cursor_ <= t1_;
    zoomAround(cursorVisible ? cursor_ : (t0_ + t1_) / 2, factor);
}

void WaveView::panPixels(float dx) {
    const double dt = dx / double(waveX1() - waveX0()) * (t1_ - t0_);
    t0_ -= dt;
    t1_ -= dt;
    clampView();
    update();
}

void WaveView::centerOn(double t) {
    const double span = t1_ - t0_;
    t0_ = t - span / 2;
    t1_ = t0_ + span;
    clampView();
    update();
}

void WaveView::setCursorTime(double t, bool ensureVisible) {
    cursor_ = t;
    if (ensureVisible && t >= 0 && (t < t0_ || t > t1_)) centerOn(t);
    Q_EMIT cursorChanged(cursor_);
    update();
}

void WaveView::jumpEdge(bool forward) {
    if (!data_ || rows_.empty()) return;
    const double from = cursor_ >= 0 ? cursor_ : t0_;
    const uint64_t f = from <= 0 ? 0 : uint64_t(std::floor(from));
    const bool onlySelected = hasSelection();
    double best = forward ? std::numeric_limits<double>::infinity() : -std::numeric_limits<double>::infinity();
    bool found = false;
    for (const auto& row : rows_) {
        if (row.isSpacer() || (onlySelected && !row.selected)) continue;
        const vcd::Signal& s = rowSignal(row);
        if (!s.count()) continue;
        const size_t i = s.indexAt(f);
        if (forward) {
            const size_t nx = i == vcd::npos ? 0 : i + 1;
            if (nx < s.count() && double(s.times[nx]) > from && double(s.times[nx]) < best) {
                best = double(s.times[nx]);
                found = true;
            }
        } else if (i != vcd::npos) {
            double t = double(s.times[i]);
            if (t >= from) {
                if (i == 0) continue;
                t = double(s.times[i - 1]);
            }
            if (t < from && t > best) {
                best = t;
                found = true;
            }
        }
    }
    if (found) setCursorTime(best, true);
}

void WaveView::setNameWidth(int w) {
    nameW_ = std::clamp(w, 120, std::max(120, width() - 200));
    layoutChildren();
    update();
}

// ---------------------------------------------------------------- markers

void WaveView::setMarkers(std::vector<Marker> m) {
    markers_ = std::move(m);
    Q_EMIT markersChanged();
    update();
}

void WaveView::addMarker(double t) {
    QString name;
    for (char c = 'A'; c <= 'Z' && name.isEmpty(); ++c) {
        QString cand(QChar::fromLatin1(c));
        if (std::none_of(markers_.begin(), markers_.end(), [&](const Marker& m) { return m.name == cand; }))
            name = cand;
    }
    if (name.isEmpty()) name = QString("M%1").arg(markers_.size() + 1);
    markers_.push_back({name, t});
    Q_EMIT markersChanged();
    update();
}

void WaveView::addMarkerAtCursor() {
    if (cursor_ >= 0) addMarker(cursor_);
}

void WaveView::removeMarker(int i) {
    if (i < 0 || i >= int(markers_.size())) return;
    markers_.erase(markers_.begin() + i);
    Q_EMIT markersChanged();
    update();
}

void WaveView::setMarker(int i, const Marker& m) {
    if (i < 0 || i >= int(markers_.size())) return;
    markers_[size_t(i)] = m;
    Q_EMIT markersChanged();
    update();
}

int WaveView::markerAt(int x) const {
    for (int i = 0; i < int(markers_.size()); ++i)
        if (std::abs(toX(markers_[size_t(i)].time) - float(x)) <= 4) return i;
    return -1;
}

// ---------------------------------------------------------------- layout

int WaveView::rowAt(int y) const {
    if (y < kRulerH || y >= contentHeight()) return -1;
    const int r = (y - kRulerH + scrollY_) / kRowH;
    return r < int(rows_.size()) ? r : -1;
}

int WaveView::insertionIndexAt(int y) const {
    return std::clamp(int(std::lround((y - kRulerH + scrollY_) / double(kRowH))), 0, int(rows_.size()));
}

void WaveView::layoutChildren() {
    vbarW_ = vbar_->sizeHint().width();
    hbarH_ = hbar_->sizeHint().height();
    vbar_->setGeometry(width() - vbarW_, kRulerH, vbarW_, contentHeight() - kRulerH);
    hbar_->setGeometry(nameW_, height() - hbarH_, width() - nameW_ - vbarW_, hbarH_);
}

void WaveView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::StyleChange || e->type() == QEvent::FontChange) layoutChildren();
    QWidget::changeEvent(e);
}

void WaveView::resizeEvent(QResizeEvent*) {
    nameW_ = std::clamp(nameW_, 120, std::max(120, width() - 200));
    layoutChildren();
}

void WaveView::syncScrollBars() {
    syncing_ = true;
    const int visible = contentHeight() - kRulerH;
    const int maxS = std::max(0, int(rows_.size()) * kRowH - visible);
    scrollY_ = std::clamp(scrollY_, 0, maxS);
    vbar_->setRange(0, maxS);
    vbar_->setPageStep(visible);
    vbar_->setSingleStep(kRowH);
    vbar_->setValue(scrollY_);
    if (data_) {
        const double end = std::max<double>(double(data_->endTime), 1.0);
        const int page = int(std::clamp((t1_ - t0_) / end, 0.0, 1.0) * kHScale);
        hbar_->setRange(0, std::max(0, kHScale - page));
        hbar_->setPageStep(std::max(1, page));
        hbar_->setSingleStep(std::max(1, page / 10));
        hbar_->setValue(int(std::clamp(t0_ / end, 0.0, 1.0) * kHScale));
    }
    syncing_ = false;
}

// ---------------------------------------------------------------- painting

void WaveView::drawTrace(Batch& b, const vcd::Signal& s, const Row& row, float yTop, const QFontMetricsF& fm) const {
    const size_t n = s.count();
    if (!n) return;
    const float x0 = waveX0(), x1 = waveX1();
    const float top = yTop + kPad, bot = yTop + kRowH - kPad, mid = (top + bot) / 2;
    const bool bus = s.isBus();
    const float thresh = bus ? 4.f : 2.f;
    const double endT = std::max<double>(double(data_->endTime), double(s.times.back()));

    size_t i = s.indexAt(t0_ <= 0 ? 0 : uint64_t(t0_));
    if (i == vcd::npos) i = 0;

    // Level of detail: segments narrower than `thresh` merge into a "busy" block,
    // and we jump ahead by binary search one pixel at a time, so cost is
    // O(pixels * log n) no matter how many changes are in view.
    float busyA = -1, busyB = -1;
    auto flushBusy = [&] {
        if (busyA < 0) return;
        if (busyB - busyA < 1.5f) (bus ? b.bus : b.wave).append(QLineF(busyA, top, busyA, bot));
        else b.busy.append(QRectF(QPointF(busyA, top), QPointF(busyB, bot)));
        busyA = busyB = -1;
    };

    while (i < n) {
        const double ts = double(s.times[i]);
        if (ts > t1_) break;
        const double te = i + 1 < n ? double(s.times[i + 1]) : endT;
        const float rawA = toX(ts), rawB = toX(te);

        if (rawB - rawA < thresh && i + 1 < n) {
            const float a = std::max(rawA, x0);
            if (busyA < 0) busyA = a;
            const double tn = toT(a + 1.f);
            size_t j = gallop(s.times, i, tn <= 0 ? 0 : uint64_t(tn));
            if (j <= i) j = i + 1;
            busyB = std::min(toX(double(s.times[j])), x1);
            i = j;
            continue;
        }
        flushBusy();

        const float a = std::max(rawA, x0), e = std::min(rawB, x1);
        const bool leftEdge = rawA >= x0, rightEdge = rawB <= x1;
        if (!bus) {
            switch (s.data[i] & 3) {
                case vcd::S1: b.wave.append(QLineF(a, top, e, top)); break;
                case vcd::S0: b.wave.append(QLineF(a, bot, e, bot)); break;
                case vcd::SZ: b.z.append(QLineF(a, mid, e, mid)); break;
                default:
                    b.xfill.append(QRectF(QPointF(a, top), QPointF(e, bot)));
                    b.x.append(QLineF(a, top, e, top));
                    b.x.append(QLineF(a, bot, e, bot));
            }
            if (leftEdge && i > 0) b.wave.append(QLineF(a, top, a, bot));
        } else {
            const ValueClass vc = classify(s, i);
            QVector<QLineF>& L = vc == ValueClass::AllZ ? b.z : vc == ValueClass::Normal ? b.bus : b.x;
            const float slope = std::min(4.f, (e - a) / 2);
            const float s0 = leftEdge ? slope : 0, s1 = rightEdge ? slope : 0;
            if (vc == ValueClass::AllX) b.xfill.append(QRectF(QPointF(a, top), QPointF(e, bot)));
            L.append(QLineF(a + s0, top, e - s1, top));
            L.append(QLineF(a + s0, bot, e - s1, bot));
            if (s0 > 0) { L.append(QLineF(a, mid, a + s0, top)); L.append(QLineF(a, mid, a + s0, bot)); }
            if (s1 > 0) { L.append(QLineF(e - s1, top, e, mid)); L.append(QLineF(e - s1, bot, e, mid)); }
            const float room = e - a - 2 * slope - 6;
            if (room > 10) {
                QString lbl = formatValue(s, i, row.radix);
                qreal tw = fm.horizontalAdvance(lbl);
                if (tw > room) {
                    lbl = fm.elidedText(lbl, Qt::ElideRight, room);
                    tw = fm.horizontalAdvance(lbl);
                }
                if (lbl.size() > 1 || (lbl.size() == 1 && lbl[0] != QChar(0x2026)))
                    b.labels.append({QPointF((a + e) / 2 - tw / 2, mid + (fm.ascent() - fm.descent()) / 2), lbl});
            }
        }
        ++i;
    }
    flushBusy();
}

void WaveView::paintEvent(QPaintEvent*) {
    syncScrollBars();
    QPainter p(this);
    const int W = width(), H = contentHeight();
    const float x0 = waveX0(), x1 = waveX1();
    p.fillRect(rect(), col::bg);
    if (!data_) {
        p.setPen(col::dim);
        p.drawText(rect(), Qt::AlignCenter, "Open a VCD file (File > Open VCD...)");
        return;
    }
    const QFontMetricsF fm(font());
    const int first = scrollY_ / kRowH;
    const int last = std::min(int(rows_.size()), (scrollY_ + H - kRulerH) / kRowH + 1);
    auto rowY = [&](int r) { return float(kRulerH + r * kRowH - scrollY_); };
    auto baseline = [&](float y) { return y + (kRowH + fm.ascent() - fm.descent()) / 2; };

    // row backgrounds
    for (int r = first; r < last; ++r) {
        const QRectF rr(0, rowY(r), W, kRowH);
        if (rows_[size_t(r)].selected) p.fillRect(rr, col::selWave);
        else if (r % 2) p.fillRect(rr, col::rowAlt);
    }

    // time grid
    const double step = std::max(1.0, niceStep((t1_ - t0_) * 110.0 / double(x1 - x0)));
    const double firstTick = std::ceil(std::max(0.0, t0_) / step) * step;
    QVector<QLineF> grid;
    for (double t = firstTick; t <= t1_; t += step) grid.append(QLineF(toX(t), kRulerH, toX(t), H));
    p.setPen(col::grid);
    p.drawLines(grid);

    // traces
    p.save();
    p.setClipRect(QRectF(x0, kRulerH, x1 - x0 + 1, H - kRulerH));
    Batch b;
    for (int r = first; r < last; ++r) {
        const Row& row = rows_[size_t(r)];
        if (row.isSpacer()) {  // a divider line in place of a trace
            const float y = rowY(r) + kRowH / 2.0f;
            b.spacer.append(QLineF(x0, y, x1, y));
            continue;
        }
        drawTrace(b, rowSignal(row), row, rowY(r), fm);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(col::busy);
    p.drawRects(b.busy);
    p.setBrush(col::xfill);
    p.drawRects(b.xfill);
    p.setBrush(Qt::NoBrush);
    p.setPen(col::wave); p.drawLines(b.wave);
    p.setPen(col::bus);  p.drawLines(b.bus);
    p.setPen(col::x);    p.drawLines(b.x);
    p.setPen(col::z);    p.drawLines(b.z);
    p.setPen(QPen(col::spacer, 1, Qt::DotLine)); p.drawLines(b.spacer);
    p.setPen(col::text);
    for (const auto& l : b.labels) p.drawText(l.pos, l.text);

    for (int i = 0; i < int(markers_.size()); ++i) {
        const float x = toX(markers_[size_t(i)].time);
        p.setPen(QPen(markerColor(i), 1, Qt::DashLine));
        p.drawLine(QPointF(x, kRulerH), QPointF(x, H));
    }
    if (cursor_ >= 0) {
        p.setPen(col::cursor);
        p.drawLine(QPointF(toX(cursor_), kRulerH), QPointF(toX(cursor_), H));
    }
    if (drag_ == Drag::Zoom) {  // zoom rectangle being drawn
        const float za = std::clamp(float(pressPos_.x()), x0, x1), zb = std::clamp(lastX_, x0, x1);
        const QRectF band(QPointF(std::min(za, zb), kRulerH), QPointF(std::max(za, zb), H));
        p.fillRect(band, col::zoomFill);
        p.setPen(col::zoom);
        p.drawRect(band);
        const QString span = fmtTime(std::abs(toT(zb) - toT(za)));
        p.drawText(QPointF(band.left() + 4, kRulerH + fm.ascent() + 4), span);
    }
    p.restore();

    // name + value column
    const float nameRight = x0 - 4;
    p.fillRect(QRectF(0, kRulerH, nameRight, H - kRulerH), col::nameBg);
    for (int r = first; r < last; ++r) {
        const Row& row = rows_[size_t(r)];
        const float y = rowY(r);
        if (row.selected) p.fillRect(QRectF(0, y, nameRight, kRowH), col::selName);
        if (row.isSpacer()) {
            QFont bold = font();
            bold.setBold(true);
            p.setFont(bold);
            p.setPen(col::spacer);
            p.drawText(QPointF(8, baseline(y)), QFontMetricsF(bold).elidedText(row.label, Qt::ElideRight, nameRight - 16));
            p.setFont(font());
            continue;
        }
        QString value;
        if (cursor_ >= 0) {
            const vcd::Signal& s = rowSignal(row);
            if (size_t k = s.indexAt(uint64_t(cursor_)); k != vcd::npos) value = formatValue(s, k, row.radix);
        }
        value = fm.elidedText(value, Qt::ElideLeft, nameRight * 0.4);
        const qreal vw = value.isEmpty() ? 0 : fm.horizontalAdvance(value);
        const QString label = fm.elidedText(rowLabel(row), Qt::ElideLeft, nameRight - 22 - vw);
        p.setPen(row.bit >= 0 ? col::dim : col::text);
        p.drawText(QPointF(8, baseline(y)), label);
        if (!value.isEmpty()) {
            p.setPen(col::z);
            p.drawText(QPointF(nameRight - 8 - vw, baseline(y)), value);
        }
    }
    p.setPen(col::grid);
    p.drawLine(QPointF(nameRight + 1, kRulerH), QPointF(nameRight + 1, H));

    // ruler
    p.fillRect(QRectF(0, 0, W, kRulerH), col::ruler);
    p.setPen(col::dim);
    const float rulerBase = (kRulerH + fm.ascent() - fm.descent()) / 2;
    p.drawText(QPointF(8, rulerBase),
               data_->timescale.empty() ? "time" : "time (" + QString::fromStdString(data_->timescale) + ")");
    p.save();
    p.setClipRect(QRectF(x0, 0, x1 - x0 + 1, kRulerH));
    for (double t = firstTick; t <= t1_; t += step) {
        const float x = toX(t);
        p.setPen(col::dim);
        p.drawLine(QPointF(x, kRulerH - 6), QPointF(x, kRulerH));
        p.drawText(QPointF(x + 3, rulerBase - 2), fmtTime(t));
    }
    auto flag = [&](float x, const QString& text, const QColor& bgc) {
        const qreal w = fm.horizontalAdvance(text) + 8;
        p.fillRect(QRectF(x - w / 2, 3, w, kRulerH - 6), bgc);
        p.setPen(col::bg);
        p.drawText(QPointF(x - w / 2 + 4, rulerBase), text);
    };
    for (int i = 0; i < int(markers_.size()); ++i)
        flag(toX(markers_[size_t(i)].time), markers_[size_t(i)].name, markerColor(i));
    if (cursor_ >= 0) flag(toX(cursor_), fmtTime(cursor_), col::cursor);
    p.restore();

    // drop / reorder indicator
    if (dropIndex_ >= 0) {
        const float y = rowY(dropIndex_);
        p.setPen(QPen(col::drop, 2));
        p.drawLine(QPointF(0, y), QPointF(x1, y));
    }

    // bottom-left corner (next to the horizontal scrollbar)
    p.fillRect(QRectF(0, H, nameW_, height() - H), col::ruler);
    p.setPen(col::dim);
    p.drawText(QRectF(8, H, nameW_ - 16, height() - H), Qt::AlignVCenter,
               QString("%1 rows  |  view %2 - %3").arg(rows_.size()).arg(fmtTime(t0_), fmtTime(t1_)));
}

// ---------------------------------------------------------------- input

void WaveView::wheelEvent(QWheelEvent* e) {
    if (!data_) return;
    const QPoint ad = e->angleDelta();
    const bool shift = e->modifiers() & Qt::ShiftModifier;
    const float x = float(e->position().x());
    if (!shift && ad.x() != 0 && ad.y() == 0) {  // horizontal wheel / trackpad: pan
        const double dt = -ad.x() / 120.0 * (t1_ - t0_) * 0.1;
        t0_ += dt;
        t1_ += dt;
        clampView();
        update();
        return;
    }
    const int d = ad.y() ? ad.y() : ad.x();
    if (shift || x < nameW_) {
        scrollY_ -= int(d / 120.0 * kRowH * 3);  // clamped in syncScrollBars
        update();
    } else if (d) {
        zoomAround(toT(std::max(x, waveX0())), d > 0 ? 0.8 : 1.25);
    }
}

void WaveView::mousePressEvent(QMouseEvent* e) {
    setFocus();
    if (drag_ != Drag::None) return;  // a second button pressed mid-drag is ignored
    const QPoint pos = e->position().toPoint();
    pressPos_ = pos;
    lastX_ = float(pos.x());
    dragButton_ = e->button();
    if (e->button() == Qt::MiddleButton && data_) {  // middle-drag draws a zoom rectangle
        if (pos.x() >= nameW_) drag_ = Drag::ZoomPending;
        return;
    }
    if (e->button() != Qt::LeftButton || !data_) return;

    if (std::abs(pos.x() - (nameW_ - 3)) <= 3 && pos.y() > kRulerH) {
        drag_ = Drag::ResizeNames;
        return;
    }
    if (pos.x() < nameW_ - 4) {
        const int r = rowAt(pos.y());
        pressRow_ = r;
        const auto mods = e->modifiers();
        if (r < 0) {
            if (!(mods & (Qt::ControlModifier | Qt::ShiftModifier))) clearSelection();
            drag_ = Drag::None;
        } else if (mods & Qt::ControlModifier) {
            rows_[size_t(r)].selected = !rows_[size_t(r)].selected;
            anchorRow_ = r;
            drag_ = Drag::Pending;
        } else if ((mods & Qt::ShiftModifier) && anchorRow_ >= 0 && anchorRow_ < int(rows_.size())) {
            clearSelection();
            for (int i = std::min(anchorRow_, r); i <= std::max(anchorRow_, r); ++i) rows_[size_t(i)].selected = true;
            drag_ = Drag::Pending;
        } else {
            if (!rows_[size_t(r)].selected) {
                clearSelection();
                rows_[size_t(r)].selected = true;
            }
            anchorRow_ = r;
            drag_ = Drag::Pending;
        }
        update();
        return;
    }
    // left-drag pans; Shift+left-drag zooms (for trackpads without a middle button)
    drag_ = (e->modifiers() & Qt::ShiftModifier) ? Drag::ZoomPending : Drag::PanPending;
}

void WaveView::mouseMoveEvent(QMouseEvent* e) {
    const QPoint pos = e->position().toPoint();
    if (drag_ == Drag::None) {
        const bool onSplit = std::abs(pos.x() - (nameW_ - 3)) <= 3 && pos.y() > kRulerH;
        setCursor(onSplit ? Qt::SplitHCursor : Qt::ArrowCursor);
        return;
    }
    const int moved = (pos - pressPos_).manhattanLength();
    switch (drag_) {
        case Drag::ResizeNames: setNameWidth(pos.x() + 3); break;
        case Drag::Pending:
            if (moved > 5 && hasSelection()) drag_ = Drag::Reorder;
            break;
        case Drag::PanPending:
            if (moved > 3) {
                drag_ = Drag::Pan;
                setCursor(Qt::ClosedHandCursor);
            }
            break;
        case Drag::ZoomPending:
            if (moved > 3) drag_ = Drag::Zoom;
            break;
        default: break;
    }
    if (drag_ == Drag::Reorder && !rect().contains(pos)) {
        startExternalDrag();  // left the view: drag the rows out as expression text
        return;
    }
    if (drag_ == Drag::Reorder) {
        dropIndex_ = insertionIndexAt(pos.y());
        update();
    } else if (drag_ == Drag::Pan) {
        panPixels(float(pos.x()) - lastX_);
    }
    lastX_ = float(pos.x());
    if (drag_ == Drag::Zoom) update();
}

void WaveView::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != dragButton_) return;  // only the button that started the drag ends it
    const QPoint pos = e->position().toPoint();
    if (drag_ == Drag::Reorder && dropIndex_ >= 0) {
        moveSelectedTo(dropIndex_);
    } else if (drag_ == Drag::Pending && pressRow_ >= 0 && !(e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
        clearSelection();  // plain click inside a multi-selection selects just that row
        rows_[size_t(pressRow_)].selected = true;
    } else if ((drag_ == Drag::PanPending || drag_ == Drag::ZoomPending) && dragButton_ == Qt::LeftButton &&
               pos.x() >= nameW_) {  // a left click without dragging places the cursor
        setCursorTime(std::max(0.0, std::round(toT(float(pos.x())))));
    } else if (drag_ == Drag::Zoom) {
        const float a = std::clamp(float(pressPos_.x()), waveX0(), waveX1());
        const float b = std::clamp(float(pos.x()), waveX0(), waveX1());
        if (std::abs(b - a) >= 3) setView(toT(std::min(a, b)), toT(std::max(a, b)));
    }
    if (drag_ == Drag::Pan) setCursor(Qt::ArrowCursor);
    drag_ = Drag::None;
    dropIndex_ = -1;
    update();
}

void WaveView::mouseDoubleClickEvent(QMouseEvent* e) {
    const QPoint pos = e->position().toPoint();
    if (pos.x() < nameW_ - 4) {
        const int r = rowAt(pos.y());
        if (r >= 0 && rows_[size_t(r)].isSpacer()) {
            drag_ = Drag::None;
            promptRenameSpacer(r);
            return;
        }
        if (r >= 0 && rows_[size_t(r)].isExpr() && rows_[size_t(r)].bit < 0) {
            drag_ = Drag::None;
            Q_EMIT editExpressionRequested(rows_[size_t(r)].expr);
            return;
        }
        toggleExpand(r);
        rowsEdited();
    }
}

void WaveView::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape && (drag_ == Drag::Zoom || drag_ == Drag::ZoomPending)) {
        drag_ = Drag::None;  // cancel the zoom rectangle
        update();
        return;
    }
    if ((e->key() == Qt::Key_Up || e->key() == Qt::Key_Down) && !rows_.empty()) {
        int cur = -1;
        for (int i = 0; i < int(rows_.size()); ++i)
            if (rows_[size_t(i)].selected) { cur = i; if (e->key() == Qt::Key_Up) break; }
        int next = std::clamp(cur + (e->key() == Qt::Key_Up ? -1 : 1), 0, int(rows_.size()) - 1);
        clearSelection();
        rows_[size_t(next)].selected = true;
        anchorRow_ = next;
        const int y = next * kRowH, visible = contentHeight() - kRulerH;
        if (y < scrollY_) scrollY_ = y;
        if (y + kRowH > scrollY_ + visible) scrollY_ = y + kRowH - visible;
        update();
        return;
    }
    QWidget::keyPressEvent(e);
}

void WaveView::contextMenuEvent(QContextMenuEvent* e) {
    if (!data_) return;
    const QPoint pos = e->pos();
    QMenu menu(this);
    if (pos.x() < nameW_ - 4) {
        const int r = rowAt(pos.y());
        if (r >= 0 && !rows_[size_t(r)].selected) {
            clearSelection();
            rows_[size_t(r)].selected = true;
            anchorRow_ = r;
            update();
        }
        if (r >= 0 && rows_[size_t(r)].isSpacer())
            menu.addAction("Rename spacer...", this, [this, r] { promptRenameSpacer(r); });
        menu.addAction(r >= 0 ? "Add spacer above..." : "Add spacer...", this, [this, r] { promptInsertSpacer(r); });
        menu.addAction("Add expression...", this,
                       [this] { Q_EMIT addExpressionRequested(rowAfterSelection(), selectionAsExpression()); });
        if (r >= 0 && rows_[size_t(r)].isExpr()) {
            const int ex = rows_[size_t(r)].expr;
            menu.addAction("Edit expression...", this, [this, ex] { Q_EMIT editExpressionRequested(ex); });
        }
        if (!hasSelection()) {
            menu.exec(e->globalPos());
            return;
        }
        menu.addSeparator();
        const bool anySignal = std::any_of(rows_.begin(), rows_.end(), [](const Row& x) { return x.selected && !x.isSpacer(); });
        if (anySignal) {  // radix only means something for signal rows
            QMenu* rm = menu.addMenu("Radix");
            const std::pair<Radix, const char*> radixes[] = {
                {Radix::Hex, "Hex"}, {Radix::Dec, "Unsigned decimal"}, {Radix::Signed, "Signed decimal"}, {Radix::Bin, "Binary"}};
            for (const auto& [rad, label] : radixes) {
                QAction* a = rm->addAction(label, this, [this, rad = rad] { setRadixForSelected(rad); });
                a->setCheckable(true);
                a->setChecked(std::all_of(rows_.begin(), rows_.end(),
                                          [rad = rad](const Row& x) { return !x.selected || x.isSpacer() || x.radix == rad; }));
            }
        }
        const bool canExpand = std::any_of(rows_.begin(), rows_.end(), [&](const Row& x) {
            if (x.isSpacer()) return false;
            const auto& s = baseSignal(x);
            return x.selected && x.bit < 0 && s.kind == vcd::Kind::Bits && s.width > 1;
        });
        if (canExpand) menu.addAction("Expand / collapse bits", this, [this] { toggleExpandSelected(); });
        menu.addAction("Remove", this, [this] { removeSelected(); });
    } else {
        const double t = std::max(0.0, std::round(toT(float(pos.x()))));
        menu.addAction(QString("Set cursor here (%1)").arg(fmtTime(t)), this, [this, t] { setCursorTime(t); });
        menu.addAction("Add marker here", this, [this, t] { addMarker(t); });
        if (const int m = markerAt(pos.x()); m >= 0)
            menu.addAction("Remove marker " + markers_[size_t(m)].name, this, [this, m] { removeMarker(m); });
        menu.addSeparator();
        menu.addAction("Zoom to fit", this, [this] { fit(); });
    }
    menu.exec(e->globalPos());
}

void WaveView::dragEnterEvent(QDragEnterEvent* e) {
    if (data_ && e->mimeData()->hasFormat(kSignalMime)) e->acceptProposedAction();
}

void WaveView::dragMoveEvent(QDragMoveEvent* e) {
    if (!e->mimeData()->hasFormat(kSignalMime)) return;
    dropIndex_ = insertionIndexAt(e->position().toPoint().y());
    e->acceptProposedAction();
    update();
}

void WaveView::dragLeaveEvent(QDragLeaveEvent*) {
    dropIndex_ = -1;
    update();
}

void WaveView::dropEvent(QDropEvent* e) {
    const int at = insertionIndexAt(e->position().toPoint().y());
    dropIndex_ = -1;
    addSignals(decodeSignalList(e->mimeData()->data(kSignalMime)), at);
    e->acceptProposedAction();
}
