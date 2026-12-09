#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

class MockCompositorSettings : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool connected READ isConnected NOTIFY connectedChanged)
    Q_PROPERTY(bool ready READ isReady NOTIFY readyChanged)
    Q_PROPERTY(int scalePercent READ scalePercent NOTIFY scalePercentChanged)
    Q_PROPERTY(int minimizeEffect READ minimizeEffect NOTIFY minimizeEffectChanged)
    Q_PROPERTY(QString wallpaperPath READ wallpaperPath NOTIFY wallpaperPathChanged)
    Q_PROPERTY(QString cursorTheme READ cursorTheme NOTIFY cursorThemeChanged)
    Q_PROPERTY(int cursorSize READ cursorSize NOTIFY cursorSizeChanged)
    Q_PROPERTY(int pointerSpeed READ pointerSpeed NOTIFY pointerSpeedChanged)
    Q_PROPERTY(int pointerAccelProfile READ pointerAccelProfile NOTIFY pointerAccelProfileChanged)
    Q_PROPERTY(bool naturalScroll READ naturalScroll NOTIFY naturalScrollChanged)
    Q_PROPERTY(bool tapToClick READ tapToClick NOTIFY tapToClickChanged)
    Q_PROPERTY(QString keyboardLayout READ keyboardLayout NOTIFY keyboardLayoutChanged)
    Q_PROPERTY(QString keyboardVariant READ keyboardVariant NOTIFY keyboardVariantChanged)
    Q_PROPERTY(int repeatRate READ repeatRate NOTIFY repeatRateChanged)
    Q_PROPERTY(int repeatDelay READ repeatDelay NOTIFY repeatDelayChanged)
    Q_PROPERTY(int xwaylandDefaultScale READ xwaylandDefaultScale NOTIFY xwaylandDefaultScaleChanged)
    Q_PROPERTY(QVariantList xwaylandScaleRules READ xwaylandScaleRules NOTIFY xwaylandScaleRulesChanged)

public:
    explicit MockCompositorSettings(QObject *parent = nullptr) : QObject(parent)
    {
        QVariantMap rule;
        rule.insert(QStringLiteral("matchType"), 0);
        rule.insert(QStringLiteral("matchTypeName"), QStringLiteral("class"));
        rule.insert(QStringLiteral("pattern"), QStringLiteral("steam"));
        rule.insert(QStringLiteral("scalePercent"), 150);
        m_rules.append(rule);
    }

    bool isConnected() const { return m_connected; }
    bool isReady() const { return true; }
    int scalePercent() const { return m_scalePercent; }
    int minimizeEffect() const { return m_minimizeEffect; }
    QString wallpaperPath() const { return m_wallpaperPath; }
    QString cursorTheme() const { return m_cursorTheme; }
    int cursorSize() const { return m_cursorSize; }
    int pointerSpeed() const { return m_pointerSpeed; }
    int pointerAccelProfile() const { return m_accel; }
    bool naturalScroll() const { return m_naturalScroll; }
    bool tapToClick() const { return m_tapToClick; }
    QString keyboardLayout() const { return m_kbLayout; }
    QString keyboardVariant() const { return m_kbVariant; }
    int repeatRate() const { return m_repeatRate; }
    int repeatDelay() const { return m_repeatDelay; }
    int xwaylandDefaultScale() const { return m_xwDefaultScale; }
    QVariantList xwaylandScaleRules() const { return m_rules; }

    Q_INVOKABLE void setConnectedState(bool c)
    {
        if (m_connected != c) {
            m_connected = c;
            Q_EMIT connectedChanged();
        }
    }

    Q_INVOKABLE void reconnect() { setConnectedState(true); }

    Q_INVOKABLE void setOutputScale(int v)
    {
        m_scalePercent = v;
        Q_EMIT scalePercentChanged();
    }

    Q_INVOKABLE void setMinimizeEffect(int e)
    {
        m_minimizeEffect = e;
        Q_EMIT minimizeEffectChanged();
    }

    Q_INVOKABLE void setWallpaper(const QString &p)
    {
        m_wallpaperPath = p;
        Q_EMIT wallpaperPathChanged();
    }

    Q_INVOKABLE void setCursorConfig(const QString &t, int s)
    {
        m_cursorTheme = t;
        m_cursorSize = s;
        Q_EMIT cursorThemeChanged();
        Q_EMIT cursorSizeChanged();
    }

    Q_INVOKABLE void setPointerConfig(int s, int a, bool n, bool t)
    {
        m_pointerSpeed = s;
        m_accel = a;
        m_naturalScroll = n;
        m_tapToClick = t;
        Q_EMIT pointerSpeedChanged();
        Q_EMIT pointerAccelProfileChanged();
        Q_EMIT naturalScrollChanged();
        Q_EMIT tapToClickChanged();
    }

    Q_INVOKABLE void setKeyboardConfig(const QString &l, const QString &v, int r, int d)
    {
        m_kbLayout = l;
        m_kbVariant = v;
        m_repeatRate = r;
        m_repeatDelay = d;
        Q_EMIT keyboardLayoutChanged();
        Q_EMIT keyboardVariantChanged();
        Q_EMIT repeatRateChanged();
        Q_EMIT repeatDelayChanged();
    }

    Q_INVOKABLE void setXwaylandDefaultScale(int s)
    {
        m_xwDefaultScale = s;
        Q_EMIT xwaylandDefaultScaleChanged();
    }

    Q_INVOKABLE void setXwaylandScaleRule(int matchType, const QString &pattern, int scalePercent)
    {
        QVariantMap rule;
        rule.insert(QStringLiteral("matchType"), matchType);
        rule.insert(QStringLiteral("matchTypeName"), matchType == 1 ? QStringLiteral("instance")
                                                                    : (matchType == 2 ? QStringLiteral("title") : QStringLiteral("class")));
        rule.insert(QStringLiteral("pattern"), pattern);
        rule.insert(QStringLiteral("scalePercent"), scalePercent);
        for (int i = 0; i < m_rules.size(); ++i) {
            const auto cur = m_rules.at(i).toMap();
            if (cur.value(QStringLiteral("matchType")).toInt() == matchType &&
                cur.value(QStringLiteral("pattern")).toString().compare(pattern, Qt::CaseInsensitive) == 0) {
                m_rules[i] = rule;
                Q_EMIT xwaylandScaleRulesChanged();
                return;
            }
        }
        m_rules.append(rule);
        Q_EMIT xwaylandScaleRulesChanged();
    }

    Q_INVOKABLE void removeXwaylandScaleRule(int matchType, const QString &pattern)
    {
        for (int i = 0; i < m_rules.size(); ++i) {
            const auto cur = m_rules.at(i).toMap();
            if (cur.value(QStringLiteral("matchType")).toInt() == matchType &&
                cur.value(QStringLiteral("pattern")).toString().compare(pattern, Qt::CaseInsensitive) == 0) {
                m_rules.removeAt(i);
                Q_EMIT xwaylandScaleRulesChanged();
                return;
            }
        }
    }

    Q_INVOKABLE void clearXwaylandScaleRules()
    {
        m_rules.clear();
        Q_EMIT xwaylandScaleRulesChanged();
    }

Q_SIGNALS:
    void connectedChanged();
    void readyChanged();
    void scalePercentChanged();
    void minimizeEffectChanged();
    void wallpaperPathChanged();
    void cursorThemeChanged();
    void cursorSizeChanged();
    void pointerSpeedChanged();
    void pointerAccelProfileChanged();
    void naturalScrollChanged();
    void tapToClickChanged();
    void keyboardLayoutChanged();
    void keyboardVariantChanged();
    void repeatRateChanged();
    void repeatDelayChanged();
    void xwaylandDefaultScaleChanged();
    void xwaylandScaleRulesChanged();

private:
    bool m_connected = true;
    int m_scalePercent = 200;
    int m_minimizeEffect = 0;
    QString m_wallpaperPath = QStringLiteral("/usr/share/wallpapers/test.png");
    QString m_cursorTheme = QStringLiteral("breeze_cursors");
    int m_cursorSize = 36;
    int m_pointerSpeed = 0;
    int m_accel = 0;
    bool m_naturalScroll = false;
    bool m_tapToClick = true;
    QString m_kbLayout = QStringLiteral("br");
    QString m_kbVariant = QStringLiteral("abnt2");
    int m_repeatRate = 30;
    int m_repeatDelay = 400;
    int m_xwDefaultScale = 0;
    QVariantList m_rules;
};

class MockOutputManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QVariantList heads READ heads NOTIFY headsChanged)
    Q_PROPERTY(bool pendingConfirmation READ pendingConfirmation NOTIFY pendingConfirmationChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    explicit MockOutputManager(QObject *parent = nullptr) : QObject(parent)
    {
        QVariantMap mode;
        mode.insert(QStringLiteral("index"), 0);
        mode.insert(QStringLiteral("width"), 3840);
        mode.insert(QStringLiteral("height"), 2160);
        mode.insert(QStringLiteral("refreshMhz"), 60000);
        mode.insert(QStringLiteral("preferred"), true);
        mode.insert(QStringLiteral("label"), QStringLiteral("3840 × 2160 @ 60.00 Hz"));

        QVariantMap head;
        head.insert(QStringLiteral("name"), QStringLiteral("DP-1"));
        head.insert(QStringLiteral("description"), QStringLiteral("Mock Display 4K"));
        head.insert(QStringLiteral("enabled"), true);
        head.insert(QStringLiteral("x"), 0);
        head.insert(QStringLiteral("y"), 0);
        head.insert(QStringLiteral("transform"), 0);
        head.insert(QStringLiteral("currentWidth"), 3840);
        head.insert(QStringLiteral("currentHeight"), 2160);
        head.insert(QStringLiteral("currentModeIndex"), 0);
        head.insert(QStringLiteral("modes"), QVariantList{mode});
        m_heads.append(head);
    }

    bool available() const { return true; }
    QVariantList heads() const { return m_heads; }
    bool pendingConfirmation() const { return m_pending; }
    QString lastError() const { return {}; }

    Q_INVOKABLE void reconnect() {}
    Q_INVOKABLE bool applyHeadConfig(const QString &, bool, int, int, int, int)
    {
        m_pending = true;
        Q_EMIT pendingConfirmationChanged();
        Q_EMIT applySucceeded();
        return true;
    }
    Q_INVOKABLE void confirmPendingChanges()
    {
        m_pending = false;
        Q_EMIT pendingConfirmationChanged();
    }
    Q_INVOKABLE void revertPendingChanges()
    {
        m_pending = false;
        Q_EMIT pendingConfirmationChanged();
    }

Q_SIGNALS:
    void headsChanged();
    void pendingConfirmationChanged();
    void lastErrorChanged();
    void applySucceeded();
    void applyFailed(const QString &message);

private:
    QVariantList m_heads;
    bool m_pending = false;
};

class MockSystemAppearance : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool preferDark READ preferDark NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeColorScheme READ activeColorScheme NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeGtkTheme READ activeGtkTheme NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeIconTheme READ activeIconTheme NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeFontFamily READ activeFontFamily NOTIFY appearanceChanged)
    Q_PROPERTY(int activeFontSize READ activeFontSize NOTIFY appearanceChanged)
    Q_PROPERTY(QVariantList colorSchemes READ colorSchemes CONSTANT)
    Q_PROPERTY(QVariantList gtkThemes READ gtkThemes CONSTANT)
    Q_PROPERTY(QVariantList iconThemes READ iconThemes CONSTANT)
    Q_PROPERTY(QVariantList cursorThemes READ cursorThemes CONSTANT)
    Q_PROPERTY(QStringList fontFamilies READ fontFamilies CONSTANT)
    Q_PROPERTY(QVariantList wallpapers READ wallpapers CONSTANT)

public:
    explicit MockSystemAppearance(QObject *parent = nullptr) : QObject(parent) {}

    bool preferDark() const { return m_dark; }
    QString activeColorScheme() const { return QStringLiteral("BreezeDark"); }
    QString activeGtkTheme() const { return QStringLiteral("adw-gtk3-dark"); }
    QString activeIconTheme() const { return QStringLiteral("oxylite"); }
    QString activeFontFamily() const { return QStringLiteral("Sans Serif"); }
    int activeFontSize() const { return 10; }

    QVariantList colorSchemes() const
    {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QStringLiteral("BreezeDark"));
        m.insert(QStringLiteral("name"), QStringLiteral("Breeze Dark"));
        return {m};
    }
    QVariantList gtkThemes() const
    {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QStringLiteral("adw-gtk3-dark"));
        m.insert(QStringLiteral("name"), QStringLiteral("adw-gtk3-dark"));
        return {m};
    }
    QVariantList iconThemes() const
    {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QStringLiteral("oxylite"));
        m.insert(QStringLiteral("name"), QStringLiteral("oxylite"));
        return {m};
    }
    QVariantList cursorThemes() const
    {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QStringLiteral("breeze_cursors"));
        m.insert(QStringLiteral("name"), QStringLiteral("Breeze"));
        return {m};
    }
    QStringList fontFamilies() const { return {QStringLiteral("Sans Serif")}; }
    QVariantList wallpapers() const { return {}; }

    Q_INVOKABLE void refreshCatalogs() {}
    Q_INVOKABLE void refreshAppearanceState() {}
    Q_INVOKABLE void refreshWallpapers() {}
    Q_INVOKABLE void setDarkMode(bool d) { m_dark = d; Q_EMIT appearanceChanged(); }
    Q_INVOKABLE void applyColorScheme(const QString &) {}
    Q_INVOKABLE void setGtkTheme(const QString &) {}
    Q_INVOKABLE void setIconTheme(const QString &) {}
    Q_INVOKABLE void setSystemFont(const QString &, int) {}
    Q_INVOKABLE void syncCursorToToolkits(const QString &, int) {}
    Q_INVOKABLE QString localPathFromUrl(const QUrl &u) const { return u.toLocalFile(); }

Q_SIGNALS:
    void appearanceChanged();

private:
    bool m_dark = true;
};

class MockSystemInfo : public QObject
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
    explicit MockSystemInfo(QObject *parent = nullptr) : QObject(parent) {}

    bool hasPavucontrol() const { return true; }
    bool hasNmConnectionEditor() const { return true; }
    bool hasBluemanManager() const { return false; }
    bool hasAnySystemTool() const { return true; }
    QString osName() const { return QStringLiteral("CachyOS"); }
    QString kernelVersion() const { return QStringLiteral("6.12"); }
    QString architecture() const { return QStringLiteral("x86_64"); }
    QString qtVersion() const { return QStringLiteral("6.12.1"); }
    QString compositorVersion() const { return QStringLiteral("0.1.0"); }
    QString gpuName() const { return QStringLiteral("AMD Radeon RX"); }
    QString gpuDriver() const { return QStringLiteral("amdgpu"); }
    QString waylandDisplay() const { return QStringLiteral("wayland-0"); }
    QString desktopSession() const { return QStringLiteral("agildo"); }

    bool reduceMotion() const { return m_reduceMotion; }
    void setReduceMotion(bool v)
    {
        if (m_reduceMotion != v) {
            m_reduceMotion = v;
            Q_EMIT reduceMotionChanged();
        }
    }

    int themeMode() const { return m_themeMode; }
    void setThemeMode(int m)
    {
        if (m_themeMode != m) {
            m_themeMode = m;
            Q_EMIT themeModeChanged();
        }
    }

    Q_INVOKABLE bool launchTool(const QString &) { return true; }

Q_SIGNALS:
    void reduceMotionChanged();
    void themeModeChanged();

private:
    bool m_reduceMotion = false;
    int m_themeMode = 0;
};
