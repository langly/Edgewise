#pragma once
#include "VcdData.h"

#include <QJsonObject>
#include <QMainWindow>

#include <functional>
#include <memory>

class MarkerPanel;
class QLabel;
class SignalTree;
class WaveView;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();

    // Opens a .vcd or a .vcdsession; `then` runs after a successful load.
    void openPath(const QString& path, std::function<void()> then = {});
    void openVcd(const QString& path, std::function<void()> then = {});
    bool openSession(const QString& path, std::function<void()> then = {});
    bool saveSession(const QString& path);
    WaveView* wave() const { return wave_; }

private:
    void createActions();
    void updateStatus();
    QJsonObject sessionJson(const QString& relativeTo) const;
    void applySession(const QJsonObject& o);

    WaveView* wave_;
    SignalTree* tree_;
    MarkerPanel* markerPanel_;
    QLabel* statusInfo_;
    QLabel* statusCursor_;
    QString sessionPath_;
    QString loadInfo_;
    bool loading_ = false;
};
