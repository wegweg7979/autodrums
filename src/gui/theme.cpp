#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>

#include <algorithm>

namespace {

const QRegularExpression &colorLine()
{
    static const QRegularExpression re(
        QStringLiteral(R"re(^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*"([^"]*)"\s*$)re"));
    return re;
}

QString valueFor(const QHash<QString, QString> &colors, const QString &key,
                 const QString &fallback)
{
    const QString value = colors.value(key);
    return value.isEmpty() ? fallback : value;
}

}  // namespace

Theme::Theme(const QString &currentDirectory, QObject *parent, const QString &hyprctl)
    : QObject(parent),
      m_currentDirectory(currentDirectory),
      m_hyprctl(hyprctl.isEmpty() ? QStringLiteral("hyprctl") : hyprctl)
{
    if (m_currentDirectory.isEmpty())
        m_currentDirectory = qEnvironmentVariable(
            "AUTODRUMS_THEME_DIR",
            QDir::homePath() + QStringLiteral("/.local/state/omarchy/current/theme"));

    m_debounce.setSingleShot(true);
    m_debounce.setInterval(120);
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this,
            [this]() { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
            [this]() { m_debounce.start(); });

    // Rounding can change at runtime (a theme may set it) and lives behind
    // `hyprctl`, so poll rather than watch a file.
    m_roundingPoll.setInterval(5000);
    connect(&m_roundingPoll, &QTimer::timeout, this, &Theme::refreshRounding);
    m_roundingPoll.start();

    reload();
    m_pixelFontFamily = pixelFamily(m_fontFamily);
    refreshRounding();
}

Theme::~Theme() = default;

QHash<QString, QString> Theme::readColors(const QString &path)
{
    QHash<QString, QString> colors;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return colors;
    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const auto match = colorLine().match(stream.readLine());
        if (match.hasMatch())
            colors.insert(match.captured(1), match.captured(2));
    }
    return colors;
}

QString Theme::pixelFamily(const QString &fallback)
{
    // HuruPixel ships in the image, but this app can also be installed on a
    // machine without it, so ask the font database instead of naming it blindly.
    // A headless run has no GUI application and QFontDatabase would only warn.
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        return fallback;
    const QStringList families = QFontDatabase::families();
    for (const QString &family : families) {
        if (family.compare(QStringLiteral("HuruPixel"), Qt::CaseInsensitive) == 0)
            return family;
    }
    return fallback;
}

void Theme::rearmWatcher()
{
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());

    if (!m_watcher.directories().contains(m_currentDirectory)
        && QFileInfo(m_currentDirectory).isDir())
        m_watcher.addPath(m_currentDirectory);

    const QString colors = m_currentDirectory + QStringLiteral("/colors.toml");
    if (QFileInfo::exists(colors))
        m_watcher.addPath(colors);
}

void Theme::reload()
{
    const QHash<QString, QString> colors =
        readColors(m_currentDirectory + QStringLiteral("/colors.toml"));

    m_accent = valueFor(colors, QStringLiteral("accent"), m_accent);
    m_background = valueFor(colors, QStringLiteral("background"), m_background);
    m_darkBackground = valueFor(colors, QStringLiteral("dark_background"), m_darkBackground);
    m_darkerBackground = valueFor(colors, QStringLiteral("darker_background"), m_darkerBackground);
    m_lighterBackground = valueFor(colors, QStringLiteral("lighter_background"), m_lighterBackground);
    m_foreground = valueFor(colors, QStringLiteral("foreground"), m_foreground);
    m_brightForeground = valueFor(colors, QStringLiteral("bright_foreground"), m_brightForeground);
    m_muted = valueFor(colors, QStringLiteral("muted"), m_muted);
    m_red = valueFor(colors, QStringLiteral("red"), m_red);
    m_yellow = valueFor(colors, QStringLiteral("yellow"), m_yellow);
    m_green = valueFor(colors, QStringLiteral("green"), m_green);

    // Omarchy records the theme by name beside the directory it links to.
    const QString themeName =
        QFileInfo(m_currentDirectory).dir().absoluteFilePath(QStringLiteral("theme.name"));
    QFile nameFile(themeName);
    if (nameFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString name = QString::fromUtf8(nameFile.readAll()).trimmed();
        if (!name.isEmpty())
            m_name = name;
    }

    // The shell's own font is what the bar is drawn in; a monospace fallback is
    // the honest default when the setting is missing.
    QString shellToml = qEnvironmentVariable("AUTODRUMS_SHELL_TOML");
    if (shellToml.isEmpty())
        shellToml = qEnvironmentVariable(
            "FLEXEQ_SHELL_TOML",
            QDir::homePath() + QStringLiteral("/.config/omarchy/shell.toml"));
    QFile toml(shellToml);
    if (toml.open(QIODevice::ReadOnly | QIODevice::Text)) {
        static const QRegularExpression fontRe(
            QStringLiteral(R"re(^\s*font\s*=\s*"([^"]+)")re"),
            QRegularExpression::MultilineOption);
        const auto match = fontRe.match(QString::fromUtf8(toml.readAll()));
        if (match.hasMatch())
            m_fontFamily = match.captured(1);
    }

    rearmWatcher();
    emit changed();
}

void Theme::refreshRounding()
{
    // Asynchronous: a blocking waitForFinished here would freeze the UI
    // thread for up to the timeout on every poll (and forever on a wedged
    // hyprctl). One process at a time; the poll simply skips while busy.
    if (m_roundingProc && m_roundingProc->state() != QProcess::NotRunning)
        return;
    const QString hyprctl = QStandardPaths::findExecutable(m_hyprctl, {QStringLiteral("/usr/bin"), QStringLiteral("/usr/local/bin")});
    const QString program = hyprctl.isEmpty() ? m_hyprctl : hyprctl;
    if (QFileInfo(program).isAbsolute() ? !QFileInfo::exists(program)
                                        : QStandardPaths::findExecutable(program).isEmpty()) {
        m_roundingPoll.stop();
        return;
    }
    if (!m_roundingProc) {
        m_roundingProc = std::make_unique<QProcess>(this);
        connect(m_roundingProc.get(), &QProcess::finished, this,
                [this](int exitCode, QProcess::ExitStatus status) {
                    if (exitCode != 0 || status != QProcess::NormalExit)
                        return;
                    static const QRegularExpression intRe(QStringLiteral(R"re("int"\s*:\s*(-?\d+))re"));
                    const auto match = intRe.match(QString::fromUtf8(m_roundingProc->readAllStandardOutput()));
                    if (!match.hasMatch())
                        return;
                    const int radius = std::max(0, match.captured(1).toInt());
                    if (radius == m_radius)
                        return;
                    m_radius = radius;
                    emit changed();
                });
    }
    m_roundingProc->start(program, {QStringLiteral("-j"), QStringLiteral("getoption"),
                                     QStringLiteral("decoration:rounding")});
}
