#pragma once

#include <QByteArray>
#include <QObject>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

class QNetworkAccessManager;

namespace decolog::core {

class EqslMemberList : public QObject {
    Q_OBJECT
public:
    explicit EqslMemberList(QObject* parent = nullptr);
    ~EqslMemberList() override;

    void start(const QString& cacheFile = {}, const QUrl& source = {});
    bool contains(const QString& callsign) const;

signals:
    void changed();
    void refreshFinished(bool accepted);

private:
    void refresh();
    void finishRefresh(bool accepted);

    QString m_cacheFile;
    QUrl m_source;
    QSet<QByteArray> m_members;
    QTimer m_timer;
    QThreadPool m_worker;
    QNetworkAccessManager* m_network = nullptr;
};

} // namespace decolog::core
