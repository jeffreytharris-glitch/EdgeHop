/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QList>
#include <QObject>
#include <QString>

class QUdpSocket;
class QTimer;

namespace edgehop {

//! UDP port used for discovery and pairing (the core keeps using 24800).
inline constexpr quint16 kPairPort = 24802;

//! Settings keys (the "edgehop" group is ignored by Deskflow's settings clean-up).
namespace keys {
inline const auto PairingCode = QStringLiteral("edgehop/pairingCode");
inline const auto PeerName = QStringLiteral("edgehop/peerName");
inline const auto PeerOs = QStringLiteral("edgehop/peerOs");
inline const auto PeerFingerprint = QStringLiteral("edgehop/peerFingerprint");
inline const auto PeerSide = QStringLiteral("edgehop/peerSide");
inline const auto SwapModifiers = QStringLiteral("edgehop/swapModifiers");
inline const auto Ripple = QStringLiteral("edgehop/ripple");
inline const auto ShowAdvanced = QStringLiteral("edgehop/showAdvanced");
inline const auto LoginItemInitialized = QStringLiteral("edgehop/loginItemInitialized");
} // namespace keys

struct PeerInfo
{
  QString name;
  QString os; // "mac", "windows" or "linux"
  QHostAddress address;
  QByteArray fingerprint; // SHA-256 of the peer's TLS certificate
};

/**
 * @brief Finds the other computer on the local network and pairs with it using a short code.
 *
 * Pairing proves both sides know the same code (HMAC-SHA256 over a transcript that includes
 * both TLS certificate fingerprints) and then adds each side's fingerprint to the other side's
 * trusted list, so the encrypted Deskflow connection is accepted without fingerprint prompts.
 *
 *   client -> broadcast  EDGEHOP1 DISCOVER
 *   server -> client     EDGEHOP1 HERE <name> <os> <fp>
 *   client -> server     EDGEHOP1 PAIR1 <name> <os> <nc> <fp>
 *   server -> client     EDGEHOP1 PAIR2 <nc> <name> <os> <ns> <fp> <macS>
 *   client -> server     EDGEHOP1 PAIR3 <nc> <ns> <macC>
 *   server -> client     EDGEHOP1 PAIROK <nc>   |   EDGEHOP1 PAIRFAIL <nc> <reason>
 */
class PairingService : public QObject
{
  Q_OBJECT
public:
  enum class Role
  {
    None,
    Server,
    Client
  };

  explicit PairingService(QObject *parent = nullptr);

  void setRole(Role role);
  Role role() const
  {
    return m_role;
  }

  //! Server: the code shown to the user (created on first use).
  static QString pairingCode();
  static QString regenerateCode();
  static QString osName();
  static QString normalizeCode(const QString &code);
  static bool isPaired();

  //! Client: broadcast for servers for a few seconds; results arrive via peerFound().
  void discover();
  //! Client: pair with a server that answered discover().
  void pairWith(const PeerInfo &server, const QString &code);

  //! Client: tell the paired server where to send visual-effect cues (sent every few seconds).
  void sendAlive(const QHostAddress &server);
  //! Server: send a visual-effect cue ("PUSH <ms>" or "CANCEL") to the paired client.
  void sendFx(const QByteArray &fx);

Q_SIGNALS:
  void peerFound(const edgehop::PeerInfo &peer);
  void pairingSucceeded(const edgehop::PeerInfo &peer);
  void pairingFailed(const QString &reason);
  //! Client: the server says the cursor is pressing into (or backing away from) this screen's edge.
  void fxReceived(bool pushStart, int durationMs);

private:
  struct ServerPending
  {
    QHostAddress address;
    quint16 port = 0;
    QString clientName;
    QString clientOs;
    QByteArray nonceC;
    QByteArray nonceS;
    QByteArray fingerprintC;
    QString transcript;
    qint64 created = 0;
    bool done = false;
  };

  void bindSocket();
  void onReadyRead();
  void handleServer(const QStringList &f, const QHostAddress &from, quint16 port);
  void handleClient(const QStringList &f, const QHostAddress &from);
  void send(const QByteArray &data, const QHostAddress &to, quint16 port);
  void broadcast(const QByteArray &data);
  void sendPair3();
  void finishClient(bool ok, const QString &reason);
  bool tooManyFailures();
  void noteFailure();

  static QByteArray ownFingerprint();
  static QByteArray mac(const QString &code, const QString &prefix, const QString &transcript);
  static bool trustFingerprint(const QByteArray &fingerprint, bool asServer);
  static QString enc(const QString &s);
  static QString dec(const QString &s);

  Role m_role = Role::None;
  QUdpSocket *m_socket = nullptr;
  QTimer *m_discoverTimer = nullptr;
  QTimer *m_retryTimer = nullptr;
  int m_discoverRounds = 0;

  // server side
  QList<ServerPending> m_pending;
  QList<qint64> m_failures;
  QList<qint64> m_pairRequests;

  // client side
  bool m_clientPairing = false;
  PeerInfo m_target;
  QString m_code;
  QByteArray m_nonceC;
  QByteArray m_nonceS;
  QByteArray m_macC;
  QString m_serverName;
  QString m_serverOs;
  QByteArray m_serverFingerprint;
  int m_retries = 0;

  // effect cues
  QHostAddress m_fxClientAddress;
  quint16 m_fxClientPort = 0;
  QHostAddress m_fxServerAddress;
};

} // namespace edgehop

Q_DECLARE_METATYPE(edgehop::PeerInfo)
