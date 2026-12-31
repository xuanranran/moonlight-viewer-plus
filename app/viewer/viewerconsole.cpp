#include "viewerconsole.h"
#include "statscolor.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileSystemWatcher>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QMessageAuthenticationCode>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <QUrl>
#include <QSet>

#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif

namespace {
constexpr int ResponseLimit = 8192;
constexpr int OfferSeconds = 120;
constexpr int PinDigits = 4;
constexpr int MaxPinFailures = 3;
constexpr int ProofKeyBytes = 32;

// A four-digit approval code must never serve as the HMAC or device key.
// This one-use key is unrelated to the user's game streaming identity.
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
std::shared_ptr<EVP_PKEY> createOfferKey(QByteArray& publicKey)
{
    KeyContext ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY* raw = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_keygen_bits(ctx.get(), 2048) <= 0 ||
        EVP_PKEY_keygen(ctx.get(), &raw) <= 0)
        return {};
    std::shared_ptr<EVP_PKEY> key(raw, EVP_PKEY_free);
    const int size = i2d_PUBKEY(raw, nullptr);
    if (size <= 0)
        return {};
    QByteArray der(size, '\0');
    auto* out = reinterpret_cast<unsigned char*>(der.data());
    if (i2d_PUBKEY(raw, &out) != size)
        return {};
    publicKey = der.toBase64();
    return key;
}

QByteArray openChallenge(EVP_PKEY* key, const QByteArray& sealed)
{
    if (!key || sealed.size() != EVP_PKEY_size(key))
        return {};
    KeyContext ctx(EVP_PKEY_CTX_new(key, nullptr), EVP_PKEY_CTX_free);
    if (!ctx || EVP_PKEY_decrypt_init(ctx.get()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_padding(ctx.get(), RSA_PKCS1_OAEP_PADDING) <= 0 ||
        EVP_PKEY_CTX_set_rsa_oaep_md(ctx.get(), EVP_sha256()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_mgf1_md(ctx.get(), EVP_sha256()) <= 0)
        return {};
    QByteArray plain(sealed.size(), '\0');
    size_t length = plain.size();
    if (EVP_PKEY_decrypt(ctx.get(), reinterpret_cast<unsigned char*>(plain.data()), &length,
                         reinterpret_cast<const unsigned char*>(sealed.constData()),
                         sealed.size()) <= 0 ||
        length != PinDigits + ProofKeyBytes)
        return {};
    plain.resize(int(length));
    return plain;
}

QString hostSetting(const QString& id)
{
    return "viewer/hosts/" + QString::fromLatin1(id.toUtf8().toHex()) + "/watch";
}

QByteArray protect(const QByteArray& value, bool save)
{
    if (value.isEmpty())
        return {};
#ifdef Q_OS_WIN
    // Only this Windows account may reuse the device credential. Never persist
    // an enrollment code, a web login or the remote Sunshine credentials.
    DATA_BLOB input{ static_cast<DWORD>(value.size()),
                     reinterpret_cast<BYTE*>(const_cast<char*>(value.constData())) };
    DATA_BLOB output{};
    BOOL ok = save ? CryptProtectData(&input, L"Moonlight V+", nullptr, nullptr, nullptr,
                                      CRYPTPROTECT_UI_FORBIDDEN, &output)
                   : CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                                        CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!ok)
        return {};
    QByteArray result(reinterpret_cast<char*>(output.pbData), static_cast<int>(output.cbData));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
#else
    Q_UNUSED(save)
    // Non-Windows builds currently use an in-memory pairing only.
    return {};
#endif
}

bool hexText(const QString& value, int length)
{
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]+$"));
    return value.size() == length && hex.match(value).hasMatch();
}
QNetworkRequest requestFor(const QString& addr, const QString& path)
{
    QNetworkRequest req(QUrl(addr + path));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(6000);
    return req;
}
void limit(QNetworkReply* reply)
{
    QObject::connect(reply, &QIODevice::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > ResponseLimit)
            reply->abort();
    });
}
}

ViewerConsole& ViewerConsole::instance()
{
    static auto* v = new ViewerConsole(QCoreApplication::instance());
    return *v;
}

ViewerConsole::ViewerConsole(QObject* parent) : QObject(parent)
{
    QSettings s;
    m_Auto = s.value("viewer/auto", true).toBool();
    m_AllowPaste = s.value("viewer/allowPaste", false).toBool();
    m_Delay = qBound(0, s.value("viewer/delay", 10).toInt(), 120);
    m_Font = qBound(10, s.value("viewer/font", 15).toInt(), 24);
    m_Gap = qBound(8, s.value("viewer/gap", 24).toInt(), 48);
    m_Transparency = qBound(0, s.value("viewer/transparency", 7).toInt(), 100);
    m_HdrBoost = s.value("viewer/hdrBoost", true).toBool();
    m_HdrNits = qBound(StatsColor::MinNits,
                       s.value("viewer/hdrNits", StatsColor::DefaultNits).toInt(),
                       StatsColor::MaxNits);
    m_Name = QHostInfo::localHostName().left(48);
    if (m_Name.isEmpty())
        m_Name = QStringLiteral("Viewer PC");
    m_Network.setProxy(QNetworkProxy::NoProxy);
    m_PollTimer.setSingleShot(true);
    connect(&m_PollTimer, &QTimer::timeout, this, &ViewerConsole::poll);
    connect(&m_AnnounceTimer, &QTimer::timeout, this, [this] { announce("hello", {}, m_Port); });
    connect(&m_Countdown, &QTimer::timeout, this, [this] {
        m_Seconds = qMax(0, OfferSeconds - int(m_OfferStarted.elapsed() / 1000));
        if (!m_Seconds) {
            stopOffering();
            return;
        }
        if (m_Seconds % 3 == 0)
            advertise();
        emit pairingTimeChanged();
    });
    connect(&m_Udp, &QUdpSocket::readyRead, this, [this] {
        const auto server = QHostAddress(QUrl(m_Address).host());
        while (m_Udp.hasPendingDatagrams()) {
            const auto datagram = m_Udp.receiveDatagram(1025);
            if (!m_OfferId.isEmpty()) {
                handlePairing(datagram);
                continue;
            }
            if (!m_Enabled || datagram.data().size() > 1024 || datagram.senderAddress() != server ||
                datagram.senderPort() < 1024)
                continue;
            const auto p = QJsonDocument::fromJson(datagram.data()).object();
            const auto nonce = p["nonce"].toString();
            if (p["protocol"].toString() == "MLC/1" && p["kind"].toString() == "probe" &&
                hexText(nonce, 32))
                announce("reply", nonce.toLatin1(), datagram.senderPort());
        }
    });
#ifdef Q_OS_WIN
    // Explorer and packaged launchers can see different HKCU overlays. Keep
    // the installed client's pairing in the same per-user directory as Qt's
    // window placement file. Portable builds deliberately keep their own INI.
    if (QSettings::defaultFormat() == QSettings::NativeFormat) {
        const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (dir.isEmpty() || !QDir().mkpath(dir)) {
            setStatus(ProfileError);
            return;
        }
        m_ProfilePath = QDir(dir).filePath(QStringLiteral("web-remote.dat"));
        auto* watcher = new QFileSystemWatcher(this);
        connect(watcher, &QFileSystemWatcher::directoryChanged, this,
                [this] { loadPairing(false); });
        if (!watcher->addPath(dir)) {
            auto* refresh = new QTimer(this);
            connect(refresh, &QTimer::timeout, this, [this] { loadPairing(false); });
            refresh->start(3000);
        }
    }
#endif
    loadPairing(true);
}

void ViewerConsole::loadPairing(bool startup)
{
    QString addr, id;
    QByteArray key;
    int port = 18797;
    bool enabled = false;
    bool migrate = false;
    const auto fail = [this] {
        stop();
        m_Key.clear();
        m_Id.clear();
        m_Address.clear();
        setStatus(ProfileError);
        emit statusChanged();
    };
    QFile file(m_ProfilePath);
    if (!m_ProfilePath.isEmpty() && file.exists()) {
        if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > ResponseLimit)
            return fail();
        const auto snapshot = file.read(ResponseLimit);
        file.close();
        if (snapshot == m_ProfileSnapshot && !startup && m_Status != ProfileError)
            return;
        const auto obj = QJsonDocument::fromJson(protect(snapshot, false)).object();
        if (obj["version"].toInt() != 1 || !obj["paired"].isBool())
            return fail();
        if (obj["paired"].toBool()) {
            addr = obj["server"].toString();
            id = obj["id"].toString();
            key = obj["device"].toString().toLatin1();
            port = obj["udp"].toInt(-1);
            enabled = obj["enabled"].toBool();
            if (!validAddress(addr) || !hexText(id, 32) || !hexText(QString::fromLatin1(key), 64) ||
                (port != 0 && (port < 1024 || port > 65535)))
                return fail();
        }
        m_ProfileSnapshot = snapshot;
    } else if (startup) {
        // Import R3/R4 once. A saved unpaired state takes priority over any
        // stale registry data, including a private copy left by a launcher.
        QSettings s;
        addr = s.value("viewer/server").toString();
        id = s.value("viewer/id").toString();
        port = s.value("viewer/udp", 18797).toInt();
        if (!s.value("viewer/device").toByteArray().isEmpty()) {
            key = protect(s.value("viewer/device").toByteArray(), false);
            if (!validAddress(addr) || !hexText(id, 32) || !hexText(QString::fromLatin1(key), 64) ||
                (port != 0 && (port < 1024 || port > 65535)))
                return fail();
            enabled = s.value("viewer/enabled", false).toBool();
            migrate = !m_ProfilePath.isEmpty();
        }
    } else if (m_ProfileSnapshot.isEmpty()) {
        return;
    } else {
        return fail();
    }
    stop();
    m_Address = addr;
    m_Id = id;
    m_Key = key;
    m_Port = port;
    if (migrate && !savePairing(enabled))
        return fail();
    if (paired() && enabled)
        connectConsole();
    else
        setStatus(paired() ? Paused : NotPaired);
    emit statusChanged();
}

bool ViewerConsole::savePairing(bool enabled)
{
    if (m_ProfilePath.isEmpty()) {
#ifdef Q_OS_WIN
        if (QSettings::defaultFormat() == QSettings::NativeFormat)
            return false;
#endif
        QSettings s;
        if (paired()) {
            const auto device = protect(m_Key, true);
#ifdef Q_OS_WIN
            if (device.isEmpty())
                return false;
#endif
            s.setValue("viewer/device", device);
            s.setValue("viewer/id", m_Id);
            s.setValue("viewer/server", m_Address);
            s.setValue("viewer/udp", m_Port);
            s.setValue("viewer/enabled", enabled);
        } else {
            for (const char* k : { "server", "id", "device", "udp", "enabled" })
                s.remove(QStringLiteral("viewer/") + k);
        }
        s.sync();
        return s.status() == QSettings::NoError;
    }
    // Prevent a stale window from re-enabling a pairing that another window
    // has just removed. Save an explicit unpaired record instead of deleting it.
    QLockFile lock(m_ProfilePath + QStringLiteral(".lock"));
    if (!lock.tryLock(500))
        return false;
    QFile previous(m_ProfilePath);
    if (previous.exists()) {
        if (!previous.open(QIODevice::ReadOnly) ||
            previous.read(ResponseLimit + 1) != m_ProfileSnapshot)
            return false;
        previous.close();
    } else if (!m_ProfileSnapshot.isEmpty()) {
        return false;
    }
    QJsonObject obj{ { "version", 1 }, { "paired", paired() } };
    if (paired()) {
        obj["server"] = m_Address;
        obj["id"] = m_Id;
        obj["device"] = QString::fromLatin1(m_Key);
        obj["udp"] = m_Port;
        obj["enabled"] = enabled;
    }
    const auto snapshot = protect(QJsonDocument(obj).toJson(QJsonDocument::Compact), true);
    QSaveFile file(m_ProfilePath);
    if (snapshot.isEmpty() || !file.open(QIODevice::WriteOnly) ||
        file.write(snapshot) != snapshot.size() || !file.commit())
        return false;
    m_ProfileSnapshot = snapshot;
    return true;
}

bool ViewerConsole::validAddress(const QString& text)
{
    const QUrl url(text, QUrl::StrictMode);
    const QHostAddress addr(url.host());
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https") ||
        url.hasFragment() || url.hasQuery() || !url.userInfo().isEmpty() || !url.path().isEmpty() ||
        url.port() < 1024 || url.port() > 65535 || addr.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    const auto ip = addr.toIPv4Address();
    return (ip >> 24) == 127 || (ip >> 24) == 10 || (ip >> 20) == 0xac1 || (ip >> 16) == 0xc0a8;
}

void ViewerConsole::setAutoWatch(bool value)
{
    m_Auto = value;
    QSettings().setValue("viewer/auto", value);
    emit preferencesChanged();
}
void ViewerConsole::setAllowPaste(bool value)
{
    m_AllowPaste = value;
    QSettings().setValue("viewer/allowPaste", value);
    emit preferencesChanged();
}
bool ViewerConsole::watchFor(const QString& hostId) const
{
    return hostId.isEmpty() ? m_Auto : QSettings().value(hostSetting(hostId), m_Auto).toBool();
}
void ViewerConsole::remember(const QString& hostId, bool watch)
{
    if (hostId.isEmpty())
        return;
    QSettings().setValue(hostSetting(hostId), watch);
    emit preferencesChanged();
}
void ViewerConsole::setDelay(int seconds)
{
    if (seconds < 0 || seconds > 120)
        return;
    m_Delay = seconds;
    QSettings().setValue("viewer/delay", seconds);
    emit preferencesChanged();
}
void ViewerConsole::setStatus(Status status)
{
    if (m_Status != status) {
        m_Status = status;
        emit statusChanged();
    }
}
void ViewerConsole::stop()
{
    stopOffering();
    ++m_Generation;
    m_Enabled = false;
    m_Joining = false;
    m_PollTimer.stop();
    m_AnnounceTimer.stop();
    m_Udp.close();
    m_Command = {};
    m_Ack.clear();
    m_Seen.clear();
    if (m_Active) {
        auto* old = m_Active.data();
        m_Active = nullptr;
        old->abort();
    }
}
void ViewerConsole::forget()
{
    stop();
    m_Address.clear();
    m_Key.clear();
    m_Id.clear();
    const bool saved = savePairing(false);
    if (saved && !m_ProfilePath.isEmpty()) {
        QSettings legacy;
        for (const char* key : { "server", "id", "device", "udp", "enabled" })
            legacy.remove(QStringLiteral("viewer/") + key);
    }
    setStatus(saved ? NotPaired : ProfileError);
    emit statusChanged();
}
void ViewerConsole::enroll(const QString& input, QString code)
{
    if (m_Joining || paired())
        return;
    QString addr = input.trimmed();
    while (addr.endsWith('/'))
        addr.chop(1);
    code = code.trimmed().remove('-').toLower();
    if (!validAddress(addr) || !hexText(code, 12)) {
        setStatus(InvalidPairing);
        return;
    }
    requestEnrollment(addr, "/api/enroll", { { "name", m_Name }, { "code", code } });
}
void ViewerConsole::requestEnrollment(const QString& addr, const QString& endpoint,
                                      const QJsonObject& body)
{
    stop();
    m_Joining = true;
    m_Address = addr;
    setStatus(Pairing);
    emit statusChanged();
    auto* reply = m_Network.post(requestFor(addr, endpoint),
                                 QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_Active = reply;
    limit(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen = m_Generation] {
        reply->deleteLater();
        if (gen != m_Generation)
            return;
        m_Active = nullptr;
        m_Joining = false;
        const auto obj = QJsonDocument::fromJson(reply->read(ResponseLimit)).object();
        auto id = obj["id"].toString(), key = obj["agent"].toString();
        int port = obj["port"].toInt(-1);
        if (reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            !hexText(id, 32) || !hexText(key, 64) || (port != 0 && (port < 1024 || port > 65535))) {
            setStatus(PairingFailed);
            emit statusChanged();
            return;
        }
        m_Id = id;
        m_Key = key.toLatin1();
        m_Port = port;
        setEnabled(true);
    });
}
void ViewerConsole::setEnabled(bool value)
{
    if (m_Joining || value == m_Enabled || (value && !paired()))
        return;
    stop();
    if (!savePairing(value)) {
        setStatus(ProfileError);
        emit statusChanged();
        return;
    }
    if (value)
        connectConsole();
    else
        setStatus(Paused);
    emit statusChanged();
}
void ViewerConsole::connectConsole()
{
    m_Enabled = true;
    m_Retry = 1000;
    setStatus(Connecting);
    if (m_Port >= 1024 && m_Port <= 65535) {
        if (m_Udp.bind(QHostAddress::AnyIPv4, 18798, QUdpSocket::DontShareAddress) ||
            m_Udp.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::DontShareAddress)) {
            announce("hello", {}, m_Port);
            m_AnnounceTimer.start(10000);
        }
    }
    m_PollTimer.start(0);
}
void ViewerConsole::announce(const QByteArray& kind, const QByteArray& nonce, quint16 port)
{
    if (!m_Enabled || !m_Udp.localPort())
        return;
    const auto local = m_Udp.localPort();
    QByteArray text = "MLC/1\n" + kind + '\n' + nonce + '\n' + m_Id.toLatin1() + '\n' +
                      m_Name.toUtf8() + '\n' + QByteArray::number(local);
    auto mac = QMessageAuthenticationCode::hash(text, m_Key, QCryptographicHash::Sha256).toHex();
    QJsonObject p{ { "protocol", "MLC/1" },
                   { "kind", QString::fromLatin1(kind) },
                   { "nonce", QString::fromLatin1(nonce) },
                   { "id", m_Id },
                   { "name", m_Name },
                   { "localPort", local },
                   { "mac", QString::fromLatin1(mac) } };
    m_Udp.writeDatagram(QJsonDocument(p).toJson(QJsonDocument::Compact),
                        QHostAddress(QUrl(m_Address).host()), port);
}
void ViewerConsole::attach(const QString& name)
{
    detach();
    m_Session = QUuid::createUuid().toString(QUuid::Id128);
    m_Window = { { "host", name }, { "session", m_Session }, { "shortcutMode", "viewer" } };
}
void ViewerConsole::update(const QJsonObject& window)
{
    for (auto it = window.begin(); it != window.end(); ++it)
        m_Window[it.key()] = it.value();
}
void ViewerConsole::detach()
{
    m_Session.clear();
    m_Window = {};
    m_Sample = {};
    if (pending())
        complete(false);
}
void ViewerConsole::poll()
{
    if (!m_Enabled || m_Active || pending())
        return;
    QJsonObject msg = m_Window;
    if (!m_Session.isEmpty()) {
        auto window = m_Window;
        if (!m_Sample.isEmpty())
            window["metrics"] = m_Sample;
        msg["streams"] = QJsonArray{ window };
    }
    msg["id"] = m_Id;
    msg["client"] = "moonlight";
    msg["name"] = m_Name;
    msg["auto"] = m_Auto;
    msg["delay"] = m_Delay;
    QJsonObject style{ { "font", m_Font }, { "gap", m_Gap },
                       { "transparency", m_Transparency }, { "enabled", true } };
#ifdef MOONLIGHT_HDR_OVERLAY
    style["hdrBoost"] = m_HdrBoost;
    style["hdrNits"] = m_HdrNits;
#endif
    msg["style"] = style;
    msg["ack"] = m_Ack;
    msg["ok"] = m_AckOK;
    auto req = requestFor(m_Address, "/agent");
    req.setRawHeader("Authorization", "Bearer " + m_Key);
    auto* reply = m_Network.post(req, QJsonDocument(msg).toJson(QJsonDocument::Compact));
    m_Active = reply;
    limit(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen = m_Generation] {
        reply->deleteLater();
        if (gen != m_Generation || !m_Enabled)
            return;
        m_Active = nullptr;
        auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = QJsonDocument::fromJson(reply->read(ResponseLimit));
        if (reply->error() != QNetworkReply::NoError || status != 200 || !result.isObject()) {
            setStatus(status == 401 ? Rejected : Retrying);
            m_PollTimer.start(m_Retry);
            m_Retry = qMin(15000, m_Retry * 2);
            return;
        }
        setStatus(Online);
        m_Retry = 1000;
        m_Ack.clear();
        receive(result.object());
        if (!pending() && !m_PollTimer.isActive())
            m_PollTimer.start(40);
    });
}
void ViewerConsole::receive(const QJsonObject& command)
{
    const auto ticket = command["ticket"].toString();
    if (ticket.isEmpty() || ticket.size() > 96)
        return;
    m_Command = command;
    m_Received.start();
    if (m_Seen.contains(ticket)) {
        complete(false);
        return;
    }
    m_Seen.enqueue(ticket);
    if (m_Seen.size() > 128)
        m_Seen.dequeue();
    if (m_Session.isEmpty())
        dispatch({});
}
void ViewerConsole::complete(bool ok)
{
    m_Ack = m_Command["ticket"].toString();
    m_AckOK = ok;
    m_Command = {};
    if (m_Enabled)
        m_PollTimer.start(0);
}
void ViewerConsole::dispatch(const Handler& handler)
{
    if (!pending())
        return;
    bool ok = apply(handler);
    if (pending())
        complete(ok);
}
bool ViewerConsole::isLocalAction(const QString& name)
{
    static const QStringList allowed = { "disconnect",
                                         "mode",
                                         "pin",
                                         "stats",
                                         "full",
                                         "count",
                                         "window.minimize",
                                         "window.restore",
                                         "menu.toggle",
                                         "audio.mute",
                                         "stats.compact",
                                         "mouse.mode",
                                         "cursor.toggle",
                                         "mouse.capture",
                                         "pointer.lock",
                                         "keyboard.capture",
                                         "clipboard.paste",
                                         "disconnect.exit" };
    return allowed.contains(name);
}
bool ViewerConsole::apply(const Handler& handler)
{
    if (!m_Received.isValid() || m_Received.elapsed() > 3000 || !m_Command["session"].isString() ||
        m_Command["session"].toString() != m_Session)
        return false;
    const auto action = m_Command["action"].toString();
    int value = m_Command["value"].toInt(-1);
    if (action == "auto" && (value == 0 || value == 1)) {
        setAutoWatch(value == 1);
        return true;
    }
    if (action == "delay" && value >= 0 && value <= 120) {
        setDelay(value);
        return true;
    }
    if (action == "style") {
        auto style = m_Command["style"].toObject();
        int font = style["font"].toInt(), gap = style["gap"].toInt(),
            alpha = style["transparency"].toInt(-1);
        if (font < 10 || font > 24 || gap < 8 || gap > 48 || alpha < 0 || alpha > 100)
            return false;
        // Older consoles send only the three SDR appearance fields. Keep
        // the existing HDR preference unless both extension values are valid.
        const bool hasHdr = style.contains("hdrBoost") || style.contains("hdrNits");
        int targetNits = m_HdrNits;
        bool boost = m_HdrBoost;
        if (hasHdr) {
#ifdef MOONLIGHT_HDR_OVERLAY
            const int nits = style["hdrNits"].toInt(-1);
            if (!style["hdrBoost"].isBool() || nits < StatsColor::MinNits ||
                nits > StatsColor::MaxNits)
                return false;
            boost = style["hdrBoost"].toBool();
            targetNits = nits;
#else
            return false;
#endif
        }
        QSettings s;
        s.setValue("viewer/font", font);
        s.setValue("viewer/gap", gap);
        s.setValue("viewer/transparency", alpha);
        if (hasHdr) {
            s.setValue("viewer/hdrBoost", boost);
            s.setValue("viewer/hdrNits", targetNits);
        }
        s.sync();
        if (s.status() != QSettings::NoError)
            return false;
        m_Font = font;
        m_Gap = gap;
        m_Transparency = alpha;
        m_HdrBoost = boost;
        m_HdrNits = targetNits;
        emit preferencesChanged();
        return true;
    }
    if (m_Session.isEmpty() || !handler || !isLocalAction(action))
        return false;
    if (action == "mode" || action == "pin") {
        const auto expected = m_Command["expected"];
        if (!expected.isBool() || expected != m_Window[action == "mode" ? "watch" : "top"])
            return false;
    }
    if (action == "count" ? (value < 0 || value > 12) : value != 0)
        return false;
    static const QStringList inputActions = {
        "mouse.mode",   "mouse.capture",    "cursor.toggle",
        "pointer.lock", "keyboard.capture", "clipboard.paste"
    };
    if (inputActions.contains(action)) {
        if (m_Window["watch"].toBool() || !m_Window["focused"].toBool())
            return false;
        if ((action == "pointer.lock" || action == "cursor.toggle") &&
            !m_Window["absoluteMouse"].toBool())
            return false;
        if (action == "clipboard.paste" && !m_AllowPaste)
            return false;
    }
    return handler(action, value);
}

namespace {
bool lanEndpoint(const QHostAddress& ip)
{
    if (ip.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    const auto n = ip.toIPv4Address();
    return ((n >> 24) == 10 || (n >> 20) == 0xac1 || (n >> 16) == 0xc0a8 || (n >> 24) == 127) &&
           (n & 255) != 255 && (n & 255) != 0;
}
}

QString ViewerConsole::pairingCode() const
{
    return m_Code;
}

QString ViewerConsole::localEndpoints() const
{
    if (!m_Udp.localPort())
        return {};
    QStringList items;
    for (const auto& ip : QNetworkInterface::allAddresses()) {
        if (lanEndpoint(ip) && !ip.isLoopback())
            items << ip.toString() + ":" + QString::number(m_Udp.localPort());
    }
    items.removeDuplicates();
    if (items.isEmpty())
        items << QStringLiteral("127.0.0.1:") + QString::number(m_Udp.localPort());
    return items.join(QStringLiteral("   ·   "));
}

void ViewerConsole::startOffering()
{
    if (paired() || m_Joining || m_Enabled || m_Status == ProfileError)
        return;
    stopOffering();
    if (!m_Udp.bind(QHostAddress::AnyIPv4, 18798, QUdpSocket::DontShareAddress) &&
        !m_Udp.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::DontShareAddress)) {
        setStatus(PairingFailed);
        return;
    }
    m_OfferKey = createOfferKey(m_OfferPublic);
    if (!m_OfferKey) {
        m_Udp.close();
        setStatus(PairingFailed);
        return;
    }
    m_OfferId = QUuid::createUuid().toString(QUuid::Id128);
    m_Code = QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(10000), PinDigits, 10,
                                      QLatin1Char('0'));
    m_OfferStarted.start();
    m_Seconds = OfferSeconds;
    m_Countdown.start(1000);
    setStatus(NotPaired);
    emit statusChanged();
    emit pairingTimeChanged();
    advertise();
}

void ViewerConsole::stopOffering()
{
    if (m_OfferId.isEmpty())
        return;
    m_Countdown.stop();
    m_Code.clear();
    m_OfferId.clear();
    m_OfferKey.reset();
    m_OfferPublic.clear();
    m_FailedNonces.clear();
    m_Udp.close();
    m_Seconds = 0;
    emit statusChanged();
    emit pairingTimeChanged();
}

void ViewerConsole::sendOffer(const QHostAddress& address, quint16 port, const QString& challenge)
{
    if (m_Code.isEmpty() || !m_Udp.localPort())
        return;
    // An offer only identifies a temporary pairing window. It never grants control.
    QJsonObject p{ { "protocol", "MLC/1" },    { "kind", "offer" },
                   { "id", m_OfferId },        { "nonce", challenge },
                   { "pinDigits", PinDigits }, { "publicKey", QString::fromLatin1(m_OfferPublic) },
                   { "name", m_Name },         { "localPort", int(m_Udp.localPort()) } };
    m_Udp.writeDatagram(QJsonDocument(p).toJson(QJsonDocument::Compact), address, port);
}

void ViewerConsole::advertise()
{
    sendOffer(QHostAddress::LocalHost, 18797);
    // An optional, locally provisioned LAN address also works across routers
    // where broadcasts cannot reach the console. It confers no pairing rights.
    const QSettings settings;
    const QHostAddress console(settings.value("viewer/discoveryHost").toString());
    const int port = settings.value("viewer/discoveryPort", 18797).toInt();
    if (lanEndpoint(console) && !console.isLoopback() && port >= 1024 && port <= 65535)
        sendOffer(console, static_cast<quint16>(port));
    QSet<QHostAddress> broadcasts;
    for (const auto& net : QNetworkInterface::allInterfaces()) {
        if (!net.flags().testFlag(QNetworkInterface::IsUp) ||
            !net.flags().testFlag(QNetworkInterface::CanBroadcast))
            continue;
        for (const auto& e : net.addressEntries()) {
            if (lanEndpoint(e.ip()) && !e.ip().isLoopback() && !e.broadcast().isNull())
                broadcasts.insert(e.broadcast());
        }
    }
    for (const auto& target : broadcasts)
        sendOffer(target, 18797);
}

void ViewerConsole::handlePairing(const QNetworkDatagram& packet)
{
    if (packet.data().size() > 1024 || packet.senderPort() < 1024 ||
        !lanEndpoint(packet.senderAddress()) || m_OfferStarted.elapsed() >= OfferSeconds * 1000 ||
        m_Code.isEmpty() || m_Joining || paired())
        return;
    const auto p = QJsonDocument::fromJson(packet.data()).object();
    const auto nonce = p.value("nonce").toString();
    if (p.value("protocol").toString() != "MLC/1" || !hexText(nonce, 32))
        return;
    if (p.value("kind").toString() == "probe") {
        sendOffer(packet.senderAddress(), packet.senderPort(), nonce);
        return;
    }
    if (p.value("kind").toString() != "connect" || p.value("id").toString() != m_OfferId)
        return;
    const auto addr = p.value("server").toString();
    if (!validAddress(addr) || QHostAddress(QUrl(addr).host()) != packet.senderAddress() ||
        m_FailedNonces.contains(nonce) || !hexText(p.value("mac").toString(), 64))
        return;
    const auto sealed = QByteArray::fromBase64(p.value("sealed").toString().toLatin1(),
                                               QByteArray::AbortOnBase64DecodingErrors);
    const auto plain = openChallenge(m_OfferKey.get(), sealed);
    if (plain.isEmpty())
        return;
    const auto proofKey = plain.mid(PinDigits);
    const QByteArray suffix =
        "\n" + m_OfferId.toLatin1() + "\n" + nonce.toLatin1() + "\n" + addr.toLatin1();
    const auto sign = [&](const QByteArray& kind) {
        return QMessageAuthenticationCode::hash("MLC/1\n" + kind + suffix, proofKey,
                                                QCryptographicHash::Sha256)
            .toHex();
    };
    const auto mac = p.value("mac").toString().toLatin1();
    const auto expected = sign("connect");
    if (mac.size() != expected.size() ||
        CRYPTO_memcmp(mac.constData(), expected.constData(), expected.size()) != 0)
        return;
    if (CRYPTO_memcmp(plain.constData(), m_Code.toLatin1().constData(), PinDigits) != 0) {
        m_FailedNonces.append(nonce);
        if (m_FailedNonces.size() >= MaxPinFailures) {
            stopOffering();
            setStatus(PairingFailed);
        }
        return;
    }
    const QJsonObject body{ { "name", m_Name },
                            { "offer", m_OfferId },
                            { "nonce", nonce },
                            { "proof", QString::fromLatin1(sign("accept")) } };
    requestEnrollment(addr, "/api/enroll-native", body);
}
