// DecoDXLog — le impostazioni che viaggiano nel Cloud.
//
// Il patto e' semplice: va tutto, meno le poche cose che parlano solo di questa
// macchina. Qui si prova che ci vada davvero tutto — anche un filtro salvato,
// che testo non e' — che il profilo attivo si ritrovi per uuid e non per numero
// di riga, e che quello che deve restare a casa resti a casa anche se il server
// prova a mandarlo.
#include "core/CloudSettings.h"
#include "core/Countries.h"
#include "core/ClubLogCty.h"
#include "core/SettingsTransfer.h"
#include <QSqlQuery>
#include <QSqlError>
#include "core/CredentialTransfer.h"
#include "core/SecretVault.h"
#include "core/LogDatabase.h"
#include "core/CallList.h"
#include "core/ActivityReport.h"
#include "core/Awards.h"
#include "core/ContestComparison.h"
#include "core/DxCampaign.h"
#include "core/QslPlanner.h"
#include "core/QslDesign.h"
#include "core/NewQsoFields.h"
#include "core/UdpReceiver.h"
#include "core/WsjtxProtocol.h"
#include "core/DxAssistant.h"
#include "core/Spots.h"
#include "app/WorldClockController.h"
#include "app/SolarController.h"
#include "app/LogLibrary.h"

#include <QSettings>
#include <QFile>
#include <QDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QImage>
#include <QPainter>
#include <QCryptographicHash>
#include <QDataStream>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTimeZone>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QTest>
#include <QTranslator>
#include <QtEndian>
#include <algorithm>
#include <memory>

using namespace decolog::core;

namespace {

// Un file di impostazioni per ogni prova: niente tocca quelle di chi lavora.
QSettings* fresh(QTemporaryDir& dir, const QString& name)
{
    return new QSettings(dir.filePath(name), QSettings::IniFormat);
}

} // namespace

class TestCloudSettings : public QObject {
    Q_OBJECT

private slots:
    void protectedCredentialEnvelopeAB()
    {
        using namespace decolog::core::credentialtransfer;
        if (!decolog::core::vault::available()) QSKIP("OpenSSL support is unavailable");
        const QList<Entry> source{{"lotw",{},"TEST1","synthetic-secret-ONE"},
                                  {"eqsl","station-uuid","TEST2","synthetic-secret-TWO"}};
        QByteArray a,b; QString error;
        QVERIFY2(seal(source,"synthetic passphrase",&a,&error),qPrintable(error));
        QVERIFY2(seal(source,"synthetic passphrase",&b,&error),qPrintable(error));
        QVERIFY(a!=b); QVERIFY(!a.contains("synthetic-secret")); QVERIFY(!a.contains("TEST1"));
        QList<Entry> restored; QVERIFY2(open(a,"synthetic passphrase",&restored,&error),qPrintable(error));
        QCOMPARE(restored.size(),2); QCOMPARE(restored.at(0).secret,source.at(0).secret);
        QCOMPARE(restored.at(1).profileUuid,source.at(1).profileUuid);
        QCOMPARE(restored.at(1).secret,source.at(1).secret);
        QVERIFY(!open(a,"wrong passphrase",&restored,&error));
        QVERIFY(restored.isEmpty());
        auto changed=QJsonDocument::fromJson(a).object();
        auto bytes=QByteArray::fromBase64(changed.value("sealed").toString().toLatin1());
        QVERIFY(bytes.size()>30); bytes[30]=char(bytes[30]^1);
        changed.insert("sealed",QString::fromLatin1(bytes.toBase64()));
        QVERIFY(!open(QJsonDocument(changed).toJson(),"synthetic passphrase",&restored,&error));
        QVERIFY(!seal({{"cloud",{},"TEST","token"}},"passphrase",&a,&error));
        QVERIFY(!seal({{"lotw","profile","TEST","secret"}},"passphrase",&a,&error));
        QVERIFY(!seal({source.first(),source.first()},"passphrase",&a,&error));
        QVERIFY(!seal(source,QString(),&a,&error));
    }
    void transferClassificationAB()
    {
        using namespace decolog::core::settingstransfer;
        QCOMPARE(classify(QStringLiteral("ui/theme")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("rig/serialPort")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("qsl/clubLogApiKey")), Classification::Sensitive);
        QCOMPARE(classify(QStringLiteral("rotor/token")), Classification::Sensitive);
        QCOMPARE(classify(QStringLiteral("credentials/lotw/stored")), Classification::Sensitive);
        QCOMPARE(classify(QStringLiteral("unrecognised/setting")), Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("rig/profiles")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("api/extensionCredentials")), Classification::Sensitive);
        QCOMPARE(classify(QStringLiteral("worldClock/cities")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("logColors/lotw")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("qsl/auto/hrdlog")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("rotor/enabled")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("udp/followDxCall")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("logs/defaultPath")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("logs/list/1/path")), Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("bandmap/zoom")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("qslPlanner/goalsJson")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("clusterWindow/windowX")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("incomingBalloon/screenX")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("Map/nightOpacity")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("chat/room")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("mirror/decfull/x")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("chatWindow/x")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("contestWindow/x")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("statsWindow/x")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("layout/windowX")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("layout/popHeight")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("layout/panel/cw/windowY")), Classification::Device);
        QCOMPARE(classify(QStringLiteral("layout/panel/cw/alwaysOnTop")), Classification::Portable);
        QCOMPARE(classify(QStringLiteral("layout/hiddenPanels")), Classification::Portable);
    }
    void transferQmlSettingsCategoriesAreClassified()
    {
        using namespace decolog::core::settingstransfer;
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR) + QStringLiteral("/qml/DecoDXLog"));
        QVERIFY2(root.exists(),qPrintable(root.path()));
        QDirIterator files(root.path(),QStringList{"*.qml"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression settings(QStringLiteral("\\bSettings\\s*\\{[^{}]*?\\bcategory\\s*:\\s*\"([^\"]+)\""));
        QSet<QString> categories;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            auto matches=settings.globalMatch(QString::fromUtf8(file.readAll()));
            while (matches.hasNext()) {
                const auto category=matches.next().captured(1); categories.insert(category);
                const auto probe=category+QStringLiteral("/__inventory_probe");
                QVERIFY2(classify(probe)!=Classification::Unknown,qPrintable(file.fileName()+QStringLiteral(": ")+category));
            }
        }
        // Dynamic board/panel categories are rooted in layout; their geometry
        // is separately classified and tested with concrete keys.
        QVERIFY(categories.size()>=15);
        QCOMPARE(classify(QStringLiteral("unclassifiedNewQmlCategory/__inventory_probe")),Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("layout/board/geometry")),Classification::Portable);
        QCOMPARE(classify(QStringLiteral("layout/panel/cw/windowX")),Classification::Device);
    }
    void transferQmlSettingsPropertiesInventory()
    {
        using namespace decolog::core::settingstransfer;
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/qml/DecoDXLog"));
        QDirIterator files(root.path(),QStringList{"*.qml"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression start(QStringLiteral("\\bSettings\\s*\\{"));
        const QRegularExpression category(QStringLiteral("\\bcategory\\s*:\\s*\"([^\"]+)\""));
        const QRegularExpression property(QStringLiteral("\\bproperty\\s+\\w+\\s+(\\w+)\\s*:"));
        QSet<QString> found;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            const auto source=QString::fromUtf8(file.readAll()); auto blocks=start.globalMatch(source);
            while (blocks.hasNext()) {
                const auto match=blocks.next(); int depth=1, end=match.capturedEnd();
                for (;end<source.size() && depth;++end) {
                    if (source.at(end)==QLatin1Char('{')) ++depth;
                    else if (source.at(end)==QLatin1Char('}')) --depth;
                }
                QVERIFY2(depth==0,qPrintable(file.fileName()));
                const auto block=source.mid(match.capturedEnd(),end-match.capturedEnd()-1);
                const auto matchCategory=category.match(block); QString prefix;
                if (QFileInfo(file).fileName()==QLatin1String("ContestLayout.qml")) prefix=QStringLiteral("layout/board");
                else if (QFileInfo(file).fileName()==QLatin1String("PanelWindow.qml")) prefix=QStringLiteral("layout/panel/cw");
                else { QVERIFY2(matchCategory.hasMatch(),qPrintable(file.fileName())); prefix=matchCategory.captured(1); }
                auto properties=property.globalMatch(block);
                while (properties.hasNext()) found.insert(prefix+QLatin1Char('/')+properties.next().captured(1));
            }
        }
        const auto keys=[](const char* text) { const auto list=QString::fromLatin1(text).split(QLatin1Char(' '),Qt::SkipEmptyParts); return QSet<QString>(list.cbegin(),list.cend()); };
        const auto device=keys("chatWindow/width chatWindow/height chatWindow/windowX chatWindow/windowY clusterWindow/width clusterWindow/height clusterWindow/windowX clusterWindow/windowY contestWindow/width contestWindow/height contestWindow/windowX contestWindow/windowY contestWindow/band contestWindow/mode contestWindow/audioFolder incomingBalloon/xFraction incomingBalloon/yFraction incomingBalloon/screenX incomingBalloon/screenY incomingBalloon/hasScreenPosition layout/popWidth layout/popHeight layout/popX layout/popY layout/windowWidth layout/windowHeight layout/windowX layout/windowY layout/panel/cw/windowWidth layout/panel/cw/windowHeight layout/panel/cw/windowX layout/panel/cw/windowY cardsWindow/width cardsWindow/height cardsWindow/windowX cardsWindow/windowY rotorWindow/width rotorWindow/height rotorWindow/windowX rotorWindow/windowY statsWindow/width statsWindow/height statsWindow/windowX statsWindow/windowY");
        const auto transient=keys("layout/contestModeOn layout/preContestHidden layout/preContestDetached layout/preContestVisibility");
        const auto portable=keys("qslPlanner/goalsJson awards/dxccOrder bandmap/band bandmap/zoom bandmap/useFilter bandmap/follow layout/clusterColumns layout/clusterColumnsContest layout/clusterWidths layout/clusterWidthsContest contest/esm contest/run layout/board/shown layout/board/floating layout/board/geometry layout/board/order contest/mults/kind contest/mults/onlyMissing layout/cwpanel/skimmerDetail layout/decodiumpanel/splitRows layout/decodiumpanel/splitColumns layout/decodiumpanel/newestOnTop layout/hiddenColumns layout/columnLayout layout/journeyColumnMigrated layout/columnWidths layout/savedFilters layout/qslTint layout/sortKey layout/sortAscending layout/leftWidth layout/rightWidth layout/bottomHeight layout/clusterBottomHeight layout/mapWidth layout/hiddenPanels layout/detachedPanels layout/clusterWindowOpen layout/dxCalendarIntroduced layout/bandMapIntroduced layout/decodiumIntroduced layout/decodiumWindowsIntroduced layout/layoutLocked layout/firstRunGuideSeen layout/panelSlots Map/nightOpacity newQsoQueue/shown rotorWindow/nightMode");
        QCOMPARE(found,portable|device|transient);
        for (const auto& key : portable) QCOMPARE(classify(key),Classification::Portable);
        for (const auto& key : device) QCOMPARE(classify(key),Classification::Device);
        for (const auto& key : transient) QCOMPARE(classify(key),Classification::Unknown);
    }
    void transferDynamicBoardLayoutsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> src(fresh(dir,"boards-source.ini")),dst(fresh(dir,"boards-target.ini"));
        const QStringList boards{"layout/board/","layout/mainboard/"};
        for (const auto& board : boards) {
            src->setValue(board+"shown","contest,logbook"); src->setValue(board+"floating","dvk");
            src->setValue(board+"geometry",QStringLiteral(R"({"contest":{"x":0.1,"y":0.2,"w":0.5,"h":0.4}})"));
            src->setValue(board+"order","logbook,contest"); dst->setValue(board+"shown","local");
        }
        src->setValue("layout/panel/dvk/windowX",1500); dst->setValue("layout/panel/dvk/windowX",20);
        const auto json=exportSettings(*src); QVariantMap portable,device; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error)); QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        importSettings(*dst,portable); importDeviceSettings(*dst,device,false);
        for (const auto& board : boards) {
            for (const auto& field : {"shown","floating","geometry","order"})
                QCOMPARE(dst->value(board+QLatin1String(field)).toString(),src->value(board+QLatin1String(field)).toString());
        }
        QCOMPARE(dst->value("layout/panel/dvk/windowX").toInt(),20);
        importDeviceSettings(*dst,device,true); QCOMPARE(dst->value("layout/panel/dvk/windowX").toInt(),1500);
    }
    void transferContestSessionUiStateStaysLocalAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> src(fresh(dir,"contest-source.ini")),dst(fresh(dir,"contest-target.ini"));
        const QVariantMap source{{"layout/contestModeOn",true},{"layout/preContestHidden","source-hidden"},
                                 {"layout/preContestDetached","source-detached"},{"layout/preContestVisibility",3}};
        const QVariantMap local{{"layout/contestModeOn",false},{"layout/preContestHidden","local-hidden"},
                                {"layout/preContestDetached","local-detached"},{"layout/preContestVisibility",2}};
        for (auto it=source.cbegin();it!=source.cend();++it) src->setValue(it.key(),it.value());
        for (auto it=local.cbegin();it!=local.cend();++it) dst->setValue(it.key(),it.value());
        src->setValue("layout/board/shown","contest,logbook");
        const auto json=exportSettings(*src); const auto root=QJsonDocument::fromJson(json).object();
        QCOMPARE(root.value("omittedUnknownCount").toInt(),4);
        QVariantMap portable,device; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        importSettings(*dst,portable); importDeviceSettings(*dst,device,true);
        QCOMPARE(dst->value("layout/board/shown").toString(),QString("contest,logbook"));
        for (auto it=local.cbegin();it!=local.cend();++it) QCOMPARE(dst->value(it.key()),it.value());
        auto forged=root; auto values=forged.value("portable").toObject();
        for (auto it=source.cbegin();it!=source.cend();++it) values.insert(it.key(),QJsonValue::fromVariant(it.value()));
        forged.insert("portable",values); QVERIFY2(readSettings(QJsonDocument(forged).toJson(),&portable,&error),qPrintable(error));
        for (auto it=source.cbegin();it!=source.cend();++it) QVERIFY(!portable.contains(it.key()));
    }
    void transferNormalDashboardWhileContestOpenAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> src(fresh(dir,"contest-layout-source.ini")),dst(fresh(dir,"contest-layout-target.ini"));
        src->setValue("layout/hiddenPanels","contest-transient"); src->setValue("layout/detachedPanels","");
        src->setValue("layout/preContestHidden","cw,bandmap"); src->setValue("layout/preContestDetached","dvk");
        dst->setValue("layout/hiddenPanels","local-hidden"); dst->setValue("layout/detachedPanels","local-detached");
        src->setValue("layout/contestModeOn",false); QVariantMap portable; QString error;
        QVERIFY2(readSettings(exportSettings(*src),&portable,&error),qPrintable(error)); importSettings(*dst,portable);
        QCOMPARE(dst->value("layout/hiddenPanels").toString(),QString("contest-transient"));
        QCOMPARE(dst->value("layout/detachedPanels").toString(),QString());
        src->setValue("layout/contestModeOn",true);
        QVERIFY2(readSettings(exportSettings(*src),&portable,&error),qPrintable(error)); importSettings(*dst,portable);
        QCOMPARE(dst->value("layout/hiddenPanels").toString(),QString("cw,bandmap"));
        QCOMPARE(dst->value("layout/detachedPanels").toString(),QString("dvk"));
        src->remove("layout/preContestHidden"); src->setValue("layout/preContestDetached",QVariantMap{{"secret","synthetic"}});
        const auto invalid=exportSettings(*src); QVERIFY(!invalid.contains("synthetic"));
        QVERIFY2(readSettings(invalid,&portable,&error),qPrintable(error));
        QVERIFY(!portable.contains("layout/hiddenPanels")); QVERIFY(!portable.contains("layout/detachedPanels"));
        importSettings(*dst,portable); QCOMPARE(dst->value("layout/hiddenPanels").toString(),QString("cw,bandmap"));
        QCOMPARE(dst->value("layout/detachedPanels").toString(),QString("dvk"));
    }
    void transferDirectCppSettingsInventory()
    {
        using namespace decolog::core::settingstransfer;
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression setting(QStringLiteral("\\bQSettings\\s*\\(\\s*\\)\\s*\\.setValue\\s*\\(\\s*(?:QStringLiteral|QLatin1String)\\s*\\(\\s*\"([^\"]+)\"\\s*\\)"));
        const QRegularExpression declaration(QStringLiteral("\\bQSettings\\s+(\\w+)\\b"));
        const QSet<QString> intentionalLocalState{"updates/lastCheck","watch/until/",
                                                   "dvk/transferReview","dvk/transferReviewCanceled",
                                                   "rig/importedProfilesPending"};
        QSet<QString> found; QStringList missing;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            const auto source=QString::fromUtf8(file.readAll()); QSet<QString> localNames;
            auto declarations=declaration.globalMatch(source);
            while (declarations.hasNext()) localNames.insert(declarations.next().captured(1));
            QList<QRegularExpression> patterns{setting};
            for (const auto& name : localNames)
                patterns.append(QRegularExpression(QStringLiteral("\\b%1\\s*\\.setValue\\s*\\(\\s*(?:QStringLiteral|QLatin1String)\\s*\\(\\s*\"([^\"]+/[^\"]*)\"\\s*\\)").arg(QRegularExpression::escape(name))));
            for (const auto& pattern : patterns) {
                auto matches=pattern.globalMatch(source);
                while (matches.hasNext()) {
                    const auto key=matches.next().captured(1); found.insert(key);
                    if (classify(key)==Classification::Unknown && !intentionalLocalState.contains(key))
                        missing.append(file.fileName()+QStringLiteral(": ")+key);
                }
            }
        }
        QVERIFY(found.size()>=80);
        QVERIFY2(missing.isEmpty(),qPrintable(missing.join(QStringLiteral("\n"))));
        QCOMPARE(classify(QStringLiteral("unknownFutureCppKey/value")),Classification::Unknown);
    }

    void transferGroupedCppSettingsInventory()
    {
        using namespace decolog::core::settingstransfer;
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp","*.h"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression group(QStringLiteral("\\bbeginGroup\\s*\\(\\s*(?:QStringLiteral|QLatin1String)\\s*\\(\\s*\"([^\"]+)\"\\s*\\)"));
        const QSet<QString> reviewed{"credentials", "mirror/", "clubLogRestPending", "awards/credits",
                                     "ui/newQso/customFieldsRecovery", "settingsTransfer"};
        QSet<QString> found; QStringList missing;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            auto matches=group.globalMatch(QString::fromUtf8(file.readAll()));
            while (matches.hasNext()) {
                const QString name=matches.next().captured(1); found.insert(name);
                if (!reviewed.contains(name)) missing.append(file.fileName()+QStringLiteral(": ")+name);
            }
        }
        QCOMPARE(found,reviewed);
        QVERIFY2(missing.isEmpty(),qPrintable(missing.join(QStringLiteral("\n"))));
        QCOMPARE(classify(QStringLiteral("credentials/qrz/stored")),Classification::Sensitive);
        QCOMPARE(classify(QStringLiteral("mirror/spectrum/target")),Classification::Device);
        QCOMPARE(classify(QStringLiteral("awards/credits/dxcc")),Classification::Portable);
        QCOMPARE(classify(QStringLiteral("clubLogRestPending/example/localIds")),Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("ui/newQso/customFieldsRecovery/example")),Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("settingsTransfer/pending")),Classification::Unknown);
    }

    void transferDynamicCppSettingsInventory()
    {
        using namespace decolog::core::settingstransfer;
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp","*.h"},QDir::Files,QDirIterator::Subdirectories);
        // Detect literal roots followed by concatenation or arg(). This is a
        // deliberately bounded inventory, not a parser for arbitrary C++.
        const QRegularExpression dynamic(QStringLiteral(
            "\\bsetValue\\s*\\(\\s*QStringLiteral\\s*\\(\\s*\"([^\"]+)\"\\s*\\)\\s*(?:\\+|\\.arg\\s*\\()"));
        const QSet<QString> reviewed{"solar/voacap%1", "qsl/auto/", "awards/credits/",
                                     "logColors/%1", "logColors/%1_on", "logColors/bg_%1",
                                     "logColors/bgOn_%1", "watch/until/"};
        QSet<QString> found;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            auto matches=dynamic.globalMatch(QString::fromUtf8(file.readAll()));
            while (matches.hasNext()) found.insert(matches.next().captured(1));
        }
        QCOMPARE(found,reviewed);
        // A newly introduced dynamic family must require an explicit review.
        const auto synthetic=dynamic.match(QStringLiteral("settings.setValue(QStringLiteral(\"newFamily/%1\").arg(id), value)"));
        QVERIFY(synthetic.hasMatch());
        QVERIFY(!reviewed.contains(synthetic.captured(1)));
        QCOMPARE(classify(QStringLiteral("newFamily/example")),Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("solar/voacapPower")),Classification::Portable);
        QCOMPARE(classify(QStringLiteral("qsl/auto/eqsl")),Classification::Device);
        QCOMPARE(classify(QStringLiteral("awards/credits/was")),Classification::Portable);
        QCOMPARE(classify(QStringLiteral("logColors/newDxcc")),Classification::Portable);
        QCOMPARE(classify(QStringLiteral("watch/until/example")),Classification::Unknown);
    }

    void transferConstantCppSettingsInventory()
    {
        using namespace decolog::core::settingstransfer;
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp","*.h"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression declaration(QStringLiteral("\\b(?:constexpr|const)\\s+(?:auto|char\\s*\\*)\\s*(\\w+)\\s*=\\s*\"([^\"]+)\""));
        const QRegularExpression use(QStringLiteral("\\bsetValue\\s*\\(\\s*(?:QString::fromLatin1|QLatin1String)\\s*\\(\\s*(\\w+)\\s*\\)"));
        const QSet<QString> portable{"cards/card"};
        const QSet<QString> device{"rig/profiles","rig/activeProfile"};
        QSet<QString> found; QStringList missing;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            const auto source=QString::fromUtf8(file.readAll()); QHash<QString,QString> constants;
            auto declarations=declaration.globalMatch(source);
            while (declarations.hasNext()) { const auto match=declarations.next(); constants.insert(match.captured(1),match.captured(2)); }
            auto calls=use.globalMatch(source);
            while (calls.hasNext()) {
                const auto symbol=calls.next().captured(1); if (!constants.contains(symbol)) continue;
                const auto key=constants.value(symbol); found.insert(key);
                if ((!portable.contains(key) && !device.contains(key))
                    || (portable.contains(key) && classify(key)!=Classification::Portable)
                    || (device.contains(key) && classify(key)!=Classification::Device))
                    missing.append(file.fileName()+QStringLiteral(": ")+key);
            }
        }
        QVERIFY2(missing.isEmpty(),qPrintable(missing.join(QStringLiteral("\n"))));
        QCOMPARE(found,portable|device);
        const auto synthetic=QStringLiteral("constexpr auto kNew = \"unreviewed/setting\"; settings.setValue(QLatin1String(kNew), value);");
        const auto declared=declaration.match(synthetic), called=use.match(synthetic);
        QVERIFY(declared.hasMatch() && called.hasMatch()); QCOMPARE(declared.captured(1),called.captured(1));
        QCOMPARE(classify(declared.captured(2)),Classification::Unknown);
    }

    void transferLiteralLogDatabaseSettingsInventory()
    {
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp","*.h"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression setting(QStringLiteral("(?:->|\\.)\\s*(?:setting|setSetting)\\s*\\(\\s*(?:QStringLiteral|QLatin1String)\\s*\\(\\s*\"([^\"]+)\"\\s*\\)"));
        // These are handled by the dedicated transfer paths, not QSettings.
        const QSet<QString> transferred{"activity_report_v1", "activity_report_v2", "awards/claims"};
        // Cursors, result caches, local paths and Cloud synchronization state
        // belong to the source log/session; they must not be copied as preferences.
        const QSet<QString> logLocal{"backup.last_at", "backup.last_file", "cloud.secretsFingerprint",
            "cloud.secretsRevision", "cloud.settingsBase", "cloud.settingsFingerprint", "cloud.settingsRevision",
            "lotw.last_qsl", "lotw.last_result", "lotw.last_sync_at", "qsl.import_summary"};
        QSet<QString> found; QStringList missing;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            auto matches=setting.globalMatch(QString::fromUtf8(file.readAll()));
            while (matches.hasNext()) {
                const QString key=matches.next().captured(1); found.insert(key);
                if (!transferred.contains(key) && !logLocal.contains(key))
                    missing.append(file.fileName()+QStringLiteral(": ")+key);
            }
        }
        QVERIFY2(missing.isEmpty(),qPrintable(missing.join(QStringLiteral("\n"))));
        QCOMPARE(found,transferred | logLocal);
    }

    void transferConstantLogDatabaseSettingsInventory()
    {
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp","*.h"},QDir::Files,QDirIterator::Subdirectories);
        const QRegularExpression declaration(QStringLiteral("\\bconstexpr\\s+(?:const\\s+)?char\\s*\\*\\s*(\\w+)\\s*=\\s*\"([^\"]+)\""));
        const QRegularExpression use(QStringLiteral("(?:->|\\.)\\s*(?:setting|setSetting|setSettingChecked)\\s*\\(\\s*QLatin1String\\s*\\(\\s*(\\w+)\\s*\\)"));
        const QSet<QString> reviewedLogLocal{"activation.session", "solar.history"};
        QSet<QString> found; QStringList missing;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            const auto source=QString::fromUtf8(file.readAll()); QHash<QString,QString> constants;
            auto declarations=declaration.globalMatch(source);
            while (declarations.hasNext()) { const auto match=declarations.next(); constants.insert(match.captured(1),match.captured(2)); }
            auto calls=use.globalMatch(source);
            while (calls.hasNext()) {
                const auto symbol=calls.next().captured(1);
                if (!constants.contains(symbol)) continue; // Runtime-computed keys require their own review.
                const auto key=constants.value(symbol); found.insert(key);
                if (!reviewedLogLocal.contains(key)) missing.append(file.fileName()+QStringLiteral(": ")+key);
            }
        }
        QVERIFY2(missing.isEmpty(),qPrintable(missing.join(QStringLiteral("\n"))));
        QCOMPARE(found,reviewedLogLocal);
    }

    void transferDirectSqlSettingsWritersInventory()
    {
        const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src"));
        QDirIterator files(root.path(),QStringList{"*.cpp","*.h"},QDir::Files,QDirIterator::Subdirectories);
        // These files either transfer reviewed preferences or maintain log-local
        // operational state. A new direct SQL user needs a transfer review.
        const QSet<QString> reviewed{"app/ActivationController.cpp", "app/CloudController.cpp",
            "app/DecoLogController.cpp", "app/NetController.cpp", "core/ActivityReport.cpp",
            "core/ContestComparison.cpp", "core/ContestHandoff.cpp", "core/DxCampaign.cpp",
            "core/LogDatabase.cpp", "core/QslPlanner.cpp", "core/SettingsTransfer.cpp"};
        const QRegularExpression table(QStringLiteral("\\bapp_setting\\b"));
        QSet<QString> found;
        while (files.hasNext()) {
            QFile file(files.next()); QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
            if (table.match(QString::fromUtf8(file.readAll())).hasMatch()) found.insert(root.relativeFilePath(file.fileName()));
        }
        QCOMPARE(found,reviewed);
    }

    void transferLogSchemaInventory()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        // app_setting contains both reviewed preferences and operational data;
        // operator/location/entity rows are reconstructed with station profiles.
        const QSet<QString> portableOrMixed{"app_setting", "station_profile", "operator_profile", "operating_location", "dxcc_entity"};
        const QSet<QString> logLocal{"activation_run", "activation_run_change", "api_idempotency", "api_postcommit_pending",
            "contest_net_change", "contest_report_archive", "contest_serial_activation", "contest_serial_block", "contest_serial_repair",
            "contest_serial_request", "contest_serial_reservation", "contest_serial_retired", "extension_qso_event", "extension_qso_event_state",
            "import_batch", "import_qso", "log_identity", "lotw_grid_match_context", "lotw_grid_observation", "lotw_grid_observation_link",
            "qsl_attachment", "qsl_attachment_qso", "qsl_ocr_acquisition", "qsl_ocr_acquisition_qso", "qsl_ocr_review", "qsl_status",
            "qso", "qso_enrichment", "qso_extra_repair", "qso_history", "radio_net_event", "radio_net_member", "radio_net_session",
            "rover_position", "rover_session", "schema_version", "sync_state"};
        const auto unreviewed=[&]() {
            QSqlQuery query(db.connection()); QSet<QString> tables;
            if (!query.exec(QStringLiteral("SELECT name FROM sqlite_schema WHERE type='table' AND name NOT LIKE 'sqlite_%'")))
                return QSet<QString>{QStringLiteral("<schema read failed>")};
            while (query.next()) tables.insert(query.value(0).toString());
            return tables-(portableOrMixed|logLocal);
        };
        QVERIFY2(unreviewed().isEmpty(),qPrintable(QStringList(unreviewed().values()).join(", ")));
        QSqlQuery synthetic(db.connection()); QVERIFY(synthetic.exec("CREATE TABLE future_user_preference (value TEXT)"));
        QCOMPARE(unreviewed(),QSet<QString>{QStringLiteral("future_user_preference")});
    }

    void transferLogDatabaseOperationalStateStaysLocalAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase source, destination;
        const auto sourcePath=dir.filePath("source.sqlite"), destinationPath=dir.filePath("destination.sqlite");
        QVERIFY(source.open(sourcePath)); QVERIFY(destination.open(destinationPath));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")), dst(fresh(dir,"destination.ini"));
        QStringList keys{"backup.last_at", "backup.last_file", "cloud.secretsFingerprint", "cloud.secretsRevision",
            "cloud.settingsBase", "cloud.settingsFingerprint", "cloud.settingsRevision", "lotw.last_qsl",
            "lotw.last_result", "lotw.last_sync_at", "qsl.import_summary", "activation.session", "solar.history",
            "contest.bandSerialEvent.test-session", "contest_handoff.in.test-offer", "contest_handoff.state.test-offer",
            "contest_handoff.history.in.test-offer", "contest_goal.clock"};
        // Confirmation cursors use both a general service key and keys with
        // database-local station IDs. Neither is a portable preference.
        for (const auto& account : {QStringLiteral("eqsl"),QStringLiteral("qrz"),
                                    QStringLiteral("eqsl@7"),QStringLiteral("qrz@7")}) {
            for (const auto& suffix : {QStringLiteral(".last_sync_at"),QStringLiteral(".last_attempt_at"),
                                       QStringLiteral(".last_result"),QStringLiteral(".retry_full")})
                keys.append(account+suffix);
        }
        for (const auto& key : keys) {
            source.setSetting(key,key==QLatin1String("contest_goal.clock") ? QStringLiteral("7") : QStringLiteral("source-local-")+key);
            destination.setSetting(key,key==QLatin1String("contest_goal.clock") ? QStringLiteral("9") : QStringLiteral("destination-local-")+key);
        }
        src->setValue("ui/language","it");
        auto document=exportSettings(*src); QString error;
        QVERIFY2(attachReportSettings(&document,source,&error),qPrintable(error));
        QVERIFY(!document.contains("source-local-"));
        QVERIFY2(stageImport(*dst,document,destinationPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,destination,destinationPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(dst->value("ui/language").toString(),QString("it"));
        for (const auto& key : keys) {
            QCOMPARE(source.setting(key),key==QLatin1String("contest_goal.clock") ? QStringLiteral("7") : QStringLiteral("source-local-")+key);
            QCOMPARE(destination.setting(key),key==QLatin1String("contest_goal.clock") ? QStringLiteral("9") : QStringLiteral("destination-local-")+key);
        }
    }

    void transferKeepsActivationSessionLocalAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase source, emptyTarget, activeTarget;
        const auto sourcePath=dir.filePath("source.sqlite"), emptyPath=dir.filePath("empty.sqlite"), activePath=dir.filePath("active.sqlite");
        QVERIFY(source.open(sourcePath)); QVERIFY(emptyTarget.open(emptyPath)); QVERIFY(activeTarget.open(activePath));
        const QString sourceSession=QStringLiteral(R"({"active":true,"sessionUuid":"source-session","kind":"contest","contestId":"CQ-WPX-CW","stationProfileId":7,"nextSerial":91,"sharedSerial":true})");
        const QString localSession=QStringLiteral(R"({"active":true,"sessionUuid":"local-session","kind":"pota","reference":"IT-1234","nextSerial":6})");
        source.setSetting("activation.session",sourceSession); activeTarget.setSetting("activation.session",localSession);
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")), emptySettings(fresh(dir,"empty.ini")), activeSettings(fresh(dir,"active.ini"));
        src->setValue("ui/language","it"); auto document=exportSettings(*src); QString error;
        QVERIFY2(attachReportSettings(&document,source,&error),qPrintable(error));
        QVERIFY(!document.contains("source-session")); QVERIFY(!document.contains("CQ-WPX-CW"));
        QVERIFY2(stageImport(*emptySettings,document,emptyPath,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*emptySettings,emptyTarget,emptyPath,&error,dir.filePath("empty-resources")),qPrintable(error));
        QVERIFY2(stageImport(*activeSettings,document,activePath,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*activeSettings,activeTarget,activePath,&error,dir.filePath("active-resources")),qPrintable(error));
        QVERIFY(emptyTarget.setting("activation.session").isEmpty());
        QCOMPARE(activeTarget.setting("activation.session"),localSession);
        QCOMPARE(source.setting("activation.session"),sourceSession);
        QCOMPARE(emptySettings->value("ui/language").toString(),QString("it"));
        QCOMPARE(activeSettings->value("ui/language").toString(),QString("it"));
    }

    void transferReservedKeyCaseAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, "case-source.ini"));
        QScopedPointer<QSettings> target(fresh(dir, "case-target.ini"));
        source->setValue("rig/enabled", true);
        const auto json=exportSettings(*source);
        QVariantMap values; QString error;
        QVERIFY2(readDeviceSettings(json,&values,&error),qPrintable(error));
        importDeviceSettings(*target,values,true);
        QVERIFY(!target->value("rig/enabled").toBool());
        for (const auto* key : {"RIG/ENABLED", "ROTOR/ENABLED", "QSL/AUTO/EQSL", "mirror/test/FORWARD",
                                "rig/BAUD", "RIG/serialPort", "CW/audioInput", "serial/RESERVED"}) {
            auto doc=QJsonDocument::fromJson(json).object(); auto device=doc.value("device").toObject();
            device.insert(QLatin1String(key),true); doc.insert("device",device);
            QVERIFY2(!readDeviceSettings(QJsonDocument(doc).toJson(),&values,&error),key);
        }
        for (const auto* key : {"CARDS/CARD", "LAYOUT/SAVEDFILTERS", "AWARDS/CREDITS/was",
                                "QSL/CRXLOGID", "qsl/WAVELOGSTATIONID", "CLOUD/AUTOSYNC",
                                "qsl/TQSLPATH", "cw/NEURALMODEL", "cloud/CALLSIGN", "cloud/LASTSYNC"}) {
            auto doc=QJsonDocument::fromJson(json).object(); auto portable=doc.value("portable").toObject();
            portable.insert(QLatin1String(key),true); doc.insert("portable",portable);
            QVERIFY2(!readSettings(QJsonDocument(doc).toJson(),&values,&error),key);
        }
        importDeviceSettings(*target,{{"RIG/ENABLED",true}},true);
        QVERIFY(!target->value("rig/enabled").toBool());
        target->setValue("rig/baud",4800);
        importDeviceSettings(*target,{{"rig/BAUD",115200}},true);
        QCOMPARE(target->value("rig/baud").toInt(),4800);
        target->setValue("credentials/crx/stored",true);
        target->setValue("qsl/crxLogId",123);
        target->setValue("credentials/wavelog/stored",true);
        target->setValue("qsl/wavelogStationId","local");
        target->setValue("credentials/cloud/stored",true);
        target->setValue("cloud/autoSync",false);
        importSettings(*target,{{"QSL/CRXLOGID",456},{"qsl/WAVELOGSTATIONID","other"},{"CLOUD/AUTOSYNC",true}});
        QCOMPARE(target->value("qsl/crxLogId").toInt(),123);
        QCOMPARE(target->value("qsl/wavelogStationId").toString(),QString("local"));
        QVERIFY(!target->value("cloud/autoSync").toBool());
        target->setValue("qsl/tqslPath",QStringLiteral("local-tqsl")); target->setValue("cw/neuralModel",QStringLiteral("local-model"));
        target->setValue("cloud/callsign",QStringLiteral("K1LOCAL")); target->setValue("cloud/lastSync",QStringLiteral("local-cursor"));
        importSettings(*target,{{"qsl/TQSLPATH","foreign-tqsl"},{"cw/NEURALMODEL","foreign-model"},
                                {"cloud/CALLSIGN","K1OTHER"},{"cloud/LASTSYNC","foreign-cursor"}});
        QCOMPARE(target->value("qsl/tqslPath").toString(),QString("local-tqsl"));
        QCOMPARE(target->value("cw/neuralModel").toString(),QString("local-model"));
        QCOMPARE(target->value("cloud/callsign").toString(),QString("K1LOCAL"));
        QCOMPARE(target->value("cloud/lastSync").toString(),QString("local-cursor"));
        target->setValue("mirror/Local/target","existing");
        importDeviceSettings(*target,{{"mirror/local/target","replacement"},{"mirror/local/forward",true}},true);
        QCOMPARE(target->value("mirror/Local/target").toString(),QString("existing"));
        QVERIFY(!target->contains("mirror/local/forward"));
    }

    void transferRejectsDeviceKeyCaseAliasesAB()
    {
        using namespace decolog::core::settingstransfer;
        QFile source(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src/core/CloudSettings.cpp"));
        QVERIFY(source.open(QIODevice::ReadOnly)); const auto code=QString::fromUtf8(source.readAll());
        const auto start=code.indexOf(QStringLiteral("const QStringList kNeverSynced{")); QVERIFY(start>=0);
        const auto end=code.indexOf(QStringLiteral("};"),start); QVERIFY(end>start);
        const QRegularExpression literal(QStringLiteral("QStringLiteral\\(\"([^\"]+)\"\\)"));
        auto matches=literal.globalMatch(code.mid(start,end-start)); QStringList keys;
        while (matches.hasNext()) keys.append(matches.next().captured(1)); QVERIFY(keys.size()>=30);
        QTemporaryDir dir; QVERIFY(dir.isValid()); QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        const auto base=QJsonDocument::fromJson(exportSettings(*src)).object();
        for (const auto& key : keys) {
            for (int index=0;index<key.size();++index) {
                if (!key.at(index).isLetter()) continue;
                QString alias=key;
                alias[index]=alias.at(index).isUpper() ? alias.at(index).toLower() : alias.at(index).toUpper();
                QVERIFY(alias!=key); auto doc=base; auto values=doc.value("portable").toObject();
                values.insert(alias,QStringLiteral("foreign-value")); doc.insert("portable",values);
                QVariantMap parsed; QString error;
                const bool accepted=readSettings(QJsonDocument(doc).toJson(),&parsed,&error);
                QVERIFY2(!accepted || !parsed.contains(alias),qPrintable(alias));
                importSettings(*dst,{{alias,QStringLiteral("foreign-value")}});
                QVERIFY2(!dst->contains(alias),qPrintable(alias));
                src->setValue(alias,QStringLiteral("foreign-value"));
                const auto exported=QJsonDocument::fromJson(exportSettings(*src)).object();
                QVERIFY2(!exported.value("portable").toObject().contains(alias),qPrintable(alias));
                src->remove(alias);
            }
        }
        // The staging path must not retain an aliased local key in its
        // persisted pending file, even when called with an edited document.
        LogDatabase db; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        auto forged=base; auto values=forged.value("portable").toObject();
        values.insert("qsl/TQSLPATH",QStringLiteral("foreign-tqsl")); forged.insert("portable",values);
        QString error; QVERIFY(!stageImport(*dst,QJsonDocument(forged).toJson(),path,false,&error));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
    }

    void transferProtectsAllLibraryLogsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> settings(fresh(dir,"library.ini"));
        const auto first=dir.filePath("active.sqlite"), second=dir.filePath("contest.sqlite");
        for (const auto& path : {first,second,second+QStringLiteral("-wal")}) {
            QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("synthetic-log"),qint64(13));
        }
        settings->beginWriteArray("logs/list");
        settings->setArrayIndex(0); settings->setValue("path",first);
        settings->setArrayIndex(1); settings->setValue("path",second); settings->endArray(); settings->sync();
        QVERIFY(protectedKnownLogDestination(*settings,first));
        QVERIFY(protectedKnownLogDestination(*settings,second));
        QVERIFY(protectedKnownLogDestination(*settings,second+"-wal"));
        QVERIFY(protectedKnownLogDestination(*settings,second+"-shm"));
        QVERIFY(!protectedKnownLogDestination(*settings,dir.filePath("export.json")));
#ifdef Q_OS_UNIX
        const auto alias=dir.filePath("alias.sqlite"); QVERIFY(QFile::link(second,alias));
        QVERIFY(protectedKnownLogDestination(*settings,alias));
#endif
        QFile check(second); QVERIFY(check.open(QIODevice::ReadOnly)); QCOMPARE(check.readAll(),QByteArray("synthetic-log"));
    }

    void transferN1mmPortRequiresReviewAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"n1mm-source.ini"));
        QScopedPointer<QSettings> freshTarget(fresh(dir,"n1mm-fresh.ini")), local(fresh(dir,"n1mm-local.ini"));
        src->setValue("n1mm/port",12060); local->setValue("n1mm/port",13000);
        src->setValue("api/port",14000); src->setValue("api/token","synthetic-source-token");
        local->setValue("api/port",15000); local->setValue("api/token","synthetic-local-token");
        const auto json=exportSettings(*src); QVariantMap device; QString error;
        QVERIFY(!json.contains("synthetic-source-token"));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        importDeviceSettings(*freshTarget,device,false);
        QVERIFY(!freshTarget->contains("n1mm/importedPort"));
        importDeviceSettings(*freshTarget,device,true);
        QCOMPARE(freshTarget->value("n1mm/port",0).toInt(),0);
        QCOMPARE(freshTarget->value("n1mm/importedPort").toInt(),12060);
        QCOMPARE(freshTarget->value("api/port",0).toInt(),0);
        QCOMPARE(freshTarget->value("api/importedPort").toInt(),14000);
        importDeviceSettings(*local,device,true);
        QCOMPARE(local->value("n1mm/port").toInt(),13000);
        QCOMPARE(local->value("n1mm/importedPort").toInt(),12060);
        QCOMPARE(local->value("api/port").toInt(),15000);
        QCOMPARE(local->value("api/importedPort").toInt(),14000);
        QCOMPARE(local->value("api/token").toString(),QString("synthetic-local-token"));
        local->setValue("n1mm/importedPort",15000); QStringList kept;
        importDeviceSettings(*local,device,true,&kept);
        QCOMPARE(local->value("n1mm/importedPort").toInt(),15000); QVERIFY(kept.contains("n1mm/importedPort"));
        auto forged=QJsonDocument::fromJson(json).object(); auto values=forged.value("device").toObject();
        values.insert("n1mm/port",70000); forged.insert("device",values);
        QVERIFY(!readDeviceSettings(QJsonDocument(forged).toJson(),&device,&error));
        values.insert("n1mm/port",12060); values.insert("api/port",-1); forged.insert("device",values);
        QVERIFY(!readDeviceSettings(QJsonDocument(forged).toJson(),&device,&error));
        QCOMPARE(classify(QStringLiteral("n1mm/importedPort")),Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("api/importedPort")),Classification::Unknown);
    }

    void transferInterAppLinksRequireReviewAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"links-source.ini")),dst(fresh(dir,"links-target.ini"));
        src->setValue("decolink/enabled",true); src->setValue("decolink/port",54001);
        src->setValue("hamhublink/enabled",true); src->setValue("hamhublink/port",54002);
        dst->setValue("decolink/enabled",false); dst->setValue("decolink/port",53001);
        dst->setValue("hamhublink/enabled",false); dst->setValue("hamhublink/port",53002);
        auto data=exportSettings(*src); QVariantMap device; QString error;
        QVERIFY2(readDeviceSettings(data,&device,&error),qPrintable(error));
        importDeviceSettings(*dst,device,false); QVERIFY(!dst->contains("decolink/importedPort"));
        importDeviceSettings(*dst,device,true);
        QVERIFY(!dst->value("decolink/enabled").toBool()); QCOMPARE(dst->value("decolink/port").toInt(),53001);
        QVERIFY(!dst->value("hamhublink/enabled").toBool()); QCOMPARE(dst->value("hamhublink/port").toInt(),53002);
        QVERIFY(dst->value("decolink/importedEnabled").toBool()); QCOMPARE(dst->value("decolink/importedPort").toInt(),54001);
        QVERIFY(dst->value("hamhublink/importedEnabled").toBool()); QCOMPARE(dst->value("hamhublink/importedPort").toInt(),54002);
        auto bad=QJsonDocument::fromJson(data).object(); auto values=bad.value("device").toObject();
        values.insert("decolink/port",0); bad.insert("device",values);
        QVERIFY(!readDeviceSettings(QJsonDocument(bad).toJson(),&device,&error));
        QCOMPARE(classify(QStringLiteral("hamhublink/importedEnabled")),Classification::Unknown);
    }

    void transferUdpNetworkSettingsRequireReviewAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"udp-review-source.ini"));
        QScopedPointer<QSettings> dst(fresh(dir,"udp-review-target.ini"));
        src->setValue("udp/port",25001); src->setValue("udp/multicastGroup","239.1.2.3");
        src->setValue("udp/forward","192.0.2.1:25002");
        dst->setValue("udp/port",2237); dst->setValue("udp/multicastGroup","239.8.8.8");
        dst->setValue("udp/forward","127.0.0.1:24000");
        const auto json=exportSettings(*src); QVariantMap device; QString error;
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        importDeviceSettings(*dst,device,false); QVERIFY(!dst->contains("udp/importedPort"));
        importDeviceSettings(*dst,device,true);
        QCOMPARE(dst->value("udp/port").toInt(),2237); QCOMPARE(dst->value("udp/multicastGroup").toString(),QString("239.8.8.8"));
        QCOMPARE(dst->value("udp/forward").toString(),QString("127.0.0.1:24000"));
        QCOMPARE(dst->value("udp/importedPort").toInt(),25001);
        QCOMPARE(dst->value("udp/importedMulticastGroup").toString(),QString("239.1.2.3"));
        QCOMPARE(dst->value("udp/importedForward").toString(),QString("192.0.2.1:25002"));
        dst->setValue("udp/importedForward","local-review"); QStringList kept;
        importDeviceSettings(*dst,device,true,&kept);
        QCOMPARE(dst->value("udp/importedForward").toString(),QString("local-review")); QVERIFY(kept.contains("udp/importedForward"));
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("device").toObject();
        values.insert("udp/forward","user:secret@example.invalid"); root.insert("device",values);
        QVERIFY(!readDeviceSettings(QJsonDocument(root).toJson(),&device,&error));
        QCOMPARE(classify(QStringLiteral("udp/importedForward")),Classification::Unknown);
    }

    void transferAdditionalPreferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("extra-source.ini")));
        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("extra-target.ini")));
        source->setValue(QStringLiteral("Map/nightOpacity"), 0.6);
        source->setValue(QStringLiteral("chat/room"), 4);
        source->setValue(QStringLiteral("mirror/decfull/x"), 0.25);
        source->setValue(QStringLiteral("contestWindow/x"), 100);
        source->setValue(QStringLiteral("layout/windowX"), 2400);
        source->setValue(QStringLiteral("layout/panel/cw/windowY"), 900);
        source->setValue(QStringLiteral("layout/hiddenPanels"), "cw,map");
        target->setValue(QStringLiteral("Map/nightOpacity"), 0.3);
        target->setValue(QStringLiteral("contestWindow/x"), 200);
        target->setValue(QStringLiteral("layout/windowX"), 20);
        QVariantMap portable, device; QString error;
        const auto json = exportSettings(*source);
        QVERIFY2(readSettings(json, &portable, &error), qPrintable(error));
        QVERIFY2(readDeviceSettings(json, &device, &error), qPrintable(error));
        importSettings(*target, portable);
        QCOMPARE(target->value(QStringLiteral("Map/nightOpacity")).toDouble(), 0.6);
        QCOMPARE(target->value(QStringLiteral("chat/room")).toInt(), 4);
        QCOMPARE(target->value(QStringLiteral("layout/hiddenPanels")).toString(),QString("cw,map"));
        QCOMPARE(target->value(QStringLiteral("layout/windowX")).toInt(),20);
        QVERIFY(!target->contains(QStringLiteral("layout/panel/cw/windowY")));
        importDeviceSettings(*target, device, false);
        QVERIFY(!target->contains(QStringLiteral("mirror/decfull/x")));
        QCOMPARE(target->value(QStringLiteral("contestWindow/x")).toInt(), 200);
        importDeviceSettings(*target, device, true);
        QCOMPARE(target->value(QStringLiteral("mirror/decfull/x")).toDouble(), 0.25);
        QCOMPARE(target->value(QStringLiteral("contestWindow/x")).toInt(), 100);
        QCOMPARE(target->value(QStringLiteral("layout/windowX")).toInt(),2400);
        QCOMPARE(target->value(QStringLiteral("layout/panel/cw/windowY")).toInt(),900);
        auto legacy=QJsonDocument::fromJson(json).object(); auto oldPortable=legacy.value("portable").toObject();
        auto oldDevice=legacy.value("device").toObject(); oldDevice.remove("layout/windowX");
        oldPortable.insert("layout/windowX",3500); legacy.insert("portable",oldPortable); legacy.insert("device",oldDevice);
        QVERIFY(readSettings(QJsonDocument(legacy).toJson(),&portable,&error)); QVERIFY(!portable.contains("layout/windowX"));
        QVERIFY(readDeviceSettings(QJsonDocument(legacy).toJson(),&device,&error)); QVERIFY(device.contains("layout/windowX"));
        target->setValue("layout/windowX",20); importSettings(*target,portable); importDeviceSettings(*target,device,false);
        QCOMPARE(target->value("layout/windowX").toInt(),20);
        importDeviceSettings(*target,device,true); QCOMPARE(target->value("layout/windowX").toInt(),3500);
    }
    void transferPreservesExistingServiceRoutingAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase db; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"routing-source.ini")),freshDst(fresh(dir,"routing-fresh.ini")),local(fresh(dir,"routing-local.ini"));
        src->setValue("qsl/crxLogId",123); src->setValue("qsl/crxLogName","Source log"); src->setValue("qsl/crxSince","2026-01-01");
        src->setValue("qsl/wavelogStationId","foreign"); src->setValue("qsl/wavelogStationRevision","source-revision");
        src->setValue("qsl/wavelogStationServerHash",QString(64,'a'));
        const auto data=exportSettings(*src); QString error;
        QVERIFY2(stageImport(*freshDst,data,path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*freshDst,db,path,&error,dir.filePath("fresh-resources")),qPrintable(error));
        QCOMPARE(freshDst->value("qsl/crxLogId").toInt(),123);
        QCOMPARE(freshDst->value("qsl/wavelogStationId").toString(),QString("foreign"));
        local->setValue("credentials/crx/stored",true); local->setValue("credentials/wavelog/replacementPending",true);
        local->setValue("qsl/crxLogId",456); local->setValue("qsl/crxLogName","Local log"); local->setValue("qsl/crxSince","2025-01-01");
        local->setValue("qsl/wavelogStationId","local"); local->setValue("qsl/wavelogStationRevision","local-revision");
        local->setValue("qsl/wavelogStationServerHash","local-hash"); local->setValue("qsl/auto/crx",true);
        QStringList kept; QVERIFY2(stageImport(*local,data,path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*local,db,path,&error,dir.filePath("local-resources"),&kept),qPrintable(error));
        QCOMPARE(local->value("qsl/crxLogId").toInt(),456); QCOMPARE(local->value("qsl/crxLogName").toString(),QString("Local log"));
        QCOMPARE(local->value("qsl/crxSince").toString(),QString("2025-01-01"));
        QCOMPARE(local->value("qsl/wavelogStationId").toString(),QString("local"));
        QCOMPARE(local->value("qsl/wavelogStationServerHash").toString(),QString("local-hash"));
        QVERIFY(local->value("qsl/auto/crx").toBool()); QVERIFY(kept.contains("qsl/crxLogId")); QVERIFY(kept.contains("qsl/wavelogStationId"));
        QScopedPointer<QSettings> accountOnly(fresh(dir,"routing-account.ini")); accountOnly->setValue("credentials/crx/stored",true);
        QVariantMap portable; QVERIFY(readSettings(data,&portable,&error)); importSettings(*accountOnly,portable);
        QVERIFY(!accountOnly->contains("qsl/crxLogId"));
    }
    void transferWavelogRequiresServerBindingAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"wave-source.ini")),dst(fresh(dir,"wave-target.ini"));
        src->setValue("qsl/wavelogStationId","3");
        const auto unbound=exportSettings(*src); QVariantMap portable; QString error;
        QVERIFY(readSettings(unbound,&portable,&error)); QVERIFY(!portable.contains("qsl/wavelogStationId"));
        QCOMPARE(QJsonDocument::fromJson(unbound).object().value("omittedUnknownCount").toInt(),1);
        src->setValue("credentials/wavelog/account","https://synthetic.example");
        const auto bound=exportSettings(*src); QVERIFY(!bound.contains("https://synthetic.example"));
        QVERIFY(readSettings(bound,&portable,&error)); QCOMPARE(decodeValue(portable.value("qsl/wavelogStationId")).toString(),QString("3"));
        QCOMPARE(decodeValue(portable.value("qsl/wavelogStationServerHash")).toString().size(),64);
        importSettings(*dst,portable); QCOMPARE(dst->value("qsl/wavelogStationId").toString(),QString("3"));
        QVERIFY(dst->value("qsl/wavelogTransferPending").toBool());
        auto legacy=QJsonDocument::fromJson(bound).object(); auto values=legacy.value("portable").toObject();
        values.remove("qsl/wavelogStationServerHash"); legacy.insert("portable",values);
        QVERIFY(readSettings(QJsonDocument(legacy).toJson(),&portable,&error));
        QScopedPointer<QSettings> oldDst(fresh(dir,"wave-legacy.ini")); QStringList kept;
        importSettings(*oldDst,portable,&kept); QVERIFY(!oldDst->contains("qsl/wavelogStationId"));
        QVERIFY(kept.contains("qsl/wavelogStationId"));
    }
    void transferExcludesQslRetryHistoryAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"history-source.ini")),dst(fresh(dir,"history-target.ini"));
        const QString key="qsl/explicitRetryHistory/hrdlog";
        src->setValue(key,QByteArray(R"([{"logPath":"source.sqlite","qsoId":"42"}])"));
        src->setValue("qsl/crxSince","2026-01-01");
        dst->setValue(key,QByteArray(R"([{"logPath":"local.sqlite","qsoId":"9"}])"));
        const auto json=exportSettings(*src); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY(!portable.contains(key)); QVERIFY(portable.contains("qsl/crxSince"));
        QVERIFY(!json.contains("source.sqlite"));
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedUnknownCount").toInt(),1);
        importSettings(*dst,portable);
        QCOMPARE(dst->value(key).toByteArray(),QByteArray(R"([{"logPath":"local.sqlite","qsoId":"9"}])"));
        QCOMPARE(dst->value("qsl/crxSince").toString(),QString("2026-01-01"));
        auto legacy=QJsonDocument::fromJson(json).object(); auto values=legacy.value("portable").toObject();
        values.insert(key,QStringLiteral("legacy-source-history")); legacy.insert("portable",values);
        QVERIFY(readSettings(QJsonDocument(legacy).toJson(),&portable,&error)); QVERIFY(!portable.contains(key));
    }
    void transferAwardConfirmationPreferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"award-source.ini")),dst(fresh(dir,"award-target.ini"));
        src->setValue("awards/credits/was","lotw,card"); dst->setValue("awards/credits/was","eqsl");
        const auto json=exportSettings(*src); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        decolog::core::AwardFilter before; before.credits.insert("was",dst->value("awards/credits/was").toString().split(',',Qt::SkipEmptyParts));
        QCOMPARE(decolog::core::awards::creditsFor("was",before),QStringList{"eqsl"});
        importSettings(*dst,portable);
        decolog::core::AwardFilter after; after.credits.insert("was",dst->value("awards/credits/was").toString().split(',',Qt::SkipEmptyParts));
        QCOMPARE(decolog::core::awards::creditsFor("was",after),(QStringList{"lotw","card"}));
        src->setValue("awards/credits/was",","); const auto none=exportSettings(*src);
        QVERIFY2(readSettings(none,&portable,&error),qPrintable(error)); importSettings(*dst,portable);
        after.credits.insert("was",dst->value("awards/credits/was").toString().split(',',Qt::SkipEmptyParts));
        QVERIFY(decolog::core::awards::creditsFor("was",after).isEmpty());
        src->setValue("awards/credits/was","lotw,future-service"); const auto invalid=exportSettings(*src);
        QCOMPARE(QJsonDocument::fromJson(invalid).object().value("omittedUnknownCount").toInt(),1);
        QVERIFY2(readSettings(invalid,&portable,&error),qPrintable(error)); QVERIFY(!portable.contains("awards/credits/was"));
        auto forged=QJsonDocument::fromJson(json).object(); auto values=forged.value("portable").toObject();
        values.insert("awards/credits/was","lotw,future-service"); forged.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(forged).toJson(),&portable,&error));
        QCOMPARE(dst->value("awards/credits/was").toString(),QString(","));
    }
    void transferRejectsSensitiveNestedSettingsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"nested-source.ini")),dst(fresh(dir,"nested-target.ini"));
        const QVariantMap safe{{"layout",QVariantMap{{"width",42}}}};
        const QVariantMap unsafe{{"layout",QVariantList{QVariantMap{{"password","synthetic-secret"}}}}};
        src->setValue("ui/safeLayout",safe); src->setValue("ui/unsafeLayout",unsafe);
        src->setValue("rig/unsafeExtra",QVariantHash{{"items",QVariantList{QVariantMap{{"apiKey","synthetic-secret"}}}}});
        src->setValue("ui/unsafeJson",QJsonObject{{"items",QJsonArray{QJsonObject{{"token","synthetic-secret"}}}}});
        src->setValue("ui/unsafeEndpoint",QString("https://user:synthetic-secret@example.test/path"));
        src->setValue("ui/unsafeUrlObject",QVariantMap{{"address",QUrl("https://example.test/?api_key=synthetic-secret")}});
        src->setValue("ui/safeEndpoint",QString("https://example.test/?band=20m"));
        dst->setValue("ui/unsafeLayout",QVariantMap{{"local",true}});
        const auto json=exportSettings(*src); const auto root=QJsonDocument::fromJson(json).object();
        QCOMPARE(root.value("omittedSensitiveCount").toInt(),5);
        QVERIFY(!root.value("portable").toObject().contains("ui/unsafeLayout"));
        QVERIFY(!root.value("portable").toObject().contains("ui/unsafeJson"));
        QVERIFY(!root.value("portable").toObject().contains("ui/unsafeEndpoint"));
        QVERIFY(!root.value("portable").toObject().contains("ui/unsafeUrlObject"));
        QVERIFY(!root.value("device").toObject().contains("rig/unsafeExtra"));
        QVariantMap portable; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        importSettings(*dst,portable); QCOMPARE(dst->value("ui/safeLayout").toMap(),safe);
        QCOMPARE(dst->value("ui/safeEndpoint").toString(),QString("https://example.test/?band=20m"));
        QCOMPARE(dst->value("ui/unsafeLayout").toMap(),QVariantMap({{"local",true}}));
        auto modified=root; auto values=modified.value("portable").toObject();
        values.insert("ui/unsafeLayout",QJsonValue::fromVariant(encodeValue(unsafe))); modified.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(modified).toJson(),&portable,&error)); QVERIFY(error.contains("Sensitive nested"));
        modified=root; values=modified.value("portable").toObject();
        values.insert("ui/unsafeEndpoint","https://user:synthetic-secret@example.test/path"); modified.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(modified).toJson(),&portable,&error)); QVERIFY(error.contains("Sensitive nested"));
        modified=root; auto device=modified.value("device").toObject();
        device.insert("rig/unsafeExtra",QJsonValue::fromVariant(encodeValue(unsafe))); modified.insert("device",device);
        QVariantMap parsedDevice; QVERIFY(!readDeviceSettings(QJsonDocument(modified).toJson(),&parsedDevice,&error));
        QVERIFY(error.contains("Sensitive nested"));
    }
    void transferUploadJournalsStayLocalAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"journals-source.ini")),dst(fresh(dir,"journals-target.ini"));
        const QStringList keys{"clubLogRestPending/synthetic/localIds", "crxPendingUpload/checkpoint",
                               "crxPendingUpload/reviewHistory", "hrdlogPendingUpload/checkpoint",
                               "lotwPendingUpload/checkpoint", "wavelogPendingUpload/checkpoint"};
        for (const auto& key : keys) { src->setValue(key,"synthetic-source-qso-42"); dst->setValue(key,"local-qso-9"); }
        src->setValue("qsl/crxSince","2026-01-01");
        const auto json=exportSettings(*src); QVERIFY(!json.contains("synthetic-source-qso-42"));
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedUnknownCount").toInt(),keys.size());
        QVariantMap portable; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        for (const auto& key : keys) QVERIFY(!portable.contains(key));
        importSettings(*dst,portable);
        QCOMPARE(dst->value("qsl/crxSince").toString(),QString("2026-01-01"));
        for (const auto& key : keys) {
            QCOMPARE(dst->value(key).toString(),QString("local-qso-9"));
            QCOMPARE(src->value(key).toString(),QString("synthetic-source-qso-42"));
        }
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        for (const auto& key : keys) values.insert(key,"synthetic-source-qso-42");
        root.insert("portable",values);
        QVERIFY2(readSettings(QJsonDocument(root).toJson(),&portable,&error),qPrintable(error));
        for (const auto& key : keys) QVERIFY(!portable.contains(key));
    }
    void transferUpdatePreferencesWithoutCheckTimestampAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"updates-source.ini")),dst(fresh(dir,"updates-target.ini"));
        src->setValue("updates/automatic",false); src->setValue("updates/skip","1.17.80");
        src->setValue("updates/lastCheck",QDateTime::fromString("2030-01-01T00:00:00Z",Qt::ISODate));
        dst->setValue("updates/automatic",true); dst->setValue("updates/lastCheck",QDateTime::fromString("2026-01-01T00:00:00Z",Qt::ISODate));
        const auto json=exportSettings(*src); QVariantMap portable; QString error;
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedUnknownCount").toInt(),1);
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY(!portable.contains("updates/lastCheck")); importSettings(*dst,portable);
        QCOMPARE(dst->value("updates/automatic").toBool(),false);
        QCOMPARE(dst->value("updates/skip").toString(),QString("1.17.80"));
        QCOMPARE(dst->value("updates/lastCheck").toDateTime(),QDateTime::fromString("2026-01-01T00:00:00Z",Qt::ISODate));
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert("updates/lastCheck","2030-01-01T00:00:00Z"); root.insert("portable",values);
        QVERIFY2(readSettings(QJsonDocument(root).toJson(),&portable,&error),qPrintable(error));
        QVERIFY(!portable.contains("updates/lastCheck"));
    }
    void transferPreservesExistingCloudSessionRoutingAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase db; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"cloud-source.ini")),freshDst(fresh(dir,"cloud-fresh.ini")),local(fresh(dir,"cloud-local.ini"));
        src->setValue("cloud/server","https://source.example"); src->setValue("cloud/auto","qso");
        src->setValue("cloud/autoSync","qso+5min"); src->setValue("cloud/conflictPolicy","latest");
        const auto json=exportSettings(*src); QString error;
        QVERIFY2(stageImport(*freshDst,json,path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*freshDst,db,path,&error,dir.filePath("fresh")),qPrintable(error));
        QCOMPARE(freshDst->value("cloud/server").toString(),QString("https://source.example"));
        local->setValue("credentials/cloud/stored",true); local->setValue("cloud/callsign","K1LOCAL");
        local->setValue("cloud/server","https://local.example"); local->setValue("cloud/auto","manual");
        local->setValue("cloud/autoSync","manual"); local->setValue("cloud/conflictPolicy","ask");
        QStringList kept; QVERIFY2(stageImport(*local,json,path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*local,db,path,&error,dir.filePath("local"),&kept),qPrintable(error));
        QCOMPARE(local->value("cloud/server").toString(),QString("https://local.example"));
        QCOMPARE(local->value("cloud/auto").toString(),QString("manual"));
        QCOMPARE(local->value("cloud/autoSync").toString(),QString("manual"));
        QCOMPARE(local->value("cloud/conflictPolicy").toString(),QString("ask"));
        QVERIFY(kept.contains("cloud/server")); QVERIFY(kept.contains("cloud/auto"));
        QScopedPointer<QSettings> pending(fresh(dir,"cloud-pending.ini"));
        pending->setValue("credentials/cloud/replacementPending",true); pending->setValue("cloud/server","https://pending.example");
        QVariantMap portable; QVERIFY(readSettings(json,&portable,&error)); importSettings(*pending,portable);
        QCOMPARE(pending->value("cloud/server").toString(),QString("https://pending.example"));
    }
    void transferCustomFieldRecoveryStaysLocalAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"recovery-source.ini")),dst(fresh(dir,"recovery-target.ini"));
        const QString key="ui/newQso/customFieldsRecovery/synthetic-id";
        const QString active=QStringLiteral(R"([{"name":"APP_FIELD","label":"Field"}])");
        src->setValue("ui/newQso/customFields",active); src->setValue(key,"synthetic-private-original");
        dst->setValue(key,"local-recovery");
        const auto json=exportSettings(*src); QVERIFY(!json.contains("synthetic-private-original"));
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedUnknownCount").toInt(),1);
        QVariantMap portable; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY(!portable.contains(key)); importSettings(*dst,portable);
        QCOMPARE(dst->value("ui/newQso/customFields").toString(),active);
        QCOMPARE(dst->value(key).toString(),QString("local-recovery"));
        QCOMPARE(src->value(key).toString(),QString("synthetic-private-original"));
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert(key,"synthetic-private-original"); root.insert("portable",values);
        const auto dbPath=dir.filePath("recovery.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),dbPath,false,&error),qPrintable(error));
        QVERIFY(!dst->value("settingsTransfer/pending").toByteArray().contains("synthetic-private-original"));
        QVERIFY2(applyStagedImport(*dst,db,dbPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(dst->value(key).toString(),QString("local-recovery"));
    }

    void transferCustomFieldDefinitionsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"destination.ini"));
        const QString key="ui/newQso/customFields";
        const QString good=QStringLiteral(R"([{"name":"APP_A","type":"number"},{"name":"APP_B","type":"number","formula":"{APP_A} * 2"}])");
        src->setValue(key,good); dst->setValue(key,QStringLiteral("[]"));
        auto json=exportSettings(*src); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error)); importSettings(*dst,portable);
        QCOMPARE(dst->value(key).toString(),good);
        bool valid=false;
        const auto beforeDefs=decolog::core::newqso::decodeCustomFields(src->value(key).toString(),nullptr,&valid); QVERIFY(valid);
        const auto before=decolog::core::newqso::computeDerivedValues(beforeDefs,{{"APP_A","7"}},QLocale::c());
        QVERIFY2(before.error.isEmpty(),qPrintable(before.error)); QCOMPARE(before.values.value("APP_B").toString(),QString("14"));
        QScopedPointer<QSettings> staged(fresh(dir,"staged.ini"));
        const auto dbPath=dir.filePath("staged.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        QVERIFY2(stageImport(*staged,json,dbPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*staged,db,dbPath,&error,dir.filePath("resources")),qPrintable(error));
        const auto afterDefs=decolog::core::newqso::decodeCustomFields(staged->value(key).toString(),nullptr,&valid); QVERIFY(valid);
        const auto after=decolog::core::newqso::computeDerivedValues(afterDefs,{{"APP_A","7"}},QLocale::c());
        QVERIFY2(after.error.isEmpty(),qPrintable(after.error)); QCOMPARE(after.values,before.values);
        AdifRecord qso{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        qso.set("APP_A","7"); qso.set("APP_B",after.values.value("APP_B").toString());
        const auto id=db.insertQso(qso,"synthetic",{},true).id; QVERIFY(id>0);
        QVERIFY(db.record(id)); QCOMPARE(db.record(id)->value("APP_B"),QString("14"));
        const QString legacy=QStringLiteral(R"([{"name":"IOTA","label":"Islands"},{"name":"APP_A","type":"number"}])");
        src->setValue(key,legacy); json=exportSettings(*src);
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error)); importSettings(*dst,portable);
        QCOMPARE(dst->value(key).toString(),legacy); // older IOTA definitions retain their existing migration path
        dst->setValue(key,good);
        const QString extra=QStringLiteral(R"([{"name":"APP_A","type":"number","secret":"synthetic-private"}])");
        src->setValue(key,extra); json=exportSettings(*src);
        QVERIFY(!json.contains("synthetic-private")); QVERIFY(readSettings(json,&portable,&error)); QVERIFY(!portable.contains(key));
        importSettings(*dst,portable); QCOMPARE(dst->value(key).toString(),good);
        auto altered=QJsonDocument::fromJson(json).object(); auto alteredValues=altered.value("portable").toObject();
        alteredValues.insert(key,extra); altered.insert("portable",alteredValues);
        QVERIFY(!readSettings(QJsonDocument(altered).toJson(),&portable,&error));
        importSettings(*dst,QVariantMap{{key,extra}}); QCOMPARE(dst->value(key).toString(),good);
        src->setValue(key,QStringLiteral("{malformed")); json=exportSettings(*src);
        QVERIFY(readSettings(json,&portable,&error)); QVERIFY(!portable.contains(key));
        importSettings(*dst,portable); QCOMPARE(dst->value(key).toString(),good);
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert(key,QStringLiteral("{malformed")); root.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(root).toJson(),&portable,&error));
        importSettings(*dst,QVariantMap{{key,QStringLiteral("{malformed")}});
        QCOMPARE(dst->value(key).toString(),good);
    }

    void transferClusterFiltersAndRulesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"spot-source.ini")),dst(fresh(dir,"spot-target.ini"));
        SpotFilter filter; filter.bands={"60m"}; filter.modes={"FT8"}; filter.onlyLotw=true;
        const auto filterObject=QJsonObject::fromVariantMap(filter.toMap());
        auto saved=filterObject; saved.insert("followDecodiumBand",false);
        const QJsonObject rule{{"id","synthetic"},{"name","60m"},{"enabled",true},{"voice",false},
                               {"decodium",false},{"popup",true},{"sound",false},{"filter",filterObject}};
        const QMap<QString,QString> expected{
            {"cluster/filter",QString::fromUtf8(QJsonDocument(filterObject).toJson(QJsonDocument::Compact))},
            {"cluster/savedFilters",QString::fromUtf8(QJsonDocument(QJsonObject{{"60m FT8",saved}}).toJson(QJsonDocument::Compact))},
            {"cluster/rules",QString::fromUtf8(QJsonDocument(QJsonArray{rule}).toJson(QJsonDocument::Compact))}};
        for (auto it=expected.cbegin();it!=expected.cend();++it) { src->setValue(it.key(),it.value()); dst->setValue(it.key(),"{}"); }
        QVariantMap portable; QString error; QVERIFY2(readSettings(exportSettings(*src),&portable,&error),qPrintable(error));
        importSettings(*dst,portable);
        for (auto it=expected.cbegin();it!=expected.cend();++it) QCOMPARE(dst->value(it.key()).toString(),it.value());
        const auto restored=SpotFilter::fromMap(QJsonDocument::fromJson(dst->value("cluster/filter").toString().toUtf8()).object().toVariantMap());
        EnrichedSpot spot; spot.spot.band="60m"; spot.spot.mode="FT8"; spot.status=StatusLotwUser;
        const auto now=QDateTime(QDate(2026,1,1),QTime(0,0),QTimeZone::UTC);
        QVERIFY(filter.matches(spot,now)); QCOMPARE(restored.matches(spot,now),filter.matches(spot,now));
        spot.spot.band="20m"; QVERIFY(!filter.matches(spot,now)); QCOMPARE(restored.matches(spot,now),filter.matches(spot,now));
        auto bad=filterObject; bad.insert("unknownCriterion",QJsonObject{{"secret","synthetic-private"}});
        const auto unsafe=QString::fromUtf8(QJsonDocument(bad).toJson(QJsonDocument::Compact)); src->setValue("cluster/filter",unsafe);
        auto json=exportSettings(*src); QVERIFY(!json.contains("synthetic-private"));
        QVERIFY(readSettings(json,&portable,&error)); QVERIFY(!portable.contains("cluster/filter")); importSettings(*dst,portable);
        QCOMPARE(dst->value("cluster/filter").toString(),expected.value("cluster/filter"));
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert("cluster/filter",unsafe); root.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(root).toJson(),&portable,&error));
        importSettings(*dst,{{"cluster/filter",unsafe}}); QCOMPARE(dst->value("cluster/filter").toString(),expected.value("cluster/filter"));
        auto badSaved=bad; badSaved.insert("followDecodiumBand",false);
        auto badRule=rule; badRule.insert("filter",bad);
        const QMap<QString,QString> invalid{
            {"cluster/savedFilters",QString::fromUtf8(QJsonDocument(QJsonObject{{"60m FT8",badSaved}}).toJson(QJsonDocument::Compact))},
            {"cluster/rules",QString::fromUtf8(QJsonDocument(QJsonArray{badRule}).toJson(QJsonDocument::Compact))}};
        for (auto it=invalid.cbegin();it!=invalid.cend();++it) {
            src->setValue("cluster/filter",expected.value("cluster/filter")); src->setValue(it.key(),it.value());
            const auto badExport=exportSettings(*src); QVERIFY(!badExport.contains("synthetic-private"));
            QVERIFY(readSettings(badExport,&portable,&error)); QVERIFY(!portable.contains(it.key()));
            auto document=QJsonDocument::fromJson(badExport).object(); auto content=document.value("portable").toObject();
            content.insert(it.key(),it.value()); document.insert("portable",content);
            QVERIFY(!readSettings(QJsonDocument(document).toJson(),&portable,&error));
            importSettings(*dst,{{it.key(),it.value()}}); QCOMPARE(dst->value(it.key()).toString(),expected.value(it.key()));
            src->setValue(it.key(),expected.value(it.key()));
        }
    }

    void transferClusterAssistantPreferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::dxassistant;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"assistant-source.ini")),dst(fresh(dir,"assistant-target.ini"));
        const QString key="cluster/assistantPreferences";
        const QJsonObject preferences{{"newEntityWeight",75},{"newBandWeight",25},{"newModeWeight",15},
            {"newReferenceWeight",20},{"propagationWeight",20},{"freshnessMinutes",30},{"rejectStale",false},
            {"stalePenalty",0.5},{"awardAccount",""},{"prioritizeWorkedUnconfirmed",true},{"requireFeasible",true},
            {"availableBands",QJsonArray{"20m"}},{"availableModes",QJsonArray{"CW"}},
            {"availableRadios",QJsonArray{"IC-9700"}},{"availableAntennas",QJsonArray{"Yagi"}}};
        const auto text=QString::fromUtf8(QJsonDocument(preferences).toJson(QJsonDocument::Compact));
        src->setValue(key,text); dst->setValue(key,QStringLiteral("{}"));
        QVariantMap portable; QString error; QVERIFY2(readSettings(exportSettings(*src),&portable,&error),qPrintable(error));
        importSettings(*dst,portable); QCOMPARE(dst->value(key).toString(),text);
        auto rankUsing=[&](QSettings& s) {
            const auto o=QJsonDocument::fromJson(s.value(key).toString().toUtf8()).object();
            Preferences p; p.newEntityWeight=o.value("newEntityWeight").toInt(); p.requireFeasible=o.value("requireFeasible").toBool();
            p.availableRadios=o.value("availableRadios").toVariant().toStringList();
            Candidate a; a.call="K1AAA"; a.status=1; a.radio="IC-9700";
            Candidate b=a; b.call="K1BBB"; b.radio="OTHER";
            return rank({a,b},p,QDateTime(QDate(2026,1,1),QTime(0,0),QTimeZone::UTC));
        };
        const auto before=rankUsing(*src),after=rankUsing(*dst); QCOMPARE(before.size(),1); QCOMPARE(after.size(),1);
        QCOMPARE(after.first().candidate.call,before.first().candidate.call); QCOMPARE(after.first().score,before.first().score);
        auto invalid=preferences; invalid.insert("password",QJsonObject{{"nested","synthetic-private"}});
        const auto bad=QString::fromUtf8(QJsonDocument(invalid).toJson(QJsonDocument::Compact)); src->setValue(key,bad);
        auto json=exportSettings(*src); QVERIFY(!json.contains("synthetic-private"));
        QVERIFY(readSettings(json,&portable,&error)); QVERIFY(!portable.contains(key)); importSettings(*dst,portable);
        QCOMPARE(dst->value(key).toString(),text);
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert(key,bad); root.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(root).toJson(),&portable,&error));
        importSettings(*dst,{{key,bad}}); QCOMPARE(dst->value(key).toString(),text);
    }

    void transferLegacyDevicePreferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"legacy-source.ini")), dst(fresh(dir,"legacy-target.ini"));
        src->setValue("backup/time","03:30"); src->setValue("backup/keep",19);
        src->setValue("rotorWindow/nightMode",false); src->setValue("udp/preferLoggedAdif",false);
        src->setValue("udp/port",2237); dst->setValue("udp/port",4567);
        const auto current=exportSettings(*src); auto legacy=QJsonDocument::fromJson(current).object();
        auto portable=legacy.value("portable").toObject(), device=legacy.value("device").toObject();
        for (const auto* key : {"backup/time","backup/keep","rotorWindow/nightMode","udp/preferLoggedAdif"}) {
            device.insert(key,portable.take(key));
        }
        legacy.insert("portable",portable); legacy.insert("device",device);
        QVariantMap values; QString error;
        QVERIFY2(readSettings(QJsonDocument(legacy).toJson(),&values,&error),qPrintable(error));
        importSettings(*dst,values);
        QCOMPARE(dst->value("backup/time").toString(),QString("03:30"));
        QCOMPARE(dst->value("backup/keep").toInt(),19);
        QCOMPARE(dst->value("rotorWindow/nightMode").toBool(),false);
        QCOMPARE(dst->value("udp/preferLoggedAdif").toBool(),false);
        QCOMPARE(dst->value("udp/port").toInt(),4567);
        const auto dbPath=dir.filePath("legacy.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        QScopedPointer<QSettings> staged(fresh(dir,"legacy-staged.ini")); staged->setValue("udp/port",9999);
        QVERIFY2(stageImport(*staged,QJsonDocument(legacy).toJson(),dbPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*staged,db,dbPath,&error,dir.filePath("legacy-resources")),qPrintable(error));
        QCOMPARE(staged->value("backup/keep").toInt(),19);
        QCOMPARE(staged->value("udp/preferLoggedAdif").toBool(),false);
        QCOMPARE(staged->value("udp/port").toInt(),9999);
        portable.insert("udp/preferLoggedAdif",true); legacy.insert("portable",portable);
        QVERIFY(readSettings(QJsonDocument(legacy).toJson(),&values,&error)); importSettings(*dst,values);
        QCOMPARE(dst->value("udp/preferLoggedAdif").toBool(),true);
        portable.remove("udp/preferLoggedAdif"); legacy.insert("portable",portable);
        for (const int numeric : {0,1}) {
            device.insert("udp/preferLoggedAdif",numeric); device.insert("rotorWindow/nightMode",numeric);
            legacy.insert("device",device);
            QVERIFY2(readSettings(QJsonDocument(legacy).toJson(),&values,&error),qPrintable(error));
            importSettings(*dst,values);
            QCOMPARE(dst->value("udp/preferLoggedAdif").toBool(),bool(numeric));
            QCOMPARE(dst->value("rotorWindow/nightMode").toBool(),bool(numeric));
        }
        for (const double invalid : {2.0,0.5,-1.0}) {
            device.insert("udp/preferLoggedAdif",invalid); legacy.insert("device",device);
            QVERIFY(!readSettings(QJsonDocument(legacy).toJson(),&values,&error));
        }
        device.insert("udp/preferLoggedAdif",QJsonObject{{"secret","not-a-boolean"}}); legacy.insert("device",device);
        QVERIFY(!readSettings(QJsonDocument(legacy).toJson(),&values,&error));
        QCOMPARE(dst->value("udp/preferLoggedAdif").toBool(),true);
    }

    void transferUdpFormatPreferenceAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"udp-source.ini")), dst(fresh(dir,"udp-destination.ini"));
        src->setValue("udp/port",2237); dst->setValue("udp/port",4567);
        wsjtx::QsoLogged q; q.timeOn=QDateTime(QDate(2026,9,17),QTime(10,15),QTimeZone::UTC);
        q.timeOff=q.timeOn.addSecs(45); q.dxCall="DL1AB"; q.dxGrid="JO62";
        q.txFrequencyHz=14084000; q.mode="FT2"; q.myCall="IU8LMC";
        const QByteArray adif="<programid:4>TEST<eoh><call:5>DL1AB<qso_date:8>20260917<time_on:6>101500<band:3>20m<mode:4>MFSK<submode:3>FT2<name:5>ALICE<eor>";
        for (const bool prefer : {false,true}) {
            src->setValue("udp/preferLoggedAdif",prefer); dst->setValue("udp/preferLoggedAdif",!prefer);
            QVariantMap portable; QString error;
            QVERIFY2(readSettings(exportSettings(*src),&portable,&error),qPrintable(error));
            importSettings(*dst,portable);
            QCOMPARE(dst->value("udp/port").toInt(),4567);
            UdpReceiver before,after;
            before.setPreferLoggedAdif(src->value("udp/preferLoggedAdif").toBool());
            after.setPreferLoggedAdif(dst->value("udp/preferLoggedAdif").toBool());
            QSignalSpy beforeSpy(&before,&UdpReceiver::qsoReceived),afterSpy(&after,&UdpReceiver::qsoReceived);
            const auto structured=wsjtx::buildQsoLogged("WSJT-X",q), detailed=wsjtx::buildLoggedAdif("WSJT-X",adif);
            before.handleDatagram(structured); before.handleDatagram(detailed);
            after.handleDatagram(structured); after.handleDatagram(detailed);
            QTRY_COMPARE_WITH_TIMEOUT(beforeSpy.size(),1,500);
            QTRY_COMPARE_WITH_TIMEOUT(afterSpy.size(),1,500);
            const auto a=beforeSpy.at(0).at(0).value<AdifRecord>();
            const auto b=afterSpy.at(0).at(0).value<AdifRecord>();
            QCOMPARE(a.value("NAME"),prefer ? QString("ALICE") : QString());
            QCOMPARE(b.value("NAME"),a.value("NAME"));
        }
    }

    void transferLogStartupPreferenceAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto oldFormat=QSettings::defaultFormat();
        const auto oldOrg=QCoreApplication::organizationName(),oldApp=QCoreApplication::applicationName();
        const auto restore=qScopeGuard([&] { QSettings::setDefaultFormat(oldFormat); QCoreApplication::setOrganizationName(oldOrg); QCoreApplication::setApplicationName(oldApp); });
        QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("decolog-transfer-test"); QCoreApplication::setApplicationName("logs-source");
        { QSettings settings; settings.clear(); settings.setValue("logs/defaultPath","/source/log.sqlite");
          settings.beginWriteArray("logs/list"); settings.setArrayIndex(0); settings.setValue("path","/source/other.sqlite"); settings.setValue("name","Source"); settings.endArray(); settings.sync(); }
        decolog::app::LogLibrary source; source.setAskAtStart(true); QVERIFY(source.askAtStart());
        QSettings sourceSettings; const auto json=exportSettings(sourceSettings); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error)); QVERIFY(portable.contains("logs/askAtStart"));
        QVERIFY(!portable.contains("logs/defaultPath"));
        QVERIFY(!json.contains("/source/other.sqlite"));
        QCoreApplication::setApplicationName("logs-target");
        { QSettings settings; settings.clear(); settings.setValue("logs/askAtStart",false); settings.setValue("logs/defaultPath","/local/log.sqlite");
          settings.beginWriteArray("logs/list"); settings.setArrayIndex(0); settings.setValue("path","/local/other.sqlite"); settings.setValue("name","Local"); settings.endArray(); settings.sync(); }
        decolog::app::LogLibrary before; QVERIFY(!before.askAtStart()); QCOMPARE(before.defaultLog(),QString("/local/log.sqlite"));
        { QSettings settings; importSettings(settings,portable); }
        decolog::app::LogLibrary after; QVERIFY(after.askAtStart()); QCOMPARE(after.defaultLog(),QString("/local/log.sqlite"));
        auto forged=QJsonDocument::fromJson(json).object(); auto forgedDevice=forged.value("device").toObject();
        forgedDevice.insert("logs/list/1/path","/foreign/overwritten.sqlite"); forgedDevice.insert("logs/list/size",1); forged.insert("device",forgedDevice);
        QVariantMap parsedDevice; QVERIFY2(readDeviceSettings(QJsonDocument(forged).toJson(),&parsedDevice,&error),qPrintable(error));
        QVERIFY(!parsedDevice.contains("logs/list/1/path"));
        { QSettings settings; importDeviceSettings(settings,parsedDevice,true); settings.beginReadArray("logs/list"); settings.setArrayIndex(0);
          QCOMPARE(settings.value("path").toString(),QString("/local/other.sqlite")); settings.endArray(); }
        auto legacy=QJsonDocument::fromJson(json).object(); auto values=legacy.value("portable").toObject();
        const auto preference=values.take("logs/askAtStart"); legacy.insert("portable",values);
        auto device=legacy.value("device").toObject(); device.insert("logs/askAtStart",preference); legacy.insert("device",device);
        QVERIFY2(readSettings(QJsonDocument(legacy).toJson(),&portable,&error),qPrintable(error));
        QVERIFY(decodeValue(portable.value("logs/askAtStart")).toBool());
        device.insert("logs/askAtStart","invalid"); legacy.insert("device",device);
        QVERIFY(!readSettings(QJsonDocument(legacy).toJson(),&portable,&error));
    }

    void transferWorldClockControllerAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto oldFormat=QSettings::defaultFormat();
        const auto oldOrg=QCoreApplication::organizationName(), oldApp=QCoreApplication::applicationName();
        auto restore=qScopeGuard([&] { QSettings::setDefaultFormat(oldFormat); QCoreApplication::setOrganizationName(oldOrg); QCoreApplication::setApplicationName(oldApp); });
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("decolog-transfer-test");
        QCoreApplication::setApplicationName("clock-source");
        { QSettings s; s.clear(); s.setValue("worldClock/cities",QStringList{"lon","tyo"});
          s.setValue("worldClock/footer",QStringList{"tyo","lon"}); s.setValue("worldClock/selected","lon"); s.sync(); }
        decolog::app::WorldClockController before({}); before.setActive(false);
        QCOMPARE(before.selected(),QString("lon")); QCOMPARE(before.footerIds(),(QStringList{"tyo","lon"}));
        QCOMPARE(before.cities().size(),2);
        QSettings source; const auto json=exportSettings(source); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QCoreApplication::setApplicationName("clock-destination");
        { QSettings target; target.clear(); target.setValue("worldClock/cities",QStringList{"nyc"});
          target.setValue("worldClock/footer",QStringList{"nyc"}); target.setValue("worldClock/selected","nyc"); target.sync(); }
        decolog::app::WorldClockController baseline({}); baseline.setActive(false);
        QCOMPARE(baseline.selected(),QString("nyc")); QCOMPARE(baseline.cities().size(),1);
        { QSettings target; importSettings(target,portable); target.sync(); QVERIFY(target.status()==QSettings::NoError); }
        decolog::app::WorldClockController after({}); after.setActive(false);
        QCOMPARE(after.selected(),before.selected()); QCOMPARE(after.footerIds(),before.footerIds());
        QCOMPARE(after.cities().size(),before.cities().size());
        for (qsizetype i=0;i<before.cities().size();++i)
            QCOMPARE(after.cities().at(i).toMap().value("id"),before.cities().at(i).toMap().value("id"));
    }

    void transferDynamicLogColorsAB()
    {
        using namespace decolog::core::settingstransfer;
        QFile controller(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src/app/DecoLogController.cpp"));
        QVERIFY(controller.open(QIODevice::ReadOnly)); const auto code=QString::fromUtf8(controller.readAll());
        const auto start=code.indexOf(QStringLiteral("kLogColors[]")); QVERIFY(start>=0);
        const auto end=code.indexOf(QStringLiteral("};"),start); QVERIFY(end>start);
        const QRegularExpression category(QStringLiteral("\\{\\s*\"(color[A-Za-z0-9]+)\"\\s*,"));
        auto matches=category.globalMatch(code.mid(start,end-start)); QSet<QString> categories;
        while (matches.hasNext()) categories.insert(matches.next().captured(1));
        QVERIFY(categories.size()>=16);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> source(fresh(dir,"colors-source.ini")),target(fresh(dir,"colors-target.ini"));
        for (const auto& name : categories) {
            source->setValue("logColors/"+name,"#1256AB"); source->setValue("logColors/"+name+"_on",true);
            source->setValue("logColors/bg_"+name,"#441256AB"); source->setValue("logColors/bgOn_"+name,true);
            target->setValue("logColors/"+name,"#FF0000"); target->setValue("logColors/bgOn_"+name,false);
        }
        target->setValue("layout/windowX",111); source->setValue("layout/windowX",222);
        QVariantMap portable; QString error;
        QVERIFY2(readSettings(exportSettings(*source),&portable,&error),qPrintable(error));
        importSettings(*target,portable);
        for (const auto& name : categories) {
            QCOMPARE(target->value("logColors/"+name).toString(),QString("#1256AB"));
            QVERIFY(target->value("logColors/"+name+"_on").toBool());
            QCOMPARE(target->value("logColors/bg_"+name).toString(),QString("#441256AB"));
            QVERIFY(target->value("logColors/bgOn_"+name).toBool());
        }
        QCOMPARE(target->value("layout/windowX").toInt(),111);
    }

    void transferSolarControllerDynamicPreferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto oldFormat=QSettings::defaultFormat();
        const auto oldOrg=QCoreApplication::organizationName(), oldApp=QCoreApplication::applicationName();
        const auto restore=qScopeGuard([&] { QSettings::setDefaultFormat(oldFormat); QCoreApplication::setOrganizationName(oldOrg); QCoreApplication::setApplicationName(oldApp); });
        QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("decolog-transfer-test"); QCoreApplication::setApplicationName("solar-source");
        { QSettings settings; settings.clear(); settings.setValue("solar/automatic",false); settings.sync(); }
        decolog::app::SolarController before({});
        before.setVoacapEnabled(false); before.setVoacapMode("CW"); before.setVoacapPower(500);
        before.setVoacapGain(7.5); before.setVoacapNoise(155); before.setIntervalMinutes(90);
        QSettings source; source.sync(); const auto json=exportSettings(source); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        for (const auto& suffix : {"Enabled","Mode","Power","Gain","Noise"})
            QVERIFY(portable.contains(QStringLiteral("solar/voacap")+QLatin1String(suffix)));
        QCoreApplication::setApplicationName("solar-target");
        { QSettings target; target.clear(); target.setValue("solar/automatic",false); target.sync(); }
        decolog::app::SolarController baseline({}); QCOMPARE(baseline.voacapMode(),QString("FT8")); QCOMPARE(baseline.voacapPower(),100);
        { QSettings target; importSettings(target,portable); target.sync(); QCOMPARE(target.status(),QSettings::NoError); }
        decolog::app::SolarController after({});
        QCOMPARE(after.voacapEnabled(),before.voacapEnabled()); QCOMPARE(after.voacapMode(),before.voacapMode());
        QCOMPARE(after.voacapPower(),before.voacapPower()); QCOMPARE(after.voacapGain(),before.voacapGain());
        QCOMPARE(after.voacapNoise(),before.voacapNoise()); QCOMPARE(after.intervalMinutes(),before.intervalMinutes());
        QVERIFY(!after.automatic());
    }

    void transferRotorWindowThemeAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"rotor-theme-source.ini")), dst(fresh(dir,"rotor-theme-destination.ini"));
        src->setValue("rotorWindow/nightMode",false); src->setValue("rotorWindow/windowX",2000);
        dst->setValue("rotorWindow/nightMode",true); dst->setValue("rotorWindow/windowX",50);
        const auto json=exportSettings(*src); QVariantMap portable,device; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        QVERIFY(portable.contains("rotorWindow/nightMode")); QVERIFY(!portable.contains("rotorWindow/windowX"));
        QVERIFY(device.contains("rotorWindow/windowX"));
        importSettings(*dst,portable);
        QCOMPARE(dst->value("rotorWindow/nightMode").toBool(),false);
        QCOMPARE(dst->value("rotorWindow/windowX").toInt(),50);
        src->setValue("rotorWindow/nightMode",true);
        QVERIFY(readSettings(exportSettings(*src),&portable,&error)); importSettings(*dst,portable);
        QCOMPARE(dst->value("rotorWindow/nightMode").toBool(),true);
        QCOMPARE(dst->value("rotorWindow/windowX").toInt(),50);
    }

    void transferBackupPreferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"backup-source.ini")), dst(fresh(dir,"backup-destination.ini"));
        src->setValue("backup/time","03:45"); src->setValue("backup/keep",17);
        src->setValue("backup/dir","/source/backup"); src->setValue("backup/enabled",true);
        dst->setValue("backup/time","02:00"); dst->setValue("backup/keep",14);
        dst->setValue("backup/dir","/destination/backup"); dst->setValue("backup/enabled",false);
        QString error; QVariantMap portable;
        const auto json=exportSettings(*src);
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        const auto dbPath=dir.filePath("backup.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        QVERIFY2(stageImport(*dst,json,dbPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,dbPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(dst->value("backup/time").toString(),QString("03:45"));
        QCOMPARE(dst->value("backup/keep").toInt(),17);
        QCOMPARE(dst->value("backup/dir").toString(),QString("/destination/backup"));
        QCOMPARE(dst->value("backup/enabled").toBool(),false);
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert("backup/keep",0); root.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(root).toJson(),&portable,&error));
        importSettings(*dst,{{"backup/keep",0},{"backup/time","99:99"}});
        QCOMPARE(dst->value("backup/keep").toInt(),17);
        QCOMPARE(dst->value("backup/time").toString(),QString("03:45"));
    }

    void transferVisibleQsoFieldsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"visible-source.ini")), dst(fresh(dir,"visible-destination.ini"));
        const QString key="ui/newQso/visibleFields"; QString error; QVariantMap portable;
        for (const QStringList fields : {QStringList{"GRIDSQUARE","NAME","STATE"}, QStringList{}}) {
            src->setValue(key,fields); src->sync();
            const auto before=decolog::core::newqso::normalizeVisibleFields(src->value(key).toStringList());
            const auto json=exportSettings(*src);
            QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
            importSettings(*dst,portable);
            QCOMPARE(decolog::core::newqso::normalizeVisibleFields(dst->value(key).toStringList()),before);
        }
        const QStringList original{"NAME","QTH"}; dst->setValue(key,original);
        src->setValue(key,QVariantList{QVariantMap{{"hidden","sensitive"}}});
        const auto json=exportSettings(*src); QVERIFY(!json.contains("sensitive"));
        QVERIFY(readSettings(json,&portable,&error)); QVERIFY(!portable.contains(key));
        importSettings(*dst,portable); QCOMPARE(dst->value(key).toStringList(),original);
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert(key,QJsonArray{QJsonObject{{"hidden","sensitive"}}}); root.insert("portable",values);
        QVERIFY(!readSettings(QJsonDocument(root).toJson(),&portable,&error));
        importSettings(*dst,QVariantMap{{key,QVariantList{42}}});
        QCOMPARE(dst->value(key).toStringList(),original);
    }

    void transferCloudServerDoesNotLeakSecretsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        QString error; QVariantMap values;
        src->setValue("cloud/server","https://cloud.example/base");
        auto json=exportSettings(*src); QVERIFY(readSettings(json,&values,&error));
        importSettings(*dst,values); QCOMPARE(dst->value("cloud/server").toString(),QString("https://cloud.example/base"));
        for (const auto& unsafe : {"https://user:synthetic-secret@cloud.example", "https://cloud.example/?token=synthetic-secret", "https://cloud.example/#synthetic-secret"}) {
            src->setValue("cloud/server",unsafe); json=exportSettings(*src);
            QVERIFY(!json.contains("synthetic-secret")); QVERIFY(readSettings(json,&values,&error));
            QVERIFY(!values.contains("cloud/server")); importSettings(*dst,values);
            QCOMPARE(dst->value("cloud/server").toString(),QString("https://cloud.example/base"));
            auto root=QJsonDocument::fromJson(json).object(); auto portable=root.value("portable").toObject();
            portable.insert("cloud/server",QLatin1String(unsafe)); root.insert("portable",portable);
            QVERIFY(!readSettings(QJsonDocument(root).toJson(),&values,&error));
        }
    }
    void transferAwardProfileMapsUuidAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase sourceDb, targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const auto targetPath=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        StationProfile wanted; wanted.uuid="station-wanted"; wanted.name="Wanted"; wanted.stationCallsign="K1AAA";
        const auto sourceId=sourceDb.saveStationProfile(wanted); QVERIFY(sourceId>0);
        StationProfile local; local.uuid="station-local"; local.name="Local"; local.stationCallsign="K1BBB";
        const auto localId=targetDb.saveStationProfile(local); QCOMPARE(localId,sourceId);
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("awards/profile",sourceId); dst->setValue("awards/profile",localId);
        auto json=exportSettings(*src,sourceDb.stationProfiles(false),{});
        auto root=QJsonDocument::fromJson(json).object();
        QCOMPARE(root.value("awardProfileUuid").toString(),wanted.uuid);
        QVERIFY(!root.value("portable").toObject().contains("awards/profile"));
        QString error; QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources")),qPrintable(error));
        const auto mapped=dst->value("awards/profile").toLongLong(); QVERIFY(mapped!=localId);
        QCOMPARE(targetDb.stationProfile(mapped)->uuid,wanted.uuid);
        // Legacy exports contained a raw row ID. Keep the destination filter.
        root.remove("awardProfileUuid"); auto portable=root.value("portable").toObject();
        portable.insert("awards/profile",int(localId)); root.insert("portable",portable);
        dst->setValue("awards/profile",mapped);
        QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),targetPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(dst->value("awards/profile").toLongLong(),mapped);
        src->setValue("awards/profile",0); json=exportSettings(*src,sourceDb.stationProfiles(false),{});
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(dst->value("awards/profile").toLongLong(),qint64(0));
        root.insert("awardProfileUuid","missing-uuid");
        QVERIFY(!stageImport(*dst,QJsonDocument(root).toJson(),targetPath,false,&error));
    }
    void transferSavedFilterProfilesByUuidAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase sourceDb,targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const QString path=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(path));
        StationProfile wanted; wanted.uuid="wanted"; wanted.name="Wanted"; wanted.stationCallsign="K1AAA";
        const auto sourceId=sourceDb.saveStationProfile(wanted); QVERIFY(sourceId>0);
        StationProfile local; local.uuid="local"; local.name="Local"; local.stationCallsign="K1BBB";
        const auto localId=targetDb.saveStationProfile(local); QCOMPARE(localId,sourceId);
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("layout/savedFilters",QVariantMap{{"Station",QVariantMap{{"profile",sourceId},{"bands",QStringList{"20m"}}}},
            {"All",QVariantMap{{"profile",0},{"text","TEST"}}},
            {"Missing",QVariantMap{{"profile",99999},{"text","UNRESOLVED"}}}});
        auto json=exportSettings(*src,sourceDb.stationProfiles(false),{}); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        auto exported=decodeValue(portable.value("layout/savedFilters")).toMap();
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedUnknownCount").toInt(),1);
        QVERIFY(!exported.contains("Missing"));
        QCOMPARE(exported.value("Station").toMap().value("__transferProfileUuid").toString(),wanted.uuid);
        QVERIFY(!exported.value("Station").toMap().contains("profile"));
        QVERIFY2(stageImport(*dst,json,path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,path,&error,dir.filePath("resources")),qPrintable(error));
        auto restored=dst->value("layout/savedFilters").toMap();
        const auto mapped=restored.value("Station").toMap().value("profile").toLongLong();
        QVERIFY(mapped!=localId); QCOMPARE(targetDb.stationProfile(mapped)->uuid,wanted.uuid);
        QCOMPARE(restored.value("Station").toMap().value("bands").toStringList(),QStringList{"20m"});
        QCOMPARE(restored.value("All").toMap().value("profile").toInt(),0);
        // Old files without UUIDs cannot redirect a local filter to another station.
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("portable").toObject();
        values.insert("layout/savedFilters",QJsonObject::fromVariantMap(encodeValue(QVariantMap{
            {"Station",QVariantMap{{"profile",sourceId}}}, {"All",QVariantMap{{"profile",0},{"text","OLD"}}}}).toMap()));
        root.insert("portable",values); QStringList kept;
        QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,path,&error,dir.filePath("resources"),&kept),qPrintable(error));
        restored=dst->value("layout/savedFilters").toMap();
        QCOMPARE(restored.value("Station").toMap().value("profile").toLongLong(),mapped);
        QCOMPARE(restored.value("All").toMap().value("text").toString(),QString("TEST"));
        QVERIFY(kept.contains("layout/savedFilters/Station"));
        QVERIFY(kept.contains("layout/savedFilters/All"));
    }
    void transferSavedFilterSanitizationAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"filter-clean-source.ini")),dst(fresh(dir,"filter-clean-target.ini"));
        QVariantMap filter{{"profile",0},{"text","DL1AB"},{"bands",QStringList{"20m"}},
                           {"fields",QVariantMap{{"custom:APP_ANTENNA","Dipole"}}}};
        src->setValue("layout/savedFilters",QVariantMap{{"Work",filter}});
        auto json=exportSettings(*src); auto root=QJsonDocument::fromJson(json).object();
        QCOMPARE(root.value("omittedSensitiveCount").toInt(),0); QCOMPARE(root.value("omittedUnknownCount").toInt(),0);
        QVariantMap portable; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        auto clean=decodeValue(portable.value("layout/savedFilters")).toMap().value("Work").toMap();
        QVERIFY(!clean.contains("password")); QVERIFY(!clean.contains("futureFlag"));
        QCOMPARE(clean.value("text").toString(),QString("DL1AB"));
        QCOMPARE(clean.value("fields").toMap(),(QVariantMap{{"custom:APP_ANTENNA","Dipole"}}));
        auto values=root.value("portable").toObject();
        values.insert("layout/savedFilters",QJsonObject::fromVariantMap(encodeValue(QVariantMap{{"Work",filter}}).toMap()));
        root.insert("portable",values); json=QJsonDocument(root).toJson();
        const auto dbPath=dir.filePath("filter.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        QVERIFY2(stageImport(*dst,json,dbPath,false,&error),qPrintable(error));
        const auto pending=QJsonDocument::fromJson(dst->value("settingsTransfer/pending").toByteArray()).object();
        const auto staged=decodeValue(pending.value("portable").toObject().value("layout/savedFilters").toVariant()).toMap();
        clean=staged.value("Work").toMap(); QVERIFY(!clean.contains("password"));
        QCOMPARE(clean.value("fields").toMap(),(QVariantMap{{"custom:APP_ANTENNA","Dipole"}}));
        QVERIFY2(applyStagedImport(*dst,db,dbPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(dst->value("layout/savedFilters").toMap().value("Work").toMap(),clean);
        auto unknown=filter; unknown.insert("password",QString("synthetic-private")); unknown.insert("futureFlag",true);
        src->setValue("layout/savedFilters",QVariantMap{{"Work",unknown}});
        const auto unknownExport=exportSettings(*src); const auto summary=QJsonDocument::fromJson(unknownExport).object();
        QCOMPARE(summary.value("omittedSensitiveCount").toInt(),1); QCOMPARE(summary.value("omittedUnknownCount").toInt(),1);
        QVERIFY(readSettings(unknownExport,&portable,&error));
        QVERIFY(!decodeValue(portable.value("layout/savedFilters")).toMap().contains("Work"));
        values.insert("layout/savedFilters",QJsonObject::fromVariantMap(encodeValue(QVariantMap{{"Work",unknown}}).toMap()));
        root.insert("portable",values);
        QVERIFY(!stageImport(*dst,QJsonDocument(root).toJson(),dbPath,false,&error));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
        QCOMPARE(dst->value("layout/savedFilters").toMap().value("Work").toMap(),clean);
        auto invalidProfile=filter; invalidProfile.insert("profile",QVariantMap{{"id",123}});
        values.insert("layout/savedFilters",QJsonObject::fromVariantMap(encodeValue(QVariantMap{{"Work",invalidProfile}}).toMap()));
        root.insert("portable",values);
        QVERIFY(!stageImport(*dst,QJsonDocument(root).toJson(),dbPath,false,&error));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
        QCOMPARE(dst->value("layout/savedFilters").toMap().value("Work").toMap(),clean);
        auto invalidBands=filter; invalidBands.insert("bands",QVariantList{QVariantMap{{"secret","synthetic-private"}}});
        src->setValue("layout/savedFilters",QVariantMap{{"Work",invalidBands}});
        const auto rejectedExport=exportSettings(*src); QVERIFY(readSettings(rejectedExport,&portable,&error));
        QVERIFY(!decodeValue(portable.value("layout/savedFilters")).toMap().contains("Work"));
        values.insert("layout/savedFilters",QJsonObject::fromVariantMap(encodeValue(QVariantMap{{"Work",invalidBands}}).toMap()));
        root.insert("portable",values);
        QVERIFY(!stageImport(*dst,QJsonDocument(root).toJson(),dbPath,false,&error));
        QCOMPARE(dst->value("layout/savedFilters").toMap().value("Work").toMap(),clean);
        for (const auto& invalid : QList<QPair<QString,QVariant>>{{"profile",1.5},{"dxcc",3.5},{"dxcc",qint64(2147483648LL)}}) {
            auto bad=filter; bad.insert(invalid.first,invalid.second);
            src->setValue("layout/savedFilters",QVariantMap{{"Work",bad}});
            QVERIFY(readSettings(exportSettings(*src),&portable,&error));
            QVERIFY(!decodeValue(portable.value("layout/savedFilters")).toMap().contains("Work"));
            values.insert("layout/savedFilters",QJsonObject::fromVariantMap(encodeValue(QVariantMap{{"Work",bad}}).toMap()));
            root.insert("portable",values);
            QVERIFY(!stageImport(*dst,QJsonDocument(root).toJson(),dbPath,false,&error));
            QCOMPARE(dst->value("layout/savedFilters").toMap().value("Work").toMap(),clean);
        }
    }

    void transferActualQmlSavedFilterFixture()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir fixture; QVERIFY(fixture.isValid());
        QString path=qEnvironmentVariable("DECODXLOG_TEST_QML_FILTER_INI");
        if (path.isEmpty()) {
            path=fixture.filePath("qml-settings.ini");
            QQmlEngine engine;
            engine.rootContext()->setContextProperty("fixtureLocation",QUrl::fromLocalFile(path));
            QQmlComponent component(&engine);
            component.setData(R"(import QtQml
import QtCore
QtObject {
    property Settings settings: Settings { location: fixtureLocation; category: "layout"; property var savedFilters: ({}) }
    Component.onCompleted: {
        settings.savedFilters = {"Fixture station": {profile: 1, bands: ["20m"], text: "SYNTHETIC"}}
        settings.sync()
    }
})",QUrl());
            QScopedPointer<QObject> object(component.create());
            QVERIFY2(object,qPrintable(component.errorString()));
        }
        QSettings settings(path,QSettings::IniFormat); settings.sync();
        const QVariant original=settings.value("layout/savedFilters");
        QCOMPARE(original.typeId(),int(QMetaType::QVariantMap));
        const auto row=original.toMap().value("Fixture station").toMap();
        QCOMPARE(row.value("text").toString(),QString("SYNTHETIC"));
        const qint64 id=row.value("profile").toLongLong(); QVERIFY(id>0);
        const QString expected=qEnvironmentVariable("DECODXLOG_TEST_QML_FILTER_EXPECT_PROFILE");
        if (!expected.isEmpty()) QCOMPARE(id,expected.toLongLong());
        StationProfile p; p.id=id; p.uuid="synthetic-profile"; p.name="Synthetic";
        const auto json=exportSettings(settings,{p},{}); QVariantMap portable; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        const auto exported=decodeValue(portable.value("layout/savedFilters")).toMap();
        QCOMPARE(exported.value("Fixture station").toMap().value("__transferProfileUuid").toString(),p.uuid);
        const auto dbPath=fixture.filePath("target.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        StationProfile local; local.uuid="local-profile"; local.name="Local"; local.stationCallsign="W1AW";
        QVERIFY(db.saveStationProfile(local)>0);
        QSettings target(fixture.filePath("destination.ini"),QSettings::IniFormat);
        QVERIFY2(stageImport(target,json,dbPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(target,db,dbPath,&error,fixture.filePath("resources")),qPrintable(error));
        const auto restored=target.value("layout/savedFilters").toMap().value("Fixture station").toMap();
        const auto mapped=restored.value("profile").toLongLong(); QVERIFY(mapped>0);
        if (qEnvironmentVariableIsEmpty("DECODXLOG_TEST_QML_FILTER_INI")) QVERIFY(mapped!=id);
        QCOMPARE(db.stationProfile(mapped)->uuid,p.uuid);
        QCOMPARE(restored.value("text").toString(),QString("SYNTHETIC"));
    }
    void transferQtStreamVersionAB()
    {
        using namespace decolog::core::settingstransfer;
        const QVariant original = QVariantMap{{QStringLiteral("bands"), QStringList{QStringLiteral("20m"), QStringLiteral("40m")}},
                                             {QStringLiteral("enabled"), true}};
        const QVariant encoded = encodeValue(original);
        QVERIFY(encoded.toMap().contains(QStringLiteral("__qvariant_qt6_0__")));
        QCOMPARE(decodeValue(encoded), original);
        QByteArray bytes;
        QDataStream writer(&bytes, QIODevice::WriteOnly); writer.setVersion(QDataStream::Qt_6_0); writer << original;
        QCOMPARE(encoded.toMap().value(QStringLiteral("__qvariant_qt6_0__")).toString(), QString::fromLatin1(bytes.toBase64()));
        QVERIFY(!decodeValue(QVariantMap{{QStringLiteral("__qvariant_qt6_0__"), QStringLiteral("!!!")}}).isValid());
        const auto legacy = decolog::core::cloudsettings::pack(original);
        QCOMPARE(decodeValue(legacy), original);
        QVERIFY(!decodeValue(QVariantMap{{QStringLiteral("__qvariant__"), QStringLiteral("!!!")}}).isValid());
        QVERIFY(!decodeValue(QVariantMap{{QStringLiteral("__qvariant__"), QStringLiteral("AAAA")}}).isValid());
        QVERIFY(!decodeValue(QVariantMap{{QStringLiteral("__qvariant__"), QStringLiteral("AAAA")},
                                         {QStringLiteral("__qvariant_qt6_0__"), QStringLiteral("AAAA")}}).isValid());
        QTemporaryDir dir;
        QScopedPointer<QSettings> settings(fresh(dir, QStringLiteral("malformed.ini")));
        auto json = QJsonDocument::fromJson(exportSettings(*settings)).object();
        json.insert(QStringLiteral("portable"), QJsonObject{{QStringLiteral("ui/theme"), QJsonObject{{QStringLiteral("__qvariant__"), QStringLiteral("!!!")}}}});
        QVariantMap portable; QString error;
        QVERIFY(!readSettings(QJsonDocument(json).toJson(), &portable, &error));
    }
    void transferLargeUnsignedSettingsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> src(fresh(dir,"uint-source.ini")), dst(fresh(dir,"uint-destination.ini"));
        const quint64 maxSigned=static_cast<quint64>(std::numeric_limits<qint64>::max());
        for (const quint64 value : {quint64(0),maxSigned,maxSigned+1,std::numeric_limits<quint64>::max()}) {
            src->setValue("ui/syntheticUnsigned",QVariant::fromValue(value));
            dst->setValue("ui/syntheticUnsigned",quint64(17));
            const auto json=exportSettings(*src);
            QVariantMap portable; QString error;
            QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
            importSettings(*dst,portable);
            QCOMPARE(dst->value("ui/syntheticUnsigned").toULongLong(),value);
            dst->sync(); QCOMPARE(dst->status(),QSettings::NoError);
            QSettings reopened(dir.filePath("uint-destination.ini"),QSettings::IniFormat);
            QCOMPARE(reopened.value("ui/syntheticUnsigned").toULongLong(),value);
        }
    }
    void transferNonFiniteSettingsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> src(fresh(dir,"nonfinite-source.ini")),dst(fresh(dir,"nonfinite-destination.ini"));
        dst->setValue("Map/nightOpacity",0.4);
        for (const double invalid : {std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()}) {
            src->setValue("Map/nightOpacity",invalid);
            const auto json=exportSettings(*src); const auto root=QJsonDocument::fromJson(json).object();
            QCOMPARE(root.value("omittedUnknownCount").toInt(),1);
            QVariantMap portable; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
            QVERIFY(!portable.contains("Map/nightOpacity")); importSettings(*dst,portable);
            QCOMPARE(dst->value("Map/nightOpacity").toDouble(),0.4);
        }
        src->setValue("Map/nightOpacity",0.7);
        QVariantMap portable; QString error; QVERIFY2(readSettings(exportSettings(*src),&portable,&error),qPrintable(error));
        importSettings(*dst,portable); QCOMPARE(dst->value("Map/nightOpacity").toDouble(),0.7);
        const QVariantMap nested{{"value",std::numeric_limits<double>::quiet_NaN()}};
        src->setValue("ui/syntheticLayout",nested);
        auto json=exportSettings(*src); auto root=QJsonDocument::fromJson(json).object();
        QCOMPARE(root.value("omittedUnknownCount").toInt(),1);
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error)); QVERIFY(!portable.contains("ui/syntheticLayout"));
        auto section=root.value("portable").toObject(); section.insert("ui/syntheticLayout",QJsonValue::fromVariant(encodeValue(nested)));
        root.insert("portable",section); QVERIFY(!readSettings(QJsonDocument(root).toJson(),&portable,&error));
        dst->setValue("ui/syntheticLayout",QVariantMap{{"value",0.5}});
        importSettings(*dst,{{"ui/syntheticLayout",encodeValue(nested)}});
        QCOMPARE(dst->value("ui/syntheticLayout").toMap().value("value").toDouble(),0.5);
    }
    void transferIniAndNativeSettingsRoundTripAB()
    {
        using namespace decolog::core::settingstransfer;
#ifndef Q_OS_MACOS
        QSKIP("native plist comparison requires macOS");
#else
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto iniPath=dir.filePath("source.ini"), nativePath=dir.filePath("native.plist"), finalPath=dir.filePath("restored.ini");
        const QStringList macros{QString::fromUtf8("CQ José"),"A,B",QString::fromUtf8("日本語")};
        const QByteArray binary=QByteArray::fromHex("0001027fff80feff");
        const QVariantMap layout{{"bands",QStringList{"20m","40m"}},{"text",QString::fromUtf8("Sicilia è bella")},{"enabled",true}};
        const qint64 largeId=9007199254740993LL;
        { QSettings source(iniPath,QSettings::IniFormat); source.setValue("cw/macros",macros);
          source.setValue("ui/syntheticBytes",binary); source.setValue("ui/syntheticLayout",layout);
          source.setValue("qsl/crxLogId",largeId); source.sync(); QCOMPARE(source.status(),QSettings::NoError); }
        QByteArray first;
        { QSettings source(iniPath,QSettings::IniFormat); first=exportSettings(source); }
        QVariantMap portable; QString error; QVERIFY2(readSettings(first,&portable,&error),qPrintable(error));
        { QSettings native(nativePath,QSettings::NativeFormat); importSettings(native,portable); native.sync(); QCOMPARE(native.status(),QSettings::NoError); }
        QFile nativeFile(nativePath); QVERIFY(nativeFile.open(QIODevice::ReadOnly)); const auto prefix=nativeFile.read(128); nativeFile.close();
        QVERIFY2(prefix.startsWith("bplist") || prefix.contains("<plist") || prefix.startsWith("<?xml"),"Native settings are not a plist fixture");
        QByteArray second;
        { QSettings native(nativePath,QSettings::NativeFormat); native.sync();
          QCOMPARE(native.value("cw/macros").toStringList(),macros); QCOMPARE(native.value("ui/syntheticBytes").toByteArray(),binary);
          QCOMPARE(native.value("ui/syntheticLayout").toMap(),layout); QCOMPARE(native.value("qsl/crxLogId").toLongLong(),largeId);
          second=exportSettings(native); }
        QVERIFY2(readSettings(second,&portable,&error),qPrintable(error));
        { QSettings restored(finalPath,QSettings::IniFormat); importSettings(restored,portable); restored.sync(); QCOMPARE(restored.status(),QSettings::NoError); }
        QSettings restored(finalPath,QSettings::IniFormat); restored.sync();
        QCOMPARE(restored.value("cw/macros").toStringList(),macros); QCOMPARE(restored.value("ui/syntheticBytes").toByteArray(),binary);
        QCOMPARE(restored.value("ui/syntheticLayout").toMap(),layout); QCOMPARE(restored.value("qsl/crxLogId").toLongLong(),largeId);
#endif
    }
    void transferDeviceUrlValueAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto srcPath=dir.filePath("url-source.ini"), dstPath=dir.filePath("url-destination.ini");
        const QUrl sourceUrl(QStringLiteral("file:///C:/Users/Operator/My%20Audio/Caf%C3%A9"));
        const QUrl localUrl(QStringLiteral("file:///home/operator/local-audio"));
        { QSettings src(srcPath,QSettings::IniFormat); src.setValue("contestWindow/audioFolder",sourceUrl); src.sync(); QVERIFY(src.status()==QSettings::NoError); }
        { QSettings dst(dstPath,QSettings::IniFormat); dst.setValue("contestWindow/audioFolder",localUrl); dst.sync(); QVERIFY(dst.status()==QSettings::NoError); }
        QSettings src(srcPath,QSettings::IniFormat); const auto json=exportSettings(src);
        QVariantMap portable,device; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        QVERIFY(!portable.contains("contestWindow/audioFolder")); QVERIFY(device.contains("contestWindow/audioFolder"));
        { QSettings dst(dstPath,QSettings::IniFormat); importSettings(dst,portable); importDeviceSettings(dst,device,false); dst.sync(); }
        { QSettings dst(dstPath,QSettings::IniFormat); QCOMPARE(dst.value("contestWindow/audioFolder").toUrl(),localUrl);
          importDeviceSettings(dst,device,true); dst.sync(); QVERIFY(dst.status()==QSettings::NoError); }
        QSettings restored(dstPath,QSettings::IniFormat); restored.sync();
        QCOMPARE(restored.value("contestWindow/audioFolder").toUrl(),sourceUrl);
    }

    void transferRadioProfilesAreSeparateAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("rig-source.ini")));
        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("rig-target.ini")));
        source->setValue(QStringLiteral("rig/profiles"), QByteArray(R"([{"id":"radio-a","name":"Kenwood","serialPort":"COM3","password":"secret-test"}])"));
        source->setValue(QStringLiteral("rig/activeProfile"), QStringLiteral("radio-a"));
        source->setValue(QStringLiteral("net/id"), QStringLiteral("source-id"));
        source->setValue(QStringLiteral("qsl/auto/hrdlog"), true);
        source->setValue(QStringLiteral("rotor/enabled"), true);
        source->setValue(QStringLiteral("logs/defaultPath"), QStringLiteral("foreign-log"));
        target->setValue(QStringLiteral("rig/activeProfile"), QStringLiteral("target-radio"));
        const auto json = exportSettings(*source);
        QVariantMap portable, device; QString error;
        QVERIFY(readSettings(json, &portable, &error));
        QVERIFY(readDeviceSettings(json, &device, &error));
        QVERIFY(!portable.contains(QStringLiteral("rig/profiles")));
        QVERIFY(device.contains(QStringLiteral("rig/profiles")));
        QVERIFY(!device.contains(QStringLiteral("net/id")));
        const auto profiles = decodeValue(device.value(QStringLiteral("rig/profiles"))).toByteArray();
        QVERIFY(profiles.contains("COM3"));
        QVERIFY(!profiles.contains("secret-test"));
        importSettings(*target, portable);
        QCOMPARE(target->value(QStringLiteral("rig/activeProfile")).toString(), QStringLiteral("target-radio"));
        QCOMPARE(importDeviceSettings(*target, device, false), 0);
        QCOMPARE(target->value(QStringLiteral("rig/activeProfile")).toString(), QStringLiteral("target-radio"));
        target->setValue(QStringLiteral("rig/enabled"), true);
        target->setValue(QStringLiteral("qsl/auto/hrdlog"), true);
        target->setValue(QStringLiteral("rotor/enabled"), true);
        target->setValue(QStringLiteral("logs/defaultPath"), QStringLiteral("local-log"));
        QVERIFY(importDeviceSettings(*target, device, true) >= 2);
        QCOMPARE(target->value(QStringLiteral("rig/activeProfile")).toString(), QStringLiteral("radio-a"));
        QVERIFY(!target->value(QStringLiteral("rig/enabled")).toBool());
        QVERIFY(!target->value(QStringLiteral("qsl/auto/hrdlog")).toBool());
        QVERIFY(!target->value(QStringLiteral("rotor/enabled")).toBool());
        QCOMPARE(target->value(QStringLiteral("logs/defaultPath")).toString(), QStringLiteral("local-log"));
        QVERIFY(!target->value(QStringLiteral("rig/profiles")).toByteArray().contains("secret-test"));
        QVERIFY(!target->contains(QStringLiteral("net/id")));
    }
    void transferRadioProfileRejectsNestedSecretsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"radio-a","name":"Home","host":"127.0.0.1","port":4532}])"));
        src->setValue("rig/host","127.0.0.1");
        auto json=exportSettings(*src); QVariantMap device; QString error;
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        importDeviceSettings(*dst,device,true); QCOMPARE(dst->value("rig/host").toString(),QString("127.0.0.1"));
        const auto initial=dst->value("rig/profiles").toByteArray(); QVERIFY(initial.contains("radio-a"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"radio-a","name":{"password":"synthetic-secret"}}])"));
        src->setValue("rig/host","user:synthetic-secret@example.invalid");
        json=exportSettings(*src); QVERIFY(!json.contains("synthetic-secret"));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        QVERIFY(!device.contains("rig/profiles")); QVERIFY(!device.contains("rig/host"));
        importDeviceSettings(*dst,device,true); QCOMPARE(dst->value("rig/profiles").toByteArray(),initial);
        QCOMPARE(dst->value("rig/host").toString(),QString("127.0.0.1"));
        auto root=QJsonDocument::fromJson(json).object(); auto forged=root.value("device").toObject();
        forged.insert("rig/profiles",QJsonValue::fromVariant(encodeValue(QByteArray(R"([{"id":"radio-a","name":{"password":"synthetic-secret"}}])"))));
        root.insert("device",forged); QVERIFY(!readDeviceSettings(QJsonDocument(root).toJson(),&device,&error));
        forged.remove("rig/profiles"); forged.insert("rig/host","user:synthetic-secret@example.invalid");
        root.insert("device",forged); QVERIFY(!readDeviceSettings(QJsonDocument(root).toJson(),&device,&error));
    }
    void transferRadioProfileFieldInventoryAB()
    {
        using namespace decolog::core::settingstransfer;
        QFile source(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src/app/RigController.cpp"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.indexOf(QStringLiteral("QVariantMap RigController::captureRadioProfile() const"));
        const auto end=text.indexOf(QStringLiteral("void RigController::writeLegacyRadioSettings() const"),begin);
        QVERIFY(begin>=0 && end>begin);
        const QRegularExpression field(QStringLiteral("\\{QStringLiteral\\(\"([^\"]+)\"\\),"));
        auto matches=field.globalMatch(text.mid(begin,end-begin)); QSet<QString> fields;
        while (matches.hasNext()) fields.insert(matches.next().captured(1));
        QVERIFY(fields.size()>=24);
        QJsonObject profile{{"id","radio-inventory"}};
        const QSet<QString> numeric{"port","tciTrx","omniRigNumber","rigModel","baud"};
        for (const auto& name : fields) {
            if (numeric.contains(name)) profile.insert(name,1);
            else if (name==QLatin1String("leaveDecodiumPort")) profile.insert(name,false);
            else profile.insert(name,QStringLiteral("fixture"));
        }
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"inventory-source.ini"));
        QScopedPointer<QSettings> dst(fresh(dir,"inventory-target.ini"));
        src->setValue("rig/profiles",QJsonDocument(QJsonArray{profile}).toJson(QJsonDocument::Compact));
        const auto data=exportSettings(*src); const auto root=QJsonDocument::fromJson(data).object();
        QCOMPARE(root.value("omittedUnknownCount").toInt(),0);
        QVariantMap device; QString error; QVERIFY2(readDeviceSettings(data,&device,&error),qPrintable(error));
        importDeviceSettings(*dst,device,true);
        const auto actual=QJsonDocument::fromJson(dst->value("rig/profiles").toByteArray()).array().first().toObject();
        QCOMPARE(actual,profile);
    }

    void transferRadioProfileReportsOmittedFieldsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"omissions.ini"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"radio","name":"Local","port":4532}])"));
        auto document=QJsonDocument::fromJson(exportSettings(*src)).object();
        QCOMPARE(document.value("omittedUnknownCount").toInt(),0);
        QCOMPARE(document.value("omittedSensitiveCount").toInt(),0);
        src->setValue("rig/profiles",QByteArray(R"([{"id":"radio","name":"Local","port":4532,"futureField":"future","apiKey":"synthetic-secret"}])"));
        const auto data=exportSettings(*src); document=QJsonDocument::fromJson(data).object();
        QCOMPARE(document.value("omittedUnknownCount").toInt(),1);
        QCOMPARE(document.value("omittedSensitiveCount").toInt(),1);
        QVERIFY(!data.contains("synthetic-secret")); QVERIFY(!data.contains("futureField"));
        QVariantMap device; QString error; QVERIFY2(readDeviceSettings(data,&device,&error),qPrintable(error));
        const auto profile=QJsonDocument::fromJson(decodeValue(device.value("rig/profiles")).toByteArray()).array().first().toObject();
        QCOMPARE(profile.value("port").toInt(),4532); QCOMPARE(profile.value("name").toString(),QString("Local"));
        // A file that already contains an unrecognized profile field must not
        // silently lose it when imported by an older version.
        for (const auto& field : {QStringLiteral("futureField"),QStringLiteral("apiKey")}) {
            auto forged=document; auto radio=profile; radio.insert(field,QStringLiteral("synthetic"));
            auto deviceObject=forged.value("device").toObject();
            deviceObject.insert("rig/profiles",QJsonValue::fromVariant(encodeValue(QJsonDocument(QJsonArray{radio}).toJson(QJsonDocument::Compact))));
            forged.insert("device",deviceObject);
            QVERIFY(!readDeviceSettings(QJsonDocument(forged).toJson(),&device,&error));
            QVERIFY(error.contains("radio profile"));
        }
        QVERIFY2(readDeviceSettings(data,&device,&error),qPrintable(error));
    }
    void transferSensitiveLocalRadioRecoveryAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"local","name":"Incoming"}])"));
        const QByteArray sensitive=R"([{"id":"local","name":"Local","password":"synthetic-only"}])";
        dst->setValue("rig/profiles",sensitive); dst->setValue("rig/activeProfile","local");
        StationProfile station; station.uuid="recovery-station"; station.name="Station"; station.stationCallsign="K1AAA";
        QString error; const auto json=exportSettings(*src,{station},station.uuid);
        QVERIFY2(stageImport(*dst,json,path,true,&error),qPrintable(error));
        QSqlQuery query(db.connection()); QVERIFY(query.exec("PRAGMA foreign_keys=ON"));
        QVERIFY(query.exec("CREATE TABLE transfer_secret_parent(id INTEGER PRIMARY KEY)"));
        QVERIFY(query.exec("CREATE TABLE transfer_secret_child(parent INTEGER REFERENCES transfer_secret_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
        QVERIFY(query.exec("CREATE TRIGGER transfer_secret_fail AFTER INSERT ON station_profile BEGIN INSERT INTO transfer_secret_child VALUES(1); END"));
        QStringList kept;
        QVERIFY(!applyStagedImport(*dst,db,path,&error,{},&kept));
        const auto recovery=dst->value("settingsTransfer/selectionRecovery").toMap();
        QVERIFY(!recovery.value("settingsSnapshot").toMap().contains("rig/profiles"));
        const auto addedIds=recovery.value("radioAddedIds").toStringList(); QCOMPARE(addedIds.size(),1);
        QVERIFY(addedIds.first()!=QLatin1String("local"));
        QCOMPARE(dst->value("rig/profiles").toByteArray(),sensitive);
        QVERIFY(query.exec("DROP TRIGGER transfer_secret_fail"));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        QVERIFY(!kept.contains("rig/profiles")); QVERIFY(!dst->contains("settingsTransfer/pending"));
        QVERIFY(!dst->contains("settingsTransfer/selectionRecovery"));
        const auto profiles=QJsonDocument::fromJson(dst->value("rig/profiles").toByteArray()).array();
        QCOMPARE(profiles.size(),2); QCOMPARE(profiles.first().toObject().value("password").toString(),QString("synthetic-only"));
        QCOMPARE(profiles.last().toObject().value("id").toString(),addedIds.first());
        QCOMPARE(db.stationProfiles(false).size(),1); QVERIFY(!dst->contains("settingsTransfer/pending"));
    }
    void transferUnreadableLocalRadioRecoveryAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"incoming","name":"Incoming"}])"));
        const QByteArray unreadable=R"({"password":"synthetic")";
        dst->setValue("rig/profiles",unreadable); dst->setValue("rig/activeProfile","local");
        StationProfile station; station.uuid="unreadable-recovery"; station.name="Station"; station.stationCallsign="K1AAA";
        QString error; const auto json=exportSettings(*src,{station},station.uuid);
        QVERIFY2(stageImport(*dst,json,path,true,&error),qPrintable(error));
        QSqlQuery query(db.connection()); QVERIFY(query.exec("PRAGMA foreign_keys=ON"));
        QVERIFY(query.exec("CREATE TABLE unreadable_parent(id INTEGER PRIMARY KEY)"));
        QVERIFY(query.exec("CREATE TABLE unreadable_child(parent INTEGER REFERENCES unreadable_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
        QVERIFY(query.exec("CREATE TRIGGER unreadable_fail AFTER INSERT ON station_profile BEGIN INSERT INTO unreadable_child VALUES(1); END"));
        QStringList kept; QVERIFY(!applyStagedImport(*dst,db,path,&error,{},&kept));
        QVERIFY(!dst->value("settingsTransfer/selectionRecovery").toMap().value("settingsSnapshot").toMap().contains("rig/profiles"));
        QCOMPARE(dst->value("rig/profiles").toByteArray(),unreadable);
        QVERIFY(query.exec("DROP TRIGGER unreadable_fail"));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        QVERIFY(kept.contains("rig/profiles")); QCOMPARE(dst->value("rig/profiles").toByteArray(),unreadable);
        QCOMPARE(QJsonDocument::fromJson(dst->value("rig/importedProfilesPending").toByteArray()).array().size(),1);
        QCOMPARE(classify(QStringLiteral("rig/importedProfilesPending")),Classification::Unknown);
        QCOMPARE(classify(QStringLiteral("rig/profilesRecovery")),Classification::Sensitive);
        QVERIFY(!exportSettings(*dst).contains("synthetic"));
        QCOMPARE(db.stationProfiles(false).size(),1); QVERIFY(!dst->contains("settingsTransfer/pending"));
    }
    void transferPendingRadioCandidatePreservedAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        const QByteArray original=R"({"password":"synthetic")";
        dst->setValue("rig/profiles",original); dst->setValue("rig/activeProfile","local");
        dst->setValue("rig/profilesRecovery",QByteArray("synthetic-backup"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"first","name":"First"}])"));
        QString error; QStringList kept;
        QVERIFY2(stageImport(*dst,exportSettings(*src),path,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        const auto first=dst->value("rig/importedProfilesPending").toByteArray(); QVERIFY(!first.isEmpty());
        src->setValue("rig/profiles",QByteArray(R"([{"id":"first","name":"Changed"},{"id":"second","name":"Second"}])"));
        QVERIFY2(stageImport(*dst,exportSettings(*src),path,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        const auto merged=dst->value("rig/importedProfilesPending").toByteArray();
        const auto rows=QJsonDocument::fromJson(merged).array(); QCOMPARE(rows.size(),3);
        QCOMPARE(rows.first().toObject().value("name").toString(),QString("First"));
        QCOMPARE(rows.at(1).toObject().value("name").toString(),QString("Changed [alternative]"));
        QVERIFY(rows.at(1).toObject().value("id").toString()!=QLatin1String("first"));
        QCOMPARE(rows.last().toObject().value("name").toString(),QString("Second"));
        QVERIFY(!kept.contains("rig/importedProfilesPending/first")); QCOMPARE(dst->value("rig/profiles").toByteArray(),original);
        QVERIFY2(stageImport(*dst,exportSettings(*src),path,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        QCOMPARE(dst->value("rig/importedProfilesPending").toByteArray(),merged);
        const auto cloud=decolog::core::cloudsettings::collect(*dst);
        QVERIFY(!cloud.contains("rig/profilesRecovery")); QVERIFY(!cloud.contains("rig/importedProfilesPending"));
        const auto exported=exportSettings(*dst); QVERIFY(!exported.contains("synthetic-backup"));
        QVERIFY(!exported.contains("synthetic\"")); QVERIFY(!exported.contains("rig/importedProfilesPending"));
        const QByteArray invalid("invalid-local-candidate"); dst->setValue("rig/importedProfilesPending",invalid);
        QVERIFY2(stageImport(*dst,exportSettings(*src),path,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        QCOMPARE(dst->value("rig/importedProfilesPending").toByteArray(),invalid);
        QVERIFY(kept.contains("rig/importedProfilesPending"));
    }
    void transferSensitiveLocalLegacyRadioRecoveryAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("rig/model",2031); src->setValue("rig/serialPort","COM3");
        const QByteArray sensitive=R"([{"id":"local","name":"Local","password":"synthetic-only"}])";
        dst->setValue("rig/profiles",sensitive); dst->setValue("rig/activeProfile","local");
        StationProfile station; station.uuid="legacy-recovery"; station.name="Station"; station.stationCallsign="K1AAA";
        QString error; const auto json=exportSettings(*src,{station},station.uuid);
        QVERIFY2(stageImport(*dst,json,path,true,&error),qPrintable(error));
        QSqlQuery query(db.connection()); QVERIFY(query.exec("PRAGMA foreign_keys=ON"));
        QVERIFY(query.exec("CREATE TABLE legacy_parent(id INTEGER PRIMARY KEY)"));
        QVERIFY(query.exec("CREATE TABLE legacy_child(parent INTEGER REFERENCES legacy_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
        QVERIFY(query.exec("CREATE TRIGGER legacy_fail AFTER INSERT ON station_profile BEGIN INSERT INTO legacy_child VALUES(1); END"));
        QStringList kept; QVERIFY(!applyStagedImport(*dst,db,path,&error,{},&kept));
        const auto recovery=dst->value("settingsTransfer/selectionRecovery").toMap();
        QVERIFY(!recovery.value("settingsSnapshot").toMap().contains("rig/profiles"));
        const auto ids=recovery.value("radioAddedIds").toStringList(); QCOMPARE(ids.size(),1);
        QCOMPARE(dst->value("rig/profiles").toByteArray(),sensitive);
        QVERIFY(query.exec("DROP TRIGGER legacy_fail"));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,{},&kept),qPrintable(error));
        QVERIFY(!kept.contains("rig/profiles"));
        const auto profiles=QJsonDocument::fromJson(dst->value("rig/profiles").toByteArray()).array();
        QCOMPARE(profiles.size(),2); QCOMPARE(profiles.first().toObject().value("password").toString(),QString("synthetic-only"));
        QCOMPARE(profiles.last().toObject().value("id").toString(),ids.first());
        QCOMPARE(profiles.last().toObject().value("serialPort").toString(),QString("COM3"));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
    }
    void transferRadioProfilesPreserveExistingAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase db; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source-radios.ini")),dst(fresh(dir,"destination-radios.ini"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":"shared","name":"Incoming","serialPort":"COM8"},{"id":"new","name":"Imported","serialPort":"COM9"}])"));
        src->setValue("rig/activeProfile","new");
        dst->setValue("rig/profiles",QByteArray(R"([{"id":"shared","name":"Local","serialPort":"/dev/local","extra":"keep"},{"id":"local","name":"Second"}])"));
        dst->setValue("rig/activeProfile","local");
        QString error; QStringList kept;
        const auto json=exportSettings(*src);
        QVERIFY2(stageImport(*dst,json,path,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,dir.filePath("resources"),&kept),qPrintable(error));
        const auto profiles=QJsonDocument::fromJson(dst->value("rig/profiles").toByteArray()).array();
        QCOMPARE(profiles.size(),4); QCOMPARE(profiles.at(0).toObject().value("name").toString(),QString("Local"));
        QCOMPARE(profiles.at(0).toObject().value("extra").toString(),QString("keep"));
        QCOMPARE(profiles.at(1).toObject().value("id").toString(),QString("local"));
        QCOMPARE(profiles.at(2).toObject().value("name").toString(),QString("Incoming [alternative]"));
        QCOMPARE(profiles.at(3).toObject().value("id").toString(),QString("new"));
        QCOMPARE(dst->value("rig/activeProfile").toString(),QString("local"));
        QVERIFY2(stageImport(*dst,json,path,true,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,dir.filePath("resources"),&kept),qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(dst->value("rig/profiles").toByteArray()).array().size(),4);
        QScopedPointer<QSettings> newer(fresh(dir,"newer-local.ini"));
        newer->setValue("rig/profiles",QByteArray(R"([{"id":"shared","name":"Incoming","serialPort":"COM8","futureOption":"keep"}])"));
        QVariantMap sameDevice; QVERIFY2(readDeviceSettings(json,&sameDevice,&error),qPrintable(error));
        importDeviceSettings(*newer,sameDevice,true);
        const auto newerRows=QJsonDocument::fromJson(newer->value("rig/profiles").toByteArray()).array();
        QCOMPARE(newerRows.size(),2); QCOMPARE(newerRows.first().toObject().value("futureOption").toString(),QString("keep"));
        // A malformed local list is preserved instead of silently overwritten.
        dst->setValue("rig/profiles",QByteArray("not-json"));
        QVariantMap device; QVERIFY(readDeviceSettings(json,&device,&error)); kept.clear();
        importDeviceSettings(*dst,device,true,&kept);
        QCOMPARE(dst->value("rig/profiles").toByteArray(),QByteArray("not-json"));
        QVERIFY(kept.contains("rig/profiles"));
    }
    void transferRadioProfileIdsMatchModelNormalizationAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"normalized-source.ini")),dst(fresh(dir,"normalized-target.ini"));
        src->setValue("rig/profiles",QByteArray(R"([{"id":" shared ","name":"Incoming"},{"id":" new ","name":"New"}])"));
        dst->setValue("rig/profiles",QByteArray(R"([{"id":"shared ","name":"Local"}])"));
        dst->setValue("rig/activeProfile"," shared "); dst->setValue("rig/host","local.example");
        src->setValue("rig/activeProfile"," new "); src->setValue("rig/host","foreign.example");
        const auto json=exportSettings(*src); QVariantMap device; QString error;
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error)); QStringList kept;
        importDeviceSettings(*dst,device,true,&kept);
        const auto profiles=QJsonDocument::fromJson(dst->value("rig/profiles").toByteArray()).array();
        QCOMPARE(profiles.size(),3); QCOMPARE(profiles.at(0).toObject().value("name").toString(),QString("Local"));
        QCOMPARE(profiles.at(1).toObject().value("name").toString(),QString("Incoming [alternative]"));
        QCOMPARE(profiles.at(2).toObject().value("id").toString(),QString("new"));
        QCOMPARE(dst->value("rig/activeProfile").toString().trimmed(),QString("shared"));
        QCOMPARE(dst->value("rig/host").toString(),QString("local.example"));
        auto root=QJsonDocument::fromJson(json).object(); auto values=root.value("device").toObject();
        const QByteArray duplicate=R"([{"id":"shared","name":"A"},{"id":" shared ","name":"B"}])";
        values.insert("rig/profiles",QJsonValue::fromVariant(encodeValue(duplicate))); root.insert("device",values);
        QVERIFY(!readDeviceSettings(QJsonDocument(root).toJson(),&device,&error));
    }
    void transferRoutingAndSharedCatStaySafeAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("cluster/bandRadioRoutes",QByteArray("{\"2m\":2}"));
        src->setValue("cluster/bandRotorRoutes",QByteArray("{\"2m\":2}"));
        for (const auto* key:{"cluster/autoPointRotor","cluster/routeBandChanges","rotor/followDx",
                              "rig/share/enabled","rig/share/lan"}) src->setValue(key,true);
        src->setValue("rig/keyerAutoOpen",true);
        src->setValue("cw/neuralModel","C:/synthetic/model.onnx"); src->setValue("cw/neuralModelAutoLoad",true);
        dst->setValue("rig/share/enabled",true); dst->setValue("cluster/autoPointRotor",true);
        const auto json=exportSettings(*src); QVariantMap portable,device; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        for (const auto* key:{"cluster/bandRadioRoutes","cluster/bandRotorRoutes","cluster/autoPointRotor",
                              "cluster/routeBandChanges","rotor/followDx","rig/share/enabled","rig/share/lan"}) {
            QVERIFY2(!portable.contains(key),key); QVERIFY2(device.contains(key),key);
        }
        importSettings(*dst,portable); QCOMPARE(importDeviceSettings(*dst,device,false),0);
        QVERIFY(dst->value("rig/share/enabled").toBool()); QVERIFY(dst->value("cluster/autoPointRotor").toBool());
        importDeviceSettings(*dst,device,true);
        QVERIFY(!dst->value("rig/keyerAutoOpen",true).toBool());
        QVERIFY(!dst->value("cw/neuralModelAutoLoad",true).toBool());
        QCOMPARE(dst->value("cw/neuralModel").toString(),QString("C:/synthetic/model.onnx"));
        QCOMPARE(dst->value("cluster/bandRadioRoutes").toByteArray(),QByteArray("{\"2m\":2}"));
        QCOMPARE(dst->value("cluster/bandRotorRoutes").toByteArray(),QByteArray("{\"2m\":2}"));
        for (const auto* key:{"cluster/autoPointRotor","cluster/routeBandChanges","rotor/followDx",
                              "rig/share/enabled","rig/share/lan"}) QVERIFY2(!dst->value(key).toBool(),key);
        // The same names placed in an older portable section cannot bypass classification.
        auto legacy=QJsonDocument::fromJson(json).object(); auto values=legacy.value("portable").toObject();
        values.insert("cluster/autoPointRotor",true); values.insert("cluster/bandRotorRoutes","{}");
        legacy.insert("portable",values); QVERIFY(readSettings(QJsonDocument(legacy).toJson(),&portable,&error));
        QVERIFY(!portable.contains("cluster/autoPointRotor")); QVERIFY(!portable.contains("cluster/bandRotorRoutes"));
    }
    void transferWatchedFilesWithoutCursorsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("watch/files",QVariantList{
            QVariantMap{{"path","/tmp/source.adi"},{"label","Remote"},{"enabled",true},{"secret","synthetic-secret"},{"futureFlag",true}},
            QVariantMap{{"path","/tmp/shared.adi"},{"label","Source copy"},{"enabled",true}}});
        src->setValue("watch/until/source-hash","2026-12-20T12:00:00Z");
        src->setValue("decodium/recoveredUntil","2026-12-20T12:00:00Z");
        src->setValue("decodium/recoverFromLog",true);
        dst->setValue("watch/files",QVariantList{QVariantMap{{"path","/tmp/shared.adi"},{"label","Local"},{"enabled",true}}});
        const auto json=exportSettings(*src); QVERIFY(!json.contains("synthetic-secret"));
        const auto report=QJsonDocument::fromJson(json).object();
        QCOMPARE(report.value("omittedSensitiveCount").toInt(),1); QCOMPARE(report.value("omittedUnknownCount").toInt(),3);
        QVariantMap device; QString error; QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        QVERIFY(!device.contains("watch/until/source-hash")); QVERIFY(!device.contains("decodium/recoveredUntil"));
        QCOMPARE(importDeviceSettings(*dst,device,false),0);
        QCOMPARE(dst->value("watch/files").toList().size(),1);
        importDeviceSettings(*dst,device,true);
        const auto rows=dst->value("watch/files").toList(); QCOMPARE(rows.size(),2);
        QCOMPARE(rows.at(0).toMap().value("label").toString(),QString("Local"));
        QVERIFY(rows.at(0).toMap().value("enabled").toBool());
        QCOMPARE(rows.at(1).toMap().value("path").toString(),QString("/tmp/source.adi"));
        QVERIFY(!rows.at(1).toMap().value("enabled").toBool());
        QVERIFY(!dst->value("decodium/recoverFromLog",true).toBool());
        QVERIFY(!dst->contains("watch/until/source-hash"));
        auto legacy=QJsonDocument::fromJson(json).object(); auto values=legacy.value("device").toObject();
        auto modifiedWatch=QVariantMap{{"path","/tmp/source.adi"},{"label","Remote"},{"enabled",false},{"futureFlag",true}};
        auto badWatch=values; badWatch.insert("watch/files",QJsonValue::fromVariant(encodeValue(QVariantList{modifiedWatch})));
        auto invalid=legacy; invalid.insert("device",badWatch);
        QVERIFY(!readDeviceSettings(QJsonDocument(invalid).toJson(),&device,&error));
        QVERIFY(error.contains("watched files"));
        modifiedWatch.remove("futureFlag"); modifiedWatch.insert("enabled",QVariantMap{{"secret","synthetic-private"}});
        badWatch.insert("watch/files",QJsonValue::fromVariant(encodeValue(QVariantList{modifiedWatch})));
        invalid.insert("device",badWatch);
        QVERIFY(!readDeviceSettings(QJsonDocument(invalid).toJson(),&device,&error));
        src->setValue("watch/files",QVariantList{modifiedWatch});
        const auto invalidExport=exportSettings(*src);
        QVERIFY(!invalidExport.contains("synthetic-private"));
        QCOMPARE(QJsonDocument::fromJson(invalidExport).object().value("omittedUnknownCount").toInt(),3);
        modifiedWatch.insert("enabled",QStringLiteral("true"));
        badWatch.insert("watch/files",QJsonValue::fromVariant(encodeValue(QVariantList{modifiedWatch})));
        invalid.insert("device",badWatch);
        QVERIFY2(readDeviceSettings(QJsonDocument(invalid).toJson(),&device,&error),qPrintable(error));
        values.insert("watch/until/source-hash","2026-12-20T12:00:00Z");
        values.insert("decodium/recoveredUntil","2026-12-20T12:00:00Z"); legacy.insert("device",values);
        QVERIFY(readDeviceSettings(QJsonDocument(legacy).toJson(),&device,&error));
        QVERIFY(!device.contains("watch/until/source-hash")); QVERIFY(!device.contains("decodium/recoveredUntil"));
    }
    void transferForeignDevicePathsRequireSelectionAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QScopedPointer<QSettings> src(fresh(dir,"foreign-source.ini")),dst(fresh(dir,"foreign-target.ini"));
        const QString windowsPath=QStringLiteral("C:\\Users\\Operator\\logs\\incoming.adi");
        const QString linuxPath=QStringLiteral("/home/operator/logs/incoming.adi");
        src->setValue("watch/files",QVariantList{QVariantMap{{"path",windowsPath},{"label","Windows"},{"enabled",true}},
                                                QVariantMap{{"path",linuxPath},{"label","Linux"},{"enabled",true}}});
        src->setValue("decodium/logPath",windowsPath); src->setValue("decodium/recoverFromLog",true);
        dst->setValue("watch/files",QVariantList{QVariantMap{{"path","/local/live.adi"},{"label","Local"},{"enabled",true}}});
        dst->setValue("decodium/logPath",QStringLiteral("/local/decodium.log")); dst->setValue("decodium/recoverFromLog",true);
        QVariantMap device; QString error;
        QVERIFY2(readDeviceSettings(exportSettings(*src),&device,&error),qPrintable(error));
        QCOMPARE(importDeviceSettings(*dst,device,false),0);
        QCOMPARE(dst->value("decodium/logPath").toString(),QStringLiteral("/local/decodium.log"));
        QCOMPARE(dst->value("watch/files").toList().size(),1);
        importDeviceSettings(*dst,device,true);
        const auto files=dst->value("watch/files").toList(); QCOMPARE(files.size(),3);
        QVERIFY(files.at(0).toMap().value("enabled").toBool());
        QCOMPARE(files.at(1).toMap().value("path").toString(),windowsPath);
        QCOMPARE(files.at(2).toMap().value("path").toString(),linuxPath);
        QVERIFY(!files.at(1).toMap().value("enabled").toBool()); QVERIFY(!files.at(2).toMap().value("enabled").toBool());
        QCOMPARE(dst->value("decodium/logPath").toString(),windowsPath);
        QVERIFY(!dst->value("decodium/recoverFromLog").toBool());
    }
    void transferWindowMirrorsRequireInputReviewAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"mirror-source.ini")),dst(fresh(dir,"mirror-target.ini"));
        src->setValue("mirror/existing/target","source-window"); src->setValue("mirror/existing/forward",true);
        src->setValue("mirror/existing/x",0.2); src->setValue("mirror/new/target","new-window");
        src->setValue("mirror/new/forward",true); src->setValue("mirror/new/x",0.3);
        dst->setValue("mirror/existing/target","local-window"); dst->setValue("mirror/existing/forward",true);
        dst->setValue("mirror/existing/x",0.8);
        const auto json=exportSettings(*src); QVariantMap device; QString error;
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        QCOMPARE(importDeviceSettings(*dst,device,false),0); QVERIFY(!dst->contains("mirror/new/target"));
        QStringList kept; importDeviceSettings(*dst,device,true,&kept);
        QCOMPARE(dst->value("mirror/existing/target").toString(),QString("local-window"));
        QVERIFY(dst->value("mirror/existing/forward").toBool()); QCOMPARE(dst->value("mirror/existing/x").toDouble(),0.8);
        QCOMPARE(dst->value("mirror/new/target").toString(),QString("new-window"));
        QVERIFY(!dst->value("mirror/new/forward").toBool()); QCOMPARE(dst->value("mirror/new/x").toDouble(),0.3);
        QVERIFY(kept.contains("mirror/existing/target"));
        // A later import cannot redirect a previously configured local mirror.
        dst->setValue("mirror/new/forward",true); importDeviceSettings(*dst,device,true);
        QVERIFY(dst->value("mirror/new/forward").toBool());
        QCOMPARE(dst->value("mirror/new/target").toString(),QString("new-window"));
    }
    void transferClusterSourcesExcludesScriptsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase db; const QString path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        const auto make=[](const QString& id,const QString& commands) {
            return QJsonObject{{"id",id},{"name",id},{"type","cluster"},{"host","example.test"},
                               {"port",7300},{"login","K1AAA"},{"enabled",true},{"commands",commands}};
        };
        auto sourceRow=make("source", "PASSWORD synthetic-secret"); sourceRow.insert("password","hidden-secret"); sourceRow.insert("futureOption","unused-value");
        const auto source=QJsonDocument(QJsonArray{make("shared","SET/DX"),sourceRow}).toJson(QJsonDocument::Compact);
        src->setValue("cluster/sources",QString::fromUtf8(source));
        dst->setValue("cluster/sources",QString::fromUtf8(QJsonDocument(QJsonArray{make("shared","LOCAL COMMAND"),make("local","")}).toJson(QJsonDocument::Compact)));
        const auto json=exportSettings(*src); QVERIFY(!json.contains("synthetic-secret")); QVERIFY(!json.contains("hidden-secret"));
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedSensitiveCount").toInt(),3);
        QCOMPARE(QJsonDocument::fromJson(json).object().value("omittedUnknownCount").toInt(),1);
        QVERIFY(!json.contains("unused-value"));
        QString error; QVariantMap portable; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        const auto cleaned=QJsonDocument::fromJson(portable.value("cluster/sources").toString().toUtf8()).array();
        QCOMPARE(cleaned.size(),2); QVERIFY(cleaned.at(1).toObject().value("commands").toString().isEmpty());
        QVERIFY2(stageImport(*dst,json,path,false,&error),qPrintable(error)); QStringList kept;
        QVERIFY2(applyStagedImport(*dst,db,path,&error,dir.filePath("resources"),&kept),qPrintable(error));
        auto restored=QJsonDocument::fromJson(dst->value("cluster/sources").toByteArray()).array();
        QCOMPARE(restored.size(),3); QCOMPARE(restored.at(0).toObject().value("commands").toString(),QString("LOCAL COMMAND"));
        QVERIFY(restored.at(0).toObject().value("enabled").toBool());
        QVERIFY(restored.at(1).toObject().value("enabled").toBool());
        QCOMPARE(restored.at(2).toObject().value("id").toString(),QString("source"));
        QVERIFY(!restored.at(2).toObject().value("enabled").toBool());
        QVERIFY(restored.at(2).toObject().value("commands").toString().isEmpty()); QVERIFY(kept.contains("cluster/sources/shared"));
        // A legacy or edited JSON file cannot smuggle command text into the pending settings.
        auto legacy=QJsonDocument::fromJson(json).object(); auto values=legacy.value("portable").toObject();
        values.insert("cluster/sources",QString::fromUtf8(source)); legacy.insert("portable",values);
        QVERIFY(!stageImport(*dst,QJsonDocument(legacy).toJson(),path,false,&error));
        QVERIFY(error.contains("cluster sources")); QVERIFY(!dst->contains("settingsTransfer/pending"));
        sourceRow.remove("futureOption");
        const auto legacySources=QJsonDocument(QJsonArray{make("shared","SET/DX"),sourceRow}).toJson(QJsonDocument::Compact);
        values.insert("cluster/sources",QString::fromUtf8(legacySources)); legacy.insert("portable",values);
        QVERIFY2(stageImport(*dst,QJsonDocument(legacy).toJson(),path,false,&error),qPrintable(error));
        QVERIFY(!dst->value("settingsTransfer/pending").toByteArray().contains("synthetic-secret"));
        QVERIFY(cancelStagedImport(*dst,&error));
    }
    void transferRotorGatewayConfigurationAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        const QByteArray live=R"({"my_locator":"JM75","park_az":180,"stop_on_client_loss":true,"limits":{"az_min":0,"az_max":360,"token":"limits-secret"},"presets":[{"name":"East","az":90,"el":null,"password":"preset-secret"}],"token":"gateway-secret","futureOption":true})";
        src->setValue("rotorGateway/live",live); src->setValue("rotor/enabled",true);
        auto json=exportSettings(*src);
        const auto report=QJsonDocument::fromJson(json).object();
        QCOMPARE(report.value("omittedSensitiveCount").toInt(),3); QCOMPARE(report.value("omittedUnknownCount").toInt(),1);
        QVariantMap portable,device; QString error;
        QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
        const auto clean=decodeValue(device.value("rotorGateway/live")).toByteArray();
        QVERIFY(!clean.contains("gateway-secret")); QVERIFY(!clean.contains("limits-secret")); QVERIFY(!clean.contains("preset-secret"));
        dst->setValue("rotorGateway/live",QByteArray("{\"park_az\":10}"));
        importDeviceSettings(*dst,device,false);
        QCOMPARE(QJsonDocument::fromJson(dst->value("rotorGateway/live").toByteArray()).object().value("park_az").toInt(),10);
        importDeviceSettings(*dst,device,true);
        const auto restored=QJsonDocument::fromJson(dst->value("rotorGateway/live").toByteArray()).object();
        QCOMPARE(restored.value("park_az").toInt(),180);
        QCOMPARE(restored.value("presets").toArray().first().toObject().value("name").toString(),QString("East"));
        QVERIFY(!dst->value("rotor/enabled").toBool());
        QVERIFY(!dst->value("rotorGateway/live").toByteArray().contains("secret"));
        auto invalid=QJsonDocument::fromJson(json).object(); auto values=invalid.value("device").toObject();
        values.insert("rotorGateway/live",QJsonValue::fromVariant(encodeValue(QByteArray(R"({"limits":{"az_min":0,"futureLimit":5}})"))));
        invalid.insert("device",values);
        QVERIFY(!readDeviceSettings(QJsonDocument(invalid).toJson(),&device,&error));
        QVERIFY(error.contains("rotor gateway"));
        QVERIFY2(readDeviceSettings(json,&device,&error),qPrintable(error));
    }
    void transferRejectsInvalidRotorGatewayBeforeStagingAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase db; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"rotor-source.ini")),dst(fresh(dir,"rotor-target.ini"));
        src->setValue("rotorGateway/live",QByteArray(R"({"park_az":180,"limits":{"az_min":0,"az_max":360}})"));
        const auto good=exportSettings(*src); QString error; QVariantMap device;
        QVERIFY2(readDeviceSettings(good,&device,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,good,path,true,&error),qPrintable(error));
        QVERIFY(cancelStagedImport(*dst,&error));
        auto root=QJsonDocument::fromJson(good).object(); auto values=root.value("device").toObject();
        values.insert("rotorGateway/live",QJsonValue::fromVariant(encodeValue(QByteArray(R"({"park_az":{"nested":"invalid"}})"))));
        root.insert("device",values); const auto bad=QJsonDocument(root).toJson();
        dst->setValue("rotorGateway/live",QByteArray(R"({"park_az":90})"));
        QVERIFY(!readDeviceSettings(bad,&device,&error)); QVERIFY(error.contains("rotor gateway"));
        QVERIFY(!stageImport(*dst,bad,path,true,&error));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
        QCOMPARE(dst->value("rotorGateway/live").toByteArray(),QByteArray(R"({"park_az":90})"));
    }
    void transferFileValidationAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("file-source.ini")));
        const QString path = dir.filePath(QStringLiteral("transfer.json"));
        const QByteArray original = exportSettings(*source);
        QString error; QByteArray loaded;
        QVERIFY2(writeSettingsFile(path, original, &error), qPrintable(error));
        QVERIFY2(readSettingsFile(path, &loaded, &error), qPrintable(error));
        QCOMPARE(loaded, original);
        QVERIFY(!writeSettingsFile(path, QByteArray("{invalid"), &error));
        auto broken=QJsonDocument::fromJson(original).object();
        broken.insert("resources",QJsonObject{{"MASTER.SCP","not-base64!"}});
        QVERIFY(!writeSettingsFile(path,QJsonDocument(broken).toJson(),&error));
        broken=QJsonDocument::fromJson(original).object();
        auto device=broken.value("device").toObject();
        device.insert("rotorGateway/live",QJsonValue::fromVariant(encodeValue(QByteArray(R"({"park_az":{}})"))));
        broken.insert("device",device); QVERIFY(!writeSettingsFile(path,QJsonDocument(broken).toJson(),&error));
        broken=QJsonDocument::fromJson(original).object(); auto values=broken.value("portable").toObject();
        const auto card=QJsonDocument(QJsonObject{{"template","@resource:cards/template-"+QString(64,'a')}}).toJson(QJsonDocument::Compact);
        values.insert("cards/card",QString::fromUtf8(card)); broken.insert("portable",values);
        QVariantMap resources; QVERIFY(!readResources(QJsonDocument(broken).toJson(),&resources,&error));
        QVERIFY(!writeSettingsFile(path,QJsonDocument(broken).toJson(),&error));
        values.insert("cards/card",QString::fromUtf8(QJsonDocument(QJsonObject{{"template",QJsonObject{}}}).toJson(QJsonDocument::Compact)));
        broken.insert("portable",values); QVERIFY(!writeSettingsFile(path,QJsonDocument(broken).toJson(),&error));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original); // Invalid input never replaces the previous file.
        QVERIFY(!readSettingsFile(dir.filePath(QStringLiteral("missing.json")), &loaded, &error));
    }
    void transferSettingsExportPreservesFileOnIoFailureAB()
    {
#ifndef Q_OS_UNIX
        QSKIP("permission fixture requires POSIX file permissions");
#else
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto folder=dir.filePath("exports"); QVERIFY(QDir().mkpath(folder));
        const auto path=QDir(folder).filePath("settings.json"); QScopedPointer<QSettings> src(fresh(dir,"source.ini"));
        src->setValue("ui/theme","Before"); QString error; const auto original=exportSettings(*src);
        QVERIFY2(writeSettingsFile(path,original,&error),qPrintable(error));
        src->setValue("ui/theme","After"); const auto updated=exportSettings(*src);
        const auto restore=qScopeGuard([&] { QFile::setPermissions(folder,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner); });
        QVERIFY(QFile::setPermissions(folder,QFileDevice::ReadOwner|QFileDevice::ExeOwner));
        QVERIFY(!writeSettingsFile(path,updated,&error)); QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),original); file.close();
        QVERIFY(QFile::setPermissions(folder,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QVERIFY2(writeSettingsFile(path,updated,&error),qPrintable(error)); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),updated);
#endif
    }
    void transferAwardRulePackagesAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::awards;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto source=dir.filePath("source"), sourceLocal=dir.filePath("source-local"),
                       destination=dir.filePath("destination"), destinationLocal=dir.filePath("destination-local");
            QVERIFY(QDir().mkpath(source)); QVERIFY(QDir().mkpath(QDir(sourceLocal).filePath("awards/.history")));
            QVERIFY(QDir().mkpath(QDir(destinationLocal).filePath("awards")));
            const QByteArray current=R"({"format":"decodxlog-award-rule-1","id":"club_dx","title":"Source 2026","source":"fixture","version":"2026","validFrom":"2026-01-01","validTo":"2026-12-31","keyField":"DXCC","target":1})";
            const QByteArray history=R"({"format":"decodxlog-award-rule-1","id":"club_dx","title":"Source 2025","source":"fixture","version":"2025","validFrom":"2025-01-01","validTo":"2025-12-31","keyField":"DXCC","target":1})";
            const QByteArray local=R"({"format":"decodxlog-award-rule-1","id":"club_dx","title":"Local 2026","source":"fixture","version":"2026","validFrom":"2026-01-01","validTo":"2026-12-31","keyField":"DXCC","target":2})";
            { QFile f(QDir(sourceLocal).filePath("awards/source.json")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(current),qint64(current.size())); }
            { QFile f(QDir(sourceLocal).filePath("awards/.history/old.json")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(history),qint64(history.size())); }
            if (conflict) { QFile f(QDir(destinationLocal).filePath("awards/local.json")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(local),qint64(local.size())); }
            QScopedPointer<QSettings> settings(fresh(dir,"rules.ini")); QByteArray json=exportSettings(*settings); QString error;
            QVERIFY2(attachResources(&json,source,&error,sourceLocal),qPrintable(error)); QVariantMap resources;
            QVERIFY2(readResources(json,&resources,&error),qPrintable(error));
            QVERIFY2(resources.size()>=2,"Active and historical rule packages must both be exported");
            auto imported=importResources(resources,destination,destinationLocal); QVERIFY2(imported.error.isEmpty(),qPrintable(imported.error));
            QCOMPARE(!imported.kept.isEmpty(),conflict);
            QStringList errors; const auto catalog=AwardRuleCatalog::loadDirectory(QDir(destinationLocal).filePath("awards"),&errors);
            QVERIFY2(errors.isEmpty(),qPrintable(errors.join(", "))); QCOMPARE(catalog.packages().size(),2);
            QString selected; for (const auto& item:catalog.packages()) if (item.version==QLatin1String("2026")) selected=item.title;
            QCOMPARE(selected,conflict ? QString("Local 2026") : QString("Source 2026"));
            LogDatabase db; QVERIFY(db.open(":memory:"));
            for (const auto& row : QList<AdifRecord>{
                     {{"CALL","K1OLD"},{"QSO_DATE","20250301"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},
                     {{"CALL","DL1NEW"},{"QSO_DATE","20260301"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","230"}}})
                QCOMPARE(db.insertQso(row,"fixture").status,InsertResult::Status::Inserted);
            AwardCalculator calc; calc.setRulePackages(catalog.packages());
            bool found=false;
            for (const auto& result : calc.compute(db,{})) {
                if (result.id != QLatin1String("club_dx")) continue;
                found=true; QCOMPARE(result.worked(),2);
                QCOMPARE(result.title,conflict ? QString("Local 2026") : QString("Source 2026"));
            }
            QVERIFY(found);
            auto again=importResources(resources,destination,destinationLocal); QVERIFY2(again.error.isEmpty(),qPrintable(again.error));
            errors.clear(); const auto repeated=AwardRuleCatalog::loadDirectory(QDir(destinationLocal).filePath("awards"),&errors);
            QVERIFY2(errors.isEmpty(),qPrintable(errors.join(", "))); QCOMPARE(repeated.packages().size(),2);
            if (!conflict) {
                auto unsafe=QJsonDocument::fromJson(current).object(); unsafe.insert("password","synthetic-secret");
                QFile f(QDir(sourceLocal).filePath("awards/source.json")); QVERIFY(f.open(QIODevice::WriteOnly|QIODevice::Truncate));
                f.write(QJsonDocument(unsafe).toJson()); f.close();
                const auto before=json; QVERIFY(!attachResources(&json,source,&error,sourceLocal)); QCOMPARE(json,before);
                auto forged=QJsonDocument::fromJson(before).object(); auto resourceObject=forged.value("resources").toObject();
                for (auto it=resourceObject.begin();it!=resourceObject.end();++it) {
                    if (it.key().startsWith("award-rules/active/")) { it.value()=QString::fromLatin1(QJsonDocument(unsafe).toJson().toBase64()); break; }
                }
                forged.insert("resources",resourceObject); QVariantMap rejected;
                QVERIFY(!readResources(QJsonDocument(forged).toJson(),&rejected,&error));
            }
        }
    }
    void transferCountryExceptionsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto sourceDir=dir.filePath("source"),targetDir=dir.filePath("target");
        QVERIFY(QDir().mkpath(sourceDir)); QVERIFY(QDir().mkpath(targetDir));
        const QByteArray sourceData("# source\n=VP0SG 240\n=K1TEST 291\n=K1TEST 248 # later value wins\n");
        QFile sourceFile(QDir(sourceDir).filePath("cty-eccezioni.txt")); QVERIFY(sourceFile.open(QIODevice::WriteOnly));
        QCOMPARE(sourceFile.write(sourceData),qint64(sourceData.size())); sourceFile.close();
        QScopedPointer<QSettings> source(fresh(dir,"exceptions.ini")); QByteArray json=exportSettings(*source); QString error;
        QVERIFY2(attachResources(&json,sourceDir,&error),qPrintable(error)); QVariantMap resources;
        QVERIFY2(readResources(json,&resources,&error),qPrintable(error)); QCOMPARE(resources.value("cty-eccezioni.txt").toByteArray(),sourceData);
        const auto empty=dir.filePath("empty"); auto first=importResources(resources,empty); QVERIFY2(first.error.isEmpty(),qPrintable(first.error));
        QFile restored(QDir(empty).filePath("cty-eccezioni.txt")); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),sourceData); restored.close();
        const QByteArray localData("# local\n=VP0SG 250 # local wins\n=J51A 109\n");
        QFile local(QDir(targetDir).filePath("cty-eccezioni.txt")); QVERIFY(local.open(QIODevice::WriteOnly)); QCOMPARE(local.write(localData),qint64(localData.size())); local.close();
        auto merged=importResources(resources,targetDir); QVERIFY2(merged.error.isEmpty(),qPrintable(merged.error));
        QVERIFY(merged.kept.contains("cty-eccezioni.txt/=VP0SG"));
        QVERIFY(local.open(QIODevice::ReadOnly)); const auto mergedData=local.readAll(); local.close(); QVERIFY(mergedData.startsWith(localData));
        QFile csv(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/resources/cty/cty.csv")); QVERIFY(csv.open(QIODevice::ReadOnly));
        decolog::core::Countries countries; QVERIFY(countries.load(csv.readAll())); QVERIFY(countries.addExceptions(mergedData)>=3);
        QVERIFY(countries.lookup("VP0SG")); QCOMPARE(countries.lookup("VP0SG")->dxcc,250);
        QVERIFY(countries.lookup("K1TEST")); QCOMPARE(countries.lookup("K1TEST")->dxcc,248);
        auto repeated=importResources(resources,targetDir); QVERIFY2(repeated.error.isEmpty(),qPrintable(repeated.error));
        QVERIFY(local.open(QIODevice::ReadOnly)); QCOMPARE(local.readAll(),mergedData); local.close();
        const QVariantMap malformed{{"cty-eccezioni.txt",QByteArray("=K1TEST 248\nNOT A VALID ENTRY\n")}};
        const auto rejected=importResources(malformed,targetDir); QVERIFY(!rejected.error.isEmpty());
        QVERIFY(local.open(QIODevice::ReadOnly)); QCOMPARE(local.readAll(),mergedData);
        local.close(); QVERIFY(sourceFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
        sourceFile.write("=K1TEST 248\nNOT A VALID ENTRY\n"); sourceFile.close();
        const auto previousJson=json; QVERIFY(!attachResources(&json,sourceDir,&error)); QCOMPARE(json,previousJson);
    }
    void transferRealCtyDatWhenSupplied()
    {
        using namespace decolog::core::settingstransfer;
        const auto originalPath=qEnvironmentVariable("DECODXLOG_TEST_TRANSFER_CTY_DAT");
        if (originalPath.isEmpty()) QSKIP("No local CTY.DAT supplied");
        QFile original(originalPath); QVERIFY(original.open(QIODevice::ReadOnly)); const auto originalBytes=original.readAll(); original.close();
        QFile csv(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/resources/cty/cty.csv")); QVERIFY(csv.open(QIODevice::ReadOnly));
        Countries reference, before, after; QVERIFY(reference.load(csv.readAll())); QString error;
        QVERIFY2(before.loadDat(originalBytes,reference,&error),qPrintable(error));
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto root=dir.filePath("source"),target=dir.filePath("target");
        QVERIFY(QDir().mkpath(root)); QFile copied(QDir(root).filePath("cty.dat")); QVERIFY(copied.open(QIODevice::WriteOnly));
        QCOMPARE(copied.write(originalBytes),qint64(originalBytes.size())); copied.close();
        QScopedPointer<QSettings> source(fresh(dir,"cty-real-source.ini")); QByteArray json=exportSettings(*source);
        QVERIFY2(attachResources(&json,root,&error),qPrintable(error)); QVariantMap resources;
        QVERIFY2(readResources(json,&resources,&error),qPrintable(error));
        const auto result=importResources(resources,target); QVERIFY2(result.error.isEmpty(),qPrintable(result.error));
        QFile restored(QDir(target).filePath("cty.dat")); QVERIFY(restored.open(QIODevice::ReadOnly));
        const auto restoredBytes=restored.readAll(); QCOMPARE(restoredBytes,originalBytes);
        QVERIFY2(after.loadDat(restoredBytes,reference,&error),qPrintable(error)); QCOMPARE(after.version(),before.version());
        for (const auto& call : {"K1ABC","VE2IDX","VP0SG","9H1SR","AA0BY"}) {
            const auto left=before.lookup(QLatin1String(call)),right=after.lookup(QLatin1String(call));
            QCOMPARE(bool(right),bool(left)); if (!left) continue;
            QCOMPARE(right->dxcc,left->dxcc); QCOMPARE(right->cqZone,left->cqZone); QCOMPARE(right->ituZone,left->ituZone);
        }
        int compared=0;
        for (const auto& entity : before.entities()) {
            if (entity.prefix.isEmpty()) continue;
            const auto left=before.lookup(entity.prefix),right=after.lookup(entity.prefix);
            QCOMPARE(bool(right),bool(left)); if (!left) continue;
            QCOMPARE(right->dxcc,left->dxcc); QCOMPARE(right->cqZone,left->cqZone); QCOMPARE(right->ituZone,left->ituZone);
            ++compared;
        }
        QVERIFY(compared>300);
        QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(),originalBytes);
    }
    void transferCtyDatReferenceConflictAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray csv("ZZ99,New Entity,999,NA,5,8,37,-91,-5,ZZ99 =VER99991231;\n");
        const QByteArray dat("New Entity: 05: 08: NA: 37: 91: 5: ZZ99:\n ZZ99,=VER99991231;\n");
        const QVariantMap incoming{{"cty.csv",csv},{"cty.dat",dat},{"dvk/F1.wav",QByteArray("fixture")}};
        const auto clean=dir.filePath("clean"); const auto success=importResources(incoming,clean);
        QVERIFY2(success.error.isEmpty(),qPrintable(success.error));
        auto empty=incoming; empty.insert("cty.dat",QByteArray());
        QVERIFY(!importResources(empty,dir.filePath("empty-dat")).error.isEmpty());
        Countries reference,loaded; QVERIFY(reference.load(csv)); QString error;
        QFile installed(QDir(clean).filePath("cty.dat")); QVERIFY(installed.open(QIODevice::ReadOnly));
        QVERIFY2(loaded.loadDat(installed.readAll(),reference,&error),qPrintable(error));
        const auto existing=dir.filePath("existing"); QVERIFY(QDir().mkpath(existing));
        QFile bundled(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/resources/cty/cty.csv")); QVERIFY(bundled.open(QIODevice::ReadOnly));
        const auto oldBytes=bundled.readAll(); QFile local(QDir(existing).filePath("cty.csv")); QVERIFY(local.open(QIODevice::WriteOnly));
        QCOMPARE(local.write(oldBytes),qint64(oldBytes.size())); local.close();
        const auto rejected=importResources(incoming,existing); QVERIFY(!rejected.error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(existing).filePath("cty.dat"))); QVERIFY(!QFileInfo::exists(QDir(existing).filePath("dvk/F1.wav")));
        QVERIFY(local.open(QIODevice::ReadOnly)); QCOMPARE(local.readAll(),oldBytes);
        const auto inverse=dir.filePath("existing-dat"); QVERIFY(QDir().mkpath(inverse));
        const QByteArray oldDat("United States: 05: 08: NA: 37: 91: 5: K:\n AA,K,=VER20260225;\n");
        QFile localDat(QDir(inverse).filePath("cty.dat")); QVERIFY(localDat.open(QIODevice::WriteOnly));
        QCOMPARE(localDat.write(oldDat),qint64(oldDat.size())); localDat.close();
        const auto rejectedInverse=importResources(incoming,inverse); QVERIFY(!rejectedInverse.error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(inverse).filePath("cty.csv"))); QVERIFY(!QFileInfo::exists(QDir(inverse).filePath("dvk/F1.wav")));
        QVERIFY(localDat.open(QIODevice::ReadOnly)); QCOMPARE(localDat.readAll(),oldDat);
        // Both references can parse the DAT while assigning different DXCCs.
        const auto remapped=dir.filePath("same-prefix-different-dxcc"); QVERIFY(QDir().mkpath(remapped));
        const QByteArray otherCsv("ZZ99,Other Entity,888,NA,5,8,37,-91,-5,ZZ99 =VER99991230;\n");
        QFile localMap(QDir(remapped).filePath("cty.csv")); QVERIFY(localMap.open(QIODevice::WriteOnly));
        QCOMPARE(localMap.write(otherCsv),qint64(otherCsv.size())); localMap.close();
        QVERIFY(!importResources(incoming,remapped).error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(remapped).filePath("cty.dat")));
        const auto inverseMap=dir.filePath("existing-dat-remap"); QVERIFY(QDir().mkpath(inverseMap));
        QFile inverseDat(QDir(inverseMap).filePath("cty.dat")); QVERIFY(inverseDat.open(QIODevice::WriteOnly));
        QCOMPARE(inverseDat.write(oldDat),qint64(oldDat.size())); inverseDat.close();
        const QByteArray remapK("K,Wrong Entity,999,NA,5,8,37,-91,-5,K =VER99991231;\n");
        QVERIFY(!importResources({{"cty.csv",remapK}},inverseMap).error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(inverseMap).filePath("cty.csv")));
        // The real staged path must keep the import retryable and complete it
        // after the operator updates the incompatible destination reference.
        const auto sourceDir=dir.filePath("source-files"); QVERIFY(QDir().mkpath(sourceDir));
        for (const auto& name : {QStringLiteral("cty.csv"),QStringLiteral("cty.dat")}) {
            QFile file(QDir(sourceDir).filePath(name)); QVERIFY(file.open(QIODevice::WriteOnly));
            const auto bytes=incoming.value(name).toByteArray(); QCOMPARE(file.write(bytes),qint64(bytes.size()));
        }
        QScopedPointer<QSettings> src(fresh(dir,"cty-source-settings.ini")),dst(fresh(dir,"cty-target-settings.ini"));
        QByteArray transfer=exportSettings(*src); QVERIFY2(attachResources(&transfer,sourceDir,&error),qPrintable(error));
        const auto log=dir.filePath("cty-target.sqlite"); LogDatabase db; QVERIFY(db.open(log));
        QVERIFY2(stageImport(*dst,transfer,log,false,&error),qPrintable(error));
        QVERIFY(!applyStagedImport(*dst,db,log,&error,existing)); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(error.contains("CTY.DAT")); QVERIFY(!QFileInfo::exists(QDir(existing).filePath("cty.dat")));
        local.close(); QVERIFY(local.open(QIODevice::WriteOnly|QIODevice::Truncate)); QCOMPARE(local.write(csv),qint64(csv.size())); local.close();
        QVERIFY2(applyStagedImport(*dst,db,log,&error,existing),qPrintable(error)); QVERIFY(!dst->contains("settingsTransfer/pending"));
        QFile retried(QDir(existing).filePath("cty.dat")); QVERIFY(retried.open(QIODevice::ReadOnly)); QCOMPARE(retried.readAll(),dat);
    }
    void transferCtyDatSourceReferenceAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto root=dir.filePath("source"),target=dir.filePath("target");
        QVERIFY(QDir().mkpath(root));
        const QByteArray dat("United States: 05: 08: NA: 37: 91: 5: K:\n AA,K,=VER20260915;\n");
        const QByteArray outdated("K,Wrong Entity,999,NA,5,8,37,-91,-5,K =VER20000101;\n");
        for (const auto& pair : {qMakePair(QStringLiteral("cty.dat"),dat),qMakePair(QStringLiteral("cty.csv"),outdated)}) {
            QFile file(QDir(root).filePath(pair.first)); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(pair.second),qint64(pair.second.size()));
        }
        QFile bundled(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/resources/cty/cty.csv")); QVERIFY(bundled.open(QIODevice::ReadOnly)); const auto bundledBytes=bundled.readAll();
        QScopedPointer<QSettings> src(fresh(dir,"source-reference.ini")); QByteArray json=exportSettings(*src); QString error;
        QVERIFY2(attachResources(&json,root,&error),qPrintable(error)); QVariantMap resources;
        QVERIFY2(readResources(json,&resources,&error),qPrintable(error));
        QCOMPARE(resources.value("countries/reference.csv").toByteArray(),bundledBytes);
        auto forged=QJsonDocument::fromJson(json).object(); auto section=forged.value("resources").toObject();
        section.insert("countries/reference.csv",QString::fromLatin1(QByteArray("invalid reference").toBase64()));
        forged.insert("resources",section); QVariantMap rejected;
        QVERIFY(!readResources(QJsonDocument(forged).toJson(),&rejected,&error));
        const auto applied=importResources(resources,target); QVERIFY2(applied.error.isEmpty(),qPrintable(applied.error));
        QVERIFY(!QFileInfo::exists(QDir(target).filePath("countries/reference.csv")));
        // Simulate an archive created by an older application whose bundled
        // reference assigned this same prefix a different DXCC.
        resources.insert("countries/reference.csv",outdated);
        const auto conflict=importResources(resources,dir.filePath("different-reference"));
        QVERIFY(!conflict.error.isEmpty());
        QVERIFY(!QFileInfo::exists(dir.filePath("different-reference/cty.dat")));
        resources.remove("cty.dat"); QVERIFY(!importResources(resources,dir.filePath("reference-without-dat")).error.isEmpty());
    }
    void transferResourcesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("resources.ini")));
        QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("dvk"))));
        QFile audio(dir.filePath(QStringLiteral("dvk/F1.wav")));
        QVERIFY(audio.open(QIODevice::WriteOnly));
        QCOMPARE(audio.write("synthetic-audio"), 15); audio.close();
        QByteArray json = exportSettings(*source); QString error;
        QVERIFY2(attachResources(&json, dir.path(), &error), qPrintable(error));
        QVariantMap resources;
        QVERIFY2(readResources(json, &resources, &error), qPrintable(error));
        QCOMPARE(resources.value(QStringLiteral("dvk/F1.wav")).toByteArray(), QByteArray("synthetic-audio"));
        const QString destination = dir.filePath(QStringLiteral("destination"));
        auto first = importResources(resources, destination);
        QVERIFY2(first.error.isEmpty(), qPrintable(first.error));
        QCOMPARE(first.added, 1);
        QFile restored(QDir(destination).filePath(QStringLiteral("dvk/F1.wav")));
        QVERIFY(restored.open(QIODevice::ReadOnly));
        QCOMPARE(restored.readAll(), QByteArray("synthetic-audio")); restored.close();
        auto again = importResources(resources, destination);
        QCOMPARE(again.identical, 1); QCOMPARE(again.added, 0);
        QVERIFY(restored.open(QIODevice::WriteOnly | QIODevice::Truncate));
        restored.write("local-audio"); restored.close();
        auto conflict = importResources(resources, destination);
        QCOMPARE(conflict.kept, QStringList{QStringLiteral("dvk/F1.wav")});
        QVERIFY(restored.open(QIODevice::ReadOnly));
        QCOMPARE(restored.readAll(), QByteArray("local-audio")); restored.close();
#ifndef Q_OS_WIN
        // A later resource resolving through a link must be rejected before
        // the earlier valid recording is written; remove it and retry.
        const auto guarded=dir.filePath(QStringLiteral("guarded"));
        QVERIFY(QDir().mkpath(QDir(guarded).filePath(QStringLiteral("dvk"))));
        const auto link=QDir(guarded).filePath(QStringLiteral("dvk/F2.wav"));
        QVERIFY(QFile::link(audio.fileName(),link));
        auto two=resources; two.insert(QStringLiteral("dvk/F2.wav"),QByteArray("other-audio"));
        const auto refused=importResources(two,guarded); QVERIFY(!refused.error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(guarded).filePath(QStringLiteral("dvk/F1.wav"))));
        QVERIFY(QFile::remove(link));
        const auto accepted=importResources(two,guarded); QVERIFY2(accepted.error.isEmpty(),qPrintable(accepted.error));
        QCOMPARE(accepted.added,2);
        QVERIFY(audio.open(QIODevice::ReadOnly)); QCOMPARE(audio.readAll(),QByteArray("synthetic-audio")); audio.close();
#endif
        const auto invalidTarget=dir.filePath(QStringLiteral("directory-target"));
        const auto badPath=QDir(invalidTarget).filePath(QStringLiteral("dvk/F2.wav"));
        QVERIFY(QDir().mkpath(badPath));
        auto twoFiles=resources; twoFiles.insert(QStringLiteral("dvk/F2.wav"),QByteArray("other-audio"));
        const auto rejectedDir=importResources(twoFiles,invalidTarget); QVERIFY(!rejectedDir.error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(invalidTarget).filePath(QStringLiteral("dvk/F1.wav"))));
        QVERIFY(QDir().rmdir(badPath));
        const auto acceptedDir=importResources(twoFiles,invalidTarget);
        QVERIFY2(acceptedDir.error.isEmpty(),qPrintable(acceptedDir.error)); QCOMPARE(acceptedDir.added,2);
        auto object = QJsonDocument::fromJson(json).object();
        object.insert(QStringLiteral("resources"), QJsonObject{{QStringLiteral("../escape"), QStringLiteral("YWJj")}});
        QVERIFY(!readResources(QJsonDocument(object).toJson(), &resources, &error));
        object.insert(QStringLiteral("resources"), QJsonObject{{QStringLiteral("dvk/F1.wav"), QStringLiteral("!!!")}});
        QVERIFY(!readResources(QJsonDocument(object).toJson(), &resources, &error));
        object.insert(QStringLiteral("resources"), QJsonObject{{QStringLiteral("dvk/F1.wav"), QStringLiteral("z://///w==")}});
        QVERIFY(!readResources(QJsonDocument(object).toJson(), &resources, &error));
        QFile large(dir.filePath(QStringLiteral("clublog-cty.xml")));
        QVERIFY(large.open(QIODevice::WriteOnly));
        const QByteArray largeFixture=QByteArray("<clublog><entities><entity><adif>1</adif><name>Test</name></entity></entities><!--")
            +QByteArray(10 * 1024 * 1024, 'x')+"--></clublog>";
        QCOMPARE(large.write(largeFixture), largeFixture.size()); large.close();
        json = exportSettings(*source);
        QVERIFY2(attachResources(&json, dir.path(), &error), qPrintable(error));
        QVERIFY2(readResources(json, &resources, &error), qPrintable(error));
        QCOMPARE(resources.value(QStringLiteral("clublog-cty.xml")).toByteArray(), largeFixture);
    }
    void transferAllVoiceKeyerSlotsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString sourceRoot=dir.filePath("source"),targetRoot=dir.filePath("target");
        QVERIFY(QDir().mkpath(sourceRoot+"/dvk")); QVERIFY(QDir().mkpath(targetRoot+"/dvk"));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        QStringList labels; QList<QByteArray> recordings;
        for (int slot=1;slot<=8;++slot) {
            labels << QString("Message %1").arg(slot);
            QByteArray wav(48,'\0'); wav.replace(0,4,"RIFF"); qToLittleEndian<quint32>(40,reinterpret_cast<uchar*>(wav.data()+4));
            wav.replace(8,8,"WAVEfmt "); qToLittleEndian<quint32>(16,reinterpret_cast<uchar*>(wav.data()+16));
            qToLittleEndian<quint16>(1,reinterpret_cast<uchar*>(wav.data()+20)); qToLittleEndian<quint16>(1,reinterpret_cast<uchar*>(wav.data()+22));
            qToLittleEndian<quint32>(8000,reinterpret_cast<uchar*>(wav.data()+24)); qToLittleEndian<quint32>(16000,reinterpret_cast<uchar*>(wav.data()+28));
            qToLittleEndian<quint16>(2,reinterpret_cast<uchar*>(wav.data()+32)); qToLittleEndian<quint16>(16,reinterpret_cast<uchar*>(wav.data()+34));
            wav.replace(36,4,"data"); qToLittleEndian<quint32>(4,reinterpret_cast<uchar*>(wav.data()+40)); wav[44]=char(slot);
            recordings << wav; QFile file(sourceRoot+QString("/dvk/F%1.wav").arg(slot));
            QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(wav),qint64(wav.size()));
        }
        src->setValue("dvk/labels",labels); src->setValue("dvk/output","source-device"); dst->setValue("dvk/output","local-device");
        QStringList localLabels=labels; localLabels[3]="Local F4"; localLabels[4]="Local F5"; dst->setValue("dvk/labels",localLabels);
        QFile conflict(targetRoot+"/dvk/F4.wav"); QVERIFY(conflict.open(QIODevice::WriteOnly)); QCOMPARE(conflict.write("local-recording"),qint64(15)); conflict.close();
        QVERIFY(QFile::remove(sourceRoot+"/dvk/F5.wav"));
        QFile localF5(targetRoot+"/dvk/F5.wav"); QVERIFY(localF5.open(QIODevice::WriteOnly)); QCOMPARE(localF5.write(recordings.at(4)),qint64(48)); localF5.close();
        auto json=exportSettings(*src); QString error; QVERIFY2(attachResources(&json,sourceRoot,&error),qPrintable(error));
        const auto dbPath=dir.filePath("target.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        QVERIFY2(stageImport(*dst,json,dbPath,false,&error),qPrintable(error)); QStringList kept;
        QVERIFY2(applyStagedImport(*dst,db,dbPath,&error,targetRoot,&kept),qPrintable(error));
        QCOMPARE(dst->value("dvk/labels").toStringList(),localLabels); QCOMPARE(dst->value("dvk/output").toString(),QString("local-device"));
        QVERIFY(kept.contains("dvk/F4.wav")); QVERIFY(kept.contains("dvk/labels/F4")); QVERIFY(kept.contains("dvk/labels/F5"));
        for (int slot=1;slot<=8;++slot) {
            QFile file(targetRoot+QString("/dvk/F%1.wav").arg(slot)); QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(),slot==4 ? QByteArray("local-recording") : recordings.at(slot-1));
        }
        // A source with no stored labels uses the application's defaults; do
        // not pair a newly imported recording with an unrelated local label.
        src->remove("dvk/labels"); json=exportSettings(*src); QVERIFY2(attachResources(&json,sourceRoot,&error),qPrintable(error));
        const auto target2=dir.filePath("target2"); QVERIFY(QDir().mkpath(target2+"/dvk"));
        QFile local4(target2+"/dvk/F4.wav"); QVERIFY(local4.open(QIODevice::WriteOnly)); QCOMPARE(local4.write(recordings.at(3)),qint64(48)); local4.close();
        // Change the retained recording so it is a real conflict.
        QVERIFY(local4.open(QIODevice::Append)); QCOMPARE(local4.write("x"),qint64(1)); local4.close();
        QScopedPointer<QSettings> dst2(fresh(dir,"target2.ini")); dst2->setValue("dvk/labels",localLabels);
        const auto dbPath2=dir.filePath("target2.sqlite"); LogDatabase db2; QVERIFY(db2.open(dbPath2));
        QVERIFY2(stageImport(*dst2,json,dbPath2,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst2,db2,dbPath2,&error,target2),qPrintable(error));
        const auto resultLabels=dst2->value("dvk/labels").toStringList();
        QCOMPARE(resultLabels.value(0),QString("CQ")); QCOMPARE(resultLabels.value(3),QString("Local F4"));
        QCOMPARE(resultLabels.value(4),QString("Local F5"));
        auto forged=QJsonDocument::fromJson(json).object(); auto values=forged.value("portable").toObject();
        values.insert("dvk/labels",QJsonArray{QJsonObject{{"secret","synthetic"}}}); forged.insert("portable",values);
        QVariantMap rejected; QVERIFY(!readSettings(QJsonDocument(forged).toJson(),&rejected,&error));
    }
    void transferVoiceRollbackPreservesReplacedFilesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QVariantMap resources{{"dvk/F1.wav",QByteArray(64,'a')},{"dvk/F2.wav",QByteArray(64,'b')}};
        const auto first=dir.filePath("first");
        auto added=importResources(resources,first); QVERIFY2(added.error.isEmpty(),qPrintable(added.error));
        QCOMPARE(added.createdVoiceIdentities.size(),2);
        const auto replacement=dir.filePath("replacement.wav"); QFile file(replacement);
        QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(QByteArray(64,'a')),qint64(64)); file.close();
        QVERIFY(QFile::remove(first+"/dvk/F1.wav")); QVERIFY(QFile::rename(replacement,first+"/dvk/F1.wav"));
        rollbackCreatedVoiceResources(resources,first,added.createdVoiceIdentities);
        QVERIFY(QFileInfo::exists(first+"/dvk/F1.wav")); QVERIFY(!QFileInfo::exists(first+"/dvk/F2.wav"));
        file.setFileName(first+"/dvk/F1.wav"); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray(64,'a'));
    }
    void transferVoiceRollbackAfterCardConflictAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto sourceRoot=dir.filePath("source"), targetRoot=dir.filePath("target"),log=dir.filePath("log.sqlite");
        QVERIFY(QDir().mkpath(sourceRoot+"/dvk")); QVERIFY(QDir().mkpath(targetRoot+"/cards"));
        QFile audio(sourceRoot+"/dvk/F1.wav"); const QByteArray recording(64,'v');
        QVERIFY(audio.open(QIODevice::WriteOnly)); QCOMPARE(audio.write(recording),qint64(recording.size())); audio.close();
        const auto imagePath=dir.filePath("template.png"); QImage image(8,8,QImage::Format_ARGB32); image.fill(Qt::red); QVERIFY(image.save(imagePath,"PNG"));
        QSettings source(dir.filePath("source.ini"),QSettings::IniFormat),destination(dir.filePath("target.ini"),QSettings::IniFormat);
        source.setValue("cards/card",QString::fromUtf8(QJsonDocument(QJsonObject{{"template",imagePath},{"fields",QJsonArray{}}}).toJson(QJsonDocument::Compact)));
        source.setValue("dvk/labels",QStringList{"Incoming"}); destination.setValue("dvk/labels",QStringList{"Local"});
        auto json=exportSettings(source); QString error; QVERIFY2(attachResources(&json,sourceRoot,&error),qPrintable(error));
        QVariantMap resources; QVERIFY2(readResources(json,&resources,&error),qPrintable(error));
        QString cardName; for (auto it=resources.cbegin();it!=resources.cend();++it) if (it.key().startsWith("cards/template-")) cardName=it.key();
        QVERIFY(!cardName.isEmpty()); QFile conflict(QDir(targetRoot).filePath(cardName));
        const QByteArray local("existing-conflict"); QVERIFY(conflict.open(QIODevice::WriteOnly)); QCOMPARE(conflict.write(local),qint64(local.size())); conflict.close();
        LogDatabase db; QVERIFY(db.open(log)); QVERIFY2(stageImport(destination,json,log,false,&error),qPrintable(error));
        QVERIFY(!applyStagedImport(destination,db,log,&error,targetRoot)); QVERIFY(error.contains("QSL card"));
        QVERIFY(destination.contains("settingsTransfer/pending")); QVERIFY(destination.value("dvk/transferReview").toBool());
        QVERIFY(!QFileInfo::exists(targetRoot+"/dvk/F1.wav"));
        QCOMPARE(destination.value("dvk/labels").toStringList().value(0),QString("Local"));
        QVERIFY(conflict.open(QIODevice::ReadOnly)); QCOMPARE(conflict.readAll(),local); conflict.close();
        QVERIFY(QFile::remove(conflict.fileName()));
        QVERIFY2(applyStagedImport(destination,db,log,&error,targetRoot),qPrintable(error));
        QFile restored(targetRoot+"/dvk/F1.wav"); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),recording);
        QCOMPARE(destination.value("dvk/labels").toStringList().value(0),QString("Incoming"));
        QVERIFY(!destination.value("dvk/transferReview",false).toBool());
    }
    void transferCardDesignAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("card-source.ini")));
        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("card-target.ini")));
        const QString imagePath = dir.filePath(QStringLiteral("original.png"));
        QImage image(16, 16, QImage::Format_ARGB32);
        image.fill(QColor(210, 45, 70));
        QVERIFY(image.save(imagePath, "PNG"));
        decolog::core::qsldesign::Card original; original.templatePath=imagePath;
        decolog::core::qsldesign::Field field; field.key="text"; field.text="73 de Salvo";
        field.x=0.25; field.y=0.75; field.size=48; field.bold=false; field.color="#123456"; field.align="right"; field.family="Helvetica";
        original.fields.append(field);
        source->setValue(QStringLiteral("cards/card"), QString::fromUtf8(QJsonDocument(decolog::core::qsldesign::toJson(original)).toJson(QJsonDocument::Compact)));
        QByteArray json = exportSettings(*source); QString error;
        QVERIFY2(attachResources(&json, dir.path(), &error), qPrintable(error));
        QVERIFY(!json.contains(imagePath.toUtf8()));
        const QString logPath = dir.filePath(QStringLiteral("card.sqlite"));
        LogDatabase db; QVERIFY(db.open(logPath));
        QVERIFY2(stageImport(*target, json, logPath, false, &error), qPrintable(error));
        const QString resourceRoot = dir.filePath(QStringLiteral("other-computer"));
        QVERIFY2(applyStagedImport(*target, db, logPath, &error, resourceRoot), qPrintable(error));
        const auto card = QJsonDocument::fromJson(target->value(QStringLiteral("cards/card")).toString().toUtf8()).object();
        const QString restoredPath = card.value(QStringLiteral("template")).toString();
        QVERIFY(restoredPath.startsWith(resourceRoot));
        QVERIFY(restoredPath != imagePath);
        const QImage restored(restoredPath);
        QVERIFY(!restored.isNull());
        QCOMPARE(restored.size(), image.size());
        QCOMPARE(restored.pixelColor(4, 4), image.pixelColor(4, 4));
        const auto decoded=decolog::core::qsldesign::fromJson(card); QCOMPARE(decoded.fields.size(),1);
        QCOMPARE(decoded.fields.first().text,field.text); QCOMPARE(decoded.fields.first().x,field.x); QCOMPARE(decoded.fields.first().y,field.y);
        QCOMPARE(decoded.fields.first().size,field.size); QCOMPARE(decoded.fields.first().bold,field.bold);
        QCOMPARE(decoded.fields.first().color,field.color); QCOMPARE(decoded.fields.first().align,field.align); QCOMPARE(decoded.fields.first().family,field.family);
        QImage before(400,250,QImage::Format_ARGB32_Premultiplied),after(400,250,QImage::Format_ARGB32_Premultiplied);
        before.fill(Qt::transparent); after.fill(Qt::transparent);
        { QPainter painter(&before); decolog::core::qsldesign::paint(painter,before.rect(),image,original,{},{}); }
        { QPainter painter(&after); decolog::core::qsldesign::paint(painter,after.rect(),restored,decoded,{},{}); }
        QCOMPARE(after,before);
    }
    void transferCardRejectsNonImageAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> source(fresh(dir,"source.ini"));
        const auto path=dir.filePath("not-an-image.png"); QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("synthetic-private-text"),qint64(22)); file.close();
        source->setValue("cards/card",QString::fromUtf8(QJsonDocument(QJsonObject{{"template",path},{"fields",QJsonArray{}}}).toJson(QJsonDocument::Compact)));
        auto json=exportSettings(*source); const auto original=json; QString error;
        QVERIFY(!attachResources(&json,dir.path(),&error)); QCOMPARE(json,original); QVERIFY(!json.contains("synthetic-private-text"));
        const QByteArray bytes("synthetic-private-text");
        const auto name=QStringLiteral("cards/template-")+QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
        auto forged=QJsonDocument::fromJson(exportSettings(*source)).object();
        forged.insert("resources",QJsonObject{{name,QString::fromLatin1(bytes.toBase64())}});
        QVariantMap resources; QVERIFY(!readResources(QJsonDocument(forged).toJson(),&resources,&error));
    }
    void transferCardRejectsUnknownFieldsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QScopedPointer<QSettings> src(fresh(dir,"card-source.ini"));
        const QJsonObject field{{"key","text"},{"text","73"},{"x",0.2},{"y",0.4},{"size",40},{"bold",true},{"color","#ffffff"},{"align","left"},{"family","Sans"}};
        const QJsonObject card{{"template",QString()},{"fields",QJsonArray{field}}};
        src->setValue("cards/card",QString::fromUtf8(QJsonDocument(card).toJson(QJsonDocument::Compact)));
        auto good=exportSettings(*src); QString error; QVERIFY2(attachResources(&good,dir.path(),&error),qPrintable(error));
        const auto path=dir.filePath("settings.json"); QVERIFY2(writeSettingsFile(path,good,&error),qPrintable(error));
        auto badField=field; badField.insert("password","synthetic-private"); auto badCard=card; badCard.insert("fields",QJsonArray{badField});
        src->setValue("cards/card",QString::fromUtf8(QJsonDocument(badCard).toJson(QJsonDocument::Compact)));
        auto bad=exportSettings(*src); const auto unmodified=bad;
        QVERIFY(!attachResources(&bad,dir.path(),&error)); QCOMPARE(bad,unmodified);
        auto forged=QJsonDocument::fromJson(good).object(); auto portable=forged.value("portable").toObject();
        portable.insert("cards/card",QString::fromUtf8(QJsonDocument(badCard).toJson(QJsonDocument::Compact)));
        forged.insert("portable",portable);
        QVERIFY(!writeSettingsFile(path,QJsonDocument(forged).toJson(),&error));
        QByteArray read; QVERIFY2(readSettingsFile(path,&read,&error),qPrintable(error)); QCOMPARE(read,good);
        badCard=card; badCard.insert("futureOption",true); portable.insert("cards/card",QString::fromUtf8(QJsonDocument(badCard).toJson(QJsonDocument::Compact)));
        forged.insert("portable",portable); QVariantMap resources; QVERIFY(!readResources(QJsonDocument(forged).toJson(),&resources,&error));
        badField=field; badField.insert("x",3.0); badCard=card; badCard.insert("fields",QJsonArray{badField});
        portable.insert("cards/card",QString::fromUtf8(QJsonDocument(badCard).toJson(QJsonDocument::Compact))); forged.insert("portable",portable);
        QVERIFY(!readResources(QJsonDocument(forged).toJson(),&resources,&error));
    }
    void transferDuplicateCallListResourceLimitAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; const auto root=dir.filePath("source");
        QVERIFY(QDir().mkpath(root+"/call-lists"));
        auto write=[](const QString& path,const QByteArray& bytes) {
            QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size();
        };
        QVERIFY(write(root+"/MASTER.SCP",QByteArray(26*1024*1024,'m')));
        QVERIFY(write(root+"/call-lists/shared.txt",QByteArray(20*1024*1024,'a')));
        QVERIFY(write(root+"/call-lists/distinct.txt",QByteArray(20*1024*1024,'b')));
        const auto row=[](const QString& id,const QString& cache) {
            return QJsonObject{{"id",id},{"label",id},{"path",QString()},{"cache",cache},
                {"importedAt",QString()},{"enabled",true},{"options",QJsonObject{}}};
        };
        const auto manifest=[&](const QJsonArray& rows) {
            return write(root+"/call-lists/lists.json",QJsonDocument(QJsonObject{{"version",1},{"sources",rows}}).toJson());
        };
        QVERIFY(manifest(QJsonArray{row("one","shared.txt"),row("two","shared.txt")}));
        QScopedPointer<QSettings> settings(fresh(dir,"resource-limit.ini"));
        QString error; auto data=exportSettings(*settings);
        QVERIFY2(attachResources(&data,root,&error),qPrintable(error));
        QVariantMap resources; QVERIFY2(readResources(data,&resources,&error),qPrintable(error));
        int snapshots=0; for (const auto& key : resources.keys()) if (key.startsWith("call-lists/snapshot-")) ++snapshots;
        QCOMPARE(snapshots,1);
        QVERIFY(manifest(QJsonArray{row("one","shared.txt"),row("two","shared.txt"),row("three","distinct.txt")}));
        auto tooLarge=exportSettings(*settings); const auto unchanged=tooLarge;
        QVERIFY(!attachResources(&tooLarge,root,&error)); QVERIFY(error.contains("too large")); QCOMPARE(tooLarge,unchanged);
    }

    void transferCallListsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        const QString sourceRoot = dir.filePath(QStringLiteral("source"));
        const QString targetRoot = dir.filePath(QStringLiteral("target"));
        QVERIFY(QDir().mkpath(QDir(sourceRoot).filePath(QStringLiteral("call-lists"))));
        QVERIFY(QDir().mkpath(QDir(targetRoot).filePath(QStringLiteral("call-lists"))));
        auto writeFile = [](const QString& path, const QByteArray& data) {
            QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        const QByteArray csv("CALL,NAME\n9H1SR,Salvo\n");
        QVERIFY(writeFile(QDir(sourceRoot).filePath(QStringLiteral("call-lists/original.txt")), csv));
        const QJsonObject entry{{"id", "imported"}, {"label", "Friends"}, {"path", "C:/private/friends.csv"},
                                {"cache", "original.txt"}, {"importedAt", "2026-01-01"}, {"enabled", true},
                                {"options", QJsonObject{{"header", true}, {"encoding", "auto"}}}};
        const auto manifest = [](const QJsonArray& rows) {
            return QJsonDocument(QJsonObject{{"version", 1}, {"sources", rows}}).toJson();
        };
        QVERIFY(writeFile(QDir(sourceRoot).filePath(QStringLiteral("call-lists/lists.json")), manifest(QJsonArray{entry})));
        QJsonObject local = entry; local.insert("id", "local"); local.insert("cache", "local.txt");
        local.insert("futureLocalField",QStringLiteral("preserve"));
        QVERIFY(writeFile(QDir(targetRoot).filePath(QStringLiteral("call-lists/local.txt")), QByteArray("CALL\nW1AW\n")));
        QVERIFY(writeFile(QDir(targetRoot).filePath(QStringLiteral("call-lists/lists.json")), manifest(QJsonArray{local})));
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("lists.ini")));
        auto json = exportSettings(*source); QString error;
        QVERIFY2(attachResources(&json, sourceRoot, &error), qPrintable(error));
        QVERIFY(!json.contains("C:/private/friends.csv"));
        QVariantMap resources;
        QVERIFY2(readResources(json, &resources, &error), qPrintable(error));
        // A bad destination manifest must be detected before writing an
        // unrelated voice recording; correcting it makes the same import work.
        const QString reviewRoot=dir.filePath(QStringLiteral("review-target"));
        QVERIFY(QDir().mkpath(QDir(reviewRoot).filePath(QStringLiteral("call-lists"))));
        const QString reviewManifest=QDir(reviewRoot).filePath(QStringLiteral("call-lists/lists.json"));
        QVERIFY(writeFile(reviewManifest,QByteArray("invalid manifest")));
        auto withVoice=resources; withVoice.insert(QStringLiteral("dvk/F1.wav"),QByteArray("synthetic voice"));
        auto rejected=importResources(withVoice,reviewRoot);
        QVERIFY(!rejected.error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(reviewRoot).filePath(QStringLiteral("dvk/F1.wav"))));
        QVERIFY(writeFile(reviewManifest,manifest(QJsonArray{})));
        auto accepted=importResources(withVoice,reviewRoot);
        QVERIFY2(accepted.error.isEmpty(),qPrintable(accepted.error));
        QFile restoredVoice(QDir(reviewRoot).filePath(QStringLiteral("dvk/F1.wav")));
        QVERIFY(restoredVoice.open(QIODevice::ReadOnly)); QCOMPARE(restoredVoice.readAll(),QByteArray("synthetic voice"));
        auto result = importResources(resources, targetRoot);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QFile restored(QDir(targetRoot).filePath(QStringLiteral("call-lists/lists.json")));
        QVERIFY(restored.open(QIODevice::ReadOnly));
        const auto rows = QJsonDocument::fromJson(restored.readAll()).object().value("sources").toArray();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toObject().value("id").toString(), QStringLiteral("local"));
        QCOMPARE(rows.at(0).toObject().value("futureLocalField").toString(),QString("preserve"));
        const auto imported = rows.at(1).toObject();
        QCOMPARE(imported.value("id").toString(), QStringLiteral("imported"));
        QVERIFY(imported.value("path").toString().isEmpty());
        QFile snapshot(QDir(targetRoot).filePath(QStringLiteral("call-lists/") + imported.value("cache").toString()));
        QVERIFY(snapshot.open(QIODevice::ReadOnly));
        const auto parsed = CallList::parse(snapshot.readAll(), imported.value("options").toObject().toVariantMap());
        QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
        QCOMPARE(parsed.records, 1);
        result = importResources(resources, targetRoot);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(result.kept.contains(QStringLiteral("call-lists/imported")));
        auto broken = resources;
        broken.remove(QStringLiteral("call-lists/") + imported.value("cache").toString());
        const auto invalid = importResources(broken, dir.filePath(QStringLiteral("broken")));
        QVERIFY(!invalid.error.isEmpty());
        // A nested value in an otherwise allowed option must never be copied
        // into the ordinary settings file, nor accepted from a crafted import.
        auto badEntry=entry; auto badOptions=badEntry.value("options").toObject();
        badOptions.insert("encoding",QJsonObject{{"password","synthetic-secret"}});
        badEntry.insert("options",badOptions);
        QVERIFY(writeFile(QDir(sourceRoot).filePath(QStringLiteral("call-lists/lists.json")),manifest(QJsonArray{badEntry})));
        auto badExport=exportSettings(*source);
        QVERIFY(!attachResources(&badExport,sourceRoot,&error));
        QVERIFY(!badExport.contains("synthetic-secret"));
        auto root=QJsonDocument::fromJson(json).object(); auto resourceObject=root.value("resources").toObject();
        const auto portableManifest=QJsonDocument::fromJson(resources.value("call-lists/lists.json").toByteArray()).object();
        auto maliciousRow=portableManifest.value("sources").toArray().at(0).toObject();
        maliciousRow.insert("options",badOptions);
        const auto malicious=manifest(QJsonArray{maliciousRow});
        resourceObject.insert("call-lists/lists.json",QStringLiteral("z:")+QString::fromLatin1(qCompress(malicious,9).toBase64()));
        root.insert("resources",resourceObject);
        QVERIFY(!readResources(QJsonDocument(root).toJson(),&broken,&error));
        badEntry=entry; badOptions=badEntry.value("options").toObject(); badOptions.insert("futureOption",true);
        badEntry.insert("options",badOptions);
        QVERIFY(writeFile(QDir(sourceRoot).filePath(QStringLiteral("call-lists/lists.json")),manifest(QJsonArray{badEntry})));
        badExport=exportSettings(*source); const auto originalExport=badExport;
        QVERIFY(!attachResources(&badExport,sourceRoot,&error)); QCOMPARE(badExport,originalExport);
        QVERIFY(error.contains("Unsupported callsign list option"));
        maliciousRow=portableManifest.value("sources").toArray().at(0).toObject();
        maliciousRow.insert("path",QStringLiteral("/another-machine/private.csv"));
        const auto foreignPath=manifest(QJsonArray{maliciousRow});
        resourceObject.insert("call-lists/lists.json",QStringLiteral("z:")+QString::fromLatin1(qCompress(foreignPath,9).toBase64()));
        root.insert("resources",resourceObject);
        QVERIFY(!readResources(QJsonDocument(root).toJson(),&broken,&error)); QVERIFY(error.contains("not portable"));
        QCOMPARE(rows.at(0).toObject().value("id").toString(),QStringLiteral("local"));
    }
    void transferActivityReportAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        LogDatabase sourceDb, targetDb;
        QVERIFY(sourceDb.open(dir.filePath(QStringLiteral("source.sqlite"))));
        const QString targetPath = dir.filePath(QStringLiteral("target.sqlite"));
        QVERIFY(targetDb.open(targetPath));
        sourceDb.setSetting(QStringLiteral("activity_report_v1"), QStringLiteral("{\"kind\":\"mode-filter-v2\"}"));
        sourceDb.setSetting(QStringLiteral("activity_report_v2"), QStringLiteral("{\"kind\":\"custom\",\"year\":2026,\"band\":\"20m\",\"dimensions\":[\"band\"],\"aggregate\":\"qsos\",\"mode\":\"FT8\",\"secret\":\"dont-export\"}"));
        targetDb.setSetting(QStringLiteral("activity_report_v1"), QStringLiteral("{\"kind\":\"activity\",\"year\":2020,\"band\":\"40m\"}"));
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("reports-source.ini")));
        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("reports-target.ini")));
        auto json = exportSettings(*source); QString error;
        QVERIFY2(attachReportSettings(&json, sourceDb, &error), qPrintable(error));
        QVERIFY(!json.contains("dont-export"));
        QVERIFY2(stageImport(*target, json, targetPath, false, &error), qPrintable(error));
        QVERIFY2(applyStagedImport(*target, targetDb, targetPath, &error, dir.filePath("resources")), qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(targetDb.setting(QStringLiteral("activity_report_v1")).toUtf8()).object().value("kind").toString(), QStringLiteral("mode-filter-v2"));
        const auto report = QJsonDocument::fromJson(targetDb.setting(QStringLiteral("activity_report_v2")).toUtf8()).object();
        QCOMPARE(report.value("mode").toString(), QStringLiteral("FT8"));
        QCOMPARE(report.value("band").toString(), QStringLiteral("20m"));
        QVERIFY(!report.contains("secret"));
        auto bad = QJsonDocument::fromJson(json).object();
        bad.insert("activityReport", QJsonObject{{"kind", "invalid"}});
        QVERIFY(!validateTransferMetadata(QJsonDocument(bad).toJson(), &error));
        QVERIFY(!stageImport(*target, QJsonDocument(bad).toJson(), targetPath, false, &error));
        QCOMPARE(QJsonDocument::fromJson(targetDb.setting(QStringLiteral("activity_report_v2")).toUtf8()).object(), report);
        sourceDb.setSetting(QStringLiteral("activity_report_v1"), QStringLiteral("{\"kind\":\"activity\",\"year\":2022,\"band\":\"80m\"}"));
        json = exportSettings(*source);
        QVERIFY2(attachReportSettings(&json, sourceDb, &error), qPrintable(error));
        QVERIFY2(stageImport(*target, json, targetPath, false, &error), qPrintable(error));
        QVERIFY2(applyStagedImport(*target, targetDb, targetPath, &error, dir.filePath("resources")), qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(targetDb.setting(QStringLiteral("activity_report_v1")).toUtf8()).object().value("year").toInt(), 2022);
        QVERIFY(targetDb.setting(QStringLiteral("activity_report_v2")).isEmpty());
    }
    void transferNamedReportsAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::activityreport;
        QTemporaryDir dir;
        LogDatabase sourceDb, targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const auto targetPath = dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        Definition source; source.name = "Remote report"; source.kind = "activity"; source.year = 2026; source.band = "20m";
        QString error; QVERIFY2(saveDefinition(sourceDb, source, &error), qPrintable(error));
        Definition local; local.name = "Local report"; local.kind = "confirmation"; local.year = 2025;
        QVERIFY2(saveDefinition(targetDb, local, &error), qPrintable(error));
        QScopedPointer<QSettings> sourceSettings(fresh(dir, "source.ini"));
        QScopedPointer<QSettings> targetSettings(fresh(dir, "target.ini"));
        auto json = exportSettings(*sourceSettings);
        QVERIFY2(attachReportSettings(&json, sourceDb, &error), qPrintable(error));
        QVERIFY2(stageImport(*targetSettings, json, targetPath, false, &error), qPrintable(error));
        QVERIFY2(applyStagedImport(*targetSettings, targetDb, targetPath, &error, dir.filePath("resources")), qPrintable(error));
        auto restored = loadDefinition(targetDb, source.id, &error);
        QVERIFY2(restored.has_value(), qPrintable(error)); QCOMPARE(restored->name, source.name); QCOMPARE(restored->band, source.band);
        QVERIFY(loadDefinition(targetDb, local.id, &error).has_value());
        restored->name = "Changed locally"; QVERIFY2(saveDefinition(targetDb, *restored, &error), qPrintable(error));
        QVERIFY2(stageImport(*targetSettings, json, targetPath, false, &error), qPrintable(error));
        QVERIFY2(applyStagedImport(*targetSettings, targetDb, targetPath, &error, dir.filePath("resources")), qPrintable(error));
        QCOMPARE(loadDefinition(targetDb, source.id, &error)->name, QString("Changed locally"));
        auto bad = QJsonDocument::fromJson(json).object();
        auto rows = bad.value("savedReports").toArray(); rows.append(rows.first()); bad.insert("savedReports", rows);
        QVERIFY(!validateTransferMetadata(QJsonDocument(bad).toJson(), &error));
        QVERIFY(!stageImport(*targetSettings, QJsonDocument(bad).toJson(), targetPath, false, &error));
    }
    void transferContestGoalsAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::contestcomparison;
        QTemporaryDir dir;
        LogDatabase sourceDb, targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const QString targetPath=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        const QDate a(2025,11,1),b(2026,11,1);
        auto source=saveGoals(sourceDb.connection(),sourceDb.identity(),"CQ-WW-CW",a,a,b,b,20,30,0,0,0);
        QVERIFY2(source.error.isEmpty(),qPrintable(source.error));
        auto target=saveGoals(targetDb.connection(),targetDb.identity(),"CQ-WW-CW",a,a,a,a,11,11,0,0,0);
        QVERIFY2(target.error.isEmpty(),qPrintable(target.error));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        auto json=exportSettings(*src); QString error;
        QVERIFY2(attachReportSettings(&json,sourceDb,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QStringList kept;
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources"),&kept),qPrintable(error));
        const auto loaded=loadGoals(targetDb.connection(),"CQ-WW-CW",a,a,b,b);
        QVERIFY2(loaded.error.isEmpty(),qPrintable(loaded.error));
        QCOMPARE(loaded.a.target,11); QCOMPARE(loaded.b.target,30); QCOMPARE(loaded.generation,2);
        QCOMPARE(kept.size(),1);
        auto invalid=QJsonDocument::fromJson(json).object();
        auto rows=invalid.value("contestGoals").toArray(); rows.append(rows.first()); invalid.insert("contestGoals",rows);
        QVERIFY(!stageImport(*dst,QJsonDocument(invalid).toJson(),targetPath,false,&error));
        QCOMPARE(loadGoals(targetDb.connection(),"CQ-WW-CW",a,a,b,b).generation,2);
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(loadGoals(targetDb.connection(),"CQ-WW-CW",a,a,b,b).generation,2);
    }
    void transferCampaignsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase sourceDb,targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const QString targetPath=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        StationProfile sourceProfile; sourceProfile.uuid="source-profile"; sourceProfile.name="Source"; sourceProfile.stationCallsign="ZZ0SRC";
        const auto sourceId=sourceDb.saveStationProfile(sourceProfile); QVERIFY(sourceId>0);
        StationProfile local; local.uuid="local-profile"; local.name="Local"; local.stationCallsign="ZZ0LOC";
        QVERIFY(targetDb.saveStationProfile(local)>0);
        dxcampaign::Campaign campaign; campaign.title="Expedition"; campaign.calls={"ZZ1AAA"};
        campaign.start=QDate(2026,1,1); campaign.end=QDate(2026,1,7); campaign.source="fixture";
        campaign.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate);
        campaign.bands={"20m"}; campaign.modes={"CW"}; campaign.stationProfileId=sourceId;
        QString error; QVERIFY2(dxcampaign::save(sourceDb,campaign,&error),qPrintable(error));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        auto json=exportSettings(*src,sourceDb.stationProfiles(false),{});
        QVERIFY2(attachReportSettings(&json,sourceDb,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources")),qPrintable(error));
        auto restored=dxcampaign::load(targetDb,campaign.id,&error);
        QVERIFY2(restored.has_value(),qPrintable(error)); QCOMPARE(restored->title,campaign.title);
        QVERIFY(restored->stationProfileId!=sourceId);
        QCOMPARE(targetDb.stationProfile(restored->stationProfileId)->uuid,sourceProfile.uuid);
        restored->title="Local edit"; QVERIFY2(dxcampaign::save(targetDb,*restored,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QStringList kept;
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources"),&kept),qPrintable(error));
        QCOMPARE(dxcampaign::load(targetDb,campaign.id)->title,QString("Local edit"));
        QVERIFY(kept.contains(QStringLiteral("dx_campaign.")+campaign.id));
        auto bad=QJsonDocument::fromJson(json).object(); auto rows=bad.value("dxCampaigns").toArray();
        rows.append(rows.first()); bad.insert("dxCampaigns",rows);
        QVERIFY(!stageImport(*dst,QJsonDocument(bad).toJson(),targetPath,false,&error));
    }
    void transferQslCostsAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::qslplanner;
        QTemporaryDir dir; LogDatabase sourceDb,targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const QString targetPath=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        QString error;
        QVERIFY2(saveRouteCost(sourceDb,"MGR1","D",{"2.50","EUR","estimate","",""},&error),qPrintable(error));
        QVERIFY2(saveRouteCost(sourceDb,"MGR2","B",{"1.00","EUR","estimate","",""},&error),qPrintable(error));
        QVERIFY2(saveRouteCost(targetDb,"MGR1","D",{"3.00","EUR","estimate","",""},&error),qPrintable(error));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        auto json=exportSettings(*src);
        QVERIFY2(attachReportSettings(&json,sourceDb,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QStringList kept;
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources"),&kept),qPrintable(error));
        QCOMPARE(routeCost(targetDb,"MGR1","D",&error)->amount,QString("3.00"));
        QCOMPARE(routeCost(targetDb,"MGR2","B",&error)->amount,QString("1.00"));
        QCOMPARE(kept.size(),1);
        auto bad=QJsonDocument::fromJson(json).object(); auto rows=bad.value("qslRouteCosts").toArray();
        rows.append(rows.first()); bad.insert("qslRouteCosts",rows);
        QVERIFY(!stageImport(*dst,QJsonDocument(bad).toJson(),targetPath,false,&error));
        QCOMPARE(routeCost(targetDb,"MGR1","D",&error)->amount,QString("3.00"));
    }
    void transferQslSelectionsAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::qslplanner;
        QTemporaryDir dir; LogDatabase sourceDb,targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite")));
        const auto targetPath=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        StationProfile station; station.uuid="portable-station"; station.name="Station"; station.stationCallsign="ZZ0SRC";
        const int sourceId=int(sourceDb.saveStationProfile(station)); QVERIFY(sourceId>0);
        StationProfile other; other.uuid="other-station"; other.name="Other"; other.stationCallsign="ZZ0LOC";
        QVERIFY(targetDb.saveStationProfile(other)>0);
        const int targetId=int(targetDb.saveStationProfile(station)); QVERIFY(targetId>0); QVERIFY(targetId!=sourceId);
        QString error;
        QVERIFY2(saveGoalSelection(sourceDb,sourceId,{"DXCC","WAS"},&error),qPrintable(error));
        QVERIFY2(saveGoalSelectionForAccount(sourceDb,sourceId,"my-award",{"WAZ"},&error),qPrintable(error));
        QVERIFY2(saveGoalSelection(targetDb,targetId,{"IOTA"},&error),qPrintable(error));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        auto json=exportSettings(*src,sourceDb.stationProfiles(false),{});
        QVERIFY2(attachReportSettings(&json,sourceDb,&error),qPrintable(error));
        QVERIFY(!json.contains("my-award"));
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        QStringList kept;
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,dir.filePath("resources"),&kept),qPrintable(error));
        QCOMPARE(*loadGoalSelection(targetDb,targetId,&error),QStringList{"IOTA"});
        QCOMPARE(*loadGoalSelectionForAccount(targetDb,targetId,"my-award",&error),QStringList{"WAZ"});
        QCOMPARE(kept.size(),1);
        auto bad=QJsonDocument::fromJson(json).object(); auto rows=bad.value("qslSelections").toArray();
        rows.append(rows.first()); bad.insert("qslSelections",rows);
        QVERIFY(!stageImport(*dst,QJsonDocument(bad).toJson(),targetPath,false,&error));
    }
    void transferDatabaseStagesRollbackAndRetryAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::contestcomparison;
        using namespace decolog::core::qslplanner;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase source, target;
        QVERIFY(source.open(dir.filePath("source.sqlite"))); const auto path=dir.filePath("destination.sqlite"); QVERIFY(target.open(path));
        StationProfile station; station.uuid="source-profile"; station.name="Station"; station.stationCallsign="K1SRC";
        QVERIFY(source.saveStationProfile(station)>0);
        StationProfile local; local.uuid="local-profile"; local.name="Local"; local.stationCallsign="K1LOC";
        QVERIFY(target.saveStationProfile(local)>0);
        const QDate a(2025,11,1),b(2026,11,1);
        const auto goals=saveGoals(source.connection(),source.identity(),"CQ-WW-CW",a,a,b,b,20,30,0,0,0);
        QVERIFY2(goals.error.isEmpty(),qPrintable(goals.error)); QString error;
        QVERIFY2(saveRouteCost(source,"MGR1","D",{"2.50","EUR","estimate","",""},&error),qPrintable(error));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"destination.ini"));
        const auto sourceResources=dir.filePath("source-resources"),targetResources=dir.filePath("resources");
        QVERIFY(QDir().mkpath(sourceResources+"/dvk"));
        QByteArray wav(48,'\0'); wav.replace(0,4,"RIFF"); qToLittleEndian<quint32>(40,reinterpret_cast<uchar*>(wav.data()+4));
        wav.replace(8,8,"WAVEfmt "); qToLittleEndian<quint32>(16,reinterpret_cast<uchar*>(wav.data()+16));
        qToLittleEndian<quint16>(1,reinterpret_cast<uchar*>(wav.data()+20)); qToLittleEndian<quint16>(1,reinterpret_cast<uchar*>(wav.data()+22));
        qToLittleEndian<quint32>(8000,reinterpret_cast<uchar*>(wav.data()+24)); qToLittleEndian<quint32>(16000,reinterpret_cast<uchar*>(wav.data()+28));
        qToLittleEndian<quint16>(2,reinterpret_cast<uchar*>(wav.data()+32)); qToLittleEndian<quint16>(16,reinterpret_cast<uchar*>(wav.data()+34));
        wav.replace(36,4,"data"); qToLittleEndian<quint32>(4,reinterpret_cast<uchar*>(wav.data()+40));
        QFile recording(sourceResources+"/dvk/F1.wav"); QVERIFY(recording.open(QIODevice::WriteOnly)); QCOMPARE(recording.write(wav),qint64(wav.size())); recording.close();
        src->setValue("dvk/labels",QStringList{"Incoming"}); dst->setValue("dvk/labels",QStringList{"Local"});
        auto json=exportSettings(*src,source.stationProfiles(false),station.uuid);
        QVERIFY2(attachReportSettings(&json,source,&error),qPrintable(error));
        QVERIFY2(attachResources(&json,sourceResources,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,path,false,&error),qPrintable(error));
        QSqlQuery query(target.connection());
        QVERIFY(query.exec(QStringLiteral("CREATE TRIGGER reject_cost BEFORE INSERT ON app_setting WHEN NEW.key LIKE 'qslplanner.paper-cost.%' BEGIN SELECT RAISE(ABORT, 'synthetic failure'); END")));
        QVERIFY(!applyStagedImport(*dst,target,path,&error,dir.filePath("resources")));
        QVERIFY(dst->contains("settingsTransfer/pending")); QCOMPARE(target.stationProfiles(false).size(),1);
        QVERIFY(!QFileInfo::exists(targetResources+"/dvk/F1.wav"));
        QCOMPARE(dst->value("dvk/labels").toStringList().value(0),QString("Local"));
        const auto before=loadGoals(target.connection(),"CQ-WW-CW",a,a,b,b);
        QVERIFY2(before.error.isEmpty(),qPrintable(before.error)); QCOMPARE(before.a.target,0); QCOMPARE(before.b.target,0); QCOMPARE(before.generation,0);
        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER reject_cost")));
        QVERIFY2(applyStagedImport(*dst,target,path,&error,dir.filePath("resources")),qPrintable(error));
        QFile restored(targetResources+"/dvk/F1.wav"); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),wav);
        QCOMPARE(dst->value("dvk/labels").toStringList().value(0),QString("Incoming"));
        QCOMPARE(target.stationProfiles(false).size(),2);
        const auto after=loadGoals(target.connection(),"CQ-WW-CW",a,a,b,b);
        QVERIFY2(after.error.isEmpty(),qPrintable(after.error)); QCOMPARE(after.a.target,20); QCOMPARE(after.b.target,30);
        QCOMPARE(routeCost(target,"MGR1","D",&error)->amount,QString("2.50"));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
    }

    void transferFailureKeepsPendingAndRollsBackSelectionsAB()
    {
        using namespace decolog::core::settingstransfer;
        using namespace decolog::core::qslplanner;
        QTemporaryDir dir; LogDatabase db;
        const QString path=dir.filePath("target.sqlite"); QVERIFY(db.open(path));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        StationProfile supplied; supplied.uuid="supplied-station"; supplied.name="Supplied"; supplied.stationCallsign="K1SRC";
        auto root=QJsonDocument::fromJson(exportSettings(*src,{supplied},{})).object();
        src->setValue("ui/theme","Imported"); dst->setValue("ui/theme","Local");
        root.insert("portable",QJsonObject{{"ui/theme","Imported"}});
        root.insert("resources",QJsonObject{{"dvk/F1.wav",QString::fromLatin1(QByteArray("incoming").toBase64())},
                                            {"dvk/F2.wav",QString::fromLatin1(QByteArray("new-resource").toBase64())}});
        const QString resourceRoot=dir.filePath("resources"); QVERIFY(QDir().mkpath(resourceRoot+"/dvk"));
        QFile local(resourceRoot+"/dvk/F1.wav"); QVERIFY(local.open(QIODevice::WriteOnly)); QCOMPARE(local.write("local"),qint64(5)); local.close();
        root.insert("qslSelections",QJsonArray{
            QJsonObject{{"profileUuid",""},{"accountKey",""},{"goals",QJsonArray{"DXCC"}}},
            QJsonObject{{"profileUuid","missing-profile"},{"accountKey",""},{"goals",QJsonArray{"WAS"}}}});
        QString error;
        QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),path,false,&error),qPrintable(error));
        QVERIFY(!applyStagedImport(*dst,db,path,&error,resourceRoot));
        QVERIFY(error.contains("profile"));
        QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(!loadGoalSelection(db,0,&error).has_value());
        QCOMPARE(dst->value("ui/theme").toString(),QString("Local"));
        QVERIFY(local.open(QIODevice::ReadOnly)); QCOMPARE(local.readAll(),QByteArray("local")); local.close();
        QVERIFY(db.stationProfiles(false).isEmpty());
        QVERIFY(!QFile::exists(resourceRoot+"/dvk/F2.wav"));
        StationProfile missing; missing.uuid="missing-profile"; missing.name="Missing"; missing.stationCallsign="K1FIX";
        const int missingId=int(db.saveStationProfile(missing)); QVERIFY(missingId>0);
        QVERIFY2(applyStagedImport(*dst,db,path,&error,resourceRoot),qPrintable(error));
        QCOMPARE(db.stationProfiles(false).size(),2);
        QCOMPARE(*loadGoalSelection(db,0,&error),QStringList{"DXCC"});
        QCOMPARE(*loadGoalSelection(db,missingId,&error),QStringList{"WAS"});
        QCOMPARE(dst->value("ui/theme").toString(),QString("Imported"));
        QVERIFY(local.open(QIODevice::ReadOnly)); QCOMPARE(local.readAll(),QByteArray("local")); local.close();
        QFile added(resourceRoot+"/dvk/F2.wav"); QVERIFY(added.open(QIODevice::ReadOnly)); QCOMPARE(added.readAll(),QByteArray("new-resource"));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
    }
    void transferLogCommitFailureRestoresSettingsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path=dir.filePath("log.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        QSqlQuery query(db.connection());
        QVERIFY2(query.exec("PRAGMA foreign_keys=ON"),qPrintable(query.lastError().text()));
        QVERIFY2(query.exec("CREATE TABLE transfer_parent(id INTEGER PRIMARY KEY)"),qPrintable(query.lastError().text()));
        QVERIFY2(query.exec("CREATE TABLE transfer_child(parent INTEGER REFERENCES transfer_parent(id) DEFERRABLE INITIALLY DEFERRED)"),qPrintable(query.lastError().text()));
        QVERIFY2(query.exec("CREATE TRIGGER transfer_fail_commit AFTER INSERT ON station_profile BEGIN INSERT INTO transfer_child VALUES(1); END"),qPrintable(query.lastError().text()));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        src->setValue("ui/theme","Imported"); src->setValue("api/port",4521);
        src->setValue("n1mm/port",12060); src->setValue("udp/port",25001);
        src->setValue("udp/multicastGroup","239.1.2.3"); src->setValue("udp/forward","127.0.0.1:25002");
        src->setValue("decolink/enabled",false); src->setValue("decolink/port",54001);
        src->setValue("hamhublink/enabled",false); src->setValue("hamhublink/port",54002);
        dst->setValue("ui/theme","Local"); dst->sync();
        dst->setValue("udp/importedForward","127.0.0.1:26000");
        StationProfile station; station.uuid="commit-failure"; station.name="Station"; station.stationCallsign="K1AAA";
        QString error; auto json=exportSettings(*src,{station},station.uuid);
        const QString sourceRoot=dir.filePath("source-resources"),targetRoot=dir.filePath("target-resources");
        QVERIFY(QDir().mkpath(sourceRoot+"/dvk")); QFile voice(sourceRoot+"/dvk/F1.wav");
        QVERIFY(voice.open(QIODevice::WriteOnly)); QCOMPARE(voice.write(QByteArray(64,'x')),qint64(64)); voice.close();
        QVERIFY2(attachResources(&json,sourceRoot,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,path,true,&error),qPrintable(error));
        QVERIFY(!applyStagedImport(*dst,db,path,&error,targetRoot));
        QCOMPARE(error,QString("Cannot finish log settings import"));
        QCOMPARE(dst->value("ui/theme").toString(),QString("Local"));
        const QStringList proposed{"api/importedPort","n1mm/importedPort","udp/importedPort",
            "udp/importedMulticastGroup","decolink/importedEnabled","decolink/importedPort",
            "hamhublink/importedEnabled","hamhublink/importedPort"};
        for (const auto& key : proposed) QVERIFY2(!dst->contains(key),qPrintable(key));
        QCOMPARE(dst->value("udp/importedForward").toString(),QString("127.0.0.1:26000"));
        QVERIFY(dst->value("dvk/transferReview").toBool());
        QVERIFY(!QFile::exists(targetRoot+"/dvk/F1.wav"));
        QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(db.stationProfiles(false).isEmpty());
        QSettings reopened(dir.filePath("target.ini"),QSettings::IniFormat);
        QCOMPARE(reopened.value("ui/theme").toString(),QString("Local"));
        QVERIFY(query.exec("DROP TRIGGER transfer_fail_commit"));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,targetRoot),qPrintable(error));
        QCOMPARE(dst->value("ui/theme").toString(),QString("Imported"));
        QCOMPARE(dst->value("api/importedPort").toInt(),4521);
        for (const auto& key : proposed) QVERIFY2(dst->contains(key),qPrintable(key));
        QCOMPARE(dst->value("udp/importedForward").toString(),QString("127.0.0.1:26000"));
        QVERIFY(!dst->value("dvk/transferReview",false).toBool());
        QVERIFY(QFile::exists(targetRoot+"/dvk/F1.wav"));
        QCOMPARE(db.stationProfiles(false).size(),1);
        QVERIFY(!dst->contains("settingsTransfer/pending"));
    }
    void transferSettingsWriteFailureKeepsPendingAB()
    {
#ifndef Q_OS_UNIX
        QSKIP("permission fixture requires POSIX file permissions");
#else
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto settingsDir=dir.filePath("settings"); QVERIFY(QDir().mkpath(settingsDir));
        const auto settingsPath=QDir(settingsDir).filePath("destination.ini");
        const auto logPath=dir.filePath("log.sqlite"); LogDatabase db; QVERIFY(db.open(logPath));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini"));
        StationProfile station; station.uuid="sync-test"; station.name="Station"; station.stationCallsign="K1AAA";
        auto json=exportSettings(*src,{station},station.uuid); QString error;
        const auto sourceResources=dir.filePath("source-resources"),targetResources=dir.filePath("resources");
        QVERIFY(QDir().mkpath(sourceResources+"/dvk"));
        const QByteArray recording(64,'x'); QFile voice(sourceResources+"/dvk/F1.wav");
        QVERIFY(voice.open(QIODevice::WriteOnly)); QCOMPARE(voice.write(recording),qint64(recording.size())); voice.close();
        QFile incomingConflict(sourceResources+"/dvk/F2.wav"); QVERIFY(incomingConflict.open(QIODevice::WriteOnly));
        QCOMPARE(incomingConflict.write(QByteArray(64,'i')),qint64(64)); incomingConflict.close();
        QVERIFY(QDir().mkpath(targetResources+"/dvk")); const QByteArray localRecording(64,'l');
        QFile localVoice(targetResources+"/dvk/F2.wav"); QVERIFY(localVoice.open(QIODevice::WriteOnly));
        QCOMPARE(localVoice.write(localRecording),qint64(localRecording.size())); localVoice.close();
        QVERIFY2(attachResources(&json,sourceResources,&error),qPrintable(error));
        auto dst=std::make_unique<QSettings>(settingsPath,QSettings::IniFormat);
        StationProfile local; local.uuid="local"; local.name="Local"; local.stationCallsign="K1LOC";
        const auto localId=db.saveStationProfile(local); QVERIFY(localId>0);
        dst->setValue("station/activeProfile",localId); dst->sync();
        QVERIFY2(stageImport(*dst,json,logPath,false,&error),qPrintable(error));
        QVERIFY(dst->contains("settingsTransfer/pending"));
        const auto restore=qScopeGuard([&] { QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner); QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner); });
        QVERIFY(QFile::setPermissions(settingsPath,QFileDevice::ReadOwner));
        QVERIFY(QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::ExeOwner));
        QVERIFY(!applyStagedImport(*dst,db,logPath,&error,dir.filePath("resources")));
        QVERIFY(error.contains("Could not apply settings")); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(!QFileInfo::exists(targetResources+"/dvk/F1.wav"));
        QVERIFY(localVoice.open(QIODevice::ReadOnly)); QCOMPARE(localVoice.readAll(),localRecording); localVoice.close();
        QCOMPARE(db.stationProfiles(false).size(),1);
        QCOMPARE(dst->value("station/activeProfile").toLongLong(),localId);
        QVERIFY(QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QVERIFY(QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner));
        dst.reset();
        QSettings retry(settingsPath,QSettings::IniFormat); retry.sync(); QVERIFY(retry.contains("settingsTransfer/pending"));
        QVERIFY2(applyStagedImport(retry,db,logPath,&error,dir.filePath("resources")),qPrintable(error));
        QFile restored(targetResources+"/dvk/F1.wav"); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),recording);
        QVERIFY(localVoice.open(QIODevice::ReadOnly)); QCOMPARE(localVoice.readAll(),localRecording); localVoice.close();
        QVERIFY(!retry.contains("settingsTransfer/pending")); QCOMPARE(db.stationProfiles(false).size(),2);
        QVERIFY(retry.value("station/activeProfile").toLongLong()!=localId);
#endif
    }
    void transferVoiceReviewSurvivesFailureAndCancelAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto log=dir.filePath("log.sqlite"),sourceRoot=dir.filePath("source"),targetRoot=dir.filePath("target");
        QVERIFY(db.open(log)); QVERIFY(QDir().mkpath(sourceRoot+"/dvk"));
        QFile sourceVoice(sourceRoot+"/dvk/F1.wav"); QVERIFY(sourceVoice.open(QIODevice::WriteOnly));
        QCOMPARE(sourceVoice.write(QByteArray(64,'x')),qint64(64)); sourceVoice.close();
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        auto json=exportSettings(*src); QString error; QVERIFY2(attachResources(&json,sourceRoot,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,log,false,&error),qPrintable(error));
        QVERIFY(QDir().mkpath(targetRoot+"/dvk/F1.wav"));
        QVERIFY(!applyStagedImport(*dst,db,log,&error,targetRoot));
        QVERIFY(dst->value("dvk/transferReview").toBool()); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(QDir().rmdir(targetRoot+"/dvk/F1.wav"));
        QVERIFY2(applyStagedImport(*dst,db,log,&error,targetRoot),qPrintable(error));
        QVERIFY(!dst->value("dvk/transferReview",false).toBool());
        QVERIFY(QFile::remove(targetRoot+"/dvk/F1.wav"));
        QVERIFY2(stageImport(*dst,json,log,false,&error),qPrintable(error));
        QVERIFY(QDir().mkpath(targetRoot+"/dvk/F1.wav"));
        QVERIFY(!applyStagedImport(*dst,db,log,&error,targetRoot));
        QVERIFY2(cancelStagedImport(*dst,&error),qPrintable(error)); QVERIFY(dst->value("dvk/transferReview").toBool());
        QVERIFY(QDir().rmdir(targetRoot+"/dvk/F1.wav"));
        QVERIFY2(stageImport(*dst,json,log,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,log,&error,targetRoot),qPrintable(error));
        QVERIFY(dst->value("dvk/transferReview",false).toBool());
        QVERIFY(dst->value("dvk/transferReviewCanceled",false).toBool());
        QVERIFY(!exportSettings(*dst).contains("dvk/transferReview"));
    }
    void transferVoiceReviewClearWriteFailureAB()
    {
#ifndef Q_OS_UNIX
        QSKIP("permission fixture requires POSIX file permissions");
#else
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto settingsPath=dir.filePath("settings.ini");
        auto settings=std::make_unique<QSettings>(settingsPath,QSettings::IniFormat);
        settings->setValue("dvk/transferReview",true); settings->sync();
        const auto restore=qScopeGuard([&] { QFile::setPermissions(dir.path(),QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner); QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner); });
        QVERIFY(QFile::setPermissions(settingsPath,QFileDevice::ReadOwner));
        QVERIFY(QFile::setPermissions(dir.path(),QFileDevice::ReadOwner|QFileDevice::ExeOwner));
        QString error; QVERIFY(!clearVoiceReviewAfterImport(*settings,&error));
        QVERIFY(settings->value("dvk/transferReview").toBool());
        QVERIFY(QFile::setPermissions(dir.path(),QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QVERIFY(QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner));
        settings.reset(); QSettings retry(settingsPath,QSettings::IniFormat); retry.sync();
        QVERIFY(retry.value("dvk/transferReview").toBool());
        QVERIFY2(clearVoiceReviewAfterImport(retry,&error),qPrintable(error));
        QVERIFY(!retry.value("dvk/transferReview",false).toBool());
#endif
    }
    void transferInterruptedSelectionsRecoverAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto logPath=dir.filePath("log.sqlite"), settingsPath=dir.filePath("settings.ini"); QVERIFY(db.open(logPath));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")); QString error;
        const QVariantMap localFilters{{"Local",QVariantMap{{"profile",qint64(42)},{"text","K1AAA"}}}};
        {
            QSettings settings(settingsPath,QSettings::IniFormat); settings.setValue("station/activeProfile",qint64(42));
            settings.setValue("layout/savedFilters",localFilters);
            QVERIFY2(stageImport(settings,exportSettings(*src),logPath,false,&error),qPrintable(error));
            settings.setValue("settingsTransfer/selectionRecovery",QVariantMap{{"stationPresent",true},{"stationValue",qint64(42)},{"awardPresent",false},{"filtersPresent",true},{"filtersValue",localFilters},
                {"reviewSnapshot",QVariantMap{{"udp/importedForward","127.0.0.1:26000"}}}});
            settings.setValue("station/activeProfile",qint64(123)); settings.setValue("awards/profile",qint64(456));
            settings.setValue("api/importedPort",4521); settings.setValue("udp/importedForward","127.0.0.1:25002");
            settings.setValue("layout/savedFilters",QVariantMap{{"Imported",QVariantMap{{"profile",qint64(123)}}}}); settings.sync();
        }
        QSettings restarted(settingsPath,QSettings::IniFormat);
        QVERIFY2(recoverPendingProfileSelections(restarted,&error),qPrintable(error));
        QCOMPARE(restarted.value("station/activeProfile").toLongLong(),qint64(42));
        QVERIFY(!restarted.contains("awards/profile")); QVERIFY(!restarted.contains("settingsTransfer/selectionRecovery"));
        QCOMPARE(restarted.value("layout/savedFilters").toMap(),localFilters);
        QVERIFY(!restarted.contains("api/importedPort"));
        QCOMPARE(restarted.value("udp/importedForward").toString(),QString("127.0.0.1:26000"));
        QVERIFY(restarted.contains("settingsTransfer/pending"));
        // Recovery records written by the previous version must not erase filters.
        restarted.setValue("settingsTransfer/selectionRecovery",QVariantMap{{"stationPresent",true},{"stationValue",qint64(42)},{"awardPresent",false}});
        QVERIFY2(recoverPendingProfileSelections(restarted,&error),qPrintable(error));
        QCOMPARE(restarted.value("layout/savedFilters").toMap(),localFilters);
        QCOMPARE(restarted.value("udp/importedForward").toString(),QString("127.0.0.1:26000"));
        restarted.setValue("settingsTransfer/selectionRecovery",QVariantMap{{"stationPresent",true},{"stationValue",qint64(999)},
            {"awardPresent",false},{"reviewSnapshot",QVariantMap{{"ui/theme","unexpected"}}}});
        QVERIFY(!recoverPendingProfileSelections(restarted,&error));
        QCOMPARE(restarted.value("station/activeProfile").toLongLong(),qint64(42));
        QVERIFY(restarted.contains("settingsTransfer/selectionRecovery"));
        restarted.setValue("settingsTransfer/selectionRecovery",QVariantMap{{"stationPresent",true},{"stationValue",qint64(999)},
            {"awardPresent",false},{"settingsSnapshot",QVariantMap{{"credentials/example/secret","synthetic"}}}});
        QVERIFY(!recoverPendingProfileSelections(restarted,&error));
        QCOMPARE(restarted.value("station/activeProfile").toLongLong(),qint64(42));
        QVERIFY(!restarted.contains("credentials/example/secret"));
        restarted.remove("settingsTransfer/selectionRecovery");
        QVERIFY2(applyStagedImport(restarted,db,logPath,&error,dir.filePath("resources")),qPrintable(error));
        QVERIFY(!restarted.contains("settingsTransfer/pending"));
        QVERIFY2(stageImport(restarted,exportSettings(*src),logPath,false,&error),qPrintable(error));
        restarted.remove("layout/savedFilters");
        restarted.setValue("settingsTransfer/selectionRecovery",QVariantMap{{"stationPresent",true},{"stationValue",qint64(42)},{"awardPresent",false},{"filtersPresent",false}});
        restarted.setValue("layout/savedFilters",QVariantMap{{"Stale",QVariantMap{{"profile",qint64(999)}}}});
        restarted.setValue("station/activeProfile",qint64(999)); restarted.sync();
        QVERIFY2(cancelStagedImport(restarted,&error),qPrintable(error));
        QCOMPARE(restarted.value("station/activeProfile").toLongLong(),qint64(42));
        QVERIFY(!restarted.contains("layout/savedFilters"));
        QVERIFY(!restarted.contains("settingsTransfer/pending"));
    }

    void transferRecoveryNativeSettingsRoundTripAB()
    {
#ifndef Q_OS_MACOS
        QSKIP("native plist comparison requires macOS");
#else
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto run=[&](QSettings::Format format,const QString& path) {
            {
                QSettings settings(path,format);
                settings.setValue("ui/theme","Imported"); settings.setValue("rig/port",4521);
                settings.setValue("ui/language","it"); settings.setValue("credentials/synthetic/secret","synthetic");
                settings.setValue("settingsTransfer/selectionRecovery",QVariantMap{
                    {"stationPresent",true},{"stationValue",qint64(42)},{"awardPresent",false},
                    {"settingsSnapshot",QVariantMap{{"ui/theme","Local"}}},
                    {"settingsSnapshotKeys",QStringList{"ui/theme","rig/port"}},
                    {"reviewSnapshot",QVariantMap{{"udp/importedForward","127.0.0.1:26000"}}}});
                settings.setValue("api/importedPort",4521); settings.sync();
                if (settings.status()!=QSettings::NoError) return QVariantMap{{"error","write"}};
            }
            QSettings reopened(path,format); reopened.sync(); QString error;
            if (!recoverPendingProfileSelections(reopened,&error)) return QVariantMap{{"error",error}};
            reopened.sync();
            return QVariantMap{{"theme",reopened.value("ui/theme")},{"portPresent",reopened.contains("rig/port")},
                {"language",reopened.value("ui/language")},{"secret",reopened.value("credentials/synthetic/secret")},
                {"forward",reopened.value("udp/importedForward")},{"apiPresent",reopened.contains("api/importedPort")},
                {"station",reopened.value("station/activeProfile")},{"recoveryPresent",reopened.contains("settingsTransfer/selectionRecovery")}};
        };
        const auto ini=run(QSettings::IniFormat,dir.filePath("recovery.ini"));
        const auto native=run(QSettings::NativeFormat,dir.filePath("recovery.plist"));
        QCOMPARE(native,ini);
        QCOMPARE(native.value("theme").toString(),QString("Local"));
        QVERIFY(!native.value("portPresent").toBool()); QCOMPARE(native.value("language").toString(),QString("it"));
        QCOMPARE(native.value("secret").toString(),QString("synthetic"));
        QCOMPARE(native.value("forward").toString(),QString("127.0.0.1:26000"));
        QVERIFY(!native.value("apiPresent").toBool()); QCOMPARE(native.value("station").toLongLong(),qint64(42));
        QVERIFY(!native.value("recoveryPresent").toBool());
#endif
    }
    void transferStageAndCancelWriteFailureAB()
    {
#ifndef Q_OS_UNIX
        QSKIP("permission fixture requires POSIX file permissions");
#else
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto settingsDir=dir.filePath("settings"); QVERIFY(QDir().mkpath(settingsDir));
        const auto settingsPath=QDir(settingsDir).filePath("destination.ini"); const auto logPath=dir.filePath("log.sqlite");
        LogDatabase db; QVERIFY(db.open(logPath)); QScopedPointer<QSettings> src(fresh(dir,"source.ini"));
        src->setValue("ui/theme","Imported"); const auto json=exportSettings(*src); QString error;
        auto dst=std::make_unique<QSettings>(settingsPath,QSettings::IniFormat); dst->setValue("ui/theme","Local"); dst->sync();
        const auto restore=qScopeGuard([&] { QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner); QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner); });
        const auto locked=[&](bool on) {
            return QFile::setPermissions(settingsPath,on ? QFileDevice::ReadOwner : QFileDevice::ReadOwner|QFileDevice::WriteOwner)
                && QFile::setPermissions(settingsDir,on ? QFileDevice::ReadOwner|QFileDevice::ExeOwner : QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);
        };
        QVERIFY(locked(true)); QVERIFY(!stageImport(*dst,json,logPath,false,&error));
        QVERIFY(!dst->contains("settingsTransfer/pending")); QCOMPARE(dst->value("ui/theme").toString(),QString("Local"));
        QVERIFY(locked(false)); dst.reset(); dst=std::make_unique<QSettings>(settingsPath,QSettings::IniFormat); dst->sync();
        QVERIFY(!dst->contains("settingsTransfer/pending")); QVERIFY2(stageImport(*dst,json,logPath,false,&error),qPrintable(error));
        QVERIFY(locked(true)); QVERIFY(!cancelStagedImport(*dst,&error)); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(locked(false)); dst.reset(); dst=std::make_unique<QSettings>(settingsPath,QSettings::IniFormat); dst->sync();
        QVERIFY(dst->contains("settingsTransfer/pending")); QVERIFY2(cancelStagedImport(*dst,&error),qPrintable(error));
        QVERIFY(!dst->contains("settingsTransfer/pending"));
#endif
    }
    void transferDeletedActiveProfileStopsBeforeWritesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; const auto path=dir.filePath("log.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        StationProfile station; station.uuid="deleted-profile"; station.name="Station"; station.stationCallsign="K1DEL";
        const auto id=db.saveStationProfile(station); QVERIFY(id>0); QVERIFY(db.deleteStationProfile(id));
        QScopedPointer<QSettings> src(fresh(dir,"source.ini")),dst(fresh(dir,"target.ini"));
        auto root=QJsonDocument::fromJson(exportSettings(*src,{station},station.uuid)).object();
        root.insert("resources",QJsonObject{{"dvk/F2.wav",QString::fromLatin1(QByteArray("new-resource").toBase64())}});
        QString error; QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),path,false,&error),qPrintable(error));
        const auto resources=dir.filePath("resources");
        QVERIFY(!applyStagedImport(*dst,db,path,&error,resources)); QVERIFY(error.contains("profile"));
        QVERIFY(!QFile::exists(resources+"/dvk/F2.wav")); QVERIFY(db.stationProfiles(false).isEmpty());
        QVERIFY(dst->contains("settingsTransfer/pending"));
    }
    void transferDeletedAwardProfileStopsBeforeWritesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; const auto path=dir.filePath("award.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        StationProfile station; station.uuid="deleted-award-profile"; station.name="Station"; station.stationCallsign="K1DEL";
        const auto id=db.saveStationProfile(station); QVERIFY(id>0); QVERIFY(db.deleteStationProfile(id));
        QScopedPointer<QSettings> src(fresh(dir,"award-source.ini")),dst(fresh(dir,"award-target.ini"));
        dst->setValue("awards/profile",123); dst->setValue("ui/language","it"); src->setValue("ui/language","en");
        auto root=QJsonDocument::fromJson(exportSettings(*src,{station},{})).object();
        root.insert("awardProfileUuid",station.uuid);
        root.insert("resources",QJsonObject{{"dvk/F2.wav",QString::fromLatin1(QByteArray("new-resource").toBase64())}});
        QString error; QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),path,false,&error),qPrintable(error));
        const auto resources=dir.filePath("award-resources");
        QVERIFY(!applyStagedImport(*dst,db,path,&error,resources)); QVERIFY(error.contains("Award station profile"));
        QCOMPARE(dst->value("awards/profile").toInt(),123); QCOMPARE(dst->value("ui/language").toString(),QString("it"));
        QVERIFY(!QFile::exists(resources+"/dvk/F2.wav")); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY2(cancelStagedImport(*dst,&error),qPrintable(error));
        root.insert("awardProfileUuid",QString());
        QVERIFY2(stageImport(*dst,QJsonDocument(root).toJson(),path,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,db,path,&error,resources),qPrintable(error));
        QCOMPARE(dst->value("awards/profile").toInt(),0); QCOMPARE(dst->value("ui/language").toString(),QString("en"));
        QVERIFY(QFile::exists(resources+"/dvk/F2.wav"));
    }
    void transferQsoCandidateSuggestionsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase source,destination;
        QVERIFY(source.open(dir.filePath("suggest-source.sqlite")));
        QVERIFY(destination.open(dir.filePath("suggest-target.sqlite")));
        const AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},
            {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","EA5IL"}};
        auto sourceQso=source.insertQso(qso,"fixture"); QVERIFY(sourceQso.id>0);
        QVERIFY(destination.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},
            {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","EA5IL"}},"fixture").id>0);
        QSqlQuery bulk(destination.connection());
        QVERIFY2(bulk.exec("WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<1001) "
            "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at) "
            "SELECT printf('bulk-%d',i),'K1AAA','2025-01-01T00:00:00Z','20m','CW','2025-01-01T00:00:00Z','2025-01-01T00:00:00Z' FROM n"),qPrintable(bulk.lastError().text()));
        auto candidate=destination.insertQso(qso,"fixture"); QVERIFY(candidate.id>0);
        QVERIFY(candidate.id>1000);
        QsoReferenceIdentity identity; QString error;
        QVERIFY2(qsoReferenceIdentity(source,sourceQso.id,&identity,&error),qPrintable(error));
        QList<qint64> ids;
        QVERIFY2(suggestQsoReferenceCandidates(destination,identity,&ids,&error),qPrintable(error));
        QCOMPARE(ids,QList<qint64>{candidate.id});
        QSqlQuery offset(destination.connection());
        offset.prepare("UPDATE qso SET qso_datetime_on=? WHERE id=?");
        offset.addBindValue("2026-10-02T00:00:00+12:00"); offset.addBindValue(candidate.id); QVERIFY(offset.exec());
        QVERIFY2(suggestQsoReferenceCandidates(destination,identity,&ids,&error),qPrintable(error));
        QCOMPARE(ids,QList<qint64>{candidate.id});
        auto different=identity; different.stationCall="OTHER";
        QVERIFY2(suggestQsoReferenceCandidates(destination,different,&ids,&error),qPrintable(error)); QVERIFY(ids.isEmpty());
        different=identity; different.time="120001";
        QVERIFY2(suggestQsoReferenceCandidates(destination,different,&ids,&error),qPrintable(error)); QVERIFY(ids.isEmpty());
        different=identity; different.stationCall.clear(); ids={42};
        QVERIFY(!suggestQsoReferenceCandidates(destination,different,&ids,&error)); QCOMPARE(ids,QList<qint64>{42});
        auto duplicate=destination.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261001"},{"TIME_ON","1300"},
            {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","EA5IL"}},"fixture"); QVERIFY(duplicate.id>0);
        QVERIFY(duplicate.id!=candidate.id);
        QSqlQuery update(destination.connection());
        update.prepare("UPDATE qso SET qso_datetime_on=(SELECT qso_datetime_on FROM qso WHERE id=?) WHERE id=?");
        update.addBindValue(candidate.id); update.addBindValue(duplicate.id); QVERIFY(update.exec());
        const auto firstRecord=destination.record(candidate.id), duplicateRecord=destination.record(duplicate.id);
        QVERIFY(firstRecord && duplicateRecord);
        QCOMPARE(duplicateRecord->value("TIME_ON"),firstRecord->value("TIME_ON"));
        QCOMPARE(duplicateRecord->value("STATION_CALLSIGN"),firstRecord->value("STATION_CALLSIGN"));
        QVERIFY2(suggestQsoReferenceCandidates(destination,identity,&ids,&error),qPrintable(error));
        QCOMPARE(ids,QList<qint64>({candidate.id,duplicate.id}));
        QVERIFY(destination.softDeleteQso(duplicate.id));
        QVERIFY(destination.softDeleteQso(candidate.id));
        QVERIFY2(suggestQsoReferenceCandidates(destination,identity,&ids,&error),qPrintable(error)); QVERIFY(ids.isEmpty());
    }

    void transferManyQsoSuggestionsAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase source,destination;
        QVERIFY(source.open(dir.filePath("many-source.sqlite")));
        const auto path=dir.filePath("many-target.sqlite"); QVERIFY(destination.open(path));
        awards::AwardClaim claim; claim.id="many-claim"; claim.awardId="DXCC"; claim.ruleVersion="v1";
        claim.createdAt=QDateTime::currentDateTimeUtc();
        for (int i=0;i<101;++i) {
            const AdifRecord qso{{"CALL",QStringLiteral("K1A%1").arg(i)},{"QSO_DATE","20261001"},
                {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","EA5IL"}};
            const auto a=source.insertQso(qso,"fixture"), b=destination.insertQso(qso,"fixture");
            QVERIFY(a.id>0 && b.id>0); claim.qsoIds.append(a.id);
        }
        QString error; QVERIFY(awards::AwardClaimStore::save(source,{claim},&error));
        QScopedPointer<QSettings> src(fresh(dir,"many-source.ini")),dst(fresh(dir,"many-target.ini"));
        auto data=exportSettings(*src); QVERIFY2(attachReportSettings(&data,source,&error),qPrintable(error));
        QVariantMap preview; QVERIFY2(previewAwardClaims(data,destination,&preview,&error),qPrintable(error));
        const auto choices=preview.value("choices").toList(); QCOMPARE(choices.size(),101);
        QVariantMap approved;
        for (const auto& value : choices) {
            const auto row=value.toMap(); const auto candidates=row.value("candidates").toList();
            QCOMPARE(candidates.size(),1);
            approved.insert(row.value("sourceUuid").toString(),candidates.first().toMap().value("uuid"));
        }
        QVERIFY2(stageImport(*dst,data,path,false,&error,approved),qPrintable(error));
        QVERIFY2(applyStagedImport(*dst,destination,path,&error,dir.filePath("many-resources")),qPrintable(error));
        const auto imported=awards::AwardClaimStore::load(destination,&error);
        QCOMPARE(imported.size(),1); QCOMPARE(imported.first().qsoIds.size(),101);
    }

    void transferQsoSuggestionsInFileAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase srcDb,dstDb;
        QVERIFY(srcDb.open(dir.filePath("suggest-file-source.sqlite")));
        const auto path=dir.filePath("suggest-file-target.sqlite"); QVERIFY(dstDb.open(path));
        const AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},
            {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","EA5IL"}};
        auto source=srcDb.insertQso(qso,"fixture"), target=dstDb.insertQso(qso,"fixture");
        QVERIFY(source.id>0 && target.id>0);
        awards::AwardClaim claim; claim.id="suggest-claim"; claim.awardId="DXCC"; claim.ruleVersion="v1";
        claim.createdAt=QDateTime::currentDateTimeUtc(); claim.qsoIds={source.id};
        QString error; QVERIFY(awards::AwardClaimStore::save(srcDb,{claim},&error));
        QScopedPointer<QSettings> src(fresh(dir,"suggest-file-source.ini")),dst(fresh(dir,"suggest-file-target.ini"));
        auto data=exportSettings(*src); QVERIFY2(attachReportSettings(&data,srcDb,&error),qPrintable(error));
        auto root=QJsonDocument::fromJson(data).object();
        QCOMPARE(root.value("qsoReferenceIdentities").toObject().size(),1);
        QVariantMap preview; QVERIFY2(previewAwardClaims(data,dstDb,&preview,&error),qPrintable(error));
        QCOMPARE(preview.value("missing").toStringList(),QStringList{"suggest-claim"});
        QCOMPARE(preview.value("suggestions").toStringList().size(),1);
        QVERIFY(preview.value("suggestions").toStringList().first().contains("K1AAA"));
        const auto choices=preview.value("choices").toList(); QCOMPARE(choices.size(),1);
        const auto choice=choices.first().toMap(); QCOMPARE(choice.value("sourceUuid").toString(),srcDb.meta(source.id)->uuid);
        QCOMPARE(choice.value("candidates").toList().size(),1);
        QCOMPARE(choice.value("candidates").toList().first().toMap().value("uuid").toString(),dstDb.meta(target.id)->uuid);
        const auto fixtureRoot=qEnvironmentVariable("DECODXLOG_TEST_QSO_MATCH_FIXTURE");
        if (!fixtureRoot.isEmpty()) {
            QVERIFY(QDir().mkpath(fixtureRoot));
            QSqlQuery checkpoint(dstDb.connection()); QVERIFY(checkpoint.exec("PRAGMA wal_checkpoint(FULL)"));
            QVERIFY(QFile::copy(path,QDir(fixtureRoot).filePath("target.sqlite")));
            QFile file(QDir(fixtureRoot).filePath("transfer.json")); QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data),qint64(data.size())); file.close();
        }
        QSqlQuery duplicates(dstDb.connection());
        duplicates.prepare("WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<31) "
            "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,submode,adif_extra,created_at,updated_at) "
            "SELECT printf('ambiguous-%d',i),q.call,q.qso_datetime_on,q.band,q.mode,q.submode,q.adif_extra,q.created_at,q.updated_at "
            "FROM n CROSS JOIN qso q WHERE q.id=?");
        duplicates.addBindValue(target.id); QVERIFY2(duplicates.exec(),qPrintable(duplicates.lastError().text()));
        QVERIFY2(previewAwardClaims(data,dstDb,&preview,&error),qPrintable(error));
        const auto multiple=preview.value("choices").toList(); QCOMPARE(multiple.size(),1);
        QCOMPARE(multiple.first().toMap().value("candidates").toList().size(),32);
        QVERIFY2(stageImport(*dst,data,path,false,&error),qPrintable(error));
        const auto staged=QJsonDocument::fromJson(dst->value("settingsTransfer/pending").toByteArray()).object();
        QCOMPARE(staged.value("qsoReferenceIdentities").toObject(),root.value("qsoReferenceIdentities").toObject());
        const auto targetUuid=dstDb.meta(target.id)->uuid; QStringList kept;
        QVERIFY2(applyStagedImport(*dst,dstDb,path,&error,dir.filePath("suggest-resources"),&kept),qPrintable(error));
        QVERIFY(kept.contains("award-claim-unmatched/suggest-claim"));
        QVERIFY(awards::AwardClaimStore::load(dstDb,&error).isEmpty());
        QCOMPARE(dstDb.meta(target.id)->uuid,targetUuid);
        const auto sourceUuid=srcDb.meta(source.id)->uuid;
        QVERIFY2(stageImport(*dst,data,path,false,&error,{{sourceUuid,targetUuid}}),qPrintable(error));
        QSqlQuery change(dstDb.connection());
        change.prepare("UPDATE qso SET call=? WHERE id=?"); change.addBindValue("K1CHANGED"); change.addBindValue(target.id); QVERIFY(change.exec());
        QVERIFY(!applyStagedImport(*dst,dstDb,path,&error,dir.filePath("suggest-resources"),&kept));
        QVERIFY(error.contains("no longer")); QVERIFY(dst->contains("settingsTransfer/pending"));
        change.prepare("UPDATE qso SET call=? WHERE id=?"); change.addBindValue("K1AAA"); change.addBindValue(target.id); QVERIFY(change.exec());
        QVERIFY2(applyStagedImport(*dst,dstDb,path,&error,dir.filePath("suggest-resources"),&kept),qPrintable(error));
        const auto imported=awards::AwardClaimStore::load(dstDb,&error);
        QCOMPARE(imported.size(),1); QCOMPARE(imported.first().qsoIds,QList<qint64>{target.id});
        QCOMPARE(dstDb.meta(target.id)->uuid,targetUuid);
        auto forged=root; auto identities=forged.value("qsoReferenceIdentities").toObject();
        identities.insert("unreferenced",identities.begin().value()); forged.insert("qsoReferenceIdentities",identities);
        QVERIFY(!previewAwardClaims(QJsonDocument(forged).toJson(),dstDb,&preview,&error));
        QVERIFY(!stageImport(*dst,QJsonDocument(forged).toJson(),path,false,&error));
        root.remove("qsoReferenceIdentities");
        QVERIFY2(previewAwardClaims(QJsonDocument(root).toJson(),dstDb,&preview,&error),qPrintable(error));
        QVERIFY(preview.value("suggestions").toStringList().isEmpty());
    }

    void transferQsoIdentityAcrossIndependentLogsAB()
    {
        QTemporaryDir dir; LogDatabase source,destination;
        QVERIFY(source.open(dir.filePath("identity-source.sqlite")));
        QVERIFY(destination.open(dir.filePath("identity-target.sqlite")));
        const AdifRecord wanted{{"CALL","K1AAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        const AdifRecord other{{"CALL","K1BBB"},{"QSO_DATE","20261001"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}};
        const auto a=source.insertQso(wanted,"fixture"); const auto unrelated=destination.insertQso(other,"fixture");
        const auto b=destination.insertQso(wanted,"fixture"); QVERIFY(a.id>0); QVERIFY(b.id>0);
        QCOMPARE(a.id,unrelated.id); QVERIFY(a.id!=b.id);
        const auto am=source.meta(a.id), bm=destination.meta(b.id); QVERIFY(am.has_value()); QVERIFY(bm.has_value());
        QVERIFY(!am->uuid.isEmpty()); QVERIFY(!bm->uuid.isEmpty()); QVERIFY(am->uuid!=bm->uuid);
        QCOMPARE(destination.idForUuid(am->uuid),qint64(0)); QCOMPARE(destination.idForUuid(bm->uuid),b.id);
        const auto sameRow=destination.record(a.id); QVERIFY(sameRow.has_value()); QCOMPARE(sameRow->value("CALL"),QString("K1BBB"));
        const auto matching=destination.record(b.id); QVERIFY(matching.has_value()); QCOMPARE(matching->value("CALL"),QString("K1AAA"));
        using namespace decolog::core::settingstransfer;
        QString error; QStringList uuids; QList<qint64> ids{999};
        QVERIFY2(exportQsoReferences(source,{a.id},&uuids,&error),qPrintable(error)); QCOMPARE(uuids,QStringList{am->uuid});
        QVERIFY(!resolveQsoReferences(destination,uuids,&ids,&error)); QCOMPARE(ids,QList<qint64>{999});
        QVERIFY(destination.adoptUuid(b.id,am->uuid));
        QVERIFY2(resolveQsoReferences(destination,uuids,&ids,&error),qPrintable(error)); QCOMPARE(ids,QList<qint64>{b.id});
        QVERIFY(!resolveQsoReferences(destination,{am->uuid,am->uuid},&ids,&error)); QCOMPARE(ids,QList<qint64>{b.id});
        QVERIFY(destination.softDeleteQso(b.id));
        QVERIFY(!resolveQsoReferences(destination,uuids,&ids,&error)); QCOMPARE(ids,QList<qint64>{b.id});
        QVERIFY(!exportQsoReferences(destination,{b.id},&uuids,&error)); QCOMPARE(uuids,QStringList{am->uuid});
    }
    void transferAwardClaimsByQsoUuidAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase srcDb,dstDb;
        QVERIFY(srcDb.open(dir.filePath("claim-source.sqlite"))); const auto path=dir.filePath("claim-target.sqlite"); QVERIFY(dstDb.open(path));
        const AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        auto source=srcDb.insertQso(qso,"fixture"); QVERIFY(source.id>0);
        QVERIFY(dstDb.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20261001"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        auto target=dstDb.insertQso(qso,"fixture"); QVERIFY(target.id>0); QVERIFY(source.id!=target.id);
        awards::AwardClaim claim; claim.id="claim-one"; claim.awardId="DXCC"; claim.ruleVersion="v1";
        claim.createdAt=QDateTime::currentDateTimeUtc(); claim.qsoIds={source.id}; claim.creditedQsoIds={source.id};
        QString error; QVERIFY(awards::AwardClaimStore::save(srcDb,{claim},&error));
        QScopedPointer<QSettings> src(fresh(dir,"claim-source.ini")),dst(fresh(dir,"claim-target.ini"));
        auto json=exportSettings(*src); QVERIFY2(attachReportSettings(&json,srcDb,&error),qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(json).object().value("version").toInt(),2);
        QVariantMap claimPreview; QVERIFY2(previewAwardClaims(json,dstDb,&claimPreview,&error),qPrintable(error));
        QCOMPARE(claimPreview.value("missing").toStringList(),QStringList{"claim-one"});
        QCOMPARE(claimPreview.value("missingDetails").toStringList(),QStringList{"DXCC (claim-one)"});
        QVERIFY(claimPreview.value("ready").toStringList().isEmpty());
        auto damaged=claim.toJson(); damaged.insert("qsoIds",QJsonArray{QStringLiteral("invalid")});
        QVERIFY(srcDb.setSettingChecked("awards/claims",QString::fromUtf8(QJsonDocument(QJsonArray{damaged}).toJson())));
        auto unchanged=exportSettings(*src); const auto before=unchanged;
        QVERIFY(!attachReportSettings(&unchanged,srcDb,&error)); QCOMPARE(unchanged,before);
        QVERIFY(error.contains("Invalid saved award claim references"));
        damaged=claim.toJson(); damaged.insert("futureField",QStringLiteral("keep me"));
        QVERIFY(srcDb.setSettingChecked("awards/claims",QString::fromUtf8(QJsonDocument(QJsonArray{damaged}).toJson())));
        QVERIFY(!attachReportSettings(&unchanged,srcDb,&error)); QCOMPARE(unchanged,before);
        damaged=claim.toJson(); damaged.insert("decidedAt",QStringLiteral("not-a-date"));
        QVERIFY(srcDb.setSettingChecked("awards/claims",QString::fromUtf8(QJsonDocument(QJsonArray{damaged}).toJson())));
        QVERIFY(!attachReportSettings(&unchanged,srcDb,&error)); QCOMPARE(unchanged,before);
        QVERIFY(awards::AwardClaimStore::save(srcDb,{claim},&error));
        auto noClaims=exportSettings(*src); LogDatabase emptyDb; QVERIFY(emptyDb.open(dir.filePath("claim-empty.sqlite")));
        QVERIFY2(attachReportSettings(&noClaims,emptyDb,&error),qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(noClaims).object().value("version").toInt(),1);
        auto row=QJsonDocument::fromJson(json).object().value("awardClaims").toArray().first().toObject();
        QVERIFY(!row.contains("qsoIds")); QCOMPARE(row.value("qsoUuids").toArray().size(),1);
        auto invalid=QJsonDocument::fromJson(json).object(); auto badRow=row; badRow.insert("qsoIds",QJsonArray{1});
        auto missingClaims=invalid; missingClaims.remove("awardClaims"); QVariantMap parsed;
        QVERIFY(!readSettings(QJsonDocument(missingClaims).toJson(),&parsed,&error));
        invalid.insert("awardClaims",QJsonArray{badRow});
        QVERIFY(!stageImport(*dst,QJsonDocument(invalid).toJson(),path,false,&error)); QVERIFY(!dst->contains("settingsTransfer/pending"));
        badRow=row; badRow.insert("qsoUuids",QJsonArray{"duplicate","duplicate"}); invalid.insert("awardClaims",QJsonArray{badRow});
        QVERIFY(!stageImport(*dst,QJsonDocument(invalid).toJson(),path,false,&error)); QVERIFY(!dst->contains("settingsTransfer/pending"));
        badRow=row; badRow.insert("evidence",QJsonObject{{"value","not a string"}}); invalid.insert("awardClaims",QJsonArray{badRow});
        QVERIFY(!stageImport(*dst,QJsonDocument(invalid).toJson(),path,false,&error)); QVERIFY(!dst->contains("settingsTransfer/pending"));
        badRow=row; badRow.insert("futureField","keep me"); invalid.insert("awardClaims",QJsonArray{badRow});
        QVERIFY(!stageImport(*dst,QJsonDocument(invalid).toJson(),path,false,&error)); QVERIFY(!dst->contains("settingsTransfer/pending"));
        badRow=row; badRow.insert("submittedAt","not-a-date"); invalid.insert("awardClaims",QJsonArray{badRow});
        QVERIFY(!stageImport(*dst,QJsonDocument(invalid).toJson(),path,false,&error)); QVERIFY(!dst->contains("settingsTransfer/pending"));
        auto preflight=QJsonDocument::fromJson(json).object();
        preflight.insert("resources",QJsonObject{{"dvk/F2.wav",QString::fromLatin1(QByteArray("new-resource").toBase64())}});
        QVERIFY(dstDb.setSettingChecked("awards/claims","invalid JSON"));
        QVERIFY2(stageImport(*dst,QJsonDocument(preflight).toJson(),path,false,&error),qPrintable(error));
        const auto preflightResources=dir.filePath("claim-preflight");
        QVERIFY(!applyStagedImport(*dst,dstDb,path,&error,preflightResources));
        QVERIFY(error.contains("Invalid local award claims")); QVERIFY(!QFile::exists(preflightResources+"/dvk/F2.wav"));
        QCOMPARE(dstDb.setting("awards/claims"),QString("invalid JSON")); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY2(cancelStagedImport(*dst,&error),qPrintable(error)); QVERIFY(dstDb.setSettingChecked("awards/claims",QString()));
        QVERIFY2(stageImport(*dst,json,path,false,&error),qPrintable(error)); QStringList kept;
        QVERIFY2(applyStagedImport(*dst,dstDb,path,&error,dir.filePath("claim-resources"),&kept),qPrintable(error));
        QVERIFY(kept.contains("award-claim-unmatched/claim-one")); QVERIFY(awards::AwardClaimStore::load(dstDb,&error).isEmpty());
        QVERIFY(dstDb.adoptUuid(target.id,srcDb.meta(source.id)->uuid));
        QVERIFY2(previewAwardClaims(json,dstDb,&claimPreview,&error),qPrintable(error));
        QCOMPARE(claimPreview.value("ready").toStringList(),QStringList{"claim-one"});
        QVERIFY(claimPreview.value("missing").toStringList().isEmpty());
        QVERIFY(claimPreview.value("missingDetails").toStringList().isEmpty());
        auto localClaim=claim; localClaim.id="local-claim"; localClaim.qsoIds.clear(); localClaim.creditedQsoIds.clear();
        auto localRow=localClaim.toJson(); localRow.insert("futureField",QJsonObject{{"preserve",42}});
        QVERIFY(dstDb.setSettingChecked("awards/claims",QString::fromUtf8(QJsonDocument(QJsonArray{localRow}).toJson())));
        QVERIFY2(stageImport(*dst,json,path,false,&error),qPrintable(error)); kept.clear();
        QVERIFY2(applyStagedImport(*dst,dstDb,path,&error,dir.filePath("claim-resources"),&kept),qPrintable(error));
        const auto localAfter=QJsonDocument::fromJson(dstDb.setting("awards/claims").toUtf8()).array();
        QCOMPARE(localAfter.size(),2); QCOMPARE(localAfter.first().toObject(),localRow);
        auto imported=awards::AwardClaimStore::load(dstDb,&error); QCOMPARE(imported.size(),2);
        QCOMPARE(imported.last().qsoIds,QList<qint64>{target.id}); QCOMPARE(imported.last().creditedQsoIds,QList<qint64>{target.id});
        QVERIFY2(previewAwardClaims(json,dstDb,&claimPreview,&error),qPrintable(error));
        QCOMPARE(claimPreview.value("existing").toStringList(),QStringList{"claim-one"});
        QVERIFY2(stageImport(*dst,json,path,false,&error),qPrintable(error)); kept.clear();
        QVERIFY2(applyStagedImport(*dst,dstDb,path,&error,dir.filePath("claim-resources"),&kept),qPrintable(error));
        QVERIFY(kept.contains("award-claim-existing/claim-one")); QCOMPARE(awards::AwardClaimStore::load(dstDb,&error).size(),2);
        QCOMPARE(QJsonDocument::fromJson(dstDb.setting("awards/claims").toUtf8()).array(),localAfter);
        auto retryRoot=QJsonDocument::fromJson(json).object(); auto retryClaim=row; retryClaim.insert("id","claim-retry");
        retryRoot.insert("awardClaims",QJsonArray{retryClaim});
        QVERIFY2(stageImport(*dst,QJsonDocument(retryRoot).toJson(),path,false,&error),qPrintable(error));
        QSqlQuery trigger(dstDb.connection());
        QVERIFY2(trigger.exec("CREATE TRIGGER reject_claim_write BEFORE UPDATE ON app_setting WHEN NEW.key='awards/claims' BEGIN SELECT RAISE(ABORT,'synthetic failure'); END"),qPrintable(trigger.lastError().text()));
        QVERIFY(!applyStagedImport(*dst,dstDb,path,&error,dir.filePath("claim-resources"),&kept));
        QVERIFY(error.contains("Cannot import award claims")); QVERIFY(dst->contains("settingsTransfer/pending"));
        QCOMPARE(QJsonDocument::fromJson(dstDb.setting("awards/claims").toUtf8()).array(),localAfter);
        QVERIFY(trigger.exec("DROP TRIGGER reject_claim_write"));
        QVERIFY2(applyStagedImport(*dst,dstDb,path,&error,dir.filePath("claim-resources"),&kept),qPrintable(error));
        const auto retried=QJsonDocument::fromJson(dstDb.setting("awards/claims").toUtf8()).array();
        QCOMPARE(retried.size(),3); QCOMPARE(retried.first().toObject(),localRow);
        QCOMPARE(retried.last().toObject().value("id").toString(),QString("claim-retry"));
    }
    void transferSeparateLocalResourceRootAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("roots.ini")));
        const QString roaming = dir.filePath(QStringLiteral("roaming"));
        const QString local = dir.filePath(QStringLiteral("local"));
        QVERIFY(QDir().mkpath(roaming)); QVERIFY(QDir().mkpath(local));
        QFile xml(QDir(local).filePath(QStringLiteral("clublog-cty.xml")));
        const QByteArray data("<clublog><entities><entity><adif>1</adif><name>Test</name></entity></entities></clublog>");
        QVERIFY(xml.open(QIODevice::WriteOnly)); xml.write(data); xml.close();
        QByteArray json = exportSettings(*source); QString error;
        QVERIFY2(attachResources(&json, roaming, &error, local), qPrintable(error));
        QVariantMap resources; QVERIFY(readResources(json, &resources, &error));
        QVERIFY(resources.contains(QStringLiteral("clublog-cty.xml")));
        const QString destRoaming = dir.filePath(QStringLiteral("destination-roaming"));
        const QString destLocal = dir.filePath(QStringLiteral("destination-local"));
        const auto result = importResources(resources, destRoaming, destLocal);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(!QFileInfo::exists(QDir(destRoaming).filePath(QStringLiteral("clublog-cty.xml"))));
        QFile restored(QDir(destLocal).filePath(QStringLiteral("clublog-cty.xml")));
        QVERIFY(restored.open(QIODevice::ReadOnly));
        QCOMPARE(restored.readAll(), data);
    }
    void transferClubLogCtyValidationAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto roaming=dir.filePath("source"),local=dir.filePath("source-local"),dest=dir.filePath("target");
        QVERIFY(QDir().mkpath(roaming)); QVERIFY(QDir().mkpath(local));
        const QByteArray valid("<clublog date=\"2026-01-01T00:00:00Z\"><entities><entity><adif>1</adif><name>Test</name><prefix>VE</prefix></entity></entities></clublog>");
        const auto path=QDir(local).filePath("clublog-cty.xml");
        const auto write=[&](const QByteArray& bytes) { QFile f(path); return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(bytes)==bytes.size(); };
        QScopedPointer<QSettings> source(fresh(dir,"cty-source.ini")); QByteArray json=exportSettings(*source); QString error;
        QVERIFY(write(valid.left(valid.size()-10))); const auto before=json;
        QVERIFY(!attachResources(&json,roaming,&error,local)); QCOMPARE(json,before);
        QVariantMap invalid{{"clublog-cty.xml",valid.left(valid.size()-10)}};
        QVERIFY(!importResources(invalid,dest).error.isEmpty());
        QVERIFY(!QFileInfo::exists(QDir(dest).filePath("clublog-cty.xml")));
        auto forged=QJsonDocument::fromJson(before).object();
        forged.insert("resources",QJsonObject{{"clublog-cty.xml",QString::fromLatin1(valid.left(valid.size()-10).toBase64())}});
        QVariantMap rejected; QVERIFY(!readResources(QJsonDocument(forged).toJson(),&rejected,&error));
        QVERIFY(write(valid)); QVERIFY2(attachResources(&json,roaming,&error,local),qPrintable(error));
        QVariantMap resources; QVERIFY2(readResources(json,&resources,&error),qPrintable(error));
        const auto result=importResources(resources,dest); QVERIFY2(result.error.isEmpty(),qPrintable(result.error));
        QFile restored(QDir(dest).filePath("clublog-cty.xml")); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),valid);
        const auto gzip=QByteArray::fromHex("1f8b08000000000002ffb349ce294dcac94fb7b349cd2bc92cc94c2d86b22aed6c125332d3ec0c6df4c1b44d5e626eaa5d486a71898d3e98695350949a96596117e66aa30f65dae8c3b4ea234cd387d900009c7afce16b000000");
        QVERIFY(write(gzip)); json=exportSettings(*source); QVERIFY2(attachResources(&json,roaming,&error,local),qPrintable(error));
        QVERIFY2(readResources(json,&resources,&error),qPrintable(error));
        QVERIFY2(importResources(resources,dir.filePath("gzip-target")).error.isEmpty(),qPrintable(error));
    }
    void transferRealClubLogCtyWhenSupplied()
    {
        using namespace decolog::core::settingstransfer;
        const auto sourcePath=qEnvironmentVariable("DECODXLOG_TEST_TRANSFER_CLUBLOG_CTY");
        if (sourcePath.isEmpty()) QSKIP("No local Club Log country file supplied");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto root=dir.filePath("source"),destination=dir.filePath("destination");
        QVERIFY(QDir().mkpath(root)); QVERIFY(QFile::copy(sourcePath,QDir(root).filePath("clublog-cty.xml")));
        QScopedPointer<QSettings> source(fresh(dir,"cty-real.ini")); QByteArray json=exportSettings(*source); QString error;
        QVERIFY2(attachResources(&json,root,&error),qPrintable(error)); QVariantMap resources;
        QVERIFY2(readResources(json,&resources,&error),qPrintable(error)); const auto result=importResources(resources,destination);
        QVERIFY2(result.error.isEmpty(),qPrintable(result.error));
        ClubLogCty cty; QVERIFY2(cty.loadFile(QDir(destination).filePath("clublog-cty.xml"),&error),qPrintable(error));
        QVERIFY(cty.entityCount()>300);
    }
    void portableSettingsFileAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("transfer-source.ini")));
        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("transfer-target.ini")));
        source->setValue(QStringLiteral("ui/theme"), QStringLiteral("new theme"));
        source->setValue(QStringLiteral("rig/serialPort"), QStringLiteral("COM9"));
        source->setValue(QStringLiteral("qsl/clubLogApiKey"), QStringLiteral("secret-fixture"));
        source->setValue(QStringLiteral("unclassified/example"), QStringLiteral("unclassified-fixture"));
        source->setValue(QStringLiteral("worldClock/selected"), QStringLiteral("rome"));
        source->setValue(QStringLiteral("qslPlanner/goalsJson"), QStringLiteral("[{\"goal\":\"DXCC\"}]"));
        source->setValue(QStringLiteral("clusterWindow/width"), 920);
        target->setValue(QStringLiteral("ui/theme"), QStringLiteral("old theme"));
        target->setValue(QStringLiteral("rig/serialPort"), QStringLiteral("local port"));
        target->setValue(QStringLiteral("clusterWindow/width"), 700);
        target->setValue(QStringLiteral("qsl/clubLogApiKey"), QStringLiteral("local secret"));
        const auto json = exportSettings(*source);
        QVERIFY(!json.contains("secret-fixture"));
        QVERIFY(!json.contains("unclassified-fixture"));
        const auto report = QJsonDocument::fromJson(json).object();
        QCOMPARE(report.value(QStringLiteral("omittedSensitiveCount")).toInt(), 1);
        QCOMPARE(report.value(QStringLiteral("omittedUnknownCount")).toInt(), 1);
        QVERIFY(json.contains("COM9"));
        QVariantMap parsed; QString error;
        QVERIFY2(readSettings(json, &parsed, &error), qPrintable(error));
        QCOMPARE(target->value(QStringLiteral("ui/theme")).toString(), QStringLiteral("old theme"));
        QCOMPARE(importSettings(*target, parsed), 3);
        QCOMPARE(target->value(QStringLiteral("ui/theme")).toString(), QStringLiteral("new theme"));
        QCOMPARE(target->value(QStringLiteral("rig/serialPort")).toString(), QStringLiteral("local port"));
        QCOMPARE(target->value(QStringLiteral("qsl/clubLogApiKey")).toString(), QStringLiteral("local secret"));
        QCOMPARE(target->value(QStringLiteral("worldClock/selected")).toString(), QStringLiteral("rome"));
        QCOMPARE(target->value(QStringLiteral("qslPlanner/goalsJson")).toString(), QStringLiteral("[{\"goal\":\"DXCC\"}]"));
        QCOMPARE(target->value(QStringLiteral("clusterWindow/width")).toInt(), 700);
        QVariantMap device; QVERIFY(readDeviceSettings(json, &device, &error));
        importDeviceSettings(*target, device, true);
        QCOMPARE(target->value(QStringLiteral("clusterWindow/width")).toInt(), 920);
        QCOMPARE(importSettings(*target, parsed), 0);
        QVERIFY(!readSettings("{bad json", &parsed, &error));
        QVERIFY(!error.isEmpty());
    }
    void transferStationProfilesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("station-transfer.ini")));
        StationProfile p;
        p.id = 42; p.uuid = QStringLiteral("station-uuid"); p.name = QStringLiteral("Home");
        p.stationCallsign = QStringLiteral("K1TEST"); p.myGridsquare = QStringLiteral("FN31");
        p.myCqZone = 5; p.myItuZone = 8; p.myDxcc = 291; p.awardAccount = QStringLiteral("home");
        p.operatorCall="K1OP"; p.myRig="TS-590S"; p.myAntenna="Dipole"; p.defaultTxPwr=75.5;
        p.lotwStationLocation="Home"; p.operatingLocation="FN31-site"; p.validFrom="2020-01-02"; p.validTo="2026-01-03";
        p.isDefault = true;
        const QByteArray json = exportSettings(*source, {p}, p.uuid);
        QList<StationProfile> restored; QString active, error;
        QVERIFY2(readProfiles(json, &restored, &active, &error), qPrintable(error));
        QCOMPARE(restored.size(), 1);
        QCOMPARE(restored[0].id, 0); // Database identifiers are never transferred.
        QCOMPARE(restored[0].uuid, p.uuid);
        QCOMPARE(restored[0].myGridsquare, p.myGridsquare);
        QCOMPARE(restored[0].myDxcc, p.myDxcc);
        QCOMPARE(restored[0].awardAccount, p.awardAccount);
        QCOMPARE(restored[0].name,p.name); QCOMPARE(restored[0].stationCallsign,p.stationCallsign);
        QCOMPARE(restored[0].operatorCall,p.operatorCall); QCOMPARE(restored[0].myCqZone,p.myCqZone);
        QCOMPARE(restored[0].myItuZone,p.myItuZone); QCOMPARE(restored[0].myRig,p.myRig);
        QCOMPARE(restored[0].myAntenna,p.myAntenna); QCOMPARE(restored[0].defaultTxPwr,p.defaultTxPwr);
        QCOMPARE(restored[0].lotwStationLocation,p.lotwStationLocation); QCOMPARE(restored[0].operatingLocation,p.operatingLocation);
        QCOMPARE(restored[0].validFrom,p.validFrom); QCOMPARE(restored[0].validTo,p.validTo); QCOMPARE(restored[0].isDefault,p.isDefault);
        QCOMPARE(active, p.uuid);
        LogDatabase db; QVERIFY(db.open(dir.filePath("profiles.sqlite")));
        StationProfile local; local.uuid="local-profile"; local.name="Local"; local.stationCallsign="K1LOC"; local.isDefault=true;
        const auto localId=db.saveStationProfile(local); QVERIFY(localId>0);
        const auto imported=importProfiles(db,restored); QVERIFY2(imported.error.isEmpty(),qPrintable(imported.error)); QCOMPARE(imported.added,1);
        const auto list=db.stationProfiles(false);
        const auto found=std::find_if(list.cbegin(),list.cend(),[&](const StationProfile& entry){return entry.uuid==p.uuid;});
        QVERIFY(found!=list.cend()); QCOMPARE(found->name,p.name); QCOMPARE(found->stationCallsign,p.stationCallsign);
        QCOMPARE(found->operatorCall,p.operatorCall); QCOMPARE(found->myGridsquare,p.myGridsquare);
        QCOMPARE(found->myCqZone,p.myCqZone); QCOMPARE(found->myItuZone,p.myItuZone); QCOMPARE(found->myDxcc,p.myDxcc);
        QCOMPARE(found->myRig,p.myRig); QCOMPARE(found->myAntenna,p.myAntenna); QCOMPARE(found->defaultTxPwr,p.defaultTxPwr);
        QCOMPARE(found->lotwStationLocation,p.lotwStationLocation); QCOMPARE(found->awardAccount,p.awardAccount);
        QCOMPARE(found->operatingLocation,p.operatingLocation); QCOMPARE(found->validFrom,p.validFrom); QCOMPARE(found->validTo,p.validTo);
        QVERIFY(!found->isDefault); QVERIFY(db.stationProfile(localId)->isDefault);
        auto invalid=QJsonDocument::fromJson(json).object(); auto profiles=invalid.value("stationProfiles").toArray();
        auto broken=profiles.first().toObject(); broken.insert("myCqZone",QStringLiteral("not a zone")); profiles[0]=broken;
        invalid.insert("stationProfiles",profiles); QVERIFY(!readProfiles(QJsonDocument(invalid).toJson(),&restored,&active,&error));
        QVERIFY(!readProfiles(exportSettings(*source, {p, p}, p.uuid), &restored, &active, &error));
        QVERIFY(!readProfiles(exportSettings(*source, {p}, QStringLiteral("missing")), &restored, &active, &error));
        // A newer profile field must not be accepted and silently dropped by
        // staging. Reject it before touching an existing pending import.
        auto future=QJsonDocument::fromJson(json).object(); auto futureRows=future.value("stationProfiles").toArray();
        auto futureProfile=futureRows.first().toObject(); futureProfile.insert("futurePreference",QStringLiteral("important"));
        futureRows[0]=futureProfile; future.insert("stationProfiles",futureRows);
        QScopedPointer<QSettings> target(fresh(dir,"unknown-profile-target.ini"));
        target->setValue("settingsTransfer/pending",QStringLiteral("existing-pending"));
        const auto futureJson=QJsonDocument(future).toJson();
        QVERIFY(!readProfiles(futureJson,&restored,&active,&error)); QVERIFY(error.contains("futurePreference"));
        QVERIFY(!stageImport(*target,futureJson,dir.filePath("profiles.sqlite"),false,&error));
        QCOMPARE(target->value("settingsTransfer/pending").toString(),QStringLiteral("existing-pending"));
        target->remove("settingsTransfer/pending");
        QVERIFY(!stageImport(*target,futureJson,dir.filePath("profiles.sqlite"),false,&error));
        QVERIFY(error.contains("futurePreference")); QVERIFY(!target->contains("settingsTransfer/pending"));
        QVERIFY2(stageImport(*target,json,dir.filePath("profiles.sqlite"),false,&error),qPrintable(error));
    }
    void transferUnknownTopLevelSectionAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto log=dir.filePath("log.sqlite"); QVERIFY(db.open(log));
        QScopedPointer<QSettings> source(fresh(dir,"source.ini")),target(fresh(dir,"target.ini"));
        source->setValue("ui/language","it"); target->setValue("ui/language","en");
        const auto valid=exportSettings(*source); auto changed=QJsonDocument::fromJson(valid).object();
        changed.insert("futureSection",QJsonObject{{"newPreference",true}});
        QString error; QVariantMap portable;
        QVERIFY(!readSettings(QJsonDocument(changed).toJson(),&portable,&error));
        QVERIFY(error.contains("futureSection"));
        QVERIFY(!stageImport(*target,QJsonDocument(changed).toJson(),log,false,&error));
        QVERIFY(!target->contains("settingsTransfer/pending")); QCOMPARE(target->value("ui/language").toString(),QString("en"));
        QVERIFY2(stageImport(*target,valid,log,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(*target,db,log,&error,dir.filePath("resources")),qPrintable(error));
        QCOMPARE(target->value("ui/language").toString(),QString("it"));
    }
    void transferValidationItalianTranslationAB()
    {
        using namespace decolog::core::settingstransfer;
        const QString path=qEnvironmentVariable("DECODXLOG_TEST_ITALIAN_QM");
        if (path.isEmpty()) QSKIP("Set DECODXLOG_TEST_ITALIAN_QM to the compiled Italian translation");
        QTemporaryDir dir; QVERIFY(dir.isValid()); QScopedPointer<QSettings> source(fresh(dir,"source.ini"));
        auto json=QJsonDocument::fromJson(exportSettings(*source)).object(); json.insert("futureSection",true);
        QVariantMap portable; QString error;
        QVERIFY(!readSettings(QJsonDocument(json).toJson(),&portable,&error));
        QCOMPARE(error,QStringLiteral("Unsupported settings section: futureSection"));
        QTranslator translator; QVERIFY(translator.load(path)); QCoreApplication::installTranslator(&translator);
        const auto restore=qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
        QVERIFY(!readSettings(QJsonDocument(json).toJson(),&portable,&error));
        QCOMPARE(error,QStringLiteral("Sezione delle impostazioni non supportata: futureSection"));
    }
    void transferStationProfileFieldInventoryAB()
    {
        QFile file(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/src/core/LogDatabase.h"));
        QVERIFY2(file.open(QIODevice::ReadOnly),qPrintable(file.fileName()));
        const QString source=QString::fromUtf8(file.readAll());
        const QRegularExpression definition(QStringLiteral("struct\\s+StationProfile\\s*\\{([\\s\\S]*?)\\n\\};"));
        const auto match=definition.match(source); QVERIFY(match.hasMatch());
        const QRegularExpression field(QStringLiteral("\\b(?:qint64|QString|int|double|bool)\\s+(\\w+)\\s*(?:\\{|;)"));
        QSet<QString> fields; auto matches=field.globalMatch(match.captured(1));
        while (matches.hasNext()) fields.insert(matches.next().captured(1));
        // The first set is exercised field by field by transferStationProfilesAB.
        // The second comprises database identity, derived links, history or QSO counts.
        const QSet<QString> portable{"uuid","name","stationCallsign","operatorCall","myGridsquare",
            "myCqZone","myItuZone","myDxcc","myRig","myAntenna","defaultTxPwr",
            "lotwStationLocation","awardAccount","operatingLocation","validFrom","validTo","isDefault"};
        const QSet<QString> localOrDerived{"id","operatorProfileId","operatingLocationId","dxccEntityId",
            "deleted","dirty","revision","qsoCount"};
        QVERIFY((portable & localOrDerived).isEmpty());
        QCOMPARE(fields,portable | localOrDerived);
        // A newly introduced field is not silently treated as already reviewed.
        const auto extra=field.match(QStringLiteral("QString futureProfilePreference;"));
        QVERIFY(extra.hasMatch()); QVERIFY(!fields.contains(extra.captured(1)));
    }
    void transferStationProfilesRollbackAndRetryAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        QVERIFY(db.open(dir.filePath("profiles-rollback.sqlite")));
        StationProfile local; local.uuid="local"; local.name="Local"; local.stationCallsign="K1LOC"; local.isDefault=true;
        QVERIFY(db.saveStationProfile(local)>0);
        StationProfile first; first.uuid="transfer-first"; first.name="First"; first.stationCallsign="K1AAA"; first.operatorCall="K1AAA";
        first.operatingLocation="site-a"; first.myGridsquare="FN31"; first.myDxcc=291;
        StationProfile second; second.uuid="transfer-second"; second.name="Reject"; second.stationCallsign="K2BBB"; second.operatorCall="K2BBB";
        second.operatingLocation="site-b"; second.myGridsquare="FN32"; second.myDxcc=291;
        QSqlQuery query(db.connection());
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER reject_transfer BEFORE INSERT ON station_profile WHEN NEW.uuid='transfer-second' BEGIN SELECT RAISE(ABORT, 'synthetic failure'); END")),qPrintable(query.lastError().text()));
        const auto failed=importProfiles(db,{first,second}); QVERIFY(!failed.error.isEmpty()); QCOMPARE(failed.added,0);
        auto profiles=db.stationProfiles(false); QCOMPARE(profiles.size(),1); QCOMPARE(profiles.first().uuid,QString("local"));
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM operating_location WHERE location_key IN ('site-a','site-b')")));
        QVERIFY(query.next()); QCOMPARE(query.value(0).toInt(),0);
        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER reject_transfer")));
        const auto retried=importProfiles(db,{first,second}); QVERIFY2(retried.error.isEmpty(),qPrintable(retried.error));
        QCOMPARE(retried.added,2); profiles=db.stationProfiles(false); QCOMPARE(profiles.size(),3);
        const auto repeated=importProfiles(db,{first,second}); QVERIFY2(repeated.error.isEmpty(),qPrintable(repeated.error));
        QCOMPARE(repeated.added,0); QCOMPARE(db.stationProfiles(false).size(),3);
    }

    void transferStationProfileRebuildsDatabaseReferencesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase sourceDb,targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite"))); QVERIFY(targetDb.open(dir.filePath("target.sqlite")));
        StationProfile station; station.uuid="station-source"; station.name="Station";
        station.stationCallsign="K1AAA"; station.operatorCall="K1OP"; station.operatingLocation="site-A";
        station.myGridsquare="FN31"; station.myDxcc=291;
        const auto sourceId=sourceDb.saveStationProfile(station); QVERIFY(sourceId>0);
        auto source=sourceDb.stationProfile(sourceId); QVERIFY(source.has_value());
        QVERIFY(source->operatorProfileId>0); QVERIFY(source->operatingLocationId>0); QCOMPARE(source->dxccEntityId,291);
        StationProfile distractor; distractor.uuid="station-local"; distractor.name="Local";
        distractor.stationCallsign="W1BBB"; distractor.operatorCall="W1OTHER"; distractor.operatingLocation="site-B";
        distractor.myGridsquare="EM10"; distractor.myDxcc=291;
        const auto localId=targetDb.saveStationProfile(distractor); QVERIFY(localId>0);
        auto local=targetDb.stationProfile(localId); QVERIFY(local.has_value());
        QCOMPARE(local->operatorProfileId,source->operatorProfileId); QCOMPARE(local->operatingLocationId,source->operatingLocationId);
        QScopedPointer<QSettings> settings(fresh(dir,"profiles-ref.ini"));
        const auto json=exportSettings(*settings,sourceDb.stationProfiles(false),source->uuid);
        QList<StationProfile> incoming; QString active,error; QVERIFY2(readProfiles(json,&incoming,&active,&error),qPrintable(error));
        QCOMPARE(incoming.size(),1); QCOMPARE(incoming.first().operatorProfileId,qint64(0)); QCOMPARE(incoming.first().operatingLocationId,qint64(0));
        const auto result=importProfiles(targetDb,incoming); QVERIFY2(result.error.isEmpty(),qPrintable(result.error)); QCOMPARE(result.added,1);
        auto all=targetDb.stationProfiles(false);
        const auto it=std::find_if(all.cbegin(),all.cend(),[](const StationProfile& p){return p.uuid==QLatin1String("station-source");});
        QVERIFY(it!=all.cend()); QVERIFY(it->operatorProfileId!=local->operatorProfileId); QVERIFY(it->operatingLocationId!=local->operatingLocationId);
        QCOMPARE(it->operatorCall,QString("K1OP")); QCOMPARE(it->operatingLocation,QString("site-A")); QCOMPARE(it->dxccEntityId,291);
        QSqlQuery q(targetDb.connection());
        q.prepare("SELECT o.callsign,l.location_key,l.gridsquare,l.dxcc FROM station_profile s JOIN operator_profile o ON o.id=s.operator_profile_id JOIN operating_location l ON l.id=s.operating_location_id WHERE s.uuid=?");
        q.addBindValue(station.uuid); QVERIFY(q.exec()); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(),QString("K1OP")); QCOMPARE(q.value(1).toString(),QString("site-A"));
        QCOMPARE(q.value(2).toString(),QString("FN31")); QCOMPARE(q.value(3).toInt(),291);
    }
    void transferRejectsConflictingStationLocationsBeforeWritesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase sourceDb,targetDb;
        QVERIFY(sourceDb.open(dir.filePath("source.sqlite"))); const auto targetPath=dir.filePath("target.sqlite"); QVERIFY(targetDb.open(targetPath));
        StationProfile incoming; incoming.uuid="source"; incoming.name="Source"; incoming.stationCallsign="K1AAA";
        incoming.operatingLocation="Home"; incoming.myGridsquare="FN31"; incoming.myDxcc=291;
        QVERIFY(sourceDb.saveStationProfile(incoming)>0);
        StationProfile local; local.uuid="local"; local.name="Local"; local.stationCallsign="K1BBB";
        local.operatingLocation="Home"; local.myGridsquare="EM10"; local.myDxcc=291;
        const auto localId=targetDb.saveStationProfile(local); QVERIFY(localId>0);
        QVERIFY(!targetDb.saveStationProfile(incoming,true));
        QVERIFY(targetDb.lastError().contains("Operating location conflicts"));
        QCOMPARE(targetDb.stationProfiles(false).size(),1);
        LogDatabase emptyDb; QVERIFY(emptyDb.open(dir.filePath("empty.sqlite")));
        auto second=incoming; second.uuid="second"; second.myGridsquare="EM10";
        const auto inconsistent=importProfiles(emptyDb,{incoming,second});
        QVERIFY(inconsistent.error.contains("disagree")); QCOMPARE(emptyDb.stationProfiles(false).size(),0);
        QScopedPointer<QSettings> src(fresh(dir,"source-conflict.ini")),dst(fresh(dir,"target-conflict.ini"));
        auto json=exportSettings(*src,sourceDb.stationProfiles(false),{});
        const auto sourceResources=dir.filePath("source-resources"); QVERIFY(QDir().mkpath(sourceResources));
        QFile resource(QDir(sourceResources).filePath("MASTER.SCP")); QVERIFY(resource.open(QIODevice::WriteOnly)); QVERIFY(resource.write("synthetic")>0); resource.close();
        QString error; QVERIFY2(attachResources(&json,sourceResources,&error),qPrintable(error));
        QVERIFY2(stageImport(*dst,json,targetPath,false,&error),qPrintable(error));
        const auto targetResources=dir.filePath("target-resources");
        QVERIFY(!applyStagedImport(*dst,targetDb,targetPath,&error,targetResources));
        QVERIFY(error.contains("Operating location conflicts")); QVERIFY(dst->contains("settingsTransfer/pending"));
        QVERIFY(!QFileInfo::exists(QDir(targetResources).filePath("MASTER.SCP")));
        QCOMPARE(targetDb.stationProfiles(false).size(),1); QCOMPARE(targetDb.stationProfile(localId)->myGridsquare,QString("EM10"));
        QSqlQuery check(targetDb.connection()); QVERIFY(check.exec("SELECT gridsquare FROM operating_location WHERE location_key='Home'")); QVERIFY(check.next()); QCOMPARE(check.value(0).toString(),QString("EM10"));
        check.finish(); auto revised=*targetDb.stationProfile(localId); revised.myGridsquare="FN31"; QVERIFY(targetDb.saveStationProfile(revised)>0);
        QVERIFY2(applyStagedImport(*dst,targetDb,targetPath,&error,targetResources),qPrintable(error));
        QCOMPARE(targetDb.stationProfiles(false).size(),2); QVERIFY(QFileInfo::exists(QDir(targetResources).filePath("MASTER.SCP")));
    }
    void transferPreservesSharedStationMetadataAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("stations.sqlite")));
        StationProfile local; local.uuid="local"; local.name="Local"; local.stationCallsign="K1AAA";
        local.operatorCall="K1OP"; local.operatingLocation="Home"; local.myGridsquare="FN31"; local.myDxcc=291;
        local.id=db.saveStationProfile(local); QVERIFY(local.id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE operator_profile SET display_name='Local operator' WHERE callsign='K1OP'"));
        QVERIFY(q.exec("UPDATE operating_location SET label='Local home' WHERE location_key='Home'"));
        auto incoming=local; incoming.uuid="source"; incoming.name="Imported";
        const auto result=importProfiles(db,{incoming}); QVERIFY2(result.error.isEmpty(),qPrintable(result.error)); QCOMPARE(result.added,1);
        QVERIFY(q.exec("SELECT display_name FROM operator_profile WHERE callsign='K1OP'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("Local operator"));
        QVERIFY(q.exec("SELECT label FROM operating_location WHERE location_key='Home'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("Local home"));
        // Normal edits retain the existing save behavior.
        q.finish();
        QVERIFY(db.saveStationProfile(local)>0);
        QVERIFY(q.exec("SELECT display_name FROM operator_profile WHERE callsign='K1OP'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("K1OP"));
    }
    void transferConflictUiFixture()
    {
        using namespace decolog::core::settingstransfer;
        const auto root=qEnvironmentVariable("DECODXLOG_TEST_CONFLICT_FIXTURE_ROOT");
        if (root.isEmpty()) QSKIP("requires isolated UI fixture directory");
        QVERIFY(QDir().mkpath(root)); QVERIFY(QDir().mkpath(QDir(root).filePath("settings/Decodium")));
        const auto dbPath=QDir(root).filePath("test.sqlite"); LogDatabase db; QVERIFY(db.open(dbPath));
        StationProfile local; local.uuid="local-fixture"; local.name="Local"; local.stationCallsign="K1BBB";
        local.operatingLocation="Home"; local.myGridsquare="EM10"; local.myDxcc=291; QVERIFY(db.saveStationProfile(local)>0);
        StationProfile incoming; incoming.uuid="source-fixture"; incoming.name="Source"; incoming.stationCallsign="K1AAA";
        incoming.operatingLocation="Home"; incoming.myGridsquare="FN31"; incoming.myDxcc=291;
        QSettings source(QDir(root).filePath("source.ini"),QSettings::IniFormat);
        QSettings target(QDir(root).filePath("settings/Decodium/DecoDXLog.ini"),QSettings::IniFormat);
        target.setValue("ui/language","it"); const auto json=exportSettings(source,{incoming},{}); QString error;
        QVERIFY2(stageImport(target,json,dbPath,false,&error),qPrintable(error));
    }
    void importStationProfilesAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        LogDatabase db;
        QVERIFY2(db.open(dir.filePath(QStringLiteral("destination.sqlite"))), qPrintable(db.lastError()));
        StationProfile local;
        local.uuid = QStringLiteral("existing-uuid"); local.name = QStringLiteral("Local");
        local.stationCallsign = QStringLiteral("K1LOC"); local.isDefault = true;
        const qint64 localId = db.saveStationProfile(local);
        QVERIFY(localId > 0);
        StationProfile conflicting = local;
        conflicting.name = QStringLiteral("Imported name");
        StationProfile incoming;
        incoming.uuid = QStringLiteral("incoming-uuid"); incoming.name = QStringLiteral("Other station");
        incoming.stationCallsign = QStringLiteral("K1NEW"); incoming.isDefault = true;
        const auto first = importProfiles(db, {conflicting, incoming});
        QVERIFY2(first.error.isEmpty(), qPrintable(first.error));
        QCOMPARE(first.added, 1); QCOMPARE(first.existing, 1);
        QCOMPARE(first.kept,QStringList{"station-profile/existing-uuid"});
        QCOMPARE(db.stationProfile(localId)->name, local.name);
        QVERIFY(db.stationProfile(localId)->isDefault);
        QScopedPointer<QSettings> src(fresh(dir,"profiles-source.ini")),dst(fresh(dir,"profiles-target.ini"));
        QString error; const auto document=exportSettings(*src,{conflicting},{});
        QVERIFY2(stageImport(*dst,document,db.path(),false,&error),qPrintable(error));
        QStringList kept;
        QVERIFY2(applyStagedImport(*dst,db,db.path(),&error,dir.filePath("resources"),&kept),qPrintable(error));
        QVERIFY(kept.contains("station-profile/existing-uuid")); QCOMPARE(db.stationProfile(localId)->name,local.name);
        const auto profiles = db.stationProfiles(false);
        const auto found = std::find_if(profiles.cbegin(), profiles.cend(), [&](const StationProfile& p) { return p.uuid == incoming.uuid; });
        QVERIFY(found != profiles.cend());
        QVERIFY(!found->isDefault);
        const auto second = importProfiles(db, {conflicting, incoming});
        QCOMPARE(second.added, 0); QCOMPARE(second.existing, 2);
        QVERIFY(second.error.isEmpty());
        const auto duplicate = importProfiles(db, {incoming, incoming});
        QVERIFY(!duplicate.error.isEmpty());
        QCOMPARE(duplicate.added, 0);
    }
    void stagedSettingsImportAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("staged-source.ini")));
        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("staged-target.ini")));
        const QString path = dir.filePath(QStringLiteral("staged.sqlite"));
        LogDatabase db; QVERIFY(db.open(path));
        source->setValue(QStringLiteral("ui/theme"), QStringLiteral("Imported"));
        source->setValue(QStringLiteral("rig/serialPort"), QStringLiteral("COM3"));
        target->setValue(QStringLiteral("ui/theme"), QStringLiteral("Original"));
        target->setValue(QStringLiteral("rig/serialPort"), QStringLiteral("Local"));
        StationProfile station; station.uuid = QStringLiteral("staged-id"); station.name = QStringLiteral("Staged");
        station.stationCallsign = QStringLiteral("K1STG");
        auto document = QJsonDocument::fromJson(exportSettings(*source, {station}, station.uuid)).object();
        auto portable = document.value(QStringLiteral("portable")).toObject();
        portable.insert(QStringLiteral("qsl/clubLogApiKey"), QStringLiteral("synthetic-secret"));
        document.insert(QStringLiteral("portable"), portable);
        document.insert(QStringLiteral("resources"), QJsonObject{{QStringLiteral("dvk/F1.wav"), QStringLiteral("dGVzdA==")}});
        const QByteArray json = QJsonDocument(document).toJson();
        QString error;
        QVERIFY2(stageImport(*target, json, path, false, &error), qPrintable(error));
        QVERIFY(!target->value(QStringLiteral("settingsTransfer/pending")).toByteArray().contains("synthetic-secret"));
        QCOMPARE(target->value(QStringLiteral("ui/theme")).toString(), QStringLiteral("Original"));
        QVERIFY(!applyStagedImport(*target, db, path + QStringLiteral("-wrong"), &error));
        QCOMPARE(target->value(QStringLiteral("ui/theme")).toString(), QStringLiteral("Original"));
#ifdef Q_OS_UNIX
        const QString alias = dir.filePath(QStringLiteral("same-log.sqlite"));
        QVERIFY(QFile::link(path, alias));
        QVERIFY(stagedLogMatches(*target, alias));
#endif
        const QString resourceRoot = dir.filePath(QStringLiteral("restored-resources"));
        QVERIFY2(applyStagedImport(*target, db, path, &error, resourceRoot), qPrintable(error));
        QCOMPARE(target->value(QStringLiteral("ui/theme")).toString(), QStringLiteral("Imported"));
        QCOMPARE(target->value(QStringLiteral("rig/serialPort")).toString(), QStringLiteral("Local"));
        QVERIFY(!target->contains(QStringLiteral("settingsTransfer/pending")));
        const auto profiles = db.stationProfiles(false);
        QVERIFY(std::any_of(profiles.cbegin(), profiles.cend(), [&](const StationProfile& p) { return p.uuid == station.uuid; }));
        const auto activeProfile = db.stationProfile(target->value(QStringLiteral("station/activeProfile")).toLongLong());
        QVERIFY(activeProfile.has_value());
        QCOMPARE(activeProfile->uuid, station.uuid);
        QFile stagedAudio(QDir(resourceRoot).filePath(QStringLiteral("dvk/F1.wav")));
        QVERIFY(stagedAudio.open(QIODevice::ReadOnly));
        QCOMPARE(stagedAudio.readAll(), QByteArray("test"));
        QVERIFY(applyStagedImport(*target, db, path, &error));
    }
    void stagedImportRejectsReplacedLogAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir;
        QScopedPointer<QSettings> settings(fresh(dir, QStringLiteral("identity.ini")));
        const QString path = dir.filePath(QStringLiteral("log.sqlite"));
        QFile original(path); QVERIFY(original.open(QIODevice::WriteOnly)); original.write("original"); original.close();
        const QByteArray json = exportSettings(*settings); QString error;
        QVERIFY2(stageImport(*settings, json, path, false, &error), qPrintable(error));
        QVERIFY(stagedLogMatches(*settings, path));
        QVERIFY(QFile::rename(path, dir.filePath(QStringLiteral("old.sqlite"))));
        QFile replacement(path); QVERIFY(replacement.open(QIODevice::WriteOnly)); replacement.write("replacement"); replacement.close();
        QVERIFY(!stagedLogMatches(*settings, path));
        QVERIFY(settings->contains(QStringLiteral("settingsTransfer/pending")));
        QVERIFY(!stageImport(*settings, json, path, false, &error));
        QVERIFY(settings->contains(QStringLiteral("settingsTransfer/pending")));
        QVERIFY2(cancelStagedImport(*settings, &error), qPrintable(error));
        QVERIFY(!settings->contains(QStringLiteral("settingsTransfer/pending")));
        QCOMPARE(settings->value(QStringLiteral("ui/theme")).toString(), QString());
        QVERIFY(stageImport(*settings, json, path, false, &error));
    }
    void scopePolicyIsVersionedAndClassified()
    {
        QCOMPARE(cloudsettings::kScopeVersion, 1);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("theme/current")), cloudsettings::Scope::Portable);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("cw/macros")), cloudsettings::Scope::Portable);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("station/profile/home")), cloudsettings::Scope::Station);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("rig/serialPort")), cloudsettings::Scope::Device);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("udp/port")), cloudsettings::Scope::Device);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("so2r/address")), cloudsettings::Scope::Device);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("station/activeProfile")), cloudsettings::Scope::Device);
        QCOMPARE(cloudsettings::scopeOf(QStringLiteral("future/unclassified")), cloudsettings::Scope::Unknown);
    }

    void everythingTravelsButTheMachine()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> s(fresh(dir, QStringLiteral("a.ini")));
        s->setValue(QStringLiteral("theme/current"), QStringLiteral("Darkcodium"));
        s->setValue(QStringLiteral("cw/macros"), QStringLiteral("CQ|CALL|TU"));
        s->setValue(QStringLiteral("layout/savedFilters"), QStringList{QStringLiteral("20m"), QStringLiteral("CW")});
        s->setValue(QStringLiteral("udp/port"), 2238);
        s->setValue(QStringLiteral("rig/serialPort"), QStringLiteral("/dev/cu.usbserial-1"));
        s->setValue(QStringLiteral("cw/audioInput"), QStringLiteral("USB Audio CODEC"));
        s->setValue(QStringLiteral("rotor/host"), QStringLiteral("127.0.0.1"));
        s->setValue(QStringLiteral("so2r/address"), QStringLiteral("127.0.0.1:4534"));
        s->setValue(QStringLiteral("backup/folder"), QStringLiteral("D:/log/backup"));
        s->setValue(QStringLiteral("credentials/cloud/stored"), true);
        s->setValue(QStringLiteral("cloud/lastSync"), QStringLiteral("2026-09-18 19:53"));
        s->setValue(QStringLiteral("cloud/server"), QStringLiteral("https://cloud.ft2.it"));
        s->setValue(QStringLiteral("future/unclassified"), QStringLiteral("local"));

        const QVariantMap out = cloudsettings::collect(*s);
        QCOMPARE(out.value(QStringLiteral("theme/current")).toString(), QStringLiteral("Darkcodium"));
        QCOMPARE(out.value(QStringLiteral("cw/macros")).toString(), QStringLiteral("CQ|CALL|TU"));
        QCOMPARE(out.value(QStringLiteral("layout/savedFilters")).toStringList(), QStringList({QStringLiteral("20m"), QStringLiteral("CW")}));
        QVERIFY(!out.contains(QStringLiteral("udp/port")));
        QVERIFY(!out.contains(QStringLiteral("rig/serialPort")));
        QVERIFY(!out.contains(QStringLiteral("cw/audioInput")));
        QVERIFY(!out.contains(QStringLiteral("rotor/host")));
        QVERIFY(!out.contains(QStringLiteral("so2r/address")));
        QVERIFY(!out.contains(QStringLiteral("backup/folder")));
        QCOMPARE(out.value(QStringLiteral("cloud/server")).toString(), QStringLiteral("https://cloud.ft2.it"));
        // Il promemoria del portachiavi e il quaderno del sync restano qui.
        QVERIFY(!out.contains(QStringLiteral("credentials/cloud/stored")));
        QVERIFY(!out.contains(QStringLiteral("cloud/lastSync")));
        QVERIFY(!out.contains(QStringLiteral("future/unclassified")));
    }

    void networkIdentityStaysOnThisMachine()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> source(fresh(dir, QStringLiteral("net-source.ini")));
        source->setValue(QStringLiteral("net/id"), QStringLiteral("source-device"));

        const QVariantMap document = cloudsettings::collect(*source);
        // L'identita' UDP e' strettamente locale: non deve diventare quella
        // del primo computer dopo un ripristino Cloud.
        QVERIFY(!document.contains(QStringLiteral("net/id")));

        QScopedPointer<QSettings> target(fresh(dir, QStringLiteral("net-target.ini")));
        target->setValue(QStringLiteral("net/id"), QStringLiteral("target-device"));
        cloudsettings::apply(*target, document);
        QCOMPARE(target->value(QStringLiteral("net/id")).toString(), QStringLiteral("target-device"));
    }

    void aSavedFilterSurvivesTheTrip()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> from(fresh(dir, QStringLiteral("b.ini")));
        const QVariantMap filter{{QStringLiteral("bands"), QStringList{QStringLiteral("20m")}},
                                 {QStringLiteral("minSnr"), -12}};
        from->setValue(QStringLiteral("layout/savedFilters"), QVariant(filter));

        const QVariantMap document = cloudsettings::collect(*from);
        // Un QVariantMap non e' testo: viaggia impacchettato, non a pezzi.
        QVERIFY(document.value(QStringLiteral("layout/savedFilters")).toMap()
                    .contains(QStringLiteral("__qvariant__")));

        QScopedPointer<QSettings> to(fresh(dir, QStringLiteral("c.ini")));
        QCOMPARE(cloudsettings::apply(*to, document), document.size());
        QCOMPARE(to->value(QStringLiteral("layout/savedFilters")).toMap(), filter);
    }

    void theActiveProfileTravelsByUuid()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> from(fresh(dir, QStringLiteral("d.ini")));
        from->setValue(QStringLiteral("station/activeProfile"), 7);

        const QVariantMap document = cloudsettings::collect(
            *from, [](qint64 id) { return id == 7 ? QStringLiteral("uuid-casa") : QString(); });
        QVERIFY(!document.contains(QStringLiteral("station/activeProfile")));
        QCOMPARE(document.value(cloudsettings::kActiveProfileUuid).toString(), QStringLiteral("uuid-casa"));

        // Sull'altro computer lo stesso profilo ha un altro numero di riga.
        QScopedPointer<QSettings> to(fresh(dir, QStringLiteral("e.ini")));
        to->setValue(QStringLiteral("station/activeProfile"), 1);
        cloudsettings::apply(*to, document, false,
                             [](const QString& uuid) -> qint64 {
                                 return uuid == QLatin1String("uuid-casa") ? 3 : 0;
                             });
        QCOMPARE(to->value(QStringLiteral("station/activeProfile")).toInt(), 3);
    }

    void whatBelongsToThisMachineIsNotAcceptedFromOutside()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> s(fresh(dir, QStringLiteral("f.ini")));
        s->setValue(QStringLiteral("credentials/cloud/stored"), false);
        s->setValue(QStringLiteral("rig/serialPort"), QStringLiteral("local-serial"));
        s->setValue(QStringLiteral("udp/port"), 2238);
        s->setValue(QStringLiteral("backup/folder"), QStringLiteral("/local/backup"));
        s->setValue(QStringLiteral("so2r/address"), QStringLiteral("127.0.0.1:4534"));

        const int written = cloudsettings::apply(
            *s, QVariantMap{{QStringLiteral("credentials/cloud/stored"), true},
                            {QStringLiteral("rig/serialPort"), QStringLiteral("remote-serial")},
                            {QStringLiteral("udp/port"), 9999},
                            {QStringLiteral("backup/folder"), QStringLiteral("D:/remote")},
                            {QStringLiteral("so2r/address"), QStringLiteral("10.0.0.2:4534")},
                            {QStringLiteral("cloud/callsign"), QStringLiteral("XX0XXX")},
                            {QStringLiteral("future/unclassified"), QStringLiteral("remote")},
                            {QStringLiteral("theme/current"), QStringLiteral("Stellar Light")}});
        QCOMPARE(written, 1);
        QCOMPARE(s->value(QStringLiteral("credentials/cloud/stored")).toBool(), false);
        QCOMPARE(s->value(QStringLiteral("rig/serialPort")).toString(), QStringLiteral("local-serial"));
        QCOMPARE(s->value(QStringLiteral("udp/port")).toInt(), 2238);
        QCOMPARE(s->value(QStringLiteral("backup/folder")).toString(), QStringLiteral("/local/backup"));
        QCOMPARE(s->value(QStringLiteral("so2r/address")).toString(), QStringLiteral("127.0.0.1:4534"));
        QVERIFY(!s->contains(QStringLiteral("cloud/callsign")));
        QVERIFY(!s->contains(QStringLiteral("future/unclassified")));
        QCOMPARE(s->value(QStringLiteral("theme/current")).toString(), QStringLiteral("Stellar Light"));
    }

    // Le macro CW cambiate qui e non ancora mandate non tornano quelle di
    // prima quando dal Cloud arrivano le impostazioni: vince la modifica di
    // qui. Quello che qui non e' cambiato arriva come sempre.
    void whatChangedHereAndWasNotSentStays()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> s(fresh(dir, QStringLiteral("m.ini")));
        s->setValue(QStringLiteral("cw/macros"), QStringLiteral("[old]"));
        s->setValue(QStringLiteral("theme/current"), QStringLiteral("Darkcodium"));
        s->setValue(QStringLiteral("udp/port"), 2237);
        const QVariantMap base = cloudsettings::collect(*s);

        // Qui si cambiano le macro...
        s->setValue(QStringLiteral("cw/macros"), QStringLiteral("[mine]"));
        // ...e dal Cloud arriva un'altra versione, con le macro vecchie e un
        // tema nuovo scelto sull'altro computer. La porta letta dal file e'
        // testo, quella in memoria un numero: e' la stessa, non una modifica.
        QVariantMap remote = base;
        remote.insert(QStringLiteral("theme/current"), QStringLiteral("Stellar Light"));
        remote.insert(QStringLiteral("udp/port"), QStringLiteral("2237"));

        QStringList kept;
        const int written = cloudsettings::apply(*s, remote, false, {}, &base, &kept);
        QCOMPARE(written, 1);
        QCOMPARE(kept, QStringList{QStringLiteral("cw/macros")});
        QCOMPARE(s->value(QStringLiteral("cw/macros")).toString(), QStringLiteral("[mine]"));
        QCOMPARE(s->value(QStringLiteral("theme/current")).toString(), QStringLiteral("Stellar Light"));

        // Senza base (come prima) arriva tutto.
        const int all = cloudsettings::apply(*s, remote);
        QCOMPARE(all, 1);
        QCOMPARE(s->value(QStringLiteral("cw/macros")).toString(), QStringLiteral("[old]"));
    }

    void sameValueReadsTextAndNumbersAlike()
    {
        QVERIFY(cloudsettings::sameValue(2237, QStringLiteral("2237")));
        QVERIFY(cloudsettings::sameValue(true, QStringLiteral("true")));
        QVERIFY(cloudsettings::sameValue(QStringList{QStringLiteral("a")}, QVariantList{QStringLiteral("a")}));
        QVERIFY(!cloudsettings::sameValue(QStringLiteral("[old]"), QStringLiteral("[mine]")));
    }

    void nothingToChangeNothingWritten()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> s(fresh(dir, QStringLiteral("g.ini")));
        s->setValue(QStringLiteral("theme/current"), QStringLiteral("Darkcodium"));
        const QVariantMap same = cloudsettings::collect(*s);

        QCOMPARE(cloudsettings::apply(*s, same), 0);
        // E l'impronta e' la stessa: al giro dopo non si rimanda niente.
        QCOMPARE(cloudsettings::fingerprint(same), cloudsettings::fingerprint(cloudsettings::collect(*s)));
    }

    void aDryRunCountsWithoutTouchingAnything()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> s(fresh(dir, QStringLiteral("h.ini")));
        s->setValue(QStringLiteral("theme/current"), QStringLiteral("Ocean Blue"));

        const int written = cloudsettings::apply(
            *s, QVariantMap{{QStringLiteral("theme/current"), QStringLiteral("Darkcodium")}}, true);
        QCOMPARE(written, 1);
        QCOMPARE(s->value(QStringLiteral("theme/current")).toString(), QStringLiteral("Ocean Blue"));
    }

    void previewListsActionsWithoutWriting()
    {
        QTemporaryDir dir;
        QScopedPointer<QSettings> s(fresh(dir, QStringLiteral("preview.ini")));
        s->setValue(QStringLiteral("theme/current"), QStringLiteral("Ocean Blue"));
        s->setValue(QStringLiteral("cw/macros"), QStringLiteral("[mine]"));
        s->setValue(QStringLiteral("udp/port"), 2238);
        const QVariantMap base = cloudsettings::collect(*s);

        QVariantMap remote = base;
        remote.insert(QStringLiteral("theme/current"), QStringLiteral("Darkcodium"));
        remote.insert(QStringLiteral("cw/macros"), QStringLiteral("[remote]"));
        remote.insert(QStringLiteral("udp/port"), 9999);

        s->setValue(QStringLiteral("cw/macros"), QStringLiteral("[changed-here]"));
        const QVariantList rows = cloudsettings::preview(*s, remote, &base);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toMap().value(QStringLiteral("key")).toString(),
                 QStringLiteral("cw/macros"));
        QCOMPARE(rows.at(0).toMap().value(QStringLiteral("action")).toString(),
                 QStringLiteral("keep-local"));
        QCOMPARE(rows.at(1).toMap().value(QStringLiteral("key")).toString(),
                 QStringLiteral("theme/current"));
        QCOMPARE(rows.at(1).toMap().value(QStringLiteral("scope")).toString(),
                 QStringLiteral("portable"));
        // La porta e' locale: non compare nella preview e non viene scritta.
        QVERIFY(!s->contains(QStringLiteral("theme/unused")));
        QCOMPARE(s->value(QStringLiteral("udp/port")).toInt(), 2238);
    }
};

QTEST_MAIN(TestCloudSettings)
#include "tst_cloudsettings.moc"
