#include "compositor_settings_client.h"
#include "output_manager_client.h"
#include "single_instance.h"
#include "system_appearance_controller.h"
#include "system_info_helper.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QLocale>
#include <QMetaObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QThread>
#include <QTranslator>

namespace
{

void loadTranslation(QGuiApplication &app, QTranslator &translator)
{
    const QString localeName = QLocale::system().name();
    QStringList candidates = {localeName};
    if (localeName.startsWith(QLatin1String("pt"))) {
        candidates.append(QStringLiteral("pt_BR"));
    } else if (localeName.startsWith(QLatin1String("en"))) {
        candidates.append(QStringLiteral("en_US"));
    } else {
        candidates.append(QStringLiteral("en_US"));
    }

    for (const QString &candidate : candidates) {
        const QString qmPath = QStringLiteral(":/i18n/agildo-settings_%1.qm").arg(candidate);
        if (translator.load(qmPath)) {
            app.installTranslator(&translator);
            return;
        }
    }
}

QString normalizePageId(const QString &raw)
{
    return raw.trimmed().toLower();
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("agildo-settings"));
    app.setOrganizationName(QStringLiteral("Agildo"));
    app.setApplicationDisplayName(QObject::tr("Configurações do Sistema"));
    app.setApplicationVersion(QStringLiteral(AGILDO_SETTINGS_VERSION));
    app.setDesktopFileName(QStringLiteral("agildo-settings"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/agildo-settings.svg")));

    QTranslator translator;
    loadTranslation(app, translator);
    app.setApplicationDisplayName(QObject::tr("Configurações do Sistema"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QObject::tr("Configurações do Sistema do AgildoCompositor"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption pageOption(QStringList{QStringLiteral("p"), QStringLiteral("page")},
                                  QObject::tr("Página inicial a exibir (appearance, displays, input, effects, system, about)."),
                                  QStringLiteral("id"));
    parser.addOption(pageOption);
    parser.process(app);

    const QString requestedPage = normalizePageId(parser.value(pageOption));

    AgildoSettings::SingleInstance singleInstance;
    const auto lockResult = singleInstance.tryAcquireLock();
    if (lockResult == AgildoSettings::SingleInstance::LockResult::AlreadyRunning) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            if (AgildoSettings::SingleInstance::sendActivate(requestedPage, 500)) {
                return 0;
            }
            QThread::msleep(60);
        }
        qWarning() << "agildo-settings: another instance is already running but did not answer IPC";
        return 0;
    }

    if (lockResult == AgildoSettings::SingleInstance::LockResult::Acquired) {
        singleInstance.startServer();
    }

    AgildoSettings::CompositorSettingsClient compositorSettings;
    AgildoSettings::OutputManagerClient outputManager;
    AgildoSettings::SystemAppearanceController systemAppearance;
    AgildoSettings::SystemInfoHelper systemInfo;

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("compositorSettings"), &compositorSettings);
    engine.rootContext()->setContextProperty(QStringLiteral("outputManager"), &outputManager);
    engine.rootContext()->setContextProperty(QStringLiteral("systemAppearance"), &systemAppearance);
    engine.rootContext()->setContextProperty(QStringLiteral("systemInfo"), &systemInfo);
    engine.rootContext()->setContextProperty(QStringLiteral("initialPage"),
                                             requestedPage.isEmpty() ? QStringLiteral("appearance") : requestedPage);
    engine.rootContext()->setContextProperty(QStringLiteral("appVersion"), QStringLiteral(AGILDO_SETTINGS_VERSION));

    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []() { QCoreApplication::exit(1); }, Qt::QueuedConnection);

    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/AgildoSettings/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }

    QObject *rootObject = engine.rootObjects().constFirst();
    QObject::connect(&singleInstance, &AgildoSettings::SingleInstance::activationRequested, rootObject,
                     [rootObject](const QString &pageId) {
                         if (!pageId.isEmpty()) {
                             QMetaObject::invokeMethod(rootObject, "navigateToPage",
                                                       Q_ARG(QVariant, QVariant(pageId)));
                         }
                         if (auto *win = qobject_cast<QQuickWindow *>(rootObject)) {
                             if (!win->isVisible()) {
                                 win->show();
                             }
                             win->showNormal();
                             win->raise();
                             win->requestActivate();
                         }
                     });

    return app.exec();
}
