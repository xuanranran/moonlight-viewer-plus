#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkDatagram>
#include <QPointer>
#include <QQueue>
#include <QTimer>
#include <QUdpSocket>
#include <functional>
#include <memory>

struct evp_pkey_st;

class ViewerConsole final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool autoWatch READ autoWatch WRITE setAutoWatch NOTIFY preferencesChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY statusChanged)
    Q_PROPERTY(QString address READ address NOTIFY statusChanged)
    Q_PROPERTY(Status status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool paired READ paired NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(int discoveryPort READ discoveryPort NOTIFY statusChanged)
    Q_PROPERTY(int delay READ delay WRITE setDelay NOTIFY preferencesChanged)
    Q_PROPERTY(bool allowPaste READ allowPaste WRITE setAllowPaste NOTIFY preferencesChanged)
    Q_PROPERTY(QString pairingCode READ pairingCode NOTIFY statusChanged)
    Q_PROPERTY(QString localEndpoints READ localEndpoints NOTIFY statusChanged)
    Q_PROPERTY(int remaining READ remaining NOTIFY pairingTimeChanged)
public:
    enum Status
    {
        NotPaired,
        Paused,
        Pairing,
        Connecting,
        Online,
        Retrying,
        Rejected,
        InvalidPairing,
        ProfileError,
        PairingFailed
    };
    Q_ENUM(Status)
    static ViewerConsole& instance();
    explicit ViewerConsole(QObject* parent = nullptr);
    bool autoWatch() const { return m_Auto; }
    bool enabled() const { return m_Enabled; }
    bool paired() const { return !m_Key.isEmpty(); }
    bool busy() const { return m_Joining; }
    QString address() const { return m_Address; }
    Status status() const { return m_Status; }
    int discoveryPort() const { return m_Udp.localPort(); }
    int delay() const { return m_Delay; }
    bool allowPaste() const { return m_AllowPaste; }
    void setAllowPaste(bool enable);
    QString pairingCode() const;
    QString localEndpoints() const;
    int remaining() const { return m_Seconds; }
    Q_INVOKABLE void startOffering();
    Q_INVOKABLE void stopOffering();
    int fontPixels() const { return m_Font; }
    int gapPixels() const { return m_Gap; }
    int transparency() const { return m_Transparency; }
    bool hdrBoost() const { return m_HdrBoost; }
    int hdrNits() const { return m_HdrNits; }
    void setAutoWatch(bool value);
    void setEnabled(bool value);
    void setDelay(int seconds);
    Q_INVOKABLE void enroll(const QString& address, QString code);
    Q_INVOKABLE void forget();
    Q_INVOKABLE bool watchFor(const QString& hostId) const;
    Q_INVOKABLE void remember(const QString& hostId, bool watch);
    static bool validAddress(const QString& url);
    static bool isLocalAction(const QString& name);
    // All methods run on the UI/SDL thread. Network completions only queue
    // actions; the owner drains them outside Qt event dispatch.
    using Handler = std::function<bool(const QString&, int)>;
    void attach(const QString& name);
    void update(const QJsonObject& window);
    void detach();
    void dispatch(const Handler& handler);
    bool pending() const { return !m_Command.isEmpty(); }
    void setSample(const QJsonObject& sample) { m_Sample = sample; }
    const QString& session() const { return m_Session; }
signals:
    void statusChanged();
    void preferencesChanged();
    void pairingTimeChanged();

private:
    void loadPairing(bool startup);
    bool savePairing(bool enabled);
    void connectConsole();
    void requestEnrollment(const QString& addr, const QString& endpoint, const QJsonObject& body);
    void sendOffer(const QHostAddress& address, quint16 port, const QString& challenge = {});
    void advertise();
    void handlePairing(const QNetworkDatagram& packet);
    void stop();
    void setStatus(Status status);
    void poll();
    void receive(const QJsonObject& command);
    void complete(bool ok);
    void announce(const QByteArray& kind, const QByteArray& nonce, quint16 port);
    bool apply(const Handler& handler);
    QNetworkAccessManager m_Network;
    QPointer<QNetworkReply> m_Active;
    QUdpSocket m_Udp;
    QTimer m_PollTimer, m_AnnounceTimer;
    QTimer m_Countdown;
    QElapsedTimer m_OfferStarted;
    int m_Seconds = 0;
    QString m_OfferId, m_Code;
    std::shared_ptr<evp_pkey_st> m_OfferKey;
    QByteArray m_OfferPublic;
    QStringList m_FailedNonces;
    bool m_AllowPaste = false;
    QString m_Address, m_Id, m_Session, m_Ack, m_Name;
    Status m_Status = NotPaired;
    QByteArray m_Key;
    QString m_ProfilePath;
    QByteArray m_ProfileSnapshot;
    int m_Port = 18797;
    bool m_Auto = true, m_Enabled = false, m_Joining = false, m_AckOK = false;
    int m_Delay = 10, m_Font = 15, m_Gap = 24, m_Transparency = 7;
    bool m_HdrBoost = true;
    int m_HdrNits = 480;
    QJsonObject m_Window, m_Command, m_Sample;
    QElapsedTimer m_Received;
    QQueue<QString> m_Seen;
    quint64 m_Generation = 0;
    int m_Retry = 1000;
};
