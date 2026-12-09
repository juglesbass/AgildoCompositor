#include "compositor_settings_client.h"

#include "qwayland-agildo-settings-v1.h"

#include <QDebug>
#include <QGuiApplication>
#include <QVariantMap>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include <algorithm>
#include <cstring>

namespace AgildoSettings
{

namespace
{

QString matchTypeNameFor(uint32_t matchType)
{
    switch (matchType) {
    case QtWayland::agildo_settings_v1::xwayland_match_type_class:
        return QStringLiteral("class");
    case QtWayland::agildo_settings_v1::xwayland_match_type_instance:
        return QStringLiteral("instance");
    case QtWayland::agildo_settings_v1::xwayland_match_type_title:
        return QStringLiteral("title");
    default:
        return QStringLiteral("class");
    }
}

} // namespace

void CompositorSettingsClient::onRegistryGlobal(void *data, wl_registry *, uint32_t name, const char *interface,
                                                uint32_t version)
{
    if (auto *self = static_cast<CompositorSettingsClient *>(data)) {
        self->handleRegistryGlobal(name, interface, version);
    }
}

void CompositorSettingsClient::onRegistryGlobalRemove(void *data, wl_registry *, uint32_t name)
{
    if (auto *self = static_cast<CompositorSettingsClient *>(data)) {
        self->handleRegistryGlobalRemove(name);
    }
}

class CompositorSettingsClient::Proxy final : public QtWayland::agildo_settings_v1
{
public:
    explicit Proxy(CompositorSettingsClient *owner) : m_owner(owner) {}

protected:
    void agildo_settings_v1_state(uint32_t scale_percent, uint32_t minimize_effect, const QString &wallpaper_path,
                                  const QString &cursor_theme, uint32_t cursor_size, int32_t pointer_speed_percent,
                                  uint32_t pointer_accel_profile, uint32_t natural_scroll, uint32_t tap_to_click,
                                  const QString &keyboard_layout, const QString &keyboard_variant,
                                  uint32_t repeat_rate, uint32_t repeat_delay,
                                  uint32_t xwayland_default_scale) override
    {
        if (!m_owner) {
            return;
        }
        m_owner->updateScalePercent(static_cast<int>(scale_percent));
        m_owner->updateMinimizeEffect(static_cast<int>(minimize_effect));
        m_owner->updateWallpaperPath(wallpaper_path);
        m_owner->updateCursorConfig(cursor_theme, static_cast<int>(cursor_size));
        m_owner->updatePointerConfig(static_cast<int>(pointer_speed_percent), static_cast<int>(pointer_accel_profile),
                                       natural_scroll != 0, tap_to_click != 0);
        m_owner->updateKeyboardConfig(keyboard_layout, keyboard_variant, static_cast<int>(repeat_rate),
                                        static_cast<int>(repeat_delay));
        m_owner->updateXwaylandDefaultScale(static_cast<int>(xwayland_default_scale));
    }

    void agildo_settings_v1_xwayland_scale_rules_reset() override
    {
        if (m_owner) {
            m_owner->m_pendingRules.clear();
        }
    }

    void agildo_settings_v1_xwayland_scale_rule(uint32_t match_type, const QString &pattern,
                                                uint32_t scale_percent) override
    {
        if (!m_owner) {
            return;
        }
        QVariantMap entry;
        entry.insert(QStringLiteral("matchType"), static_cast<int>(match_type));
        entry.insert(QStringLiteral("matchTypeName"), matchTypeNameFor(match_type));
        entry.insert(QStringLiteral("pattern"), pattern);
        entry.insert(QStringLiteral("scalePercent"), static_cast<int>(scale_percent));
        m_owner->m_pendingRules.append(entry);
    }

    void agildo_settings_v1_xwayland_scale_rules_done() override
    {
        if (!m_owner) {
            return;
        }
        m_owner->m_xwaylandScaleRules = m_owner->m_pendingRules;
        m_owner->m_pendingRules.clear();
        Q_EMIT m_owner->xwaylandScaleRulesChanged();
    }

    void agildo_settings_v1_done() override
    {
        if (m_owner) {
            m_owner->setReady(true);
        }
    }

    void agildo_settings_v1_output_scale_changed(uint32_t scale_percent) override
    {
        if (m_owner) {
            m_owner->updateScalePercent(static_cast<int>(scale_percent));
        }
    }

    void agildo_settings_v1_minimize_effect_changed(uint32_t effect_mode) override
    {
        if (m_owner) {
            m_owner->updateMinimizeEffect(static_cast<int>(effect_mode));
        }
    }

    void agildo_settings_v1_wallpaper_changed(const QString &path) override
    {
        if (m_owner) {
            m_owner->updateWallpaperPath(path);
        }
    }

    void agildo_settings_v1_cursor_config_changed(const QString &theme, uint32_t size) override
    {
        if (m_owner) {
            m_owner->updateCursorConfig(theme, static_cast<int>(size));
        }
    }

    void agildo_settings_v1_pointer_config_changed(int32_t speed_percent, uint32_t accel_profile,
                                                    uint32_t natural_scroll, uint32_t tap_to_click) override
    {
        if (m_owner) {
            m_owner->updatePointerConfig(static_cast<int>(speed_percent), static_cast<int>(accel_profile),
                                           natural_scroll != 0, tap_to_click != 0);
        }
    }

    void agildo_settings_v1_keyboard_config_changed(const QString &layout, const QString &variant,
                                                     uint32_t repeat_rate, uint32_t repeat_delay) override
    {
        if (m_owner) {
            m_owner->updateKeyboardConfig(layout, variant, static_cast<int>(repeat_rate),
                                            static_cast<int>(repeat_delay));
        }
    }

    void agildo_settings_v1_xwayland_default_scale_changed(uint32_t scale_percent) override
    {
        if (m_owner) {
            m_owner->updateXwaylandDefaultScale(static_cast<int>(scale_percent));
        }
    }

private:
    CompositorSettingsClient *m_owner = nullptr;
};

CompositorSettingsClient::CompositorSettingsClient(QObject *parent) : QObject(parent)
{
    bindToRegistry();
}

CompositorSettingsClient::~CompositorSettingsClient()
{
    teardownWayland();
}

void CompositorSettingsClient::reconnect()
{
    teardownWayland();
    bindToRegistry();
}

void CompositorSettingsClient::bindToRegistry()
{
    auto *waylandApp = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    if (!waylandApp) {
        return;
    }

    wl_display *display = waylandApp->display();
    if (!display) {
        return;
    }

    m_display = display;
    m_registry = wl_display_get_registry(display);
    if (!m_registry) {
        return;
    }

    static const wl_registry_listener kRegistryListener = {
        &CompositorSettingsClient::onRegistryGlobal,
        &CompositorSettingsClient::onRegistryGlobalRemove,
    };

    wl_registry_add_listener(m_registry, &kRegistryListener, this);
    wl_display_roundtrip(m_display);

    if (m_proxy && m_proxy->isInitialized()) {
        wl_display_roundtrip(m_display);
    }
}

void CompositorSettingsClient::teardownWayland()
{
    if (m_proxy) {
        if (m_proxy->isInitialized()) {
            m_proxy->destroy();
        }
        m_proxy.reset();
    }
    if (m_registry) {
        wl_registry_destroy(m_registry);
        m_registry = nullptr;
    }
    m_globalName = 0;
    flushDisplay();
    m_display = nullptr;
    setReady(false);
    setConnected(false);
}

void CompositorSettingsClient::flushDisplay()
{
    if (m_display) {
        wl_display_flush(m_display);
    }
}

void CompositorSettingsClient::handleRegistryGlobal(uint32_t name, const char *interface, uint32_t version)
{
    if (!interface || std::strcmp(interface, "agildo_settings_v1") != 0 || !m_registry) {
        return;
    }

    if (m_proxy) {
        if (m_proxy->isInitialized()) {
            m_proxy->destroy();
        }
        m_proxy.reset();
    }

    const int bindVersion = static_cast<int>(std::min<uint32_t>(version, 1U));
    m_proxy = std::make_unique<Proxy>(this);
    m_proxy->init(m_registry, static_cast<int>(name), bindVersion);
    m_globalName = name;
    setConnected(m_proxy->isInitialized());
}

void CompositorSettingsClient::handleRegistryGlobalRemove(uint32_t name)
{
    if (name == m_globalName && m_globalName != 0) {
        m_globalName = 0;
        if (m_proxy) {
            if (m_proxy->isInitialized()) {
                m_proxy->destroy();
            }
            m_proxy.reset();
        }
        setReady(false);
        setConnected(false);
    }
}

void CompositorSettingsClient::setConnected(bool value)
{
    if (m_connected != value) {
        m_connected = value;
        Q_EMIT connectedChanged();
    }
}

void CompositorSettingsClient::setReady(bool value)
{
    if (m_ready != value) {
        m_ready = value;
        Q_EMIT readyChanged();
    }
}

void CompositorSettingsClient::updateScalePercent(int value)
{
    if (m_scalePercent != value) {
        m_scalePercent = value;
        Q_EMIT scalePercentChanged();
    }
}

void CompositorSettingsClient::updateMinimizeEffect(int value)
{
    if (m_minimizeEffect != value) {
        m_minimizeEffect = value;
        Q_EMIT minimizeEffectChanged();
    }
}

void CompositorSettingsClient::updateWallpaperPath(const QString &value)
{
    if (m_wallpaperPath != value) {
        m_wallpaperPath = value;
        Q_EMIT wallpaperPathChanged();
    }
}

void CompositorSettingsClient::updateCursorConfig(const QString &theme, int size)
{
    if (m_cursorTheme != theme) {
        m_cursorTheme = theme;
        Q_EMIT cursorThemeChanged();
    }
    if (m_cursorSize != size) {
        m_cursorSize = size;
        Q_EMIT cursorSizeChanged();
    }
}

void CompositorSettingsClient::updatePointerConfig(int speed, int accelProfile, bool naturalScroll, bool tapToClick)
{
    if (m_pointerSpeed != speed) {
        m_pointerSpeed = speed;
        Q_EMIT pointerSpeedChanged();
    }
    if (m_pointerAccelProfile != accelProfile) {
        m_pointerAccelProfile = accelProfile;
        Q_EMIT pointerAccelProfileChanged();
    }
    if (m_naturalScroll != naturalScroll) {
        m_naturalScroll = naturalScroll;
        Q_EMIT naturalScrollChanged();
    }
    if (m_tapToClick != tapToClick) {
        m_tapToClick = tapToClick;
        Q_EMIT tapToClickChanged();
    }
}

void CompositorSettingsClient::updateKeyboardConfig(const QString &layout, const QString &variant, int rate, int delay)
{
    if (m_keyboardLayout != layout) {
        m_keyboardLayout = layout;
        Q_EMIT keyboardLayoutChanged();
    }
    if (m_keyboardVariant != variant) {
        m_keyboardVariant = variant;
        Q_EMIT keyboardVariantChanged();
    }
    if (m_repeatRate != rate) {
        m_repeatRate = rate;
        Q_EMIT repeatRateChanged();
    }
    if (m_repeatDelay != delay) {
        m_repeatDelay = delay;
        Q_EMIT repeatDelayChanged();
    }
}

void CompositorSettingsClient::updateXwaylandDefaultScale(int value)
{
    if (m_xwaylandDefaultScale != value) {
        m_xwaylandDefaultScale = value;
        Q_EMIT xwaylandDefaultScaleChanged();
    }
}

void CompositorSettingsClient::setOutputScale(int scalePercent)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->set_output_scale(static_cast<uint32_t>(std::clamp(scalePercent, 100, 300)));
    flushDisplay();
}

void CompositorSettingsClient::setMinimizeEffect(int effectMode)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->set_minimize_effect(static_cast<uint32_t>(effectMode == 1 ? 1 : 0));
    flushDisplay();
}

void CompositorSettingsClient::setWallpaper(const QString &path)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->set_wallpaper(path);
    flushDisplay();
}

void CompositorSettingsClient::setCursorConfig(const QString &theme, int size)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->set_cursor_config(theme, static_cast<uint32_t>(std::clamp(size, 16, 64)));
    flushDisplay();
}

void CompositorSettingsClient::setPointerConfig(int speedPercent, int accelProfile, bool naturalScroll,
                                                bool tapToClick)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->set_pointer_config(std::clamp(speedPercent, -100, 100), static_cast<uint32_t>(accelProfile == 1 ? 1 : 0),
                                  naturalScroll ? 1U : 0U, tapToClick ? 1U : 0U);
    flushDisplay();
}

void CompositorSettingsClient::setKeyboardConfig(const QString &layout, const QString &variant, int repeatRate,
                                                 int repeatDelay)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->set_keyboard_config(layout, variant, static_cast<uint32_t>(std::clamp(repeatRate, 1, 200)),
                                   static_cast<uint32_t>(std::clamp(repeatDelay, 100, 2000)));
    flushDisplay();
}

void CompositorSettingsClient::setXwaylandDefaultScale(int scalePercent)
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    const int clamped = (scalePercent <= 0) ? 0 : std::clamp(scalePercent, 50, 300);
    m_proxy->set_xwayland_default_scale(static_cast<uint32_t>(clamped));
    flushDisplay();
}

void CompositorSettingsClient::setXwaylandScaleRule(int matchType, const QString &pattern, int scalePercent)
{
    if (!m_proxy || !m_proxy->isInitialized() || pattern.trimmed().isEmpty()) {
        return;
    }
    const int clampedType = std::clamp(matchType, 0, 2);
    const int clampedScale = (scalePercent <= 0) ? 0 : std::clamp(scalePercent, 50, 300);
    m_proxy->set_xwayland_scale_rule(static_cast<uint32_t>(clampedType), pattern.trimmed(),
                                     static_cast<uint32_t>(clampedScale));
    flushDisplay();
}

void CompositorSettingsClient::removeXwaylandScaleRule(int matchType, const QString &pattern)
{
    if (!m_proxy || !m_proxy->isInitialized() || pattern.trimmed().isEmpty()) {
        return;
    }
    const int clampedType = std::clamp(matchType, 0, 2);
    m_proxy->remove_xwayland_scale_rule(static_cast<uint32_t>(clampedType), pattern.trimmed());
    flushDisplay();
}

void CompositorSettingsClient::clearXwaylandScaleRules()
{
    if (!m_proxy || !m_proxy->isInitialized()) {
        return;
    }
    m_proxy->clear_xwayland_scale_rules();
    flushDisplay();
}

} // namespace AgildoSettings
