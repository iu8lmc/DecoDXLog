#include "app/NetController.h"

#include "core/Adif.h"
#include "core/ContestSerialProtocol.h"
#include "core/ContestHandoff.h"
#include "core/ContestNetReconcile.h"
#include "core/ContestNetSecure.h"
#include "core/FileIdentity.h"
#include "core/LogDatabase.h"

#include <QHostInfo>
#include <QPointer>
#include <QRandomGenerator>
#include <QSettings>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <utility>

namespace decolog::app {

using namespace decolog::core;

namespace {
constexpr int kPeerTimeoutSecs = 30;
constexpr int kKeepMessages = 300;
constexpr int kResendBatch = 20;
}

NetController::NetController(Context context, QObject* parent)
    : QObject(parent)
    , m_ctx(std::move(context))
{
    m_handoffWatch.setInterval(1000);
    connect(&m_handoffWatch,&QTimer::timeout,this,[this] {
        if (!m_handoffScope.isEmpty() && !m_handoffInvalidated && !handoffLogCurrent()) {
            m_handoffInvalidated=true; emit handoffChanged();
        }
    });
    m_handoffWatch.start();
    m_skedReminderTimer.setInterval(30000);
    connect(&m_skedReminderTimer,&QTimer::timeout,this,[this] { checkSkedReminders(QDateTime::currentDateTimeUtc()); });
    m_skedReminderTimer.start();
    m_skedContinuationTimer.setSingleShot(true); m_skedContinuationTimer.setInterval(25);
    connect(&m_skedContinuationTimer,&QTimer::timeout,this,[this] { checkSkedReminders(QDateTime::currentDateTimeUtc()); });
    m_durablePool.setMaxThreadCount(1);
    m_serialRecoveryPool.setMaxThreadCount(1);
    m_qsoWirePool.setMaxThreadCount(1);
    m_qsoWireExpiry.setSingleShot(true); m_qsoWireExpiry.setInterval(300000);
    connect(&m_qsoWireExpiry,&QTimer::timeout,this,&NetController::clearExperimentalQso);
    m_qsoWireRetry.setInterval(2000);
    connect(&m_qsoWireRetry,&QTimer::timeout,this,[this] {
        if (!m_net.running() || !m_wireReceiver || m_wireReceiver->complete() || m_wireReceiver->failed()) { m_qsoWireRetry.stop(); return; }
        requestExperimentalQsoMissingImpl(false);
    });
    m_qsoWireTimer.setInterval(20);
    connect(&m_qsoWireTimer,&QTimer::timeout,this,[this] {
        if (!m_net.running() || !m_wireEncoder) { clearExperimentalQso(); return; }
        bool failed=false;
        for (int i=0;i<8 && !m_wireIndices.isEmpty();++i) {
            auto body=m_wireEncoder->frame(m_wireIndices.takeFirst()); body.insert(QStringLiteral("to"),m_wirePeer);
            if (!sendExperimentalWireFrame(QStringLiteral("qso_chunk_v1"),body)) { m_qsoWireTimer.stop(); m_wireIndices.clear(); failed=true; break; }
        }
        if (m_wireIndices.isEmpty()) { m_qsoWireTimer.stop(); if (!failed) m_wireStatus=tr("Fragments sent; missing fragments can be requested."); emit experimentalQsoChanged(); }
    });
    m_qsoComparisonPool.setMaxThreadCount(1);
    m_qsoComparisonTimer.setInterval(750);
    connect(&m_qsoComparisonTimer,&QTimer::timeout,this,[this] {
        if (!m_ctx.db || !m_ctx.db->isOpen() || m_ctx.db->path()!=m_qsoComparisonPath ||
            m_ctx.db->identity()!=m_qsoComparisonIdentity || m_ctx.db->openGeneration()!=m_qsoComparisonOpenGeneration ||
            m_ctx.db->openFileIdentity()!=m_qsoComparisonFileIdentity || !m_ctx.db->fileIdentityMatchesOpen() ||
            m_ctx.db->changeStamp()!=m_qsoComparisonStamp ||
            fileidentity::read(m_qsoComparisonRemotePath)!=m_qsoComparisonRemoteFileIdentity ||
            !m_qsoComparisonRemoteWatcher || !m_qsoComparisonRemoteWatcher->fileIdentityMatchesOpen() ||
            m_qsoComparisonRemoteWatcher->dataVersion()!=m_qsoComparisonRemoteVersion) {
            m_qsoComparisonTimer.stop(); m_qsoComparisonRemoteWatcher.reset(); m_qsoComparisonSummary.insert(QStringLiteral("stale"),true);
            ++m_qsoReviewGeneration; m_qsoReviewBusy=false; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); emit qsoReviewChanged(); emit qsoComparisonChanged();
        }
    });
    m_durableRetry.setInterval(2000);
    connect(&m_durableRetry, &QTimer::timeout, this, [this] {
        if (!m_net.running() || !m_ctx.db || m_ctx.db->openGeneration()!=m_durableRetryDbGeneration ||
            m_ctx.db->identity()!=m_durableRetryIdentity || m_ctx.db->openFileIdentity()!=m_durableRetryFileIdentity ||
            !m_ctx.db->fileIdentityMatchesOpen()) {
            m_durableRetry.stop();
            m_durableStatus=tr("Retry stopped: the network or log changed. Reconfigure and retry.");
            emit durableSerialStatusChanged();
            return;
        }
        if (!m_durableBusy) requestDurableSerialImpl(m_durableRetryMinimum,m_durableRetryRequestId);
    });
    QSettings s;
    m_enabled = s.value(QStringLiteral("net/enabled"), false).toBool();
    m_group = s.value(QStringLiteral("net/group"), QStringLiteral("DECODXLOG")).toString();
    m_name = s.value(QStringLiteral("net/station"), QHostInfo::localHostName()).toString();
    m_port = s.value(QStringLiteral("net/port"), 12060).toInt();
    m_id = s.value(QStringLiteral("net/id")).toString();
    if (m_id.isEmpty()) {
        m_id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
        s.setValue(QStringLiteral("net/id"), m_id);
    }
    connect(&m_net, &ContestNet::received, this,
            [this](const QString& from, const QString& type, const QJsonObject& body, const QHostAddress& sender) {
                if (m_peers.contains(from))
                    m_peers[from].address = sender.toString();
                onReceived(from, type, body);
            });
    m_hello.setInterval(5000);
    connect(&m_hello, &QTimer::timeout, this, &NetController::hello);
    m_resendTimer.setInterval(60);
    connect(&m_resendTimer, &QTimer::timeout, this, [this] {
        for (int i = 0; i < kResendBatch && !m_resend.isEmpty(); ++i) {
            const QJsonObject qso = qsoMessage(m_resend.takeFirst());
            if (!qso.isEmpty())
                send(QStringLiteral("qso"), qso);
        }
        if (m_resend.isEmpty())
            m_resendTimer.stop();
    });
    if (m_enabled)
        QTimer::singleShot(0, this, &NetController::restart);
    m_status = tr("off");
}

NetController::~NetController()
{
    if (m_qsoComparisonCancel) m_qsoComparisonCancel->store(true);
    ++m_wireGeneration; m_qsoWirePool.clear(); m_qsoWirePool.waitForDone();
    m_qsoComparisonPool.clear(); m_qsoComparisonPool.waitForDone();
    m_durablePool.clear();
    m_durablePool.waitForDone();
    m_serialRecoveryPool.clear();
    m_serialRecoveryPool.waitForDone();
}

bool NetController::startQsoComparison(const QUrl& remoteFile)
{
    if (m_qsoComparisonBusy || !remoteFile.isLocalFile() || remoteFile.toLocalFile().isEmpty() || !m_ctx.db ||
        !m_ctx.db->isOpen() || m_ctx.db->openFileIdentity().isEmpty() || !m_ctx.db->fileIdentityMatchesOpen()) return false;
    ++m_qsoReviewGeneration; m_qsoReviewBusy=false; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); emit qsoReviewChanged();
    const QString localPath=m_ctx.db->path(), remotePath=remoteFile.toLocalFile(), identity=m_ctx.db->identity(), stamp=m_ctx.db->changeStamp();
    const QByteArray localFileIdentity=m_ctx.db->openFileIdentity(), remoteFileIdentity=fileidentity::read(remotePath);
    if (identity.isEmpty() || stamp.isEmpty() || remoteFileIdentity.isEmpty()) return false;
    auto watcher=std::make_unique<LogDatabase>();
    if (!watcher->openReadOnly(remotePath) || watcher->openFileIdentity()!=remoteFileIdentity || !watcher->fileIdentityMatchesOpen()) return false;
    const qint64 remoteVersion=watcher->dataVersion();
    if (remoteVersion<0) return false;
    const quint64 dbGeneration=m_ctx.db->openGeneration(), generation=++m_qsoComparisonGeneration;
    auto cancelled=std::make_shared<std::atomic_bool>(false); m_qsoComparisonCancel=cancelled;
    m_qsoComparisonTimer.stop(); m_qsoComparisonRemoteWatcher=std::move(watcher); m_qsoComparisonRemoteVersion=remoteVersion;
    m_qsoComparisonBusy=true; m_qsoComparisonSummary.clear(); m_qsoComparisonRows.clear(); emit qsoComparisonChanged();
    QPointer<NetController> self(this);
    m_qsoComparisonPool.start([self,cancelled,localPath,remotePath,identity,stamp,localFileIdentity,remoteFileIdentity,dbGeneration,generation] {
        ContestNetReconcile comparison; QVariantMap counts{{QStringLiteral("matching"),0},{QStringLiteral("localOnly"),0},{QStringLiteral("remoteOnly"),0},
            {QStringLiteral("revisionDifference"),0},{QStringLiteral("contentConflict"),0},{QStringLiteral("deletionConflict"),0}};
        QVariantList rows; QString error; qint64 localWatermark=0,remoteWatermark=0; QString remoteIdentity;
        if (!comparison.begin(localPath,remotePath)) error=comparison.error();
        else if (comparison.localIdentity()!=identity || comparison.localFileIdentity()!=localFileIdentity || comparison.remoteFileIdentity()!=remoteFileIdentity)
            error=QStringLiteral("A log file changed before comparison started");
        else {
            localWatermark=comparison.localWatermark(); remoteWatermark=comparison.remoteWatermark(); remoteIdentity=comparison.remoteIdentity();
            bool more=true;
            while (more && !cancelled->load()) {
                const auto page=comparison.next(128);
                if (!page.ok) { error=page.error; break; }
                for (const auto& difference:page.rows) {
                    QString kind;
                    switch (difference.kind) {
                    case ContestNetDifference::Kind::MatchingFingerprint: kind=QStringLiteral("matching"); break;
                    case ContestNetDifference::Kind::LocalOnly: kind=QStringLiteral("localOnly"); break;
                    case ContestNetDifference::Kind::RemoteOnly: kind=QStringLiteral("remoteOnly"); break;
                    case ContestNetDifference::Kind::RevisionDifference: kind=QStringLiteral("revisionDifference"); break;
                    case ContestNetDifference::Kind::ContentConflict: kind=QStringLiteral("contentConflict"); break;
                    case ContestNetDifference::Kind::DeletionConflict: kind=QStringLiteral("deletionConflict"); break;
                    }
                    counts[kind]=counts.value(kind).toLongLong()+1;
                    if (kind!=QLatin1String("matching") && rows.size()<200) {
                        QVariantList fields;
                        for (const auto& field:difference.fields)
                            fields.append(QVariantMap{{QStringLiteral("name"),field.name},{QStringLiteral("local"),field.localValue},{QStringLiteral("remote"),field.remoteValue},
                                {QStringLiteral("localPresent"),field.localPresent},{QStringLiteral("remotePresent"),field.remotePresent},{QStringLiteral("nameTruncated"),field.nameTruncated},
                                {QStringLiteral("localTruncated"),field.localTruncated},{QStringLiteral("remoteTruncated"),field.remoteTruncated}});
                        rows.append(QVariantMap{{QStringLiteral("uuid"),difference.uuid},{QStringLiteral("kind"),kind},
                            {QStringLiteral("localCall"),difference.local.call},{QStringLiteral("localBand"),difference.local.band},
                            {QStringLiteral("localMode"),difference.local.mode},{QStringLiteral("localDate"),difference.local.date},
                            {QStringLiteral("localRevision"),difference.local.present?QVariant(difference.local.revision):QVariant()},
                            {QStringLiteral("localDeleted"),difference.local.deleted}, {QStringLiteral("localHash"),QString::fromLatin1(difference.local.contentHash.toHex())},
                            {QStringLiteral("remoteCall"),difference.remote.call},{QStringLiteral("remoteBand"),difference.remote.band},
                            {QStringLiteral("remoteMode"),difference.remote.mode},{QStringLiteral("remoteDate"),difference.remote.date},
                            {QStringLiteral("remoteRevision"),difference.remote.present?QVariant(difference.remote.revision):QVariant()},
                            {QStringLiteral("remoteDeleted"),difference.remote.deleted}, {QStringLiteral("remoteHash"),QString::fromLatin1(difference.remote.contentHash.toHex())},
                            {QStringLiteral("fields"),fields},{QStringLiteral("fieldsOmitted"),difference.fieldsOmitted}});
                    }
                }
                more=page.hasMore;
            }
        }
        if (cancelled->load()) error=QStringLiteral("Comparison cancelled");
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,cancelled,localPath,remotePath,identity,stamp,localFileIdentity,remoteFileIdentity,dbGeneration,generation,counts,rows,error,localWatermark,remoteWatermark,remoteIdentity] {
            if (!self || self->m_qsoComparisonGeneration!=generation) return;
            self->m_qsoComparisonBusy=false; self->m_qsoComparisonCancel.reset();
            if (cancelled->load() || !error.isEmpty()) {
                self->m_qsoComparisonRemoteWatcher.reset();
                self->m_qsoComparisonRows.clear(); self->m_qsoComparisonSummary={{QStringLiteral("error"),cancelled->load()?self->tr("Comparison cancelled"):error}};
            } else if (!self->m_ctx.db || !self->m_ctx.db->isOpen() || self->m_ctx.db->path()!=localPath ||
                self->m_ctx.db->identity()!=identity || self->m_ctx.db->openGeneration()!=dbGeneration ||
                self->m_ctx.db->openFileIdentity()!=localFileIdentity || !self->m_ctx.db->fileIdentityMatchesOpen() ||
                fileidentity::read(remotePath)!=remoteFileIdentity) {
                self->m_qsoComparisonRemoteWatcher.reset();
                self->m_qsoComparisonRows.clear(); self->m_qsoComparisonSummary={{QStringLiteral("error"),self->tr("A log changed; compare again.")}};
            } else {
                self->m_qsoComparisonPath=localPath; self->m_qsoComparisonIdentity=identity; self->m_qsoComparisonStamp=stamp;
                self->m_qsoComparisonOpenGeneration=dbGeneration; self->m_qsoComparisonFileIdentity=localFileIdentity;
                self->m_qsoComparisonRemotePath=remotePath; self->m_qsoComparisonRemoteFileIdentity=remoteFileIdentity;
                self->m_qsoComparisonRows=rows; self->m_qsoComparisonSummary=counts;
                const qint64 differences=counts.value(QStringLiteral("localOnly")).toLongLong()+counts.value(QStringLiteral("remoteOnly")).toLongLong()+
                    counts.value(QStringLiteral("revisionDifference")).toLongLong()+counts.value(QStringLiteral("contentConflict")).toLongLong()+counts.value(QStringLiteral("deletionConflict")).toLongLong();
                self->m_qsoComparisonSummary.insert(QStringLiteral("differences"),differences);
                self->m_qsoComparisonSummary.insert(QStringLiteral("truncated"),differences>rows.size());
                self->m_qsoComparisonSummary.insert(QStringLiteral("localWatermark"),localWatermark); self->m_qsoComparisonSummary.insert(QStringLiteral("remoteWatermark"),remoteWatermark);
                self->m_qsoComparisonSummary.insert(QStringLiteral("remoteIdentity"),remoteIdentity); self->m_qsoComparisonSummary.insert(QStringLiteral("remotePath"),remotePath);
                const bool stale=self->m_ctx.db->changeStamp()!=stamp || !self->m_qsoComparisonRemoteWatcher ||
                    !self->m_qsoComparisonRemoteWatcher->fileIdentityMatchesOpen() ||
                    self->m_qsoComparisonRemoteWatcher->dataVersion()!=self->m_qsoComparisonRemoteVersion;
                self->m_qsoComparisonSummary.insert(QStringLiteral("stale"),stale);
                if (!stale) self->m_qsoComparisonTimer.start(); else self->m_qsoComparisonRemoteWatcher.reset();
            }
            emit self->qsoComparisonChanged();
        },Qt::QueuedConnection);
    });
    return true;
}

void NetController::cancelQsoComparison()
{
    ++m_qsoReviewGeneration; m_qsoReviewBusy=false; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); emit qsoReviewChanged();
    if (m_qsoComparisonCancel) m_qsoComparisonCancel->store(true);
    if (!m_qsoComparisonBusy) {
        m_qsoComparisonTimer.stop(); m_qsoComparisonRemoteWatcher.reset(); m_qsoComparisonSummary.clear(); m_qsoComparisonRows.clear();
        emit qsoComparisonChanged();
    }
}

bool NetController::qsoComparisonCurrent() const
{
    return !m_qsoComparisonBusy && m_ctx.db && m_ctx.db->isOpen() && !m_qsoComparisonSummary.isEmpty()
        && !m_qsoComparisonSummary.value(QStringLiteral("stale")).toBool() && m_ctx.db->path()==m_qsoComparisonPath
        && m_ctx.db->identity()==m_qsoComparisonIdentity && m_ctx.db->openGeneration()==m_qsoComparisonOpenGeneration
        && m_ctx.db->openFileIdentity()==m_qsoComparisonFileIdentity && m_ctx.db->fileIdentityMatchesOpen()
        && m_ctx.db->changeStamp()==m_qsoComparisonStamp && fileidentity::read(m_qsoComparisonRemotePath)==m_qsoComparisonRemoteFileIdentity
        && m_qsoComparisonRemoteWatcher && m_qsoComparisonRemoteWatcher->fileIdentityMatchesOpen()
        && m_qsoComparisonRemoteWatcher->dataVersion()==m_qsoComparisonRemoteVersion;
}
bool NetController::reviewQsoComparison(const QString& uuid)
{
    if (m_qsoReviewBusy || uuid.isEmpty() || !qsoComparisonCurrent()) return false;
    m_reviewFromNetwork=false; m_reviewWireOriginal.reset();
    QVariantMap selected;
    for (const auto& value:m_qsoComparisonRows) if (value.toMap().value(QStringLiteral("uuid")).toString()==uuid) { selected=value.toMap(); break; }
    if (selected.isEmpty()) return false;
    const QString local=m_qsoComparisonPath, remote=m_qsoComparisonRemotePath, localId=m_qsoComparisonIdentity;
    const QString remoteId=m_qsoComparisonSummary.value(QStringLiteral("remoteIdentity")).toString();
    const QByteArray localFile=m_qsoComparisonFileIdentity, remoteFile=m_qsoComparisonRemoteFileIdentity;
    const quint64 generation=++m_qsoReviewGeneration; m_qsoReviewBusy=true; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); emit qsoReviewChanged();
    QPointer<NetController> self(this);
    m_qsoComparisonPool.start([self,local,remote,localId,remoteId,localFile,remoteFile,selected,uuid,generation] {
        QVariantMap output; QString error; ContestNetInventory a,b;
        std::shared_ptr<contestqso::Receiver> candidate;
        contestqso::Review existingReview;
        if (!a.begin(local) || !b.begin(remote)) error=QStringLiteral("Cannot open a log snapshot");
        else if (a.logIdentity()!=localId || b.logIdentity()!=remoteId || a.fileIdentity()!=localFile || b.fileIdentity()!=remoteFile) error=QStringLiteral("A log file changed");
        else {
            const auto left=a.findUuid(uuid,4*1024*1024), right=b.findUuid(uuid,4*1024*1024);
            if (!left.ok || !right.ok) error=!left.ok?left.error:right.error;
            else {
                auto matches=[&](const ContestNetInventoryPage& page,const char* hashKey,const char* revKey,const char* deletedKey) {
                    const auto expected=selected.value(QLatin1String(hashKey)).toString();
                    if (expected.isEmpty()) return page.rows.isEmpty();
                    if (page.rows.size()!=1) return false;
                    const auto& row=page.rows.first();
                    return QString::fromLatin1(row.contentHash.toHex())==expected && row.revision==selected.value(QLatin1String(revKey)).toInt()
                        && row.deleted==selected.value(QLatin1String(deletedKey)).toBool();
                };
                if (!matches(left,"localHash","localRevision","localDeleted") || !matches(right,"remoteHash","remoteRevision","remoteDeleted")) error=QStringLiteral("A QSO changed; compare again");
                else {
                    QMap<QString,QString> localFields,remoteFields;
                    auto fill=[](const ContestNetInventoryPage& page,QMap<QString,QString>& fields) {
                        if (page.rows.isEmpty()) return;
                        const auto document=adif::parse(page.rows.first().adifPayload);
                        if (document.records.size()==1) for (const auto& f:document.records.first().fields()) fields.insert(f.name,f.value);
                    };
                    fill(left,localFields); fill(right,remoteFields); QSet<QString> names(localFields.keyBegin(),localFields.keyEnd());
                    for (auto it=remoteFields.cbegin();it!=remoteFields.cend();++it) names.insert(it.key());
                    QStringList ordered=names.values(); ordered.sort(Qt::CaseSensitive); QVariantList fields;
                    bool hasLongFields=false;
                    for (const auto& name:ordered) {
                        if (name.size()>2048 || localFields.value(name).size()>2048 || remoteFields.value(name).size()>2048) hasLongFields=true;
                        fields.append(QVariantMap{{QStringLiteral("name"),name},{QStringLiteral("local"),localFields.value(name)},
                        {QStringLiteral("remote"),remoteFields.value(name)},{QStringLiteral("localPresent"),localFields.contains(name)},{QStringLiteral("remotePresent"),remoteFields.contains(name)}});
                    }
                    output={{QStringLiteral("ok"),true},{QStringLiteral("uuid"),uuid},{QStringLiteral("kind"),selected.value(QStringLiteral("kind"))},
                            {QStringLiteral("localDeleted"),selected.value(QStringLiteral("localDeleted"))},{QStringLiteral("remoteDeleted"),selected.value(QStringLiteral("remoteDeleted"))},
                            {QStringLiteral("fields"),fields},{QStringLiteral("hasLongFields"),hasLongFields}};
                    if (right.rows.size()==1 && ((left.rows.isEmpty() && !right.rows.first().deleted)
                        || (left.rows.size()==1 && !left.rows.first().deleted && selected.value(QStringLiteral("kind"))!=QLatin1String("revisionDifference")))) {
                        const QString transfer=QUuid::createUuid().toString(QUuid::WithoutBraces);
                        contestqso::Encoder encoder(transfer,remoteId,right.rows.first());
                        auto prepared=std::make_shared<contestqso::Receiver>(QStringLiteral("offline"),transfer);
                        if (encoder.ok()) {
                            for (int index=0;index<encoder.count();++index) if (!prepared->accept(QStringLiteral("offline"),encoder.frame(index))) break;
                            if (prepared->complete()) candidate=prepared;
                        }
                    }
                    if (candidate && !left.rows.isEmpty()) {
                        LogDatabase reviewDb;
                        if (reviewDb.openReadOnly(local) && reviewDb.openFileIdentity()==localFile) existingReview=contestqso::reviewExisting(reviewDb,localId,*candidate);
                        const auto& row=left.rows.first();
                        if (!existingReview.ok || existingReview.uuid!=row.uuid || existingReview.localRevision!=row.revision || existingReview.localDeleted!=row.deleted || existingReview.localHash!=row.contentHash)
                            { candidate.reset(); existingReview={}; }
                    }
                    output.insert(QStringLiteral("canInsert"),bool(candidate) && left.rows.isEmpty() && !hasLongFields);
                    output.insert(QStringLiteral("canApply"),bool(candidate) && existingReview.ok && !hasLongFields);
                    if (!a.fileIdentityCurrent() || !b.fileIdentityCurrent()) { output.clear(); candidate.reset(); error=QStringLiteral("A log file changed"); }
                }
            }
        }
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,generation,output,error,candidate,existingReview] {
            if (!self || self->m_qsoReviewGeneration!=generation) return;
            self->m_qsoReviewBusy=false;
            if (!self->qsoComparisonCurrent()) self->m_qsoReview={{QStringLiteral("error"),self->tr("A log changed; compare again.")}};
            else if (!error.isEmpty()) self->m_qsoReview={{QStringLiteral("error"),error}};
            else {
                self->m_qsoReview=output; self->m_reviewedMissing=candidate; self->m_reviewedExisting=existingReview;
                self->m_reviewedLongOffsets.clear(); const auto fields=output.value(QStringLiteral("fields")).toList();
                for (int i=0;i<fields.size();++i) {
                    const auto field=fields.at(i).toMap();
                    for (const auto& part:{QStringLiteral("name"),QStringLiteral("local"),QStringLiteral("remote")})
                        if (field.value(part).toString().size()>2048) self->m_reviewedLongOffsets.insert(QString::number(i)+QLatin1Char(':')+part,0);
                }
                self->m_qsoReview.insert(QStringLiteral("longRemaining"),self->m_reviewedLongOffsets.size());
            }
            emit self->qsoReviewChanged();
        },Qt::QueuedConnection);
    });
    return true;
}

QVariantMap NetController::qsoLongFieldPage(int fieldIndex,const QString& part,int offset)
{
    if (m_qsoReviewBusy || !qsoReviewCurrent() || (part!=QLatin1String("name") && part!=QLatin1String("local") && part!=QLatin1String("remote"))) return {};
    const auto fields=m_qsoReview.value(QStringLiteral("fields")).toList();
    if (fieldIndex<0 || fieldIndex>=fields.size()) return {};
    const auto key=QString::number(fieldIndex)+QLatin1Char(':')+part;
    if (!m_reviewedLongOffsets.contains(key)) return {};
    int expected=m_reviewedLongOffsets.value(key);
    if (offset==0) expected=0;
    if (offset!=expected || offset<0) return {};
    const QString value=fields.at(fieldIndex).toMap().value(part).toString();
    if (offset>=value.size()) return {};
    int end=qMin(offset+2048,int(value.size()));
    if (end<value.size() && value.at(end-1).isHighSurrogate() && value.at(end).isLowSurrogate()) --end;
    const QString text=value.mid(offset,end-offset); const bool done=end==value.size();
    m_reviewedLongOffsets[key]=done?-1:end;
    int remaining=0; for (auto it=m_reviewedLongOffsets.cbegin();it!=m_reviewedLongOffsets.cend();++it) if (it.value()!=-1) ++remaining;
    const bool ready=remaining==0;
    m_qsoReview.insert(QStringLiteral("longRemaining"),remaining);
    m_qsoReview.insert(QStringLiteral("canInsert"),ready && bool(m_reviewedMissing) && m_qsoReview.value(QStringLiteral("kind"))==QLatin1String("remoteOnly") && !m_qsoReview.value(QStringLiteral("remoteDeleted")).toBool());
    m_qsoReview.insert(QStringLiteral("canApply"),ready && bool(m_reviewedMissing) && m_reviewedExisting.ok);
    emit qsoReviewChanged();
    return {{QStringLiteral("text"),text},{QStringLiteral("next"),end},{QStringLiteral("done"),done},{QStringLiteral("total"),value.size()}};
}

QString NetController::applyReviewedMissingQso()
{
    if (m_qsoReviewBusy || !m_reviewedMissing || !m_qsoReview.value(QStringLiteral("ok")).toBool()
        || !m_qsoReview.value(QStringLiteral("canInsert")).toBool() || !qsoReviewCurrent())
        return tr("Review the current comparison again before importing.");
    const auto result=contestqso::applyMissing(*m_ctx.db,m_reviewFromNetwork?m_reviewWireIdentity:m_qsoComparisonIdentity,*m_reviewedMissing);
    if (!result.ok) return result.error;
    m_qsoComparisonTimer.stop(); m_qsoComparisonRemoteWatcher.reset(); m_qsoComparisonSummary.insert(QStringLiteral("stale"),true);
    ++m_qsoReviewGeneration; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); m_reviewFromNetwork=false; m_reviewWireOriginal.reset(); emit qsoReviewChanged(); emit qsoComparisonChanged();
    if (result.inserted && m_ctx.reviewedQsoInserted) m_ctx.reviewedQsoInserted(result.id);
    return {};
}

QString NetController::applyReviewedExistingQso()
{
    if (m_qsoReviewBusy || !m_reviewedMissing || !m_reviewedExisting.ok || !m_qsoReview.value(QStringLiteral("canApply")).toBool() || !qsoReviewCurrent())
        return tr("Review the current comparison again before applying changes.");
    const auto before=m_ctx.db->record(m_reviewedExisting.id);
    const QString oldCall=before?before->value(QStringLiteral("CALL")):QString();
    const bool deleted=m_reviewedMissing->row().deleted;
    const auto result=contestqso::applyReviewed(*m_ctx.db,m_reviewFromNetwork?m_reviewWireIdentity:m_qsoComparisonIdentity,*m_reviewedMissing,m_reviewedExisting);
    if (!result.ok) return result.error;
    m_qsoComparisonTimer.stop(); m_qsoComparisonRemoteWatcher.reset(); m_qsoComparisonSummary.insert(QStringLiteral("stale"),true);
    ++m_qsoReviewGeneration; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); m_reviewFromNetwork=false; m_reviewWireOriginal.reset(); emit qsoReviewChanged(); emit qsoComparisonChanged();
    if (m_ctx.reviewedQsoChanged) m_ctx.reviewedQsoChanged(result.id,deleted,oldCall);
    return {};
}

bool NetController::qsoReviewCurrent() const
{
    if (!m_reviewFromNetwork) return qsoComparisonCurrent();
    return m_net.running() && m_reviewWireOriginal && m_wireReceiver==m_reviewWireOriginal && m_wireReceiver->complete()
        && m_ctx.db && m_ctx.db->isOpen() && m_ctx.db->path()==m_reviewWirePath && m_ctx.db->identity()==m_reviewWireIdentity
        && m_ctx.db->openGeneration()==m_reviewWireDbGeneration && m_ctx.db->openFileIdentity()==m_reviewWireFileIdentity
        && m_ctx.db->fileIdentityMatchesOpen() && m_ctx.db->changeStamp()==m_reviewWireStamp;
}
void NetController::invalidateNetworkReview()
{
    if (!m_reviewFromNetwork) return;
    ++m_qsoReviewGeneration; m_qsoReviewBusy=false; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={};
    m_reviewedLongOffsets.clear(); m_reviewFromNetwork=false; m_reviewWireOriginal.reset(); emit qsoReviewChanged();
}
bool NetController::reviewExperimentalQso()
{
    if (m_qsoComparisonBusy || m_qsoReviewBusy || !m_net.running() || !m_wireReceiver || !m_wireReceiver->complete()
        || !m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen()) return false;
    const QString path=m_ctx.db->path(), identity=m_ctx.db->identity(), stamp=m_ctx.db->changeStamp(), sender=m_wireSender;
    const QByteArray file=m_ctx.db->openFileIdentity(); const quint64 dbGeneration=m_ctx.db->openGeneration();
    if (identity.isEmpty() || stamp.isEmpty() || file.isEmpty()) return false;
    const bool secure=!m_wireKey.isEmpty(); const auto original=m_wireReceiver;
    const auto received=std::make_shared<contestqso::Receiver>(*original);
    m_qsoComparisonTimer.stop(); m_qsoComparisonRemoteWatcher.reset();
    if (!m_qsoComparisonSummary.isEmpty()) { m_qsoComparisonSummary.insert(QStringLiteral("stale"),true); emit qsoComparisonChanged(); }
    m_reviewFromNetwork=true; m_reviewWireOriginal=original; m_reviewWirePath=path; m_reviewWireIdentity=identity; m_reviewWireStamp=stamp;
    m_reviewWireFileIdentity=file; m_reviewWireDbGeneration=dbGeneration;
    const quint64 generation=++m_qsoReviewGeneration; m_qsoReviewBusy=true; m_qsoReview.clear(); m_reviewedMissing.reset(); m_reviewedExisting={}; m_reviewedLongOffsets.clear(); emit qsoReviewChanged();
    QPointer<NetController> self(this);
    m_qsoComparisonPool.start([self,path,identity,file,sender,secure,received,generation] {
        QVariantMap output; QString error; contestqso::Review review; ContestNetInventory inventory;
        const auto incoming=received->row();
        if (!inventory.begin(path) || inventory.logIdentity()!=identity || inventory.fileIdentity()!=file) error=QStringLiteral("Destination log changed or could not be opened");
        else {
            const auto local=inventory.findUuid(incoming.uuid,4*1024*1024);
            if (!local.ok) error=local.error;
            else {
                QMap<QString,QString> left,right;
                if (!local.rows.isEmpty()) { const auto doc=adif::parse(local.rows.first().adifPayload); if (doc.records.size()==1) for (const auto& f:doc.records.first().fields()) left.insert(f.name,f.value); }
                const auto doc=adif::parse(incoming.adifPayload); if (doc.records.size()!=1) error=QStringLiteral("Invalid received ADIF");
                else {
                    for (const auto& f:doc.records.first().fields()) right.insert(f.name,f.value);
                    QSet<QString> names(left.keyBegin(),left.keyEnd()); for (auto it=right.cbegin();it!=right.cend();++it) names.insert(it.key());
                    QStringList ordered=names.values(); ordered.sort(Qt::CaseSensitive); QVariantList fields; bool longFields=false;
                    for (const auto& name:ordered) {
                        if (name.size()>2048 || left.value(name).size()>2048 || right.value(name).size()>2048) longFields=true;
                        fields.append(QVariantMap{{QStringLiteral("name"),name},{QStringLiteral("local"),left.value(name)},{QStringLiteral("remote"),right.value(name)},
                            {QStringLiteral("localPresent"),left.contains(name)},{QStringLiteral("remotePresent"),right.contains(name)}});
                    }
                    QString kind=QStringLiteral("remoteOnly"); bool canInsert=local.rows.isEmpty() && !incoming.deleted, canApply=false;
                    if (!local.rows.isEmpty()) {
                        const auto& current=local.rows.first();
                        kind=current.deleted!=incoming.deleted?QStringLiteral("deletionConflict"):current.contentHash!=incoming.contentHash?QStringLiteral("contentConflict"):QStringLiteral("matching");
                        if (!current.deleted && kind!=QLatin1String("matching")) {
                            LogDatabase db; if (db.openReadOnly(path) && db.openFileIdentity()==file) review=contestqso::reviewExisting(db,identity,*received);
                            if (!review.ok || review.uuid!=current.uuid || review.localRevision!=current.revision || review.localDeleted!=current.deleted || review.localHash!=current.contentHash) error=QStringLiteral("Cannot pin current QSO review");
                            else canApply=true;
                        }
                    }
                    output={{QStringLiteral("ok"),true},{QStringLiteral("fromNetwork"),true},{QStringLiteral("transportSecure"),secure},{QStringLiteral("sender"),sender},{QStringLiteral("sourceLog"),received->sourceLog()},
                        {QStringLiteral("uuid"),incoming.uuid},{QStringLiteral("kind"),kind},{QStringLiteral("localDeleted"),!local.rows.isEmpty() && local.rows.first().deleted},
                        {QStringLiteral("remoteDeleted"),incoming.deleted},{QStringLiteral("fields"),fields},{QStringLiteral("hasLongFields"),longFields},
                        {QStringLiteral("canInsert"),canInsert && !longFields},{QStringLiteral("canApply"),canApply && !longFields}};
                    if (!inventory.fileIdentityCurrent()) error=QStringLiteral("Destination log changed");
                }
            }
        }
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,generation,output,error,received,review] {
            if (!self || self->m_qsoReviewGeneration!=generation) return;
            self->m_qsoReviewBusy=false;
            if (!self->qsoReviewCurrent()) self->m_qsoReview={{QStringLiteral("error"),self->tr("The log or received transfer changed; review again.")},{QStringLiteral("fromNetwork"),true}};
            else if (!error.isEmpty()) self->m_qsoReview={{QStringLiteral("error"),error},{QStringLiteral("fromNetwork"),true}};
            else {
                self->m_qsoReview=output; self->m_reviewedMissing=received; self->m_reviewedExisting=review; self->m_reviewedLongOffsets.clear();
                const auto fields=output.value(QStringLiteral("fields")).toList();
                for (int i=0;i<fields.size();++i) { const auto field=fields.at(i).toMap();
                    for (const auto& part:{QStringLiteral("name"),QStringLiteral("local"),QStringLiteral("remote")})
                        if (field.value(part).toString().size()>2048) self->m_reviewedLongOffsets.insert(QString::number(i)+QLatin1Char(':')+part,0);
                }
                self->m_qsoReview.insert(QStringLiteral("longRemaining"),self->m_reviewedLongOffsets.size());
            }
            emit self->qsoReviewChanged();
        },Qt::QueuedConnection);
    });
    return true;
}

void NetController::clearExperimentalQso()
{
    invalidateNetworkReview();
    ++m_wireGeneration; m_qsoWireTimer.stop(); m_qsoWireExpiry.stop(); m_qsoWireRetry.stop(); m_wireServeLimit.invalidate(); m_wireIndices.clear(); m_wireEncoder.reset(); m_wireReceiver.reset();
    m_wirePeer.clear(); m_wireSender.clear(); m_wireTransferIn.clear(); m_wireTransferOut.clear(); m_wirePreview.clear();
    m_wireKey.fill('\0'); m_wireKey.clear(); m_wireSeenNonces.clear(); m_wirePreparing=false; m_wireStatus.clear(); emit experimentalQsoChanged();
}
QString NetController::generateExperimentalQsoKey() const
{
    QByteArray key(32,Qt::Uninitialized); for (char& byte:key) byte=char(QRandomGenerator::system()->bounded(256));
    const auto hex=QString::fromLatin1(key.toHex()); key.fill('\0'); return hex;
}
QString NetController::setExperimentalQsoKey(const QString& hexKey)
{
    const QString clean=hexKey.trimmed();
    static const QRegularExpression valid(QStringLiteral("^[0-9a-fA-F]{64}$"));
    if (!clean.isEmpty() && !valid.match(clean).hasMatch()) return tr("Use a random 64-character hexadecimal key, or leave it empty for unencrypted transfer.");
    clearExperimentalQso();
    if (!clean.isEmpty()) m_wireKey=QByteArray::fromHex(clean.toLatin1());
    m_wireStatus=m_wireKey.isEmpty()?tr("Unencrypted transfer selected."):tr("Shared-key protection selected for this session.");
    emit experimentalQsoChanged(); return {};
}
bool NetController::sendExperimentalWireFrame(const QString& type,const QJsonObject& body)
{
    if (m_wireKey.isEmpty()) { emit experimentalQsoFrameSent(type,body); send(type,body); return true; }
    const auto sealed=contestsecure::seal(m_wireKey,m_group,m_id,body.value(QStringLiteral("to")).toString(),type,body);
    if (!sealed.ok) { m_wireStatus=sealed.error; emit experimentalQsoChanged(); return false; }
    auto envelope=sealed.frame; envelope.insert(QStringLiteral("seq"),std::numeric_limits<qint64>::max()); envelope.insert(QStringLiteral("session"),m_sessionId);
    envelope.insert(QStringLiteral("protocol"),2); envelope.insert(QStringLiteral("name"),m_name);
    if (ContestNet::pack(m_group,m_id,QStringLiteral("qso_secure_v1"),envelope).size()>1472) {
        m_wireStatus=tr("Protected datagram too large; shorten station or network identifiers."); emit experimentalQsoChanged(); return false;
    }
    emit experimentalQsoFrameSent(QStringLiteral("qso_secure_v1"),sealed.frame); send(QStringLiteral("qso_secure_v1"),sealed.frame); return true;
}

QString NetController::armExperimentalQsoReceiver(const QString& sender,const QString& transfer)
{
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z0-9_.:-]{1,128}$"));
    if (!m_net.running() || !identifier.match(sender).hasMatch() || !identifier.match(transfer).hasMatch() || sender==m_id)
        return tr("Enter a running network, a different sender ID and a valid transfer ID.");
    invalidateNetworkReview();
    m_wireReceiver=std::make_shared<contestqso::Receiver>(sender,transfer); m_wireSender=sender; m_wireTransferIn=transfer; m_wirePreview.clear(); m_qsoWireRetry.start();
    m_wireStatus=tr("Waiting for the selected sender and transfer."); m_qsoWireExpiry.start(); emit experimentalQsoChanged(); return {};
}
QString NetController::sendExperimentalQso(const QString& receiver,const QString& uuid,const QString& transfer)
{
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z0-9_.:-]{1,128}$"));
    if (!m_net.running() || !m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen() || receiver==m_id
        || !identifier.match(receiver).hasMatch() || !identifier.match(uuid).hasMatch() || !identifier.match(transfer).hasMatch())
        return tr("Enter a valid QSO UUID, recipient and transfer ID on a running network.");
    if (experimentalQsoSending()) return tr("A QSO transfer is already being prepared or sent.");
    const QString path=m_ctx.db->path(), identity=m_ctx.db->identity(), stamp=m_ctx.db->changeStamp(); const auto file=m_ctx.db->openFileIdentity(); const auto dbGeneration=m_ctx.db->openGeneration();
    if (identity.isEmpty() || stamp.isEmpty()) return tr("Cannot identify the source log.");
    const int fragmentSize=m_wireKey.isEmpty()?512:256;
    const quint64 generation=++m_wireGeneration; m_wirePreparing=true; m_wireEncoder.reset(); m_wireIndices.clear(); m_wirePeer=receiver; m_wireTransferOut=transfer; m_wireServeLimit.invalidate();
    m_wireStatus=tr("Preparing the selected QSO…"); emit experimentalQsoChanged(); QPointer<NetController> self(this);
    m_qsoWirePool.start([self,path,identity,stamp,file,dbGeneration,generation,uuid,transfer,receiver,fragmentSize] {
        QString error; std::shared_ptr<contestqso::Encoder> encoder; ContestNetInventory inv;
        if (!inv.begin(path) || inv.logIdentity()!=identity || inv.fileIdentity()!=file) error=QStringLiteral("Source log changed or could not be opened");
        else {
            const auto page=inv.findUuid(uuid,4*1024*1024);
            if (!page.ok) error=page.error;
            else if (page.rows.size()!=1) error=QStringLiteral("QSO not found");
            else { encoder=std::make_shared<contestqso::Encoder>(transfer,identity,page.rows.first(),fragmentSize); if (!encoder->ok()) { error=encoder->error(); encoder.reset(); } }
            if (!inv.fileIdentityCurrent()) { error=QStringLiteral("Source log changed"); encoder.reset(); }
        }
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,path,identity,stamp,file,dbGeneration,generation,receiver,encoder,error] {
            if (!self || self->m_wireGeneration!=generation) return;
            self->m_wirePreparing=false;
            if (!self->m_net.running() || !self->m_ctx.db || self->m_ctx.db->path()!=path || self->m_ctx.db->identity()!=identity
                || self->m_ctx.db->openGeneration()!=dbGeneration || self->m_ctx.db->openFileIdentity()!=file || !self->m_ctx.db->fileIdentityMatchesOpen()
                || self->m_ctx.db->changeStamp()!=stamp)
                self->m_wireStatus=self->tr("The network or source log changed.");
            else if (!error.isEmpty() || !encoder) self->m_wireStatus=error;
            else {
                self->m_wireEncoder=encoder; self->m_wirePeer=receiver;
                for (int i=0;i<encoder->count();++i) self->m_wireIndices.append(i);
                self->m_wireStatus=self->tr("Sending QSO fragments…"); self->m_qsoWireExpiry.start(); self->m_qsoWireTimer.start();
            }
            emit self->experimentalQsoChanged();
        },Qt::QueuedConnection);
    });
    return {};
}
QString NetController::requestExperimentalQsoMissing() { return requestExperimentalQsoMissingImpl(true); }
QString NetController::requestExperimentalQsoMissingImpl(bool extendExpiry)
{
    if (!m_net.running() || !m_wireReceiver || m_wireReceiver->complete()) return tr("No incomplete QSO transfer is ready.");
    if (m_wireReceiver->failed()) return m_wireReceiver->error();
    auto body=m_wireReceiver->missingRequest(0);
    const QString type=body.isEmpty()?QStringLiteral("qso_first_v1"):QStringLiteral("qso_missing_v1");
    if (body.isEmpty()) body={{QStringLiteral("version"),1},{QStringLiteral("transfer"),m_wireTransferIn}};
    body.insert(QStringLiteral("to"),m_wireSender); if (!sendExperimentalWireFrame(type,body)) return m_wireStatus;
    if (extendExpiry) m_qsoWireExpiry.start(); return {};
}

QString NetController::configureDurableSerialAuthority(const QString& scope, const QString& authority)
{
    const QString s = scope.trimmed();
    const QString a = authority.trimmed();
    if (s.isEmpty() != a.isEmpty() || s.size() > 256 || a.size() > 256)
        return tr("Enter both a contest scope and an authority ID, or leave both empty to disable.");
    ++m_durableGeneration;
    m_durableRetry.stop();
    m_durableRetryRequestId.clear();
    m_durablePool.clear();
    m_durableBusy = false;
    m_durableBandEvent.clear();
    m_durableScope = s;
    m_durableAuthority = a;
    m_durableStatus = s.isEmpty() ? tr("Experimental serials disabled.") : tr("Configured; no request checked yet.");
    emit durableSerialStatusChanged();
    if (m_net.running() && !s.isEmpty()) QTimer::singleShot(0,this,&NetController::resumeDurableSerialRequest);
    return {};
}

QString NetController::configureDurableBandSerialAuthority(const QString& eventId, const QString& band, const QString& authority)
{
    const QString scope=LogDatabase::contestSerialBandScope(eventId,band);
    if (scope.isEmpty() || authority.trimmed().isEmpty() || authority.trimmed().size()>256) return tr("Enter a valid contest event, band and authority ID.");
    const QString session=m_ctx.durableSerialSession ? m_ctx.durableSerialSession() : QString();
    if (!session.isEmpty()) {
        if (!m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen()) return tr("Open the original log before configuring band serials.");
        QSqlQuery q(m_ctx.db->connection());
        q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(QStringLiteral("contest.bandSerialEvent.")+session);
        if (!q.exec()) return tr("Cannot check the contest event in the log.");
        const bool found=q.next();
        if (!found && q.lastError().isValid()) return tr("Cannot check the contest event in the log.");
        const QString current=found ? q.value(0).toString() : QString(); q.finish();
        if (current!=eventId) {
            QString error;
            if (!m_ctx.db->setContestBandEventBeforeRequests(session,current,eventId,&error))
                return tr("Could not set the contest event: %1").arg(error);
        }
    }
    const QString error=configureDurableSerialAuthority(scope,authority);
    if (!error.isEmpty()) return error;
    m_durableBandEvent=eventId;
    return {};
}

QString NetController::requestDurableSerial(int minimum)
{
    return requestDurableSerialImpl(minimum,{});
}

QString NetController::requestDurableSerialImpl(int minimum, const QString& expectedRequestId)
{
    if (minimum < 1) return tr("Enter a positive minimum serial.");
    if (!m_net.running() || m_durableScope.isEmpty() || m_durableAuthority.isEmpty())
        return tr("Enable the network and configure the contest scope and authority first.");
    if (m_durableBusy) return tr("Serial operation in progress; retry shortly.");
    if (!m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen())
        return tr("Open the original file-backed log before requesting a serial.");
    const QString activationSession=m_ctx.durableSerialSession ? m_ctx.durableSerialSession() : QString();
    const QString contestId=m_ctx.durableSerialContestId ? m_ctx.durableSerialContestId() : QString();
    if (m_ctx.durableSerialSession && activationSession.isEmpty())
        return tr("Open a tracked serial-enabled contest session first.");
    if (m_ctx.durableSerialContestId && contestId.isEmpty()) return tr("Open a tracked serial-enabled contest session first.");
    const QString path=m_ctx.db->path(), identity=m_ctx.db->identity();
    const QByteArray fileIdentity=m_ctx.db->openFileIdentity();
    if (fileIdentity.isEmpty()) return tr("A file-backed log is required.");
    const quint64 dbGeneration=m_ctx.db->openGeneration(), configGeneration=m_durableGeneration;
    const QString scope=m_durableScope, authority=m_durableAuthority, requester=m_id, bandEvent=m_durableBandEvent;
    const QString requestId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_durableBusy=true;
    QPointer<NetController> self(this);
    m_durablePool.start([self,path,identity,fileIdentity,dbGeneration,configGeneration,scope,authority,requester,requestId,minimum,expectedRequestId,activationSession,contestId,bandEvent] {
        ContestSerialRequest request;
        LogDatabase db;
        if (db.openExistingReadWrite(path) && db.openFileIdentity()==fileIdentity && db.fileIdentityMatchesOpen() && db.identity()==identity) {
            request=db.activeContestSerialRequest(scope,requester);
            if (!request.ok && request.error==QLatin1String("No active serial request") && expectedRequestId.isEmpty())
                request=db.beginContestSerialRequest(scope,requester,requestId,authority,minimum,activationSession,contestId,bandEvent);
            else if (!request.ok && request.error==QLatin1String("No active serial request") && !expectedRequestId.isEmpty())
                request.error=QStringLiteral("The pending request is no longer active");
            else if (request.ok && !expectedRequestId.isEmpty() && request.requestId!=expectedRequestId) {
                request.ok=false; request.error=QStringLiteral("A different serial request is active");
            }
            else if (request.ok && (request.authority!=authority || request.minimum!=minimum)) {
                request.ok=false; request.error=QStringLiteral("An active request has different authority or minimum");
            }
            if (request.ok && !activationSession.isEmpty()) {
                QString error; const auto bound=db.contestSerialActivationSession(scope,requester,request.requestId,&error);
                if (!error.isEmpty() || bound!=activationSession) {
                    request.ok=false; request.error=error.isEmpty() ? QStringLiteral("Serial request belongs to another activation or needs review") : error;
                }
            }
            if (request.ok && request.blocked) { request.ok=false; request.error=request.blockReason==QLatin1String("assigned")
                ? QStringLiteral("Serial grant conflicts with another request") : QStringLiteral("Serial grant was already retired"); }
            if (request.ok && request.state==QLatin1String("pending") && authority==requester) {
                const auto reservation=db.reserveContestSerial(scope,requester,request.requestId,request.minimum);
                if (!reservation.ok) { request.ok=false; request.error=reservation.error; }
                else request=db.acceptContestSerialGrant(scope,requester,request.requestId,authority,reservation.serial);
            }
        } else request.error=QStringLiteral("Cannot open the original log");
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,request,identity,fileIdentity,dbGeneration,configGeneration,expectedRequestId,activationSession,contestId] {
            if (!self || self->m_durableGeneration!=configGeneration) return;
            self->m_durableBusy=false;
            if (!self->m_ctx.db || self->m_ctx.db->openGeneration()!=dbGeneration || self->m_ctx.db->identity()!=identity ||
                self->m_ctx.db->openFileIdentity()!=fileIdentity || !self->m_ctx.db->fileIdentityMatchesOpen()) return;
            if (self->m_ctx.durableSerialSession && self->m_ctx.durableSerialSession()!=activationSession) return;
            if (self->m_ctx.durableSerialContestId && self->m_ctx.durableSerialContestId()!=contestId) return;
            if (!request.ok) {
                if (request.error==QLatin1String("Serial grant was already retired") || request.error==QLatin1String("Serial grant conflicts with another request")) {
                    self->m_durableRetry.stop();
                    self->m_durableStatus=request.error==QLatin1String("Serial grant conflicts with another request")
                        ? tr("Authority returned a serial already assigned for this band. Request paused; review the authorities and request.")
                        : tr("Authority returned a serial already retired for this band. Request paused; review the authority and request.");
                    emit self->durableSerialStatusChanged(); return;
                }
                if (!expectedRequestId.isEmpty() && (request.error==QLatin1String("The pending request is no longer active") || request.error==QLatin1String("A different serial request is active")))
                    self->m_durableRetry.stop();
                self->m_durableStatus=tr("Request failed: %1").arg(request.error);
            }
            else if (request.state==QLatin1String("granted")) {
                if (self->m_durableRetryRequestId==request.requestId) self->m_durableRetry.stop();
                const auto active=self->m_ctx.db->activeContestSerialRequest(request.scope,request.requester);
                if (!active.ok || active.state!=QLatin1String("granted") || active.requestId!=request.requestId ||
                    active.authority!=request.authority || active.serial!=request.serial)
                    self->m_durableStatus=tr("The serial grant changed; review the current request.");
                else self->m_durableStatus=tr("Experimental grant: %1; select it explicitly for a manual QSO.").arg(request.serial);
            }
            else if (self->m_net.running()) {
                const auto active=self->m_ctx.db->activeContestSerialRequest(request.scope,request.requester);
                if (!active.ok || active.requestId!=request.requestId || active.authority!=request.authority ||
                    active.minimum!=request.minimum || active.state!=QLatin1String("pending") || active.blocked) {
                    self->m_durableRetry.stop();
                    self->m_durableStatus=active.ok && active.blocked
                        ? (active.blockReason==QLatin1String("assigned")
                            ? tr("Authority returned a serial already assigned for this band. Request paused; review the authorities and request.")
                            : tr("Authority returned a serial already retired for this band. Request paused; review the authority and request."))
                        : tr("The serial request or contest changed; review it again.");
                    emit self->durableSerialStatusChanged(); return;
                }
                const QJsonObject body=contestserial::requestFrame(request);
                if (!body.isEmpty()) {
                    self->send(QStringLiteral("serial_request_v3"),body);
                    self->m_durableStatus=tr("Pending; no serial granted. Retrying while the authority is unavailable.");
                    self->m_durableRetryRequestId=request.requestId;
                    self->m_durableRetryMinimum=request.minimum;
                    self->m_durableRetryIdentity=identity;
                    self->m_durableRetryFileIdentity=fileIdentity;
                    self->m_durableRetryDbGeneration=dbGeneration;
                    self->m_durableRetry.start();
                    emit self->durableSerialRequestSent(body);
                }
            }
            emit self->durableSerialStatusChanged();
        },Qt::QueuedConnection);
    });
    return {};
}

void NetController::resumeDurableSerialRequest()
{
    if (m_durableBusy || !m_net.running() || m_durableScope.isEmpty() || m_durableAuthority.isEmpty() ||
        !m_ctx.db || !m_ctx.db->isOpen() ||
        m_ctx.db->openFileIdentity().isEmpty() || !m_ctx.db->fileIdentityMatchesOpen()) return;
    const QString path=m_ctx.db->path(), identity=m_ctx.db->identity();
    const QByteArray fileIdentity=m_ctx.db->openFileIdentity();
    const quint64 dbGeneration=m_ctx.db->openGeneration(), configGeneration=m_durableGeneration;
    const QString scope=m_durableScope, authority=m_durableAuthority, requester=m_id;
    m_durableBusy=true;
    QPointer<NetController> self(this);
    m_durablePool.start([self,path,identity,fileIdentity,dbGeneration,configGeneration,scope,authority,requester] {
        ContestSerialRequest request; LogDatabase db;
        if (db.openExistingReadWrite(path) && db.openFileIdentity()==fileIdentity && db.fileIdentityMatchesOpen() && db.identity()==identity)
            request=db.activeContestSerialRequest(scope,requester);
        else request.error=QStringLiteral("Cannot open the original log");
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,request,identity,fileIdentity,dbGeneration,configGeneration,authority] {
            if (!self || self->m_durableGeneration!=configGeneration) return;
            self->m_durableBusy=false;
            if (!self->m_net.running() || !self->m_ctx.db || self->m_ctx.db->openGeneration()!=dbGeneration ||
                self->m_ctx.db->identity()!=identity || self->m_ctx.db->openFileIdentity()!=fileIdentity ||
                !self->m_ctx.db->fileIdentityMatchesOpen()) return;
            if (request.ok && self->m_ctx.durableSerialSession) {
                QString error;
                const QString bound=self->m_ctx.db->contestSerialActivationSession(request.scope,request.requester,request.requestId,&error);
                const QString current=self->m_ctx.durableSerialSession();
                if (!error.isEmpty() || current.isEmpty() || bound!=current) {
                    self->m_durableStatus=tr("Saved serial request belongs to another activation or needs review.");
                    self->m_durableRetry.stop(); emit self->durableSerialStatusChanged(); return;
                }
            }
            if (!request.ok) {
                self->m_durableStatus=request.error==QLatin1String("No active serial request") ? tr("No saved serial request for this scope.") : tr("Cannot recover serial request: %1").arg(request.error);
            } else if (request.authority!=authority) {
                self->m_durableStatus=tr("The saved serial request names a different authority; review the configuration.");
            } else if (request.blocked) {
                self->m_durableRetry.stop();
                self->m_durableStatus=request.blockReason==QLatin1String("assigned")
                    ? tr("Authority returned a serial already assigned for this band. Request paused; review the authorities and request.")
                    : tr("Authority returned a serial already retired for this band. Request paused; review the authority and request.");
            } else if (request.state==QLatin1String("pending")) {
                self->requestDurableSerialImpl(request.minimum,request.requestId); return;
            } else {
                const auto active=self->m_ctx.db->activeContestSerialRequest(request.scope,request.requester);
                if (!active.ok || active.state!=QLatin1String("granted") || active.requestId!=request.requestId ||
                    active.authority!=request.authority || active.serial!=request.serial)
                    self->m_durableStatus=tr("The serial grant changed; review the current request.");
                else self->m_durableStatus=tr("Experimental grant: %1; select it explicitly for a manual QSO.").arg(request.serial);
            }
            emit self->durableSerialStatusChanged();
        },Qt::QueuedConnection);
    });
}

QVariantMap NetController::durableSerialGrantForQso() const
{
    return durableSerialGrantForQsoChecked(nullptr);
}

QVariantMap NetController::legacySerialReview() const
{
    if (!m_ctx.durableSerialSession || !m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen() ||
        m_durableScope.isEmpty() || m_durableAuthority.isEmpty()) return {};
    const QString session=m_ctx.durableSerialSession();
    if (session.isEmpty()) return {};
    const QString contestId=m_ctx.durableSerialContestId ? m_ctx.durableSerialContestId() : QString();
    if (m_ctx.durableSerialContestId && contestId.isEmpty()) return {};
    const auto request=m_ctx.db->activeContestSerialRequest(m_durableScope,m_id);
    if (!request.ok || request.authority!=m_durableAuthority) return {};
    QString error;
    if (!m_ctx.db->contestSerialActivationSession(request.scope,request.requester,request.requestId,&error).isEmpty() || !error.isEmpty()) return {};
    return {{QStringLiteral("scope"),request.scope},{QStringLiteral("requester"),request.requester},
            {QStringLiteral("requestId"),request.requestId},{QStringLiteral("authority"),request.authority},
            {QStringLiteral("minimum"),request.minimum},{QStringLiteral("serial"),request.serial},{QStringLiteral("state"),request.state},
            {QStringLiteral("session"),session},{QStringLiteral("contestId"),contestId},{QStringLiteral("logGeneration"),qulonglong(m_ctx.db->openGeneration())}};
}

QVariantMap NetController::bandSerialEventReview(int offset, const QString& expectedEvent, const QString& expectedSession) const
{
    if (!m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen())
        return {{QStringLiteral("error"),tr("Open the original log before reviewing contest serials.")}};
    const QString session=m_ctx.durableSerialSession ? m_ctx.durableSerialSession() : QString();
    if (session.isEmpty()) return {{QStringLiteral("error"),tr("Open a tracked serial-enabled contest session first.")}};
    if (!expectedSession.isEmpty() && expectedSession!=session) return {{QStringLiteral("error"),tr("The contest session changed; refresh the review.")}};
    auto review=m_ctx.db->contestBandEventReview(session,offset,expectedEvent);
    if (review.contains(QStringLiteral("requests"))) {
        QVariantList rows=review.value(QStringLiteral("requests")).toList();
        for (auto& row : rows) {
            QVariantMap item=row.toMap(); item.insert(QStringLiteral("logGeneration"),qulonglong(m_ctx.db->openGeneration()));
            item.insert(QStringLiteral("logIdentity"),m_ctx.db->identity()); row=item;
        }
        review.insert(QStringLiteral("requests"),rows);
    }
    return review;
}

QString NetController::retireReviewedBandRequest(const QVariantMap& request, const QString& session, const QString& event)
{
    if (m_durableBusy) return tr("Serial operation in progress; retry shortly.");
    if (!m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen()) return tr("Open the original log before reviewing contest serials.");
    if (!m_ctx.durableSerialSession || session.isEmpty() || m_ctx.durableSerialSession()!=session)
        return tr("The contest session changed; refresh the review.");
    const QString scope=request.value(QStringLiteral("scope")).toString();
    const QString prefix=QStringLiteral("band-v1:")+event+QLatin1Char(':');
    const QString band=scope.startsWith(prefix) ? scope.mid(prefix.size()) : QString();
    const QString state=request.value(QStringLiteral("state")).toString();
    const int serial=request.value(QStringLiteral("serial")).toInt();
    if (request.value(QStringLiteral("logGeneration")).toULongLong()!=m_ctx.db->openGeneration() ||
        request.value(QStringLiteral("logIdentity")).toString()!=m_ctx.db->identity() ||
        !((state==QLatin1String("pending") && serial==0) || (state==QLatin1String("granted") && serial>0)) ||
        request.value(QStringLiteral("requester")).toString()!=m_id ||
        LogDatabase::contestSerialBandScope(event,band)!=scope)
        return tr("The serial request or contest changed; review it again.");
    QString error;
    if (!m_ctx.db->retireReviewedBandSerialRequest(session,scope,m_id,request.value(QStringLiteral("requestId")).toString(),request.value(QStringLiteral("authority")).toString(),state,serial,&error))
        return tr("Could not retire the serial request: %1").arg(error);
    ++m_durableGeneration; m_durableRetry.stop(); m_durableRetryRequestId.clear(); m_durablePool.clear();
    m_durableStatus=tr("Serial request retired. The authority may have reserved a serial; do not reuse it.");
    emit durableSerialStatusChanged();
    if (m_net.running()) QTimer::singleShot(0,this,&NetController::resumeDurableSerialRequest);
    return {};
}

QString NetController::bindReviewedLegacySerial(const QVariantMap& review)
{
    if (review.isEmpty() || review!=legacySerialReview()) return tr("The serial request or contest changed; review it again.");
    ContestSerialRequest request; request.ok=true;
    request.scope=review.value(QStringLiteral("scope")).toString(); request.requester=review.value(QStringLiteral("requester")).toString();
    request.requestId=review.value(QStringLiteral("requestId")).toString(); request.authority=review.value(QStringLiteral("authority")).toString();
    request.minimum=review.value(QStringLiteral("minimum")).toInt(); request.serial=review.value(QStringLiteral("serial")).toInt();
    request.state=review.value(QStringLiteral("state")).toString();
    QString error;
    if (!m_ctx.db->bindLegacyContestSerialRequest(request,review.value(QStringLiteral("session")).toString(),&error,review.value(QStringLiteral("contestId")).toString()))
        return tr("Could not bind the reviewed serial request: %1").arg(error);
    m_durableStatus=tr("Serial request associated with the current contest; verify the authority before use.");
    emit durableSerialStatusChanged();
    if (m_net.running()) QTimer::singleShot(0,this,&NetController::resumeDurableSerialRequest);
    return {};
}

QVariantMap NetController::durableSerialGrantForQsoChecked(QString* error) const
{
    if (error) error->clear();
    if (m_durableScope.isEmpty() || m_durableAuthority.isEmpty()) return {};
    if (!m_ctx.db || !m_ctx.db->isOpen() || m_ctx.db->openFileIdentity().isEmpty() || !m_ctx.db->fileIdentityMatchesOpen()) {
        if (error) *error=QStringLiteral("durable serial log unavailable");
        return {};
    }
    const auto request=m_ctx.db->activeContestSerialRequest(m_durableScope,m_id);
    if (!request.ok) {
        if (error && request.error!=QLatin1String("No active serial request")) *error=QStringLiteral("durable serial lookup unavailable");
        return {};
    }
    if (request.state!=QLatin1String("granted") || request.authority!=m_durableAuthority || request.serial<1) return {};
    if (m_ctx.durableSerialSession) {
        const QString session=m_ctx.durableSerialSession(); QString lookupError;
        const QString bound=m_ctx.db->contestSerialActivationSession(request.scope,request.requester,request.requestId,&lookupError);
        if (!lookupError.isEmpty()) { if (error) *error=QStringLiteral("durable serial lookup unavailable"); return {}; }
        if (session.isEmpty() || bound!=session) return {};
    }
    QVariantMap grant{{QStringLiteral("scope"),request.scope},{QStringLiteral("requester"),request.requester},
            {QStringLiteral("requestId"),request.requestId},{QStringLiteral("authority"),request.authority},
            {QStringLiteral("serial"),request.serial}};
    if (!m_durableBandEvent.isEmpty()) {
        grant.insert(QStringLiteral("bandEvent"),m_durableBandEvent);
        const QString prefix=QStringLiteral("band-v1:")+m_durableBandEvent+QLatin1Char(':');
        grant.insert(QStringLiteral("band"),request.scope.mid(prefix.size()));
    }
    return grant;
}

void NetController::durableSerialQsoSaved()
{
    m_durableRetry.stop();
    m_durableStatus=tr("Experimental grant used; request the next serial.");
    emit durableSerialStatusChanged();
}

void NetController::serveDurableSerialRequest(const QString& from, const QJsonObject& body)
{
    if (m_durableBusy || m_durableScope.isEmpty() || m_durableAuthority != m_id ||
        !m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen())
        return;
    const QString path = m_ctx.db->path();
    const QString identity = m_ctx.db->identity();
    const QByteArray fileIdentity = m_ctx.db->openFileIdentity();
    const quint64 dbGeneration = m_ctx.db->openGeneration();
    const quint64 configGeneration = m_durableGeneration;
    QString scope = m_durableScope;
    if (!m_durableBandEvent.isEmpty()) {
        const QString candidate=body.value(QStringLiteral("scope")).toString();
        const QString prefix=QStringLiteral("band-v1:")+m_durableBandEvent+QLatin1Char(':');
        if (!candidate.startsWith(prefix) || LogDatabase::contestSerialBandScope(m_durableBandEvent,candidate.mid(prefix.size()))!=candidate) return;
        scope=candidate;
    }
    const QString authority = m_id;
    m_durableBusy = true;
    QPointer<NetController> self(this);
    m_durablePool.start([self, path, identity, fileIdentity, dbGeneration, configGeneration, scope, authority, from, body] {
        contestserial::Reply reply;
        LogDatabase db;
        if (db.openExistingReadWrite(path) && db.openFileIdentity() == fileIdentity &&
            db.fileIdentityMatchesOpen() && db.identity() == identity)
            reply = contestserial::handleRequest(db, scope, authority, from, body);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, reply, identity, fileIdentity, dbGeneration, configGeneration] {
            if (!self || self->m_durableGeneration != configGeneration) return;
            self->m_durableBusy = false;
            if (!reply.ok || !self->m_net.running() || !self->m_ctx.db ||
                self->m_ctx.db->openGeneration() != dbGeneration || self->m_ctx.db->identity() != identity ||
                self->m_ctx.db->openFileIdentity() != fileIdentity || !self->m_ctx.db->fileIdentityMatchesOpen())
                return;
            self->send(QStringLiteral("serial_grant_v3"), reply.body);
            emit self->durableSerialGrantReady(reply.body);
        }, Qt::QueuedConnection);
    });
}

void NetController::acceptDurableSerialGrant(const QString& from, const QJsonObject& body)
{
    if (m_durableBusy || m_durableScope.isEmpty() || m_durableAuthority.isEmpty() ||
        from != m_durableAuthority || !m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen())
        return;
    const QString path = m_ctx.db->path();
    const QString identity = m_ctx.db->identity();
    const QByteArray fileIdentity = m_ctx.db->openFileIdentity();
    const quint64 dbGeneration = m_ctx.db->openGeneration();
    const quint64 configGeneration = m_durableGeneration;
    const QString scope = m_durableScope, authority = m_durableAuthority, requester = m_id;
    m_durableBusy = true;
    QPointer<NetController> self(this);
    m_durablePool.start([self, path, identity, fileIdentity, dbGeneration, configGeneration, scope, authority, requester, from, body] {
        ContestSerialRequest grant;
        LogDatabase db;
        if (db.openExistingReadWrite(path) && db.openFileIdentity() == fileIdentity &&
            db.fileIdentityMatchesOpen() && db.identity() == identity)
            grant = contestserial::acceptGrant(db, scope, requester, authority, from, body);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, grant, body, identity, fileIdentity, dbGeneration, configGeneration] {
            if (!self || self->m_durableGeneration != configGeneration) return;
            self->m_durableBusy = false;
            if (!self->m_ctx.db || self->m_ctx.db->openGeneration() != dbGeneration ||
                self->m_ctx.db->identity() != identity || self->m_ctx.db->openFileIdentity() != fileIdentity ||
                !self->m_ctx.db->fileIdentityMatchesOpen()) return;
            if (!grant.ok) {
                if (grant.matchedGrant) {
                    const auto active=self->m_ctx.db->activeContestSerialRequest(self->m_durableScope,self->m_id);
                    const QString requestId=body.value(QStringLiteral("requestId")).toString();
                    const bool matches=active.ok && active.state==QLatin1String("pending") && active.authority==self->m_durableAuthority && active.requestId==requestId;
                    const bool cannotRead=!active.ok && active.error!=QLatin1String("No active serial request") &&
                        !requestId.isEmpty() && self->m_durableRetryRequestId==requestId;
                    if (matches || cannotRead) {
                        self->m_durableRetry.stop();
                        self->m_durableStatus=grant.error==QLatin1String("Serial grant was already retired")
                            ? tr("Authority returned a serial already retired for this band. Request paused; review the authority and request.")
                            : grant.error==QLatin1String("Serial grant conflicts with another request")
                                ? tr("Authority returned a serial already assigned for this band. Request paused; review the authorities and request.")
                                : tr("Unable to save serial grant. Request paused; check the log before retrying.");
                        emit self->durableSerialStatusChanged();
                    }
                }
                return;
            }
            const auto active=self->m_ctx.db->activeContestSerialRequest(grant.scope,grant.requester);
            if (grant.state!=QLatin1String("granted") || !active.ok || active.state!=QLatin1String("granted") ||
                active.requestId!=grant.requestId || active.authority!=grant.authority || active.serial!=grant.serial) return;
            if (self->m_durableRetryRequestId==grant.requestId) self->m_durableRetry.stop();
            self->m_durableStatus = tr("Experimental grant: %1; select it explicitly for a manual QSO.").arg(grant.serial);
            emit self->durableSerialStatusChanged();
            emit self->durableSerialGrantAccepted(body);
        }, Qt::QueuedConnection);
    });
}

void NetController::setEnabled(bool on)
{
    if (on == m_enabled)
        return;
    m_enabled = on;
    QSettings().setValue(QStringLiteral("net/enabled"), on);
    restart();
    emit settingsChanged();
}

void NetController::setGroup(const QString& group)
{
    const QString g = group.trimmed().toUpper();
    if (g.isEmpty() || g == m_group)
        return;
    if (!m_handoffScope.isEmpty()) m_handoffInvalidated=true;
    m_group = g;
    QSettings().setValue(QStringLiteral("net/group"), g);
    if (m_enabled)
        restart();
    emit handoffChanged();
    emit settingsChanged();
}

void NetController::setStationName(const QString& name)
{
    const QString n = name.trimmed();
    if (n.isEmpty() || n == m_name)
        return;
    m_name = n;
    QSettings().setValue(QStringLiteral("net/station"), n);
    if (m_net.running()) {
        m_status = tr("on the network %1 (UDP %2) as %3").arg(m_group).arg(m_port).arg(m_name);
        hello();
        emit stateChanged();
    }
    emit settingsChanged();
}

void NetController::setPort(int port)
{
    if (port <= 1024 || port > 65535 || port == m_port)
        return;
    m_port = port;
    QSettings().setValue(QStringLiteral("net/port"), port);
    if (m_enabled)
        restart();
    emit settingsChanged();
}

void NetController::restart()
{
    ++m_serialNetworkGeneration;
    if (m_ctx.sharedSerialSession) m_serialRecoveryReady=false;
    m_serialRecoveryWaiters.clear();
    clearExperimentalQso();
    ++m_durableGeneration;
    m_durableRetry.stop();
    m_durableRetryRequestId.clear();
    m_durablePool.clear();
    m_durableBusy = false;
    m_net.stop();
    m_hello.stop();
    m_peers.clear();
    if (!m_enabled) {
        m_status = tr("off");
    } else if (m_net.start(static_cast<quint16>(m_port), m_group, m_id)) {
        m_status = tr("on the network %1 (UDP %2) as %3").arg(m_group).arg(m_port).arg(m_name);
        m_hello.start();
        hello();
        if (!m_durableScope.isEmpty()) QTimer::singleShot(0,this,&NetController::resumeDurableSerialRequest);
        // Chi arriva a gara iniziata si fa mandare quello che manca.
        QTimer::singleShot(1500, this, &NetController::requestSync);
        if (m_ctx.activity)
            m_ctx.activity(QStringLiteral("NET"), m_status, QStringLiteral("info"));
    } else {
        m_status = tr("cannot open UDP %1: %2").arg(m_port).arg(m_net.lastError());
        if (m_ctx.activity)
            m_ctx.activity(QStringLiteral("NET"), m_status, QStringLiteral("warning"));
    }
    emit stateChanged();
    emit peersChanged();
}

void NetController::send(const QString& type, QJsonObject body)
{
    if (!m_net.running())
        return;
    body.insert(QStringLiteral("seq"), ++m_seq);
    body.insert(QStringLiteral("session"), m_sessionId);
    body.insert(QStringLiteral("protocol"), 2);
    body.insert(QStringLiteral("name"), m_name);
    m_net.send(type, body);
    ++m_sent;
    emit stateChanged();
}

void NetController::hello()
{
    QVariantMap here = m_ctx.here ? m_ctx.here() : QVariantMap();
    int qsos = 0;
    if (m_ctx.db && m_ctx.sessionStart) {
        const QDateTime start = m_ctx.sessionStart();
        if (start.isValid()) {
            QSqlQuery q(m_ctx.db->connection());
            q.prepare(QStringLiteral("SELECT COUNT(*) FROM qso WHERE deleted = 0 AND qso_datetime_on >= ?"));
            q.addBindValue(start.toString(Qt::ISODate));
            if (q.exec() && q.next())
                qsos = q.value(0).toInt();
        }
    }
    send(QStringLiteral("hello"), QJsonObject{{QStringLiteral("op"), here.value(QStringLiteral("op")).toString()},
                                              {QStringLiteral("band"), here.value(QStringLiteral("band")).toString()},
                                              {QStringLiteral("mode"), here.value(QStringLiteral("mode")).toString()},
                                              {QStringLiteral("khz"), here.value(QStringLiteral("freqKhz")).toDouble()},
                                              {QStringLiteral("qsos"), qsos}});
    // Chi non si fa sentire da mezzo minuto non c'e' piu'.
    const QDateTime now = QDateTime::currentDateTimeUtc();
    bool gone = false;
    for (auto it = m_peers.begin(); it != m_peers.end();) {
        if (it->seen.secsTo(now) > kPeerTimeoutSecs) {
            if (m_ctx.activity)
                m_ctx.activity(QStringLiteral("NET"), tr("%1 left the network").arg(it->name), QStringLiteral("warning"));
            it = m_peers.erase(it);
            gone = true;
        } else {
            ++it;
        }
    }
    if (gone)
        emit peersChanged();
}

QVariantList NetController::peers() const
{
    QList<Peer> list = m_peers.values();
    std::sort(list.begin(), list.end(), [](const Peer& a, const Peer& b) { return a.name < b.name; });
    QVariantList out;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const Peer& p : list)
        out << QVariantMap{{QStringLiteral("id"), p.id},       {QStringLiteral("name"), p.name},
                           {QStringLiteral("op"), p.op},       {QStringLiteral("band"), p.band},
                           {QStringLiteral("mode"), p.mode},   {QStringLiteral("khz"), p.khz},
                           {QStringLiteral("qsos"), p.qsos},   {QStringLiteral("address"), p.address},
                           {QStringLiteral("age"), int(p.seen.secsTo(now))}};
    return out;
}

QJsonObject NetController::qsoMessage(qint64 id) const
{
    if (!m_ctx.db)
        return {};
    const auto record = m_ctx.db->record(id);
    if (!record)
        return {};
    return QJsonObject{{QStringLiteral("adif"), adif::writeRecord(*record)}};
}

QString NetController::queueCall(const QString& input)
{
    const QString call = input.trimmed().toUpper();
    static const QRegularExpression pattern(QStringLiteral("^[A-Z0-9/?]{1,32}$"));
    if (!pattern.match(call).hasMatch())
        return tr("Enter up to 32 letters, digits, / or ? without spaces.");
    if (m_queuedCalls.contains(call))
        return tr("This callsign is already queued.");
    if (m_queuedCalls.size() >= 100)
        return tr("The callsign queue is full (100 entries).");
    m_queuedCalls.append(call);
    emit queuedCallsChanged();
    return {};
}

bool NetController::moveQueuedCall(int index, int delta)
{
    const int target = index + delta;
    if (index < 0 || index >= m_queuedCalls.size() || (delta != -1 && delta != 1) ||
        target < 0 || target >= m_queuedCalls.size()) return false;
    m_queuedCalls.swapItemsAt(index, target);
    emit queuedCallsChanged();
    return true;
}

bool NetController::removeQueuedCall(int index)
{
    if (index < 0 || index >= m_queuedCalls.size()) return false;
    m_queuedCalls.removeAt(index);
    emit queuedCallsChanged();
    return true;
}

QString NetController::takeQueuedCall()
{
    if (m_queuedCalls.isEmpty()) return {};
    const QString call = m_queuedCalls.takeFirst();
    emit queuedCallsChanged();
    return call;
}

void NetController::qsoLogged(qint64 id)
{
    if (m_ctx.db) {
        if (const auto r = m_ctx.db->record(id))
            noteSerial(r->value(QStringLiteral("STX")));
    }
    if (!m_net.running())
        return;
    const QJsonObject qso = qsoMessage(id);
    if (!qso.isEmpty())
        send(QStringLiteral("qso"), qso);
}

void NetController::noteSerial(const QString& stx)
{
    bool ok = false;
    const int n = stx.trimmed().toInt(&ok);
    if (ok)
        m_serials.markUsed(n);
}

bool NetController::isSerialServer() const
{
    // Il piu' piccolo fra quelli sentiti nell'ultimo minuto.
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QStringList present;
    for (const Peer& p : m_peers) {
        if (p.seen.secsTo(now) < 60)
            present << p.id;
    }
    return core::SharedSerials::isServer(m_id, present);
}

void NetController::requestSerial()
{
    if (!m_serialSharing || !m_net.running() || isSerialServer())
        return;
    send(QStringLiteral("serialreq"), QJsonObject{});
}

void NetController::setSerialSharing(bool on)
{
    if (on == m_serialSharing)
        return;
    m_serialSharing = on;
    ++m_serialSharingGeneration;
    m_serialRecoveryReady=!m_ctx.sharedSerialSession;
    if (!on) m_serialRecoveryWaiters.clear();
    if (on) {
        ensureSerialRecovery();
        requestSerial();
    }
}

bool NetController::ensureSerialRecovery()
{
    if (!m_ctx.sharedSerialSession) return true;
    if (!m_serialSharing || !m_ctx.db || !m_ctx.db->isOpen() || !m_ctx.db->fileIdentityMatchesOpen()) return false;
    const QString session=m_ctx.sharedSerialSession(), identity=m_ctx.db->identity();
    const QByteArray file=m_ctx.db->openFileIdentity(); const quint64 generation=m_ctx.db->openGeneration();
    if (session.isEmpty() || identity.isEmpty() || file.isEmpty()) return false;
    const QString scope=QStringLiteral("legacy:")+session+QLatin1Char(':')+m_id;
    if (m_serialRecoveryReady && m_serialRecoveryScope==scope && m_serialRecoveryIdentity==identity &&
        m_serialRecoveryFile==file && m_serialRecoveryGeneration==generation) return true;
    m_serialRecoveryReady=false;
    if (m_serialRecoveryBusy) return false;
    m_serialRecoveryBusy=true; const QString path=m_ctx.db->path(); QPointer<NetController> self(this);
    const quint64 sharingGeneration=m_serialSharingGeneration, networkGeneration=m_serialNetworkGeneration;
    const auto afterRead=m_ctx.serialRecoveryReadForTests;
    m_serialRecoveryPool.start([self,path,scope,identity,file,generation,session,sharingGeneration,networkGeneration,afterRead] {
        QString error; std::optional<int> high; LogDatabase db;
        if (db.openReadOnly(path,1000) && db.openFileIdentity()==file && db.fileIdentityMatchesOpen() && db.identity()==identity)
            high=db.contestSerialHighWater(scope,&error);
        if (afterRead) afterRead();
        if (!self) return;
        QMetaObject::invokeMethod(self,[self,scope,identity,file,generation,session,sharingGeneration,networkGeneration,high] {
            if (!self) return;
            self->m_serialRecoveryBusy=false;
            if (self->m_serialSharingGeneration!=sharingGeneration || self->m_serialNetworkGeneration!=networkGeneration) {
                self->m_serialRecoveryReady=false;
                if (self->m_serialSharing) self->ensureSerialRecovery();
                return;
            }
            if (!high) {
                self->m_serialRecoveryReady=false; self->m_serialRecoveryWaiters.clear();
                if (self->m_ctx.activity) self->m_ctx.activity(QStringLiteral("NET"),self->tr("Cannot recover shared serials; allocation is paused."),QStringLiteral("error"));
                return;
            }
            if (!self->m_serialSharing || !self->m_ctx.sharedSerialSession || self->m_ctx.sharedSerialSession()!=session ||
                !self->m_ctx.db || self->m_ctx.db->openGeneration()!=generation || self->m_ctx.db->identity()!=identity ||
                self->m_ctx.db->openFileIdentity()!=file || !self->m_ctx.db->fileIdentityMatchesOpen() ||
                scope!=QStringLiteral("legacy:")+session+QLatin1Char(':')+self->m_id) {
                self->m_serialRecoveryReady=false; self->m_serialRecoveryWaiters.clear(); return;
            }
            self->m_serials.restorePersistedHighWater(*high);
            self->m_serialRecoveryScope=scope; self->m_serialRecoveryIdentity=identity;
            self->m_serialRecoveryFile=file; self->m_serialRecoveryGeneration=generation; self->m_serialRecoveryReady=true;
            const auto waiters=std::exchange(self->m_serialRecoveryWaiters,QStringList{});
            if (self->m_net.running() && self->isSerialServer()) for (const auto& peer:waiters) self->serveLegacySerial(peer);
            self->requestSerial(); emit self->stateChanged();
        },Qt::QueuedConnection);
    });
    return false;
}

void NetController::serveLegacySerial(const QString& from)
{
    const int floor=m_ctx.nextContestSerial ? m_ctx.nextContestSerial() : 1;
    if (m_ctx.sharedSerialSession) {
        if (m_serialReservationBusy) {
            if (m_serialRecoveryWaiters.size()<32 && !m_serialRecoveryWaiters.contains(from)) m_serialRecoveryWaiters << from;
            return;
        }
        if (!ensureSerialRecovery() || floor<=0 || floor>=std::numeric_limits<int>::max() ||
            m_serials.highest()>=std::numeric_limits<int>::max()-1 || !m_ctx.db) {
            if (m_ctx.activity) m_ctx.activity(QStringLiteral("NET"),tr("Contest serial unavailable or exhausted; no grant sent."),QStringLiteral("error"));
            return;
        }
        const QString path=m_ctx.db->path(), identity=m_ctx.db->identity(), scope=m_serialRecoveryScope;
        const QString session=m_ctx.sharedSerialSession(), group=m_group, authority=m_id;
        const QByteArray file=m_ctx.db->openFileIdentity(); const quint64 generation=m_ctx.db->openGeneration();
        const quint64 sharingGeneration=m_serialSharingGeneration, networkGeneration=m_serialNetworkGeneration;
        const int minimum=qMax(floor,m_serials.highest()+1);
        const QString requestId=QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_serialReservationBusy=true; QPointer<NetController> self(this);
        m_serialRecoveryPool.start([self,path,identity,scope,session,group,authority,file,generation,sharingGeneration,networkGeneration,minimum,requestId,from] {
            ContestSerialReservation reservation; LogDatabase db;
            if (db.openExistingReadWrite(path) && db.openFileIdentity()==file && db.fileIdentityMatchesOpen() && db.identity()==identity)
                reservation=db.reserveContestSerial(scope,from,requestId,minimum);
            if (!self) return;
            QMetaObject::invokeMethod(self,[self,reservation,identity,scope,session,group,authority,file,generation,sharingGeneration,networkGeneration,from] {
                if (!self) return;
                self->m_serialReservationBusy=false;
                const bool current=self->m_serialSharing && self->m_serialSharingGeneration==sharingGeneration &&
                    self->m_serialNetworkGeneration==networkGeneration && self->m_net.running() && self->isSerialServer() &&
                    self->m_group==group && self->m_id==authority && self->m_ctx.sharedSerialSession &&
                    self->m_ctx.sharedSerialSession()==session && self->m_serialRecoveryScope==scope && self->m_ctx.db &&
                    self->m_ctx.db->openGeneration()==generation && self->m_ctx.db->identity()==identity &&
                    self->m_ctx.db->openFileIdentity()==file && self->m_ctx.db->fileIdentityMatchesOpen();
                if (!current) {
                    if (self->m_serialSharingGeneration!=sharingGeneration || self->m_serialNetworkGeneration!=networkGeneration) {
                        if (self->m_serialSharing) self->ensureSerialRecovery();
                    } else self->m_serialRecoveryWaiters.clear();
                    return;
                }
                if (!reservation.ok || reservation.serial<=0) {
                    self->m_serialRecoveryWaiters.clear();
                    if (self->m_ctx.activity) self->m_ctx.activity(QStringLiteral("NET"),self->tr("Contest serial unavailable or exhausted; no grant sent."),QStringLiteral("error"));
                    return;
                }
                const int currentFloor=self->m_ctx.nextContestSerial ? self->m_ctx.nextContestSerial() : 1;
                const bool available=reservation.serial<std::numeric_limits<int>::max() && currentFloor>0 &&
                    currentFloor<=reservation.serial && self->m_serials.highest()<reservation.serial;
                self->m_serials.restorePersistedHighWater(reservation.serial);
                if (available) self->send(QStringLiteral("serialgrant"),QJsonObject{{QStringLiteral("to"),from},{QStringLiteral("n"),reservation.serial}});
                else if (self->m_ctx.activity) self->m_ctx.activity(QStringLiteral("NET"),self->tr("Contest serial unavailable or exhausted; no grant sent."),QStringLiteral("error"));
                if (!self->m_serialRecoveryWaiters.isEmpty()) self->serveLegacySerial(self->m_serialRecoveryWaiters.takeFirst());
            },Qt::QueuedConnection);
        });
        return;
    }
    if (floor>0 && floor<std::numeric_limits<int>::max()) m_serials.note(floor-1);
    const int serial=(floor>0 && floor<std::numeric_limits<int>::max()) ? m_serials.serve() : 0;
    if (serial>0) send(QStringLiteral("serialgrant"), QJsonObject{{QStringLiteral("to"),from},{QStringLiteral("n"),serial}});
    else if (m_ctx.activity) m_ctx.activity(QStringLiteral("NET"),tr("Contest serial unavailable or exhausted; no grant sent."),QStringLiteral("error"));
}

int NetController::takeSerial(int localNext)
{
    if (m_serialSharing && (!ensureSerialRecovery() || m_serialReservationBusy)) return 0;
    const bool online = m_serialSharing && m_net.running();
    const bool server = online && isSerialServer();
    const int n = m_serials.take(localNext, server, online);
    // Il prossimo si chiede adesso, per averlo pronto al QSO dopo.
    if (online && !server)
        requestSerial();
    return n;
}

void NetController::sendGab(const QString& text, const QString& to)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || !m_net.running())
        return;
    send(QStringLiteral("gab"), QJsonObject{{QStringLiteral("text"), t}, {QStringLiteral("to"), to}});
    addMessage(m_name, t, true, to);
}

void NetController::sendSpot(const QString& call, double khz, const QString& comment)
{
    const QString c = call.trimmed().toUpper();
    if (c.isEmpty() || khz <= 0 || !m_net.running())
        return;
    send(QStringLiteral("spot"), QJsonObject{{QStringLiteral("call"), c}, {QStringLiteral("khz"), khz},
                                             {QStringLiteral("comment"), comment.trimmed()}});
    addMessage(m_name, tr("spot %1 %2 %3").arg(c).arg(khz, 0, 'f', 1).arg(comment.trimmed()), true);
}

bool NetController::handoffLogCurrent() const
{
    return !m_handoffScope.isEmpty() && !m_handoffInvalidated && m_handoffGroup==m_group && m_ctx.db && m_ctx.db->isOpen() && m_ctx.db->path()==m_handoffPath &&
        m_ctx.db->identity()==m_handoffIdentity && m_ctx.db->openGeneration()==m_handoffGeneration &&
        m_ctx.db->openFileIdentity()==m_handoffFileIdentity && m_ctx.db->fileIdentityMatchesOpen();
}
QString NetController::configureHandoffScope(const QString& scope)
{
    const QString clean=scope.trimmed();
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_.:-]{1,128}$"));
    if (!clean.isEmpty() && (!valid.match(clean).hasMatch() || !m_ctx.db || !m_ctx.db->isOpen() ||
        m_ctx.db->identity().isEmpty() || m_ctx.db->openFileIdentity().isEmpty() || !m_ctx.db->fileIdentityMatchesOpen()))
        return tr("Enter a valid contest scope with an open file-backed log.");
    m_handoffScope=clean;
    m_skedContinuationTimer.stop();
    m_skedScanCursor.clear();
    m_handoffInvalidated=false;
    m_handoffPath=clean.isEmpty()?QString():m_ctx.db->path(); m_handoffIdentity=clean.isEmpty()?QString():m_ctx.db->identity();
    m_handoffGroup=clean.isEmpty()?QString():m_group;
    m_handoffFileIdentity=clean.isEmpty()?QByteArray():m_ctx.db->openFileIdentity(); m_handoffGeneration=clean.isEmpty()?0:m_ctx.db->openGeneration();
    m_handoffStatus=clean.isEmpty()?QString():tr("Handoff offers are unauthenticated; delivery is not confirmed.");
    emit handoffChanged();
    if (!clean.isEmpty()) QTimer::singleShot(0,this,[this] { checkSkedReminders(QDateTime::currentDateTimeUtc()); });
    return {};
}
static QVariantList handoffRows(const QList<contesthandoff::Offer>& offers)
{
    QVariantList rows;
    for (const auto& o : offers) rows << QVariantMap{{QStringLiteral("id"),o.id},{QStringLiteral("scope"),o.scope},
        {QStringLiteral("sender"),o.sender},{QStringLiteral("recipient"),o.recipient},{QStringLiteral("call"),o.call},
        {QStringLiteral("frequencyHz"),o.frequencyHz},{QStringLiteral("createdUtc"),o.createdUtc},{QStringLiteral("state"),o.state},
        {QStringLiteral("scheduledUtc"),o.scheduledUtc}};
    return rows;
}
QVariantList NetController::handoffInbox() const
{
    if (!handoffLogCurrent()) return {};
    return handoffRows(contesthandoff::incomingOffers(*m_ctx.db,m_handoffScope,m_id));
}
QVariantList NetController::handoffOutbox() const
{
    if (!handoffLogCurrent()) return {};
    return handoffRows(contesthandoff::outgoingOffers(*m_ctx.db,m_handoffScope,m_id));
}
QVariantMap NetController::handoffHistory(const QString& id,bool outgoing) const
{
    if (!handoffLogCurrent()) return {{QStringLiteral("error"),tr("Log or network changed; configure the handoff scope again.")}};
    QString error; const auto entries=contesthandoff::history(*m_ctx.db,m_handoffScope,m_id,id,outgoing,&error);
    if (!error.isEmpty()) return {{QStringLiteral("error"),tr("Cannot read handoff history: %1").arg(error)}};
    QVariantList rows; for (const auto& entry:entries) rows << QVariantMap{{QStringLiteral("previous"),entry.previous},
        {QStringLiteral("state"),entry.state},{QStringLiteral("atUtc"),entry.atUtc}};
    return {{QStringLiteral("rows"),rows}};
}
QString NetController::handoffError() const
{
    if (m_handoffScope.isEmpty()) return {};
    if (!handoffLogCurrent()) return tr("Log or network changed; configure the handoff scope again.");
    QString error; contesthandoff::incomingOffers(*m_ctx.db,m_handoffScope,m_id,&error);
    if (error.isEmpty()) contesthandoff::outgoingOffers(*m_ctx.db,m_handoffScope,m_id,&error);
    return error.isEmpty()?QString():tr("Cannot read handoff offers: %1").arg(error);
}
QString NetController::sendHandoffOffer(const QString& recipient,const QString& call,qint64 frequencyHz)
{ return sendHandoffOfferImpl(recipient,call,frequencyHz,{}); }
QString NetController::sendSkedOffer(const QString& recipient,const QString& call,qint64 frequencyHz,const QString& scheduledUtc)
{
    if (scheduledUtc.trimmed().isEmpty()) return tr("Enter the sked time in UTC.");
    return sendHandoffOfferImpl(recipient,call,frequencyHz,scheduledUtc.trimmed());
}
QString NetController::sendHandoffOfferImpl(const QString& recipient,const QString& call,qint64 frequencyHz,const QString& scheduledUtc)
{
    if (!m_net.running() || !handoffLogCurrent()) return tr("Configure a running network and the current log's handoff scope first.");
    contesthandoff::Offer offer{QUuid::createUuid().toString(QUuid::WithoutBraces),m_handoffScope,m_id,recipient.trimmed(),
        call.trimmed().toUpper(),frequencyHz,QDateTime::currentDateTimeUtc().toString(Qt::ISODate)};
    offer.scheduledUtc=scheduledUtc;
    const auto frame=contesthandoff::offerFrame(offer);
    if (frame.isEmpty()) return tr("Enter a valid recipient, callsign, frequency and UTC sked time.");
    QJsonObject body{{QStringLiteral("offer"),frame}}; auto sizeProbe=body;
    sizeProbe.insert(QStringLiteral("seq"),std::numeric_limits<qint64>::max()); sizeProbe.insert(QStringLiteral("session"),m_sessionId);
    sizeProbe.insert(QStringLiteral("protocol"),2); sizeProbe.insert(QStringLiteral("name"),m_name);
    if (ContestNet::pack(m_group,m_id,QStringLiteral("handoff_offer_v1"),sizeProbe).size()>1472)
        return tr("Handoff datagram is too large; shorten station or network identifiers.");
    const auto saved=contesthandoff::storeOutgoing(*m_ctx.db,offer);
    if (!saved.ok) return tr("Cannot save handoff offer: %1").arg(saved.error);
    emit handoffOfferSent(frame); send(QStringLiteral("handoff_offer_v1"),body);
    m_handoffStatus=tr("Offer transmission attempted; delivery is not confirmed."); emit handoffChanged(); return {};
}
QString NetController::retryHandoffOffer(const QString& id)
{
    if (!m_net.running() || !handoffLogCurrent()) return tr("Configure a running network and the current log's handoff scope first.");
    QString error; const auto offers=contesthandoff::outgoingOffers(*m_ctx.db,m_handoffScope,m_id,&error);
    if (!error.isEmpty()) return tr("Cannot read handoff offers: %1").arg(error);
    for (const auto& offer : offers) if (offer.id==id) {
        const auto frame=contesthandoff::offerFrame(offer); QJsonObject body{{QStringLiteral("offer"),frame}}, sizeProbe=body;
        sizeProbe.insert(QStringLiteral("seq"),std::numeric_limits<qint64>::max()); sizeProbe.insert(QStringLiteral("session"),m_sessionId);
        sizeProbe.insert(QStringLiteral("protocol"),2); sizeProbe.insert(QStringLiteral("name"),m_name);
        if (ContestNet::pack(m_group,m_id,QStringLiteral("handoff_offer_v1"),sizeProbe).size()>1472)
            return tr("Handoff datagram is too large; shorten station or network identifiers.");
        emit handoffOfferSent(frame); send(QStringLiteral("handoff_offer_v1"),body);
        m_handoffStatus=tr("Offer transmission attempted; delivery is not confirmed."); emit handoffChanged(); return {};
    }
    return tr("Handoff offer not found in this log and scope.");
}
QString NetController::setHandoffState(const QString& id,const QString& state)
{
    if (!handoffLogCurrent()) return tr("Log or network changed; configure the handoff scope again.");
    const auto result=contesthandoff::setIncomingState(*m_ctx.db,m_handoffScope,m_id,id,state);
    if (!result.ok) return tr("Cannot change handoff state: %1").arg(result.error);
    emit handoffChanged();
    if (m_net.running()) return sendHandoffStatus(id);
    return {};
}
QString NetController::sendHandoffStatus(const QString& id)
{
    if (!m_net.running() || !handoffLogCurrent()) return tr("Configure a running network and the current log's handoff scope first.");
    QString error; const auto offers=contesthandoff::incomingOffers(*m_ctx.db,m_handoffScope,m_id,&error);
    if (!error.isEmpty()) return tr("Cannot read handoff offers: %1").arg(error);
    for (const auto& offer : offers) if (offer.id==id) {
        const auto frame=contesthandoff::offerFrame(offer);
        QJsonObject body{{QStringLiteral("offer"),frame},{QStringLiteral("state"),offer.state}}, probe=body;
        probe.insert(QStringLiteral("seq"),std::numeric_limits<qint64>::max()); probe.insert(QStringLiteral("session"),m_sessionId);
        probe.insert(QStringLiteral("protocol"),2); probe.insert(QStringLiteral("name"),m_name);
        if (ContestNet::pack(m_group,m_id,QStringLiteral("handoff_state_v1"),probe).size()>1472)
            return tr("Handoff state saved locally, but the datagram is too large.");
        emit handoffStatusSent(frame,offer.state); send(QStringLiteral("handoff_state_v1"),body);
        m_handoffStatus=tr("Status transmission attempted; delivery and station identity are not confirmed."); emit handoffChanged(); return {};
    }
    return tr("Handoff offer not found in this log and scope.");
}
void NetController::checkSkedReminders(const QDateTime& nowUtc)
{
    if (!m_ctx.activity || !handoffLogCurrent() || !nowUtc.isValid() || nowUtc.timeSpec()!=Qt::UTC) return;
    QString error; const auto offers=contesthandoff::incomingOffers(*m_ctx.db,m_handoffScope,m_id,&error);
    if (!error.isEmpty()) return;
    if (offers.isEmpty()) return;
    int start=0;
    if (!m_skedScanCursor.isEmpty()) {
        while (start<offers.size() && offers.at(start).id<=m_skedScanCursor) ++start;
        if (start==offers.size()) start=0;
    }
    int attempts=0, recorded=0; bool more=false;
    for (int offset=0;offset<offers.size();++offset) {
        const auto& offer=offers.at((start+offset)%offers.size());
        if (!handoffLogCurrent()) return;
        const QString seenKey=m_handoffPath+QChar::Null+QString::fromLatin1(m_handoffFileIdentity.toHex())+QChar::Null+m_handoffIdentity+QChar::Null+offer.id;
        if (offer.state!=QLatin1String("accepted") || offer.scheduledUtc.isEmpty() || m_remindedSkeds.contains(seenKey)) continue;
        const auto when=QDateTime::fromString(offer.scheduledUtc,Qt::ISODate);
        const auto elapsed=when.secsTo(nowUtc);
        if (!when.isValid() || elapsed < -300 || elapsed > 600) continue;
        if (attempts>=64) { more=true; break; }
        ++attempts; m_skedScanCursor=offer.id;
        const auto claimed=contesthandoff::claimSkedReminderSnapshot(*m_ctx.db,m_handoffScope,m_id,offer,nowUtc);
        if (!claimed.ok) continue;
        ++recorded;
        m_remindedSkeds.insert(seenKey);
        m_ctx.activity(QStringLiteral("SKED"),tr("Sked %1 at %2 UTC on %3 Hz from %4").arg(offer.call,offer.scheduledUtc,QString::number(offer.frequencyHz),offer.sender),QStringLiteral("warning"));
    }
    if (more && recorded>0 && !m_skedContinuationTimer.isActive()) m_skedContinuationTimer.start();
}

void NetController::requestSync()
{
    if (!m_net.running() || !m_ctx.sessionStart)
        return;
    const QDateTime start = m_ctx.sessionStart();
    if (!start.isValid())
        return;
    send(QStringLiteral("syncreq"), QJsonObject{{QStringLiteral("since"), start.toString(Qt::ISODate)}});
}

void NetController::addMessage(const QString& from, const QString& text, bool mine, const QString& to)
{
    m_messages << QVariantMap{{QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm"))},
                              {QStringLiteral("from"), from},
                              {QStringLiteral("to"), to},
                              {QStringLiteral("text"), text},
                              {QStringLiteral("mine"), mine}};
    while (m_messages.size() > kKeepMessages)
        m_messages.removeFirst();
    emit messagesChanged();
}

void NetController::onReceived(const QString& from, const QString& type, const QJsonObject& body)
{
    // Lo stesso datagramma arriva una volta per ogni scheda di rete.
    const qint64 seq = body.value(QStringLiteral("seq")).toInteger();
    const QString session = body.value(QStringLiteral("session")).toString();
    // I client precedenti alla sessione 2 non inviano il campo: li trattiamo
    // come una sessione legacy, mantenendo la compatibilita' senza farli
    // contaminare le sequenze delle nuove istanze.
    const QString frameSession = session.isEmpty() ? QStringLiteral("legacy") : session;
    QSet<QString>& seen = m_seenSeq[from];
    if (seq > 0) {
        const QString frameId = frameKey(frameSession, seq);
        if (seen.contains(frameId))
            return;
        seen.insert(frameId);
        if (seen.size() > 2000)
            seen.clear();
    }
    ++m_received;
    const QString name = body.value(QStringLiteral("name")).toString(from);
    Peer& p = m_peers[from];
    const bool isNew = p.id.isEmpty();
    p.id = from;
    p.name = name;
    p.seen = QDateTime::currentDateTimeUtc();
    if (isNew && m_ctx.activity)
        m_ctx.activity(QStringLiteral("NET"), tr("%1 joined the network").arg(name), QStringLiteral("info"));

    if (type == QLatin1String("hello")) {
        p.op = body.value(QStringLiteral("op")).toString();
        p.band = body.value(QStringLiteral("band")).toString();
        p.mode = body.value(QStringLiteral("mode")).toString();
        p.khz = body.value(QStringLiteral("khz")).toDouble();
        p.qsos = body.value(QStringLiteral("qsos")).toInt();
    } else if (type == QLatin1String("qso")) {
        const AdifDocument doc = adif::parse(body.value(QStringLiteral("adif")).toString().toUtf8());
        for (const AdifRecord& r : doc.records) {
            bool serialOk = false;
            const int serial = r.value(QStringLiteral("STX")).trimmed().toInt(&serialOk);
            const bool collision = serialOk && m_serials.noteRemote(serial);
            if (collision && m_ctx.activity)
                m_ctx.activity(QStringLiteral("NET"),
                               tr("Serial collision detected: %1 was already assigned locally; verify the contest log")
                                   .arg(serial),
                               QStringLiteral("error"));
            if (m_ctx.insertRemote && m_ctx.insertRemote(r, name))
                ++p.qsos;
        }
    } else if (type == QLatin1String("qso_secure_v1")) {
        if (!m_wireKey.isEmpty() && body.value(QStringLiteral("to")).toString()==m_id
            && ((m_wireReceiver && from==m_wireSender) || (m_wireEncoder && from==m_wirePeer))) {
            const auto opened=contestsecure::open(m_wireKey,m_group,from,m_id,body);
            const auto nonce=body.value(QStringLiteral("nonce")).toString().toLatin1();
            if (opened.ok && !m_wireSeenNonces.contains(nonce)) {
                if (m_wireSeenNonces.size()>=32768) { m_qsoWireRetry.stop(); m_wireStatus=tr("Replay limit reached; start a new transfer with a new key."); emit experimentalQsoChanged(); }
                else { m_wireSeenNonces.insert(nonce); handleExperimentalWireFrame(from,opened.type,opened.body); }
            }
        }
    } else if (type == QLatin1String("qso_chunk_v1") || type == QLatin1String("qso_first_v1") || type == QLatin1String("qso_missing_v1")) {
        if (m_wireKey.isEmpty()) handleExperimentalWireFrame(from,type,body);
    } else if (type == QLatin1String("handoff_offer_v1")) {
        if (handoffLogCurrent() && body.value(QStringLiteral("offer")).isObject()) {
            const auto received=contesthandoff::receiveOffer(*m_ctx.db,m_handoffScope,m_id,from,body.value(QStringLiteral("offer")).toObject());
            if (received.ok && !received.replayed) {
                m_handoffStatus=tr("Handoff offer received; sender identity is not authenticated.");
                emit handoffChanged();
            }
            if (received.ok) sendHandoffStatus(body.value(QStringLiteral("offer")).toObject().value(QStringLiteral("id")).toString());
        }
    } else if (type == QLatin1String("handoff_state_v1")) {
        if (handoffLogCurrent() && body.value(QStringLiteral("offer")).isObject() && body.value(QStringLiteral("state")).isString()) {
            const auto received=contesthandoff::receiveRemoteState(*m_ctx.db,m_handoffScope,m_id,from,body.value(QStringLiteral("offer")).toObject(),body.value(QStringLiteral("state")).toString());
            if (received.ok && !received.replayed) {
                m_handoffStatus=tr("Remote handoff status received; station identity is not authenticated."); emit handoffChanged();
            }
        }
    } else if (type == QLatin1String("serial_request_v3")) {
        serveDurableSerialRequest(from, body);
    } else if (type == QLatin1String("serial_grant_v3")) {
        acceptDurableSerialGrant(from, body);
    } else if (type == QLatin1String("serialreq")) {
        if (m_serialSharing && isSerialServer()) {
            if (!ensureSerialRecovery()) {
                if (m_serialRecoveryBusy && m_serialRecoveryWaiters.size()<32 && !m_serialRecoveryWaiters.contains(from)) m_serialRecoveryWaiters << from;
                return;
            }
            serveLegacySerial(from);
        }
    } else if (type == QLatin1String("serialgrant")) {
        const int n = body.value(QStringLiteral("n")).toInt();
        // Anche quelli dati agli altri sono gia' presi.
        if (body.value(QStringLiteral("to")).toString() == m_id)
            m_serials.reserve(n);
        else
            m_serials.note(n);
    } else if (type == QLatin1String("gab")) {
        const QString to = body.value(QStringLiteral("to")).toString();
        if (to.isEmpty() || to.compare(m_name, Qt::CaseInsensitive) == 0) {
            const QString text = body.value(QStringLiteral("text")).toString();
            addMessage(name, text, false, to);
            emit gabReceived(name, text);
            if (m_ctx.activity)
                m_ctx.activity(QStringLiteral("NET"), QStringLiteral("%1: %2").arg(name, text), QStringLiteral("highlight"));
        }
    } else if (type == QLatin1String("spot")) {
        const QString call = body.value(QStringLiteral("call")).toString();
        const double khz = body.value(QStringLiteral("khz")).toDouble();
        const QString comment = body.value(QStringLiteral("comment")).toString();
        addMessage(name, tr("spot %1 %2 %3").arg(call).arg(khz, 0, 'f', 1).arg(comment), false);
        if (m_ctx.spot)
            m_ctx.spot(call, khz, comment, name);
    } else if (type == QLatin1String("syncreq") && m_ctx.db) {
        // Si rimandano i QSO della gara fatti qui (non quelli arrivati dalla rete:
        // quelli li rimanda chi li ha fatti).
        const QString since = body.value(QStringLiteral("since")).toString();
        QSqlQuery q(m_ctx.db->connection());
        q.prepare(QStringLiteral("SELECT id FROM qso WHERE deleted = 0 AND qso_datetime_on >= ? AND source <> 'network' "
                                 "ORDER BY qso_datetime_on"));
        q.addBindValue(since);
        if (q.exec()) {
            while (q.next())
                if (!m_resend.contains(q.value(0).toLongLong()))
                    m_resend << q.value(0).toLongLong();
        }
        if (!m_resend.isEmpty())
            m_resendTimer.start();
    }
    emit peersChanged();
    emit stateChanged();
}

void NetController::handleExperimentalWireFrame(const QString& from,const QString& type,const QJsonObject& body)
{
    if (type == QLatin1String("qso_chunk_v1")) {
        if (body.value(QStringLiteral("to")).toString()==m_id && m_wireReceiver && from==m_wireSender) {
            if (!m_wireReceiver->accept(from,body)) { m_wireStatus=m_wireReceiver->error(); if (m_wireReceiver->failed()) m_qsoWireRetry.stop(); emit experimentalQsoChanged(); }
            else if (m_wireReceiver->complete()) {
                m_qsoWireRetry.stop();
                const auto row=m_wireReceiver->row(); const auto doc=adif::parse(row.adifPayload);
                m_wirePreview={{QStringLiteral("complete"),true},{QStringLiteral("uuid"),row.uuid},{QStringLiteral("revision"),row.revision},
                    {QStringLiteral("deleted"),row.deleted},{QStringLiteral("sourceLog"),m_wireReceiver->sourceLog()},
                    {QStringLiteral("call"),doc.records.size()==1?doc.records.first().value(QStringLiteral("CALL")):QString()}};
                m_wireStatus=tr("QSO received for inspection; nothing was added to the log.");
            } else m_wireStatus=tr("Receiving QSO fragments…");
            m_qsoWireExpiry.start(); emit experimentalQsoChanged();
        }
    } else if (type == QLatin1String("qso_first_v1") || type == QLatin1String("qso_missing_v1")) {
        if (body.value(QStringLiteral("to")).toString()==m_id && m_wireEncoder && from==m_wirePeer) {
            QList<int> requested;
            if (type==QLatin1String("qso_first_v1")) {
                if (body.value(QStringLiteral("version"))==QJsonValue(1) && body.value(QStringLiteral("transfer")).toString()==m_wireTransferOut) requested.append(0);
            } else {
                const auto frames=m_wireEncoder->framesForRequest(body);
                for (const auto& frame:frames) requested.append(frame.value(QStringLiteral("index")).toInt(-1));
            }
            if (!requested.isEmpty() && (!m_wireServeLimit.isValid() || m_wireServeLimit.elapsed()>=1000)) {
                m_wireServeLimit.start();
                for (const auto index:requested) if (index>=0 && !m_wireIndices.contains(index)) m_wireIndices.append(index);
                if (!m_wireIndices.isEmpty()) { m_qsoWireExpiry.start(); m_qsoWireTimer.start(); emit experimentalQsoChanged(); }
            }
        }
    }
}

QString NetController::frameKey(const QString& session, qint64 seq)
{
    return session + QLatin1Char(':') + QString::number(seq);
}

} // namespace decolog::app
