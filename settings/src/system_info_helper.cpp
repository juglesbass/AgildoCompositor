#include "system_info_helper.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>

namespace AgildoSettings
{

namespace
{

QString readTextFileTrimmed(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(f.readAll()).trimmed();
}

} // namespace

SystemInfoHelper::SystemInfoHelper(QObject *parent) : QObject(parent)
{
    m_hasPavucontrol = !QStandardPaths::findExecutable(QStringLiteral("pavucontrol")).isEmpty();
    m_hasNmConnectionEditor = !QStandardPaths::findExecutable(QStringLiteral("nm-connection-editor")).isEmpty();
    m_hasBluemanManager = !QStandardPaths::findExecutable(QStringLiteral("blueman-manager")).isEmpty();

    m_osName = QSysInfo::prettyProductName();
    m_kernelVersion = QSysInfo::kernelVersion();
    m_architecture = QSysInfo::currentCpuArchitecture();
    m_qtVersion = QString::fromLatin1(qVersion());
    m_compositorVersion = QStringLiteral(AGILDO_SETTINGS_VERSION);
    m_waylandDisplay = QString::fromLocal8Bit(qgetenv("WAYLAND_DISPLAY"));
    if (m_waylandDisplay.isEmpty()) {
        m_waylandDisplay = tr("Indisponível");
    }
    m_desktopSession = QString::fromLocal8Bit(qgetenv("XDG_CURRENT_DESKTOP"));
    if (m_desktopSession.isEmpty()) {
        m_desktopSession = QStringLiteral("agildo");
    }

    detectGpu();

    QSettings settings(QStringLiteral("Agildo"), QStringLiteral("agildo-settings"));
    m_reduceMotion = settings.value(QStringLiteral("ui/reduceMotion"), false).toBool();
    m_themeMode = qBound(0, settings.value(QStringLiteral("ui/themeMode"), 0).toInt(), 2);
}

void SystemInfoHelper::detectGpu()
{
    QString driver;
    QDir drmDir(QStringLiteral("/sys/class/drm"));
    const QStringList cards = drmDir.entryList({QStringLiteral("card[0-9]")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &card : cards) {
        const QString uevent = readTextFileTrimmed(drmDir.filePath(card + QStringLiteral("/device/uevent")));
        for (const QString &line : uevent.split(QLatin1Char('\n'))) {
            if (line.startsWith(QLatin1String("DRIVER="))) {
                driver = line.mid(7).trimmed();
                break;
            }
        }
        if (!driver.isEmpty()) {
            break;
        }
    }
    m_gpuDriver = driver.isEmpty() ? tr("Desconhecido") : driver;

    const QString lspciExe = QStandardPaths::findExecutable(QStringLiteral("lspci"));
    if (!lspciExe.isEmpty()) {
        QProcess proc;
        proc.start(lspciExe, {QStringLiteral("-nn")});
        if (proc.waitForFinished(1200) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
            const QString output = QString::fromUtf8(proc.readAllStandardOutput());
            for (const QString &line : output.split(QLatin1Char('\n'))) {
                if (line.contains(QLatin1String("VGA compatible controller")) ||
                    line.contains(QLatin1String("3D controller")) ||
                    line.contains(QLatin1String("Display controller"))) {
                    const qsizetype colon = line.indexOf(QLatin1String(": "));
                    m_gpuName = (colon >= 0) ? line.mid(colon + 2).trimmed() : line.trimmed();
                    break;
                }
            }
        }
    }
    if (m_gpuName.isEmpty()) {
        m_gpuName = tr("Adaptador gráfico (%1)").arg(m_gpuDriver);
    }
}

void SystemInfoHelper::setReduceMotion(bool value)
{
    if (m_reduceMotion == value) {
        return;
    }
    m_reduceMotion = value;
    QSettings settings(QStringLiteral("Agildo"), QStringLiteral("agildo-settings"));
    settings.setValue(QStringLiteral("ui/reduceMotion"), m_reduceMotion);
    Q_EMIT reduceMotionChanged();
}

void SystemInfoHelper::setThemeMode(int value)
{
    const int clamped = qBound(0, value, 2);
    if (m_themeMode == clamped) {
        return;
    }
    m_themeMode = clamped;
    QSettings settings(QStringLiteral("Agildo"), QStringLiteral("agildo-settings"));
    settings.setValue(QStringLiteral("ui/themeMode"), m_themeMode);
    Q_EMIT themeModeChanged();
}

bool SystemInfoHelper::launchTool(const QString &toolId)
{
    QString exeName;
    if (toolId == QLatin1String("pavucontrol") && m_hasPavucontrol) {
        exeName = QStringLiteral("pavucontrol");
    } else if (toolId == QLatin1String("nm-connection-editor") && m_hasNmConnectionEditor) {
        exeName = QStringLiteral("nm-connection-editor");
    } else if (toolId == QLatin1String("blueman-manager") && m_hasBluemanManager) {
        exeName = QStringLiteral("blueman-manager");
    } else {
        return false;
    }

    const QString fullPath = QStandardPaths::findExecutable(exeName);
    if (fullPath.isEmpty()) {
        return false;
    }
    return QProcess::startDetached(fullPath, {});
}

} // namespace AgildoSettings
