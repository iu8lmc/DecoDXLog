#include "ThemeManager.h"

#include <QAccessible>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>

using decodium::ui::ThemeManager;

class AccessibilityTest : public QObject {
    Q_OBJECT
    QTemporaryDir profile;

    static double luminance(QColor c)
    {
        auto linear = [](double x) {
            return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
    }

private slots:
    void initTestCase()
    {
        QVERIFY(profile.isValid());
        QCoreApplication::setOrganizationName("DecodiumTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
    }

    void preferences()
    {
        ThemeManager theme;
        QCOMPARE(theme.interfaceScale(), 100);
        QVERIFY(!theme.highContrast());
        QVERIFY(!theme.increasedSpacing());
        const auto row = theme.rowHeight();
        const auto panel = theme.panelHeight();
        theme.setCustomBgColor("#ffffff");
        theme.setCustomColorsEnabled(true);
        const auto original = theme.bgDeep();
        theme.setHighContrast(true);
        theme.setIncreasedSpacing(true);
        for (int scale : {125, 150, 100}) {
            theme.setInterfaceScale(scale);
            ThemeManager restored;
            QCOMPARE(restored.interfaceScale(), scale);
            QCOMPARE(ThemeManager::startupScale("1.2").toDouble(), 1.2 * scale / 100.0);
            if (scale == 100)
                QVERIFY(ThemeManager::startupScale({}).isEmpty());
            else
                QCOMPARE(ThemeManager::startupScale({}).toDouble(), scale / 100.0);
            QVERIFY(restored.highContrast());
            QVERIFY(restored.increasedSpacing());
            QVERIFY(restored.rowHeight() > row);
            QVERIFY(restored.panelHeight() > panel);
            QCOMPARE(restored.bgDeep(), QColor(Qt::black));
        }
        theme.setHighContrast(false);
        QCOMPARE(theme.bgDeep(), original);
        QSettings().setValue("theme/interfaceScale", 999);
        QCOMPARE(ThemeManager::savedScale(), 100);
    }

    void contrast()
    {
        ThemeManager t;
        t.setHighContrast(true);
        for (auto bg : {t.bgDeep(), t.bgMedium(), t.bgLight(), t.panelColor(), t.panelHeader(), t.rowMatchBg()})
            for (auto fg : {t.textPrimary(), t.textSecondary(), t.primaryColor(), t.secondaryColor(),
                            t.accentColor(), t.warningColor(), t.errorColor(), t.successColor()})
                QVERIFY((luminance(fg) + 0.05) / (luminance(bg) + 0.05) >= 4.5);
    }

    void iconButton()
    {
        ThemeManager theme;
        qmlRegisterSingletonInstance("Decodium.UI", 1, 0, "Theme", &theme);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl::fromLocalFile(QStringLiteral(UI_QML_DIR "/PanelControl.qml")));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        QScopedPointer<QObject> button(component.createWithInitialProperties({{"glyph", "+"}, {"hint", "Expand"}}));
        QVERIFY(button);
        QVERIFY(button->property("activeFocusOnTab").toBool());
        auto *iface = QAccessible::queryAccessibleInterface(button.data());
        QVERIFY(iface);
        QCOMPARE(iface->role(), QAccessible::Button);
        QCOMPARE(iface->text(QAccessible::Name), QStringLiteral("Expand"));
    }
};

QTEST_MAIN(AccessibilityTest)
#include "tst_accessibility.moc"
