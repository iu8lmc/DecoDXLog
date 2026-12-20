#include <QtQuickTest/quicktest.h>
#include <QtQml/QQmlExtensionPlugin>

#include <QCoreApplication>
#include <QSettings>
#include <QTemporaryDir>

Q_IMPORT_QML_PLUGIN(Decodium_UIPlugin)

class QuickSetup : public QObject {
    Q_OBJECT
    QTemporaryDir profile;
public slots:
    void applicationAvailable()
    {
        if (!profile.isValid()) qFatal("Unable to create test settings directory");
        QCoreApplication::setOrganizationName("DecodiumTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
    }
};

QUICK_TEST_MAIN_WITH_SETUP(maplayers, QuickSetup)
#include "tst_maplayers.moc"
