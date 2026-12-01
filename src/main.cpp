// Edgewise: VCD waveform viewer (Qt 6)
// Usage: edgewise [file.vcd | file.vcdsession] [--view T0 T1] [--cursor T] [--screenshot out.png]
#include "MainWindow.h"
#include "WaveView.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>
#include <QTimer>

static void applyDarkTheme(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, QColor(37, 40, 46));
    p.setColor(QPalette::WindowText, QColor(220, 222, 228));
    p.setColor(QPalette::Base, QColor(26, 28, 33));
    p.setColor(QPalette::AlternateBase, QColor(32, 35, 40));
    p.setColor(QPalette::Text, QColor(220, 222, 228));
    p.setColor(QPalette::Button, QColor(45, 49, 56));
    p.setColor(QPalette::ButtonText, QColor(220, 222, 228));
    p.setColor(QPalette::Highlight, QColor(44, 92, 160));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, QColor(45, 49, 56));
    p.setColor(QPalette::ToolTipText, QColor(220, 222, 228));
    p.setColor(QPalette::PlaceholderText, QColor(120, 126, 138));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(110, 115, 125));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(110, 115, 125));
    app.setPalette(p);
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setOrganizationName("Edgewise");
    app.setOrganizationDomain("example.org");  // QSettings location; placeholder until there's a real domain
    app.setApplicationName("Edgewise");
    applyDarkTheme(app);

    QStringList args = app.arguments().mid(1);
    QString shot;
    double viewT0 = -1, viewT1 = -1, cursor = -1;
    if (int i = args.indexOf("--screenshot"); i >= 0 && i + 1 < args.size()) { shot = args[i + 1]; args.remove(i, 2); }
    if (int i = args.indexOf("--view"); i >= 0 && i + 2 < args.size()) {
        viewT0 = args[i + 1].toDouble();
        viewT1 = args[i + 2].toDouble();
        args.remove(i, 3);
    }
    if (int i = args.indexOf("--cursor"); i >= 0 && i + 1 < args.size()) { cursor = args[i + 1].toDouble(); args.remove(i, 2); }

    MainWindow win;
    win.setRecordRecent(shot.isEmpty());
    win.resize(1500, 900);
    win.show();

    auto afterLoad = [&] {
        if (viewT1 > viewT0) win.wave()->setView(viewT0, viewT1);
        if (cursor >= 0) win.wave()->setCursorTime(cursor);
        if (!shot.isEmpty())
            QTimer::singleShot(300, &win, [&] { win.grab().save(shot); app.quit(); });
    };
    if (!args.isEmpty()) win.openPath(args.first(), afterLoad);
    else afterLoad();
    return app.exec();
}
