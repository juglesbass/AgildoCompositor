#pragma once

#include <QObject>
#include <QString>

#include <memory>

class QLocalServer;
class QLockFile;

namespace AgildoSettings
{

class SingleInstance : public QObject
{
    Q_OBJECT

public:
    enum class LockResult {
        Acquired,
        AlreadyRunning,
        Error,
    };

    explicit SingleInstance(QObject *parent = nullptr);
    ~SingleInstance() override;

    static QString socketName();
    static QString lockFilePath();
    static bool sendActivate(const QString &pageId, int timeoutMs = 1000);

    LockResult tryAcquireLock();
    bool startServer();
    void stop();

Q_SIGNALS:
    void activationRequested(const QString &pageId);

private:
    static QString sanitizePageId(const QString &pageId);
    void handleCommand(const QString &line);

    std::unique_ptr<QLockFile> m_lock;
    QLocalServer *m_server = nullptr;
};

} // namespace AgildoSettings
