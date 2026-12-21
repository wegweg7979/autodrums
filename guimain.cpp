// autodrums-gui — the drum machine window. The beat engine and audio live in
// core.cpp (DrumModel); this is the QML shell, the single-instance socket and
// the command line options (--shot for offscreen renders, --status, --demo).
#include <QCoreApplication>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <unistd.h>

#include "core.h"
#include "gui/theme.h"

#ifndef AUTODRUMS_VERSION
#define AUTODRUMS_VERSION "1.2.0"
#endif

namespace {

void setAppIdentity()
{
    QCoreApplication::setApplicationName(QStringLiteral("autodrums"));
    QCoreApplication::setApplicationVersion(QStringLiteral(AUTODRUMS_VERSION));
}

struct Options {
    QString shotPath;
    QString playList;
    bool beat = false;
    bool demo = false;
    bool status = false;
    bool help = false;
    bool version = false;
    bool unknown = false;
};

Options parseOptions(int argc, char *argv[])
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        if (a == "--shot" && i + 1 < argc) o.shotPath = QString::fromLocal8Bit(argv[++i]);
        else if (a == "--play" && i + 1 < argc) o.playList = QString::fromLocal8Bit(argv[++i]);
        else if (a == "--beat") o.beat = true;
        else if (a == "--demo") o.demo = true;
        else if (a == "--status") o.status = true;
        else if (a == "--help" || a == "-h") o.help = true;
        else if (a == "--version") o.version = true;
        else o.unknown = true;
    }
    return o;
}

void printUsage()
{
    QTextStream out(stdout);
    out << "Usage: autodrums [options]\n\n"
           "  (no options)     the window\n"
           "  --shot FILE      render the window offscreen to FILE and exit\n"
           "  --demo           (with --shot) seed the default pattern\n"
           "  --play LIST      play pad indices (comma-separated, e.g. 0,1,7)\n"
          "  --beat           start the transport running\n"
           "  --status         one line of state and exit\n"
           "  --help, --version\n";
    out.flush();
}

QString instanceSocketPath()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) return {};
    return runtime + QStringLiteral("/autodrums-gui-%1.sock").arg(QString::number(::getuid()));
}

bool raiseRunningInstance(const QString &path)
{
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(300)) return false;
    socket.write("raise\n");
    socket.flush();
    socket.waitForBytesWritten(300);
    socket.disconnectFromServer();
    return true;
}

} // namespace

int main(int argc, char *argv[])
{
    const Options options = parseOptions(argc, argv);
    if (options.help || options.unknown) {
        QCoreApplication app(argc, argv);
        if (options.unknown) QTextStream(stderr) << "autodrums: unknown argument\n";
        printUsage();
        return options.unknown ? 2 : 0;
    }
    if (options.version) {
        QCoreApplication app(argc, argv);
        setAppIdentity();
        QTextStream(stdout) << "autodrums " << AUTODRUMS_VERSION << '\n';
        return 0;
    }
    if (options.status) {
        QCoreApplication app(argc, argv);
        setAppIdentity();
        DrumModel model;
        QTextStream out(stdout);
        out << (model.playing() ? "playing" : "paused")
            << " @ " << QString::number(model.bpm(), 'f', 0) << " bpm"
            << " · step " << (model.currentStep() + 1)
            << " · " << model.status() << '\n';
        out.flush();
        return 0;
    }

    QGuiApplication app(argc, argv);
    setAppIdentity();
    app.setDesktopFileName(QStringLiteral("autodrums"));

    const QString socketPath = instanceSocketPath();
    QLocalServer server;
    if (options.shotPath.isEmpty() && !socketPath.isEmpty()) {
        if (server.listen(socketPath)) {
            QObject::connect(&server, &QLocalServer::newConnection, &app, [&server, &app]() {
                while (QLocalSocket *socket = server.nextPendingConnection()) {
                    QObject::connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
                    QObject::connect(socket, &QLocalSocket::readyRead, socket, [&app, socket]() {
                        socket->readAll();
                        socket->disconnectFromServer();
                        for (QObject *root : app.topLevelWindows()) {
                            if (auto *w = qobject_cast<QQuickWindow *>(root)) {
                                w->show(); w->raise(); w->requestActivate();
                            }
                        }
                    });
                }
            });
        } else if (raiseRunningInstance(socketPath)) {
            return 0;
        } else {
            QLocalServer::removeServer(socketPath);
            server.listen(socketPath);
        }
    }

    Theme theme;
    DrumModel drum;
    if (options.demo) drum.seed();

    if (!options.playList.isEmpty()) {
        const auto parts = options.playList.split(',', Qt::SkipEmptyParts);
        for (const auto &part : parts) {
            bool ok = false;
            const int index = part.trimmed().toInt(&ok);
            if (ok) drum.playPad(index);
        }
    }
    if (options.beat) drum.setPlaying(true);

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
                     [](const QList<QQmlError> &warnings) {
                         for (const QQmlError &w : warnings)
                             QTextStream(stderr) << "qml: " << w.toString() << '\n';
                     });
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("drum"), &drum);
    engine.rootContext()->setContextProperty(QStringLiteral("appVersion"), QStringLiteral(AUTODRUMS_VERSION));
    engine.loadFromModule("AutoDrums", "Main");
    if (engine.rootObjects().isEmpty()) {
        QTextStream(stderr) << "error: the window failed to load (see the QML errors above)\n";
        return 1;
    }

    if (!options.shotPath.isEmpty()) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        window->setVisible(true);
        QTimer::singleShot(1500, &app, [window, shot = options.shotPath]() {
            const bool saved = window->grabWindow().save(shot);
            QTextStream(stderr) << (saved ? "saved " : "could not save ") << shot << '\n';
            QCoreApplication::exit(saved ? 0 : 1);
        });
    }
    return app.exec();
}