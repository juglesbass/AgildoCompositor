#pragma once

#include <QObject>
#include <QString>

namespace AgildoSettings
{

class SystemInfoHelper : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool hasPavucontrol READ hasPavucontrol CONSTANT)
    Q_PROPERTY(bool hasNmConnectionEditor READ hasNmConnectionEditor CONSTANT)
    Q_PROPERTY(bool hasBluemanManager READ hasBluemanManager CONSTANT)
    Q_PROPERTY(bool hasAnySystemTool READ hasAnySystemTool CONSTANT)

    Q_PROPERTY(QString osName READ osName CONSTANT)
    Q_PROPERTY(QString kernelVersion READ kernelVersion CONSTANT)
    Q_PROPERTY(QString architecture READ architecture CONSTANT)
    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)
    Q_PROPERTY(QString compositorVersion READ compositorVersion CONSTANT)
    Q_PROPERTY(QString gpuName READ gpuName CONSTANT)
    Q_PROPERTY(QString gpuDriver READ gpuDriver CONSTANT)
    Q_PROPERTY(QString waylandDisplay READ waylandDisplay CONSTANT)
    Q_PROPERTY(QString desktopSession READ desktopSession CONSTANT)

    Q_PROPERTY(bool reduceMotion READ reduceMotion WRITE setReduceMotion NOTIFY reduceMotionChanged)
    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)

public:
    explicit SystemInfoHelper(QObject *parent = nullptr);
    ~SystemInfoHelper() override = default;

    bool hasPavucontrol() const { return m_hasPavucontrol; }
    bool hasNmConnectionEditor() const { return m_hasNmConnectionEditor; }
    bool hasBluemanManager() const { return m_hasBluemanManager; }
    bool hasAnySystemTool() const { return m_hasPavucontrol || m_hasNmConnectionEditor || m_hasBluemanManager; }

    QString osName() const { return m_osName; }
    QString kernelVersion() const { return m_kernelVersion; }
    QString architecture() const { return m_architecture; }
    QString qtVersion() const { return m_qtVersion; }
    QString compositorVersion() const { return m_compositorVersion; }
    QString gpuName() const { return m_gpuName; }
    QString gpuDriver() const { return m_gpuDriver; }
    QString waylandDisplay() const { return m_waylandDisplay; }
    QString desktopSession() const { return m_desktopSession; }

    bool reduceMotion() const { return m_reduceMotion; }
    void setReduceMotion(bool value);

    int themeMode() const { return m_themeMode; }
    void setThemeMode(int value);

    Q_INVOKABLE bool launchTool(const QString &toolId);

Q_SIGNALS:
    void reduceMotionChanged();
    void themeModeChanged();

private:
    void detectGpu();

    bool m_hasPavucontrol = false;
    bool m_hasNmConnectionEditor = false;
    bool m_hasBluemanManager = false;

    QString m_osName;
    QString m_kernelVersion;
    QString m_architecture;
    QString m_qtVersion;
    QString m_compositorVersion;
    QString m_gpuName;
    QString m_gpuDriver;
    QString m_waylandDisplay;
    QString m_desktopSession;

    bool m_reduceMotion = false;
    int m_themeMode = 0; // 0 = sistema, 1 = escuro, 2 = claro
};

} // namespace AgildoSettings
