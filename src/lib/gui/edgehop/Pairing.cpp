/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "Pairing.h"
#include "LiquidOverlay.h"

#include "common/Settings.h"
#include "gui/TlsUtility.h"
#include "net/Fingerprint.h"
#include "net/FingerprintDatabase.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMessageAuthenticationCode>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>

namespace edgehop {

namespace {
const QByteArray kMagic = QByteArrayLiteral("EDGEHOP1");
constexpr int kNonceBytes = 16;
constexpr int kFingerprintBytes = 32;
constexpr qint64 kPendingLifetimeMs = 60 * 1000;
constexpr qint64 kFailureWindowMs = 10 * 60 * 1000;
constexpr int kMaxFailures = 8;
constexpr int kMaxPairRequestsPerMinute = 20;

QByteArray randomBytes(int n)
{
  QByteArray b(n, Qt::Uninitialized);
  for (int i = 0; i < n; ++i)
    b[i] = static_cast<char>(QRandomGenerator::system()->bounded(256));
  return b;
}

bool constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
  if (a.size() != b.size())
    return false;
  unsigned char diff = 0;
  for (qsizetype i = 0; i < a.size(); ++i)
    diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}

bool isHex(const QString &s, int bytes)
{
  if (s.size() != bytes * 2)
    return false;
  for (const auto c : s) {
    if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))))
      return false;
  }
  return true;
}

QString ownName()
{
  return Settings::value(Settings::Core::ComputerName).toString();
}
} // namespace

PairingService::PairingService(QObject *parent)
    : QObject(parent),
      m_discoverTimer{new QTimer(this)},
      m_retryTimer{new QTimer(this)}
{
  qRegisterMetaType<edgehop::PeerInfo>();

  m_discoverTimer->setInterval(700);
  connect(m_discoverTimer, &QTimer::timeout, this, [this] {
    broadcast(kMagic + " DISCOVER");
    if (++m_discoverRounds >= 5)
      m_discoverTimer->stop();
  });

  m_retryTimer->setInterval(800);
  connect(m_retryTimer, &QTimer::timeout, this, [this] {
    if (!m_clientPairing) {
      m_retryTimer->stop();
      return;
    }
    if (++m_retries > 5) {
      finishClient(false, tr("%1 didn't answer. Make sure EdgeHop is open on it and both computers are on the same "
                             "network.")
                              .arg(m_target.name));
      return;
    }
    if (m_nonceS.isEmpty()) {
      send(
          kMagic + " PAIR1 " + enc(ownName()).toUtf8() + ' ' + osName().toUtf8() + ' ' + m_nonceC.toHex() + ' ' +
              ownFingerprint().toHex(),
          m_target.address, kPairPort
      );
    } else {
      sendPair3();
    }
  });
}

void PairingService::setRole(Role role)
{
  if (role == m_role && m_socket)
    return;
  m_role = role;
  m_pending.clear();
  bindSocket();
}

void PairingService::bindSocket()
{
  if (m_socket) {
    m_socket->close();
    m_socket->deleteLater();
    m_socket = nullptr;
  }
  if (m_role == Role::None)
    return;

  m_socket = new QUdpSocket(this);
  const quint16 port = m_role == Role::Server ? kPairPort : 0;
  if (!m_socket->bind(QHostAddress::AnyIPv4, port, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
    qWarning().noquote() << "edgehop: could not bind pairing socket:" << m_socket->errorString();
  }
  connect(m_socket, &QUdpSocket::readyRead, this, &PairingService::onReadyRead);
}

QString PairingService::normalizeCode(const QString &code)
{
  QString out;
  for (const auto c : code.toUpper()) {
    if ((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')))
      out.append(c);
  }
  return out;
}

QString PairingService::regenerateCode()
{
  static const QString alphabet = QStringLiteral("ABCDEFGHJKMNPQRSTUVWXYZ23456789");
  QString code;
  for (int i = 0; i < 8; ++i) {
    if (i == 4)
      code.append(QLatin1Char('-'));
    code.append(alphabet.at(QRandomGenerator::system()->bounded(static_cast<int>(alphabet.size()))));
  }
  Settings::setValue(keys::PairingCode, code);
  return code;
}

QString PairingService::pairingCode()
{
  const auto code = Settings::value(keys::PairingCode).toString();
  if (normalizeCode(code).size() < 6)
    return regenerateCode();
  return code;
}

QString PairingService::osName()
{
#if defined(Q_OS_MACOS)
  return QStringLiteral("mac");
#elif defined(Q_OS_WIN)
  return QStringLiteral("windows");
#else
  return QStringLiteral("linux");
#endif
}

bool PairingService::isPaired()
{
  return !Settings::value(keys::PeerFingerprint).toString().isEmpty();
}

QByteArray PairingService::ownFingerprint()
{
  return deskflow::gui::TlsUtility::certFingerprint();
}

QByteArray PairingService::mac(const QString &code, const QString &prefix, const QString &transcript)
{
  const auto key = QCryptographicHash::hash("edgehop-pair-v1|" + normalizeCode(code).toUtf8(), QCryptographicHash::Sha256);
  return QMessageAuthenticationCode::hash((prefix + QLatin1Char('|') + transcript).toUtf8(), key, QCryptographicHash::Sha256);
}

bool PairingService::trustFingerprint(const QByteArray &fingerprint, bool asServer)
{
  const auto path = asServer ? Settings::tlsTrustedClientsDb() : Settings::tlsTrustedServersDb();
  QDir().mkpath(QFileInfo(path).absolutePath());
  FingerprintDatabase db;
  db.read(path);
  db.addTrusted({QCryptographicHash::Sha256, fingerprint});
  return db.write(path);
}

QString PairingService::enc(const QString &s)
{
  return QString::fromLatin1(QUrl::toPercentEncoding(s));
}

QString PairingService::dec(const QString &s)
{
  return QUrl::fromPercentEncoding(s.toLatin1());
}

void PairingService::send(const QByteArray &data, const QHostAddress &to, quint16 port)
{
  if (m_socket)
    m_socket->writeDatagram(data, to, port);
}

void PairingService::broadcast(const QByteArray &data)
{
  if (!m_socket)
    return;
  m_socket->writeDatagram(data, QHostAddress::Broadcast, kPairPort);
  const auto interfaces = QNetworkInterface::allInterfaces();
  for (const auto &iface : interfaces) {
    const auto flags = iface.flags();
    if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::CanBroadcast) ||
        (flags & QNetworkInterface::IsLoopBack))
      continue;
    for (const auto &entry : iface.addressEntries()) {
      if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.broadcast().isNull())
        m_socket->writeDatagram(data, entry.broadcast(), kPairPort);
    }
  }
}

void PairingService::discover()
{
  if (m_role != Role::Client)
    return;
  m_discoverRounds = 0;
  broadcast(kMagic + " DISCOVER");
  m_discoverTimer->start();
}

void PairingService::pairWith(const PeerInfo &server, const QString &code)
{
  if (m_role != Role::Client || !m_socket)
    return;
  if (normalizeCode(code).size() < 6) {
    Q_EMIT pairingFailed(tr("Type the code shown on your other computer."));
    return;
  }
  m_clientPairing = true;
  m_target = server;
  m_code = code;
  m_nonceC = randomBytes(kNonceBytes);
  m_nonceS.clear();
  m_macC.clear();
  m_retries = 0;
  send(
      kMagic + " PAIR1 " + enc(ownName()).toUtf8() + ' ' + osName().toUtf8() + ' ' + m_nonceC.toHex() + ' ' +
          ownFingerprint().toHex(),
      server.address, kPairPort
  );
  m_retryTimer->start();
}

void PairingService::sendAlive(const QHostAddress &server)
{
  if (m_role != Role::Client || server.isNull())
    return;
  m_fxServerAddress = server;
  send(kMagic + " ALIVE " + ownFingerprint().toHex(), server, kPairPort);
}

void PairingService::sendFx(const QByteArray &fx)
{
  if (m_role != Role::Server || m_fxClientAddress.isNull())
    return;
  send(kMagic + " FX " + fx, m_fxClientAddress, m_fxClientPort);
}

void PairingService::sendPair3()
{
  send(kMagic + " PAIR3 " + m_nonceC.toHex() + ' ' + m_nonceS.toHex() + ' ' + m_macC.toHex(), m_target.address, kPairPort);
}

void PairingService::finishClient(bool ok, const QString &reason)
{
  m_clientPairing = false;
  m_retryTimer->stop();
  if (!ok) {
    Q_EMIT pairingFailed(reason);
    return;
  }
  if (!trustFingerprint(m_serverFingerprint, false)) {
    Q_EMIT pairingFailed(tr("Couldn't save the other computer's security key on this computer."));
    return;
  }
  Settings::setValue(keys::PeerName, m_serverName);
  Settings::setValue(keys::PeerOs, m_serverOs);
  Settings::setValue(keys::PeerFingerprint, QString::fromLatin1(m_serverFingerprint.toHex()));
  Q_EMIT pairingSucceeded({m_serverName, m_serverOs, m_target.address, m_serverFingerprint});
}

bool PairingService::tooManyFailures()
{
  const auto now = QDateTime::currentMSecsSinceEpoch();
  m_failures.removeIf([now](qint64 t) { return now - t > kFailureWindowMs; });
  return m_failures.size() >= kMaxFailures;
}

void PairingService::noteFailure()
{
  m_failures.append(QDateTime::currentMSecsSinceEpoch());
}

void PairingService::onReadyRead()
{
  while (m_socket && m_socket->hasPendingDatagrams()) {
    const auto datagram = m_socket->receiveDatagram(2048);
    const auto text = QString::fromUtf8(datagram.data());
    const auto f = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (f.size() < 2 || f.at(0) != QString::fromLatin1(kMagic))
      continue;
    auto from = datagram.senderAddress();
    if (from.protocol() == QAbstractSocket::IPv6Protocol) {
      bool ok = false;
      const auto v4 = from.toIPv4Address(&ok);
      if (ok)
        from = QHostAddress(v4);
    }
    if (m_role == Role::Server)
      handleServer(f, from, static_cast<quint16>(datagram.senderPort()));
    else if (m_role == Role::Client)
      handleClient(f, from);
  }
}

void PairingService::handleServer(const QStringList &f, const QHostAddress &from, quint16 port)
{
  const auto &cmd = f.at(1);
  const auto now = QDateTime::currentMSecsSinceEpoch();

  if (cmd == QLatin1String("DISCOVER")) {
    send(
        kMagic + " HERE " + enc(ownName()).toUtf8() + ' ' + osName().toUtf8() + ' ' + ownFingerprint().toHex(), from,
        port
    );
    return;
  }

  if (cmd == QLatin1String("ALIVE") && f.size() >= 3) {
    if (f.at(2) == Settings::value(keys::PeerFingerprint).toString()) {
      m_fxClientAddress = from;
      m_fxClientPort = port;
    }
    return;
  }

  if (cmd == QLatin1String("PAIR1") && f.size() >= 6) {
    const auto ncHex = f.at(4);
    const auto fpHex = f.at(5);
    if (!isHex(ncHex, kNonceBytes) || !isHex(fpHex, kFingerprintBytes))
      return;
    m_pairRequests.removeIf([now](qint64 t) { return now - t > 60 * 1000; });
    if (tooManyFailures() || m_pairRequests.size() >= kMaxPairRequestsPerMinute) {
      send(kMagic + " PAIRFAIL " + ncHex.toLatin1() + " locked", from, port);
      return;
    }
    m_pairRequests.append(now);
    m_pending.removeIf([now](const ServerPending &p) { return now - p.created > kPendingLifetimeMs; });
    while (m_pending.size() >= 8)
      m_pending.removeFirst();

    ServerPending p;
    p.address = from;
    p.port = port;
    p.clientName = dec(f.at(2));
    p.clientOs = f.at(3);
    p.nonceC = QByteArray::fromHex(ncHex.toLatin1());
    p.nonceS = randomBytes(kNonceBytes);
    p.fingerprintC = QByteArray::fromHex(fpHex.toLatin1());
    p.created = now;
    const auto ownFp = ownFingerprint();
    p.transcript = QStringList{
        enc(p.clientName), p.clientOs, ncHex, fpHex, enc(ownName()), osName(),
        QString::fromLatin1(p.nonceS.toHex()), QString::fromLatin1(ownFp.toHex())
    }.join(QLatin1Char('|'));
    const auto macS = mac(pairingCode(), QStringLiteral("S"), p.transcript);
    m_pending.append(p);
    send(
        kMagic + " PAIR2 " + ncHex.toLatin1() + ' ' + enc(ownName()).toUtf8() + ' ' + osName().toUtf8() + ' ' +
            p.nonceS.toHex() + ' ' + ownFp.toHex() + ' ' + macS.toHex(),
        from, port
    );
    return;
  }

  if (cmd == QLatin1String("PAIR3") && f.size() >= 5) {
    const auto nc = QByteArray::fromHex(f.at(2).toLatin1());
    const auto ns = QByteArray::fromHex(f.at(3).toLatin1());
    const auto macC = QByteArray::fromHex(f.at(4).toLatin1());
    for (auto &p : m_pending) {
      if (p.nonceC != nc || p.nonceS != ns || p.address != from)
        continue;
      if (p.done) {
        send(kMagic + " PAIROK " + f.at(2).toLatin1(), from, port);
        return;
      }
      if (!constantTimeEquals(macC, mac(pairingCode(), QStringLiteral("C"), p.transcript))) {
        noteFailure();
        send(kMagic + " PAIRFAIL " + f.at(2).toLatin1() + " code", from, port);
        return;
      }
      if (!trustFingerprint(p.fingerprintC, true)) {
        send(kMagic + " PAIRFAIL " + f.at(2).toLatin1() + " storage", from, port);
        Q_EMIT pairingFailed(tr("Couldn't save the other computer's security key on this computer."));
        return;
      }
      p.done = true;
      Settings::setValue(keys::PeerName, p.clientName);
      Settings::setValue(keys::PeerOs, p.clientOs);
      Settings::setValue(keys::PeerFingerprint, QString::fromLatin1(p.fingerprintC.toHex()));
      send(kMagic + " PAIROK " + f.at(2).toLatin1(), from, port);
      Q_EMIT pairingSucceeded({p.clientName, p.clientOs, from, p.fingerprintC});
      return;
    }
  }
}

void PairingService::handleClient(const QStringList &f, const QHostAddress &from)
{
  const auto &cmd = f.at(1);

  if (cmd == QLatin1String("HERE") && f.size() >= 5) {
    if (!isHex(f.at(4), kFingerprintBytes))
      return;
    Q_EMIT peerFound({dec(f.at(2)), f.at(3), from, QByteArray::fromHex(f.at(4).toLatin1())});
    return;
  }

  if (cmd == QLatin1String("FX") && f.size() >= 3) {
    if (from != m_fxServerAddress)
      return;
    if (f.at(2) == QLatin1String("PUSH"))
      Q_EMIT fxReceived(true, f.size() >= 4 ? f.at(3).toInt() : kGooMs);
    else if (f.at(2) == QLatin1String("CANCEL"))
      Q_EMIT fxReceived(false, 0);
    return;
  }

  if (!m_clientPairing || from != m_target.address)
    return;

  const auto ncHex = QString::fromLatin1(m_nonceC.toHex());

  if (cmd == QLatin1String("PAIR2") && f.size() >= 8 && f.at(2) == ncHex && m_nonceS.isEmpty()) {
    const auto serverName = dec(f.at(3));
    const auto serverOs = f.at(4);
    const auto nsHex = f.at(5);
    const auto fpHex = f.at(6);
    if (!isHex(nsHex, kNonceBytes) || !isHex(fpHex, kFingerprintBytes))
      return;
    const auto transcript = QStringList{
        enc(ownName()), osName(), ncHex, QString::fromLatin1(ownFingerprint().toHex()), enc(serverName), serverOs, nsHex,
        fpHex
    }.join(QLatin1Char('|'));
    if (!constantTimeEquals(QByteArray::fromHex(f.at(7).toLatin1()), mac(m_code, QStringLiteral("S"), transcript))) {
      finishClient(false, tr("That code doesn't match the one shown on %1. Check it and try again.").arg(serverName));
      return;
    }
    m_serverName = serverName;
    m_serverOs = serverOs;
    m_serverFingerprint = QByteArray::fromHex(fpHex.toLatin1());
    m_nonceS = QByteArray::fromHex(nsHex.toLatin1());
    m_macC = mac(m_code, QStringLiteral("C"), transcript);
    m_retries = 0;
    sendPair3();
    return;
  }

  if (cmd == QLatin1String("PAIROK") && f.size() >= 3 && f.at(2) == ncHex && !m_nonceS.isEmpty()) {
    finishClient(true, {});
    return;
  }

  if (cmd == QLatin1String("PAIRFAIL") && f.size() >= 4 && f.at(2) == ncHex) {
    const auto reason = f.at(3);
    if (reason == QLatin1String("locked"))
      finishClient(false, tr("%1 is pausing pairing after several wrong codes. Wait a few minutes and try again.")
                              .arg(m_target.name));
    else if (reason == QLatin1String("code"))
      finishClient(false, tr("That code doesn't match the one shown on %1.").arg(m_target.name));
    else
      finishClient(false, tr("%1 couldn't finish pairing.").arg(m_target.name));
  }
}

} // namespace edgehop
