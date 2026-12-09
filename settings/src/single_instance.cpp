#include "single_instance.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>

#include <unistd.h>

namespace AgildoSettings
{

namespace
{
constexpr qsizetype kMaxSocketPathBytes = 100;
constexpr qint64 kMaxLineBytes = 256;
constexpr qint64 kMaxBufferBytes = 1024;
const QLatin1String kActivatePrefix("activate:");
} // namespace

SingleInstance::SingleInstance(QObject *parent) : QObject(parent)
{
}

SingleInstance::~SingleInstance()
{
    stop();
}

QString SingleInstance::socketName()
{
    QString baseDir;
    const QByteArray xdgRuntime = qgetenv("XDG_RUNTIME_DIR");
    if (!xdgRuntime.isEmpty()) {
        const QString candidate = QDir::cleanPath(QString::fromLocal8Bit(xdgRuntime).trimmed());
        if (!candidate.isEmpty() && QFileInfo(candidate).isDir()) {
            baseDir = candidate;
        }
    }
    if (baseDir.isEmpty()) {
        const QString runtimeLoc = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (!runtimeLoc.isEmpty()) {
            const QString candidate = QDir::cleanPath(runtimeLoc);
            if (QFileInfo(candidate).isDir()) {
                baseDir = candidate;
            }
        }
    }

    bool useUidPrefix = false;
    if (baseDir.isEmpty()) {
        baseDir = QStringLiteral("/tmp");
        useUidPrefix = true;
    } else if (baseDir == QLatin1String("/tmp")) {
        useUidPrefix = true;
    }

    const QByteArray display = qgetenv("WAYLAND_DISPLAY");
    QString suffix = display.isEmpty() ? QStringLiteral("default") : QString::fromLocal8Bit(display).trimmed();
    suffix.replace(QLatin1Char('/'), QLatin1Char('_'));
    suffix.replace(QLatin1Char('\\'), QLatin1Char('_'));
    if (suffix.isEmpty()) {
        suffix = QStringLiteral("default");
    }

    const QString uidStr = QString::number(static_cast<qulonglong>(::getuid()));
    const QString prefix =
        useUidPrefix ? QStringLiteral("agildo-settings-%1-").arg(uidStr) : QStringLiteral("agildo-settings-");

    QString fullPath = baseDir + QLatin1Char('/') + prefix + suffix;
    if (fullPath.toLocal8Bit().size() > kMaxSocketPathBytes) {
        const QByteArray digest =
            QCryptographicHash::hash(fullPath.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
        const QString hashStr = QString::fromLatin1(digest);
        fullPath = baseDir + QLatin1Char('/') + prefix + hashStr;
        if (fullPath.toLocal8Bit().size() > kMaxSocketPathBytes) {
            fullPath = QStringLiteral("/tmp/agildo-settings-%1-%2").arg(uidStr, hashStr);
        }
    }
    return fullPath;
}

QString SingleInstance::lockFilePath()
{
    return socketName() + QStringLiteral(".lock");
}

QString SingleInstance::sanitizePageId(const QString &pageId)
{
    QString cleaned;
    cleaned.reserve(pageId.size());
    for (const QChar ch : pageId.trimmed().toLower()) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_')) {
            cleaned.append(ch);
        }
        if (cleaned.size() >= 64) {
            break;
        }
    }
    return cleaned;
}

SingleInstance::LockResult SingleInstance::tryAcquireLock()
{
    m_lock.reset();
    const QString path = lockFilePath();
    auto lock = std::make_unique<QLockFile>(path);
    lock->setStaleLockTime(0);

    if (lock->tryLock(0)) {
        m_lock = std::move(lock);
        return LockResult::Acquired;
    }

    if (lock->error() == QLockFile::LockFailedError) {
        if (lock->removeStaleLockFile() && lock->tryLock(0)) {
            m_lock = std::move(lock);
            return LockResult::Acquired;
        }
        if (lock->error() == QLockFile::LockFailedError) {
            return LockResult::AlreadyRunning;
        }
    }

    qWarning() << "agildo-settings: failed to acquire lock file" << path << "error=" << lock->error();
    return LockResult::Error;
}

bool SingleInstance::sendActivate(const QString &pageId, int timeoutMs)
{
    QLocalSocket socket;
    socket.connectToServer(socketName(), QIODevice::ReadWrite);
    if (!socket.waitForConnected(timeoutMs)) {
        return false;
    }

    const QString payload = QString(kActivatePrefix) + sanitizePageId(pageId) + QLatin1Char('\n');
    const QByteArray bytes = payload.toUtf8();
    if (socket.write(bytes) != bytes.size() || !socket.waitForBytesWritten(timeoutMs)) {
        socket.abort();
        return false;
    }

    if (socket.waitForReadyRead(timeoutMs)) {
        const QByteArray ack = socket.readLine(64);
        if (ack.startsWith("ok")) {
            socket.disconnectFromServer();
            return true;
        }
    }

    socket.disconnectFromServer();
    return true;
}

bool SingleInstance::startServer()
{
    if (m_server) {
        m_server->close();
        delete m_server;
        m_server = nullptr;
    }

    const QString sockPath = socketName();
    QLocalServer::removeServer(sockPath);

    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(sockPath)) {
        qWarning() << "agildo-settings: failed to listen on IPC socket" << sockPath << m_server->errorString();
        delete m_server;
        m_server = nullptr;
        return false;
    }

    QFile::setPermissions(sockPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    connect(m_server, &QLocalServer::newConnection, this, [this]() {
        while (m_server && m_server->hasPendingConnections()) {
            QLocalSocket *client = m_server->nextPendingConnection();
            if (!client) {
                continue;
            }
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            connect(client, &QLocalSocket::readyRead, this, [this, client]() {
                QByteArray buf = client->property("_ipcBuf").toByteArray();
                buf.append(client->read(kMaxBufferBytes - buf.size()));
                if (buf.size() >= kMaxBufferBytes && !buf.contains('\n')) {
                    client->disconnectFromServer();
                    return;
                }

                qsizetype newlineIdx = -1;
                while ((newlineIdx = buf.indexOf('\n')) >= 0) {
                    const QByteArray line = buf.left(newlineIdx).trimmed();
                    buf.remove(0, newlineIdx + 1);
                    if (!line.isEmpty() && line.size() <= kMaxLineBytes) {
                        handleCommand(QString::fromUtf8(line));
                        client->write("ok\n");
                        client->flush();
                    }
                }
                client->setProperty("_ipcBuf", buf);
            });
        }
    });

    return true;
}

void SingleInstance::stop()
{
    if (m_server) {
        m_server->close();
        delete m_server;
        m_server = nullptr;
    }
    QLocalServer::removeServer(socketName());
    if (m_lock) {
        m_lock->unlock();
        m_lock.reset();
    }
}

void SingleInstance::handleCommand(const QString &line)
{
    if (line.startsWith(kActivatePrefix)) {
        const QString pageId = sanitizePageId(line.mid(kActivatePrefix.size()));
        Q_EMIT activationRequested(pageId);
    } else if (line == QLatin1String("activate")) {
        Q_EMIT activationRequested(QString());
    }
}

} // namespace AgildoSettings
