// autodrums-gui — the drum machine window. DrumModel (drummodel.cpp) owns the
// pattern, samples, presets and styles and writes them to the shared file the
// LADSPA plugin reads; this is the QML shell, the single-instance socket and
// the command line options (--shot for offscreen renders, --status, --demo).
#include <QColor>
#include <QCoreApplication>
#include <QImage>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <memory>

#include <unistd.h>

#include "autodrums_shared.h"
#include "drummodel.h"
#include "theme.h"

#ifndef AUTODRUMS_VERSION
#define AUTODRUMS_VERSION "2.0.0"
#endif

namespace {

void setAppIdentity()
{
    QCoreApplication::setApplicationName(QStringLiteral("autodrums-gui"));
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
    out << "Usage: autodrums-gui [options]\n\n"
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

bool raiseRunningInstance(const QString &path, const QByteArray &payload)
{
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(300)) return false;
    socket.write(payload);
    socket.flush();
    socket.waitForBytesWritten(300);
    socket.disconnectFromServer();
    return true;
}

// One command per line: "raise", "play 0,1,7", "beat", "seed". Lets a
// second invocation drive the running window instead of being dropped.
QByteArray instancePayload(const Options &options)
{
    QByteArray payload = "raise\n";
    if (!options.playList.isEmpty())
        payload += "play " + options.playList.toUtf8() + "\n";
    if (options.beat)
        payload += "beat\n";
    if (options.demo)
        payload += "seed\n";
    return payload;
}

void applyInstancePayload(const QByteArray &data, DrumModel &drum, QGuiApplication &app)
{
    const QString text = QString::fromUtf8(data);
    for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("play "))) {
            for (const auto &part : trimmed.mid(5).split(',', Qt::SkipEmptyParts)) {
                bool ok = false;
                const int index = part.trimmed().toInt(&ok);
                if (ok) drum.playPad(index);
            }
        } else if (trimmed == QStringLiteral("beat")) {
            drum.setPlaying(true);
        } else if (trimmed == QStringLiteral("seed")) {
            drum.seed();
        }
    }
    for (QObject *root : app.topLevelWindows()) {
        if (auto *w = qobject_cast<QQuickWindow *>(root)) {
            w->show();
            w->raise();
            w->requestActivate();
        }
    }
}

bool sharedRunning(const QString &path)
{
    if (path.isEmpty()) return false;
    AdShared *sh = ad_shared_open(path.toLocal8Bit().constData(), 0);
    if (!sh) return false;
    const bool running = sh->running != 0;
    ad_shared_close(sh);
    return running;
}

} // namespace

int main(int argc, char *argv[])
{
    const Options options = parseOptions(argc, argv);
    if (options.help || options.unknown) {
        QCoreApplication app(argc, argv);
        if (options.unknown) QTextStream(stderr) << "autodrums-gui: unknown argument\n";
        printUsage();
        return options.unknown ? 2 : 0;
    }
    if (options.version) {
        QCoreApplication app(argc, argv);
        setAppIdentity();
        QTextStream(stdout) << "autodrums-gui " << AUTODRUMS_VERSION << '\n';
        return 0;
    }
    if (options.status) {
        QCoreApplication app(argc, argv);
        setAppIdentity();
        DrumModel model;
        // Synchronous read of the shared file: --status must not depend on
        // the model's async meter poll having run before exit.
        const bool live = sharedRunning(model.sharedPath()) || model.pluginRunning();
        QTextStream out(stdout);
        out << (model.playing() ? "playing" : "paused")
            << " @ " << QString::number(model.musicalBpm(), 'f', 0) << " bpm"
            << " (" << QString::number(model.bpm(), 'f', 0) << " steps/min)"
            << " · step " << (model.currentStep() + 1)
            << " · " << model.sampleCount() << " samples"
            << (model.usingSynthFallback() ? " + synth kit" : "")
            << " · chain " << (live ? "live" : "idle")
            << " · shared " << model.sharedPath()
            << " · " << model.status() << '\n';
        out.flush();
        return 0;
    }

    QGuiApplication app(argc, argv);
    setAppIdentity();
    // Must match the installed desktop-file basename (autodrums-gui.desktop)
    // or the compositor cannot associate the window with its launcher/icon.
    app.setDesktopFileName(QStringLiteral("autodrums-gui"));
    // The Basic Quick Controls style follows the application palette, which
    // we fill from the theme below; the platform default style ignores the
    // carefully-themed QML and renders light widgets on the dark window.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // Single instance, decided before any model exists: a forwarding
    // invocation must not load samples or rewrite settings on its way out.
    const QString socketPath = instanceSocketPath();
    QLocalServer server;
    const bool singleInstance = options.shotPath.isEmpty() && !socketPath.isEmpty();
    if (singleInstance && !server.listen(socketPath)) {
        if (raiseRunningInstance(socketPath, instancePayload(options)))
            return 0;
        QLocalServer::removeServer(socketPath);
        server.listen(socketPath);
    }

    Theme theme;
    DrumModel drum;
    if (singleInstance && server.isListening()) {
        QObject::connect(&server, &QLocalServer::newConnection, &app, [&server, &app, &drum]() {
            while (QLocalSocket *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
                QObject::connect(socket, &QLocalSocket::readyRead, socket, [&app, &drum, socket]() {
                    const QByteArray data = socket->readAll();
                    socket->disconnectFromServer();
                    applyInstancePayload(data, drum, app);
                });
            }
        });
    }

    {
        QPalette palette = app.palette();
        auto color = [](const QString &hex) { return QColor(hex); };
        palette.setColor(QPalette::Window, color(theme.darkerBackground()));
        palette.setColor(QPalette::Base, color(theme.darkBackground()));
        palette.setColor(QPalette::AlternateBase, color(theme.background()));
        palette.setColor(QPalette::Text, color(theme.foreground()));
        palette.setColor(QPalette::WindowText, color(theme.brightForeground()));
        palette.setColor(QPalette::Button, color(theme.lighterBackground()));
        palette.setColor(QPalette::ButtonText, color(theme.brightForeground()));
        palette.setColor(QPalette::Highlight, color(theme.accent()));
        palette.setColor(QPalette::HighlightedText, color(theme.darkerBackground()));
        palette.setColor(QPalette::Mid, color(theme.muted()));
        palette.setColor(QPalette::PlaceholderText, color(theme.muted()));
        app.setPalette(palette);
    }
    if (options.demo) {
        drum.seed();
        drum.demoSeed();  // placeholder devices/levels: no live session is queried
    }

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
        // Grabbing before the first frame (or on a slow start) yields a
        // null image; retry a few times instead of failing outright.
        auto attempts = std::make_shared<int>(0);
        auto grabTimer = std::make_shared<QTimer>(&app);
        QObject::connect(grabTimer.get(), &QTimer::timeout, &app,
                         [window, shot = options.shotPath, attempts, grabTimer]() {
                             ++*attempts;
                             const QImage image = window->grabWindow();
                             if (!image.isNull() && image.save(shot)) {
                                 QTextStream(stderr) << "saved " << shot << '\n';
                                 QCoreApplication::exit(0);
                                 return;
                             }
                             if (*attempts >= 12) {
                                 QTextStream(stderr) << "could not save " << shot << '\n';
                                 QCoreApplication::exit(1);
                             }
                         });
        grabTimer->start(200);
    }
    return app.exec();
}