#include "MainWindow.h"
#include "PdfView.h"
#include "Shell.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QScreen>
#include <QSettings>

#include <windows.h>

#include <shellapi.h>

static QStringList filesFromCommandLine()
{
    int count = 0;
    QStringList files;
    if (wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i)
            files << QFileInfo(QString::fromWCharArray(args[i])).absoluteFilePath();
        LocalFree(args);
    }
    return files;
}

int main(int argc, char** argv)
{
    Win::traceMark("main");
    QStringList files = filesFromCommandLine();
    if (!files.isEmpty()) {
        files.removeDuplicates();
        files.removeIf([](const QString& f) { return Win::activateWindowFor(f); }); // open already
        if (files.isEmpty())
            return 0;
    }
    const QString path = files.value(0);

    // Kept in the registry; tests use a private file instead.
    const QString testSettings = qEnvironmentVariable("PDFJORD_SETTINGS");
    QSettings settings(testSettings.isEmpty() ? QStringLiteral("HKEY_CURRENT_USER\\Software\\PDFjord\\Settings")
                                              : testSettings,
                       testSettings.isEmpty() ? QSettings::NativeFormat : QSettings::IniFormat);
    const MainWindow::Saved saved = MainWindow::load(settings);

    // The engine thread loads PDFium, opens the file and draws the first page
    // while this thread is still bringing up Qt and the window.
    PdfEngine engine;
    if (!path.isEmpty())
        engine.open(path, {}, saved.hint);
    Win::traceMark("engine_started");

    QApplication::setStyle(QStringLiteral("Fusion")); // built in: no style plugin to load
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false); // the window decides (it may still be printing)
    Win::traceMark("qt_ready");

    MainWindow window(&engine, &settings, saved.hint, path);
    Win::traceMark("widgets_built");
    auto* view = window.findChild<PdfView*>();
    QObject::connect(view, &PdfView::firstPageShown, &window, [] {
        Win::traceMark("first_page");
        Win::traceWrite();
        if (qEnvironmentVariableIsSet("PDFJORD_BENCH"))
            QApplication::quit();
    });
    engine.setWake([&engine, view] {
        QMetaObject::invokeMethod(view, [&engine, view] { engine.drain(view); }, Qt::QueuedConnection);
    });

    const QScreen* screen = QGuiApplication::screenAt(saved.geometry.center());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    window.setGeometry(MainWindow::placement(saved.geometry, saved.maximized ? 0 : Win::windowCount(),
                                             screen->availableGeometry()));
    Win::traceMark("placed");
    Win::tagWindow(window.winId(), path);
    Win::traceMark("native_window");
    engine.drain(view); // the first page may be ready before the first paint
    saved.maximized ? window.showMaximized() : window.show();
    Win::traceMark("window_shown");

    for (qsizetype i = 1; i < files.size(); ++i)
        Win::openInNewWindow(files[i]);
    const int code = app.exec();
    engine.setWake(nullptr);
    return code;
}
