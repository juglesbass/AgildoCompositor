#include "output_manager_client.h"

#include "qwayland-wlr-output-management-unstable-v1.h"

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

QString formatModeLabel(int width, int height, int refreshMhz)
{
    if (refreshMhz > 0) {
        const double hz = static_cast<double>(refreshMhz) / 1000.0;
        return QStringLiteral("%1 × %2 @ %3 Hz").arg(width).arg(height).arg(QString::number(hz, 'f', 2));
    }
    return QStringLiteral("%1 × %2").arg(width).arg(height);
}

} // namespace

class OutputManagerClient::ModeProxy final : public QtWayland::zwlr_output_mode_v1
{
public:
    explicit ModeProxy(HeadProxy *head) : m_head(head) {}
    ~ModeProxy() override
    {
        if (isInitialized()) {
            if (zwlr_output_mode_v1_get_version(object()) >= 3) {
                release();
            }
        }
    }

    int width = 0;
    int height = 0;
    int refreshMhz = 0;
    bool preferred = false;
    bool finished = false;

protected:
    void zwlr_output_mode_v1_size(int32_t w, int32_t h) override
    {
        width = w;
        height = h;
    }

    void zwlr_output_mode_v1_refresh(int32_t r) override
    {
        refreshMhz = r;
    }

    void zwlr_output_mode_v1_preferred() override
    {
        preferred = true;
    }

    void zwlr_output_mode_v1_finished() override;

private:
    HeadProxy *m_head = nullptr;
};

class OutputManagerClient::HeadProxy final : public QtWayland::zwlr_output_head_v1
{
public:
    explicit HeadProxy(OutputManagerClient *owner) : m_owner(owner) {}
    ~HeadProxy() override
    {
        modes.clear();
        if (isInitialized()) {
            if (zwlr_output_head_v1_get_version(object()) >= 3) {
                release();
            }
        }
    }

    QString name;
    QString description;
    QString make;
    QString model;
    int physicalWidthMm = 0;
    int physicalHeightMm = 0;
    bool enabled = true;
    int x = 0;
    int y = 0;
    int transform = 0;
    double scale = 1.0;
    ModeProxy *currentMode = nullptr;
    std::vector<std::unique_ptr<ModeProxy>> modes;

    void removeMode(ModeProxy *mode)
    {
        if (currentMode == mode) {
            currentMode = nullptr;
        }
        modes.erase(std::remove_if(modes.begin(), modes.end(),
                                   [mode](const std::unique_ptr<ModeProxy> &ptr) { return ptr.get() == mode; }),
                    modes.end());
    }

    ModeProxy *findMatchingMode(int w, int h, int refreshMhz) const
    {
        for (const auto &m : modes) {
            if (m->width == w && m->height == h && m->refreshMhz == refreshMhz) {
                return m.get();
            }
        }
        for (const auto &m : modes) {
            if (m->width == w && m->height == h) {
                return m.get();
            }
        }
        return nullptr;
    }

protected:
    void zwlr_output_head_v1_name(const QString &n) override { name = n; }
    void zwlr_output_head_v1_description(const QString &d) override { description = d; }
    void zwlr_output_head_v1_make(const QString &m) override { make = m; }
    void zwlr_output_head_v1_model(const QString &m) override { model = m; }
    void zwlr_output_head_v1_physical_size(int32_t w, int32_t h) override
    {
        physicalWidthMm = w;
        physicalHeightMm = h;
    }
    void zwlr_output_head_v1_enabled(int32_t e) override { enabled = (e != 0); }
    void zwlr_output_head_v1_position(int32_t px, int32_t py) override
    {
        x = px;
        y = py;
    }
    void zwlr_output_head_v1_transform(int32_t t) override { transform = t; }
    void zwlr_output_head_v1_scale(wl_fixed_t s) override { scale = wl_fixed_to_double(s); }

    void zwlr_output_head_v1_mode(struct ::zwlr_output_mode_v1 *modeObj) override
    {
        auto mode = std::make_unique<ModeProxy>(this);
        mode->init(modeObj);
        modes.push_back(std::move(mode));
    }

    void zwlr_output_head_v1_current_mode(struct ::zwlr_output_mode_v1 *modeObj) override
    {
        currentMode = nullptr;
        for (const auto &m : modes) {
            if (m->object() == modeObj) {
                currentMode = m.get();
                break;
            }
        }
    }

    void zwlr_output_head_v1_finished() override
    {
        if (m_owner) {
            m_owner->removeHead(this);
        }
    }

private:
    OutputManagerClient *m_owner = nullptr;
};

void OutputManagerClient::ModeProxy::zwlr_output_mode_v1_finished()
{
    finished = true;
    if (m_head) {
        m_head->removeMode(this);
    }
}

class OutputManagerClient::ManagerProxy final : public QtWayland::zwlr_output_manager_v1
{
public:
    explicit ManagerProxy(OutputManagerClient *owner) : m_owner(owner) {}

protected:
    void zwlr_output_manager_v1_head(struct ::zwlr_output_head_v1 *headObj) override
    {
        if (!m_owner) {
            return;
        }
        auto head = std::make_unique<HeadProxy>(m_owner);
        head->init(headObj);
        m_owner->handleManagerHead(std::move(head));
    }

    void zwlr_output_manager_v1_done(uint32_t serial) override
    {
        if (m_owner) {
            m_owner->handleManagerDone(serial);
        }
    }

    void zwlr_output_manager_v1_finished() override
    {
        if (m_owner) {
            m_owner->handleManagerFinished();
        }
    }

private:
    OutputManagerClient *m_owner = nullptr;
};

class OutputManagerClient::ConfigProxy final : public QtWayland::zwlr_output_configuration_v1
{
public:
    explicit ConfigProxy(OutputManagerClient *owner) : m_owner(owner) {}
    ~ConfigProxy() override
    {
        if (isInitialized()) {
            destroy();
        }
    }

protected:
    void zwlr_output_configuration_v1_succeeded() override
    {
        if (m_owner) {
            m_owner->handleConfigSucceeded();
        }
    }

    void zwlr_output_configuration_v1_failed() override
    {
        if (m_owner) {
            m_owner->handleConfigFailed(QObject::tr("O compositor rejeitou a configuração solicitada para a tela."));
        }
    }

    void zwlr_output_configuration_v1_cancelled() override
    {
        if (m_owner) {
            m_owner->handleConfigFailed(QObject::tr("A configuração de tela foi cancelada por mudança concorrente."));
        }
    }

private:
    OutputManagerClient *m_owner = nullptr;
};

OutputManagerClient::OutputManagerClient(QObject *parent) : QObject(parent)
{
    bindToRegistry();
}

OutputManagerClient::~OutputManagerClient()
{
    teardownWayland();
}

void OutputManagerClient::onRegistryGlobal(void *data, wl_registry *, uint32_t name, const char *interface,
                                           uint32_t version)
{
    if (auto *self = static_cast<OutputManagerClient *>(data)) {
        self->handleRegistryGlobal(name, interface, version);
    }
}

void OutputManagerClient::onRegistryGlobalRemove(void *data, wl_registry *, uint32_t name)
{
    if (auto *self = static_cast<OutputManagerClient *>(data)) {
        self->handleRegistryGlobalRemove(name);
    }
}

void OutputManagerClient::reconnect()
{
    teardownWayland();
    bindToRegistry();
}

void OutputManagerClient::bindToRegistry()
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
        &OutputManagerClient::onRegistryGlobal,
        &OutputManagerClient::onRegistryGlobalRemove,
    };

    wl_registry_add_listener(m_registry, &kRegistryListener, this);
    wl_display_roundtrip(m_display);

    if (m_manager && m_manager->isInitialized()) {
        wl_display_roundtrip(m_display);
    }
}

void OutputManagerClient::teardownWayland()
{
    m_activeConfig.reset();
    m_headProxies.clear();
    if (m_manager) {
        if (m_manager->isInitialized()) {
            m_manager->stop();
        }
        m_manager.reset();
    }
    if (m_registry) {
        wl_registry_destroy(m_registry);
        m_registry = nullptr;
    }
    if (m_display) {
        wl_display_flush(m_display);
        m_display = nullptr;
    }
    m_globalName = 0;
    m_serial = 0;
    m_hasSerial = false;
    setAvailable(false);
}

void OutputManagerClient::handleRegistryGlobal(uint32_t name, const char *interface, uint32_t version)
{
    if (!interface || std::strcmp(interface, "zwlr_output_manager_v1") != 0 || !m_registry) {
        return;
    }

    m_headProxies.clear();
    m_manager = std::make_unique<ManagerProxy>(this);
    const int bindVersion = static_cast<int>(std::min<uint32_t>(version, 4U));
    m_manager->init(m_registry, static_cast<int>(name), bindVersion);
    m_globalName = name;
    setAvailable(m_manager->isInitialized());
}

void OutputManagerClient::handleRegistryGlobalRemove(uint32_t name)
{
    if (name == m_globalName && m_globalName != 0) {
        m_globalName = 0;
        m_activeConfig.reset();
        m_headProxies.clear();
        m_manager.reset();
        setAvailable(false);
        rebuildHeadsModel();
    }
}

void OutputManagerClient::handleManagerHead(std::unique_ptr<HeadProxy> head)
{
    m_headProxies.push_back(std::move(head));
}

void OutputManagerClient::handleManagerDone(uint32_t serial)
{
    m_serial = serial;
    m_hasSerial = true;
    rebuildHeadsModel();
}

void OutputManagerClient::handleManagerFinished()
{
    m_activeConfig.reset();
    m_headProxies.clear();
    m_manager.reset();
    setAvailable(false);
    rebuildHeadsModel();
}

void OutputManagerClient::removeHead(HeadProxy *head)
{
    m_headProxies.erase(
        std::remove_if(m_headProxies.begin(), m_headProxies.end(),
                       [head](const std::unique_ptr<HeadProxy> &ptr) { return ptr.get() == head; }),
        m_headProxies.end());
    rebuildHeadsModel();
}

void OutputManagerClient::rebuildHeadsModel()
{
    QVariantList nextHeads;
    for (const auto &head : m_headProxies) {
        QVariantList modesList;
        int currentIdx = -1;
        for (int i = 0; i < static_cast<int>(head->modes.size()); ++i) {
            const ModeProxy *m = head->modes.at(static_cast<size_t>(i)).get();
            if (head->currentMode == m) {
                currentIdx = i;
            }
            QVariantMap mm;
            mm.insert(QStringLiteral("index"), i);
            mm.insert(QStringLiteral("width"), m->width);
            mm.insert(QStringLiteral("height"), m->height);
            mm.insert(QStringLiteral("refreshMhz"), m->refreshMhz);
            mm.insert(QStringLiteral("preferred"), m->preferred);
            mm.insert(QStringLiteral("label"), formatModeLabel(m->width, m->height, m->refreshMhz));
            modesList.append(mm);
        }
        if (currentIdx < 0 && !head->modes.empty()) {
            currentIdx = 0;
        }

        int currentW = 0;
        int currentH = 0;
        int currentRefresh = 0;
        if (head->currentMode) {
            currentW = head->currentMode->width;
            currentH = head->currentMode->height;
            currentRefresh = head->currentMode->refreshMhz;
        } else if (!head->modes.empty()) {
            currentW = head->modes.front()->width;
            currentH = head->modes.front()->height;
            currentRefresh = head->modes.front()->refreshMhz;
        }

        QVariantMap hm;
        hm.insert(QStringLiteral("name"), head->name);
        hm.insert(QStringLiteral("description"), head->description);
        hm.insert(QStringLiteral("make"), head->make);
        hm.insert(QStringLiteral("model"), head->model);
        hm.insert(QStringLiteral("enabled"), head->enabled);
        hm.insert(QStringLiteral("x"), head->x);
        hm.insert(QStringLiteral("y"), head->y);
        hm.insert(QStringLiteral("transform"), head->transform);
        hm.insert(QStringLiteral("scale"), head->scale);
        hm.insert(QStringLiteral("physicalWidthMm"), head->physicalWidthMm);
        hm.insert(QStringLiteral("physicalHeightMm"), head->physicalHeightMm);
        hm.insert(QStringLiteral("currentWidth"), currentW);
        hm.insert(QStringLiteral("currentHeight"), currentH);
        hm.insert(QStringLiteral("currentRefreshMhz"), currentRefresh);
        hm.insert(QStringLiteral("currentModeIndex"), currentIdx);
        hm.insert(QStringLiteral("modes"), modesList);
        nextHeads.append(hm);
    }

    m_heads = std::move(nextHeads);
    Q_EMIT headsChanged();
}

bool OutputManagerClient::applyHeadConfig(const QString &headName, bool enabled, int modeIndex, int x, int y,
                                          int transform)
{
    if (!m_manager || !m_manager->isInitialized() || !m_hasSerial) {
        const QString err = tr("Gerenciador de saídas Wayland indisponível nesta sessão.");
        setLastError(err);
        Q_EMIT applyFailed(err);
        return false;
    }

    std::vector<HeadSnapshot> prevSnapshots;
    std::vector<HeadSnapshot> targetSnapshots;
    int enabledAfter = 0;
    bool foundTarget = false;

    for (const auto &head : m_headProxies) {
        HeadSnapshot cur;
        cur.name = head->name;
        cur.enabled = head->enabled;
        cur.x = head->x;
        cur.y = head->y;
        cur.transform = head->transform;
        if (head->currentMode) {
            cur.modeWidth = head->currentMode->width;
            cur.modeHeight = head->currentMode->height;
            cur.modeRefreshMhz = head->currentMode->refreshMhz;
        }
        prevSnapshots.push_back(cur);

        HeadSnapshot next = cur;
        if (head->name == headName) {
            foundTarget = true;
            next.enabled = enabled;
            next.x = x;
            next.y = y;
            next.transform = std::clamp(transform, 0, 7);
            if (modeIndex >= 0 && modeIndex < static_cast<int>(head->modes.size())) {
                const ModeProxy *m = head->modes.at(static_cast<size_t>(modeIndex)).get();
                next.modeWidth = m->width;
                next.modeHeight = m->height;
                next.modeRefreshMhz = m->refreshMhz;
            }
        }
        if (next.enabled) {
            ++enabledAfter;
        }
        targetSnapshots.push_back(next);
    }

    if (!foundTarget) {
        const QString err = tr("Monitor \"%1\" não encontrado.").arg(headName);
        setLastError(err);
        Q_EMIT applyFailed(err);
        return false;
    }

    if (enabledAfter == 0) {
        const QString err = tr("Não é possível desativar o único monitor ativo.");
        setLastError(err);
        Q_EMIT applyFailed(err);
        return false;
    }

    m_previousSnapshot = std::move(prevSnapshots);
    m_reverting = false;
    setLastError(QString());
    return submitSnapshots(targetSnapshots);
}

bool OutputManagerClient::submitSnapshots(const std::vector<HeadSnapshot> &snapshots)
{
    if (!m_manager || !m_manager->isInitialized() || !m_hasSerial) {
        return false;
    }

    m_activeConfig = std::make_unique<ConfigProxy>(this);
    m_activeConfig->init(m_manager->create_configuration(m_serial));
    if (!m_activeConfig->isInitialized()) {
        m_activeConfig.reset();
        return false;
    }

    for (const auto &head : m_headProxies) {
        const auto it = std::find_if(snapshots.begin(), snapshots.end(),
                                     [&head](const HeadSnapshot &s) { return s.name == head->name; });
        const HeadSnapshot snap = (it != snapshots.end()) ? *it : HeadSnapshot{head->name, head->enabled, head->x,
                                                                               head->y, head->transform, 0, 0, 0};

        if (!snap.enabled) {
            m_activeConfig->disable_head(head->object());
            continue;
        }

        // Mantem agildo_settings_v1.set_output_scale como unico dono da escala:
        // aqui configuramos apenas modo, posicao e rotacao, sem enviar set_scale.
        QtWayland::zwlr_output_configuration_head_v1 cfgHead(m_activeConfig->enable_head(head->object()));
        if (ModeProxy *mode = head->findMatchingMode(snap.modeWidth, snap.modeHeight, snap.modeRefreshMhz)) {
            cfgHead.set_mode(mode->object());
        }
        cfgHead.set_position(snap.x, snap.y);
        cfgHead.set_transform(snap.transform);
    }

    m_activeConfig->apply();
    if (m_display) {
        wl_display_flush(m_display);
    }
    return true;
}

void OutputManagerClient::handleConfigSucceeded()
{
    m_activeConfig.reset();
    if (m_reverting) {
        m_reverting = false;
        m_previousSnapshot.clear();
        setPendingConfirmation(false);
        return;
    }
    setPendingConfirmation(true);
    Q_EMIT applySucceeded();
}

void OutputManagerClient::handleConfigFailed(const QString &message)
{
    m_activeConfig.reset();
    m_reverting = false;
    setPendingConfirmation(false);
    setLastError(message);
    Q_EMIT applyFailed(message);
}

void OutputManagerClient::confirmPendingChanges()
{
    m_previousSnapshot.clear();
    m_reverting = false;
    setPendingConfirmation(false);
}

void OutputManagerClient::revertPendingChanges()
{
    if (m_previousSnapshot.empty()) {
        setPendingConfirmation(false);
        return;
    }
    m_reverting = true;
    if (!submitSnapshots(m_previousSnapshot)) {
        m_reverting = false;
        setPendingConfirmation(false);
    }
}

void OutputManagerClient::setAvailable(bool value)
{
    if (m_available != value) {
        m_available = value;
        Q_EMIT availableChanged();
    }
}

void OutputManagerClient::setPendingConfirmation(bool value)
{
    if (m_pendingConfirmation != value) {
        m_pendingConfirmation = value;
        Q_EMIT pendingConfirmationChanged();
    }
}

void OutputManagerClient::setLastError(const QString &error)
{
    if (m_lastError != error) {
        m_lastError = error;
        Q_EMIT lastErrorChanged();
    }
}

} // namespace AgildoSettings
