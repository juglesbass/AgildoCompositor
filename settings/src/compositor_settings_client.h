#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

#include <cstdint>
#include <memory>

struct wl_display;
struct wl_registry;

namespace AgildoSettings
{

class CompositorSettingsClient : public QObject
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
    explicit CompositorSettingsClient(QObject *parent = nullptr);
    ~CompositorSettingsClient() override;

    bool isConnected() const { return m_connected; }
    bool isReady() const { return m_ready; }
    int scalePercent() const { return m_scalePercent; }
    int minimizeEffect() const { return m_minimizeEffect; }
    QString wallpaperPath() const { return m_wallpaperPath; }
    QString cursorTheme() const { return m_cursorTheme; }
    int cursorSize() const { return m_cursorSize; }
    int pointerSpeed() const { return m_pointerSpeed; }
    int pointerAccelProfile() const { return m_pointerAccelProfile; }
    bool naturalScroll() const { return m_naturalScroll; }
    bool tapToClick() const { return m_tapToClick; }
    QString keyboardLayout() const { return m_keyboardLayout; }
    QString keyboardVariant() const { return m_keyboardVariant; }
    int repeatRate() const { return m_repeatRate; }
    int repeatDelay() const { return m_repeatDelay; }
    int xwaylandDefaultScale() const { return m_xwaylandDefaultScale; }
    QVariantList xwaylandScaleRules() const { return m_xwaylandScaleRules; }

    Q_INVOKABLE void reconnect();
    Q_INVOKABLE void setOutputScale(int scalePercent);
    Q_INVOKABLE void setMinimizeEffect(int effectMode);
    Q_INVOKABLE void setWallpaper(const QString &path);
    Q_INVOKABLE void setCursorConfig(const QString &theme, int size);
    Q_INVOKABLE void setPointerConfig(int speedPercent, int accelProfile, bool naturalScroll, bool tapToClick);
    Q_INVOKABLE void setKeyboardConfig(const QString &layout, const QString &variant, int repeatRate, int repeatDelay);
    Q_INVOKABLE void setXwaylandDefaultScale(int scalePercent);
    Q_INVOKABLE void setXwaylandScaleRule(int matchType, const QString &pattern, int scalePercent);
    Q_INVOKABLE void removeXwaylandScaleRule(int matchType, const QString &pattern);
    Q_INVOKABLE void clearXwaylandScaleRules();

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
    class Proxy;
    friend class Proxy;

    void bindToRegistry();
    void teardownWayland();
    void flushDisplay();

    static void onRegistryGlobal(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                                 uint32_t version);
    static void onRegistryGlobalRemove(void *data, struct wl_registry *registry, uint32_t name);

    void handleRegistryGlobal(uint32_t name, const char *interface, uint32_t version);
    void handleRegistryGlobalRemove(uint32_t name);

    void updateScalePercent(int value);
    void updateMinimizeEffect(int value);
    void updateWallpaperPath(const QString &value);
    void updateCursorConfig(const QString &theme, int size);
    void updatePointerConfig(int speed, int accelProfile, bool naturalScroll, bool tapToClick);
    void updateKeyboardConfig(const QString &layout, const QString &variant, int rate, int delay);
    void updateXwaylandDefaultScale(int value);
    void setConnected(bool value);
    void setReady(bool value);

    wl_display *m_display = nullptr;
    wl_registry *m_registry = nullptr;
    uint32_t m_globalName = 0;
    std::unique_ptr<Proxy> m_proxy;

    bool m_connected = false;
    bool m_ready = false;
    int m_scalePercent = 100;
    int m_minimizeEffect = 0;
    QString m_wallpaperPath;
    QString m_cursorTheme;
    int m_cursorSize = 24;
    int m_pointerSpeed = 0;
    int m_pointerAccelProfile = 0;
    bool m_naturalScroll = false;
    bool m_tapToClick = true;
    QString m_keyboardLayout = QStringLiteral("us");
    QString m_keyboardVariant;
    int m_repeatRate = 25;
    int m_repeatDelay = 600;
    int m_xwaylandDefaultScale = 0;
    QVariantList m_xwaylandScaleRules;
    QVariantList m_pendingRules;
};

} // namespace AgildoSettings
