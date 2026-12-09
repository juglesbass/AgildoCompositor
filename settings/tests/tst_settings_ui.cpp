#include "mock_settings_backend.h"

#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QtQuickTest/quicktest.h>

class SettingsTestSetup : public QObject
{
    Q_OBJECT

public:
    SettingsTestSetup() = default;

public Q_SLOTS:
    void applicationAvailable()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

    void qmlEngineAvailable(QQmlEngine *engine)
    {
        engine->rootContext()->setContextProperty(QStringLiteral("compositorSettings"), &m_compositorSettings);
        engine->rootContext()->setContextProperty(QStringLiteral("outputManager"), &m_outputManager);
        engine->rootContext()->setContextProperty(QStringLiteral("systemAppearance"), &m_systemAppearance);
        engine->rootContext()->setContextProperty(QStringLiteral("systemInfo"), &m_systemInfo);
        engine->rootContext()->setContextProperty(QStringLiteral("initialPage"), QStringLiteral("appearance"));
        engine->rootContext()->setContextProperty(QStringLiteral("appVersion"), QStringLiteral("0.1.0"));
    }

private:
    MockCompositorSettings m_compositorSettings;
    MockOutputManager m_outputManager;
    MockSystemAppearance m_systemAppearance;
    MockSystemInfo m_systemInfo;
};

QUICK_TEST_MAIN_WITH_SETUP(agildo_settings_ui, SettingsTestSetup)

#include "tst_settings_ui.moc"
