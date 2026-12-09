#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

#include <cstdint>
#include <memory>
#include <vector>

struct wl_display;
struct wl_registry;

namespace AgildoSettings
{

class OutputManagerClient : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)
    Q_PROPERTY(QVariantList heads READ heads NOTIFY headsChanged)
    Q_PROPERTY(bool pendingConfirmation READ pendingConfirmation NOTIFY pendingConfirmationChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    explicit OutputManagerClient(QObject *parent = nullptr);
    ~OutputManagerClient() override;

    bool isAvailable() const { return m_available; }
    QVariantList heads() const { return m_heads; }
    bool pendingConfirmation() const { return m_pendingConfirmation; }
    QString lastError() const { return m_lastError; }

    Q_INVOKABLE void reconnect();
    Q_INVOKABLE bool applyHeadConfig(const QString &headName, bool enabled, int modeIndex, int x, int y,
                                       int transform);
    Q_INVOKABLE void confirmPendingChanges();
    Q_INVOKABLE void revertPendingChanges();

Q_SIGNALS:
    void availableChanged();
    void headsChanged();
    void pendingConfirmationChanged();
    void lastErrorChanged();
    void applySucceeded();
    void applyFailed(const QString &message);

private:
    class ManagerProxy;
    class HeadProxy;
    class ModeProxy;
    class ConfigProxy;

    struct HeadSnapshot {
        QString name;
        bool enabled = true;
        int x = 0;
        int y = 0;
        int transform = 0;
        int modeWidth = 0;
        int modeHeight = 0;
        int modeRefreshMhz = 0;
    };

    static void onRegistryGlobal(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                                 uint32_t version);
    static void onRegistryGlobalRemove(void *data, struct wl_registry *registry, uint32_t name);

    void bindToRegistry();
    void teardownWayland();
    void rebuildHeadsModel();
    void setAvailable(bool value);
    void setPendingConfirmation(bool value);
    void setLastError(const QString &error);
    bool submitSnapshots(const std::vector<HeadSnapshot> &snapshots);

    void handleRegistryGlobal(uint32_t name, const char *interface, uint32_t version);
    void handleRegistryGlobalRemove(uint32_t name);
    void handleManagerHead(std::unique_ptr<HeadProxy> head);
    void handleManagerDone(uint32_t serial);
    void handleManagerFinished();
    void handleConfigSucceeded();
    void handleConfigFailed(const QString &message);
    void removeHead(HeadProxy *head);

    wl_display *m_display = nullptr;
    wl_registry *m_registry = nullptr;
    uint32_t m_globalName = 0;
    uint32_t m_serial = 0;
    bool m_hasSerial = false;

    std::unique_ptr<ManagerProxy> m_manager;
    std::vector<std::unique_ptr<HeadProxy>> m_headProxies;
    std::unique_ptr<ConfigProxy> m_activeConfig;
    std::vector<HeadSnapshot> m_previousSnapshot;

    bool m_available = false;
    bool m_pendingConfirmation = false;
    bool m_reverting = false;
    QString m_lastError;
    QVariantList m_heads;
};

} // namespace AgildoSettings
