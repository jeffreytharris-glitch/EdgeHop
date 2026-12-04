/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "Pairing.h"

#include <QFrame>
#include <QHostAddress>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTimer;

namespace edgehop {

//! Start-at-login helpers (Windows registry Run key / macOS SMAppService).
bool loginItemSupported();
bool loginItemEnabled();
void setLoginItemEnabled(bool enabled);

/**
 * @brief The simple two-computer setup shown at the top of the main window:
 * pairing code, "where is the other computer?" and the few switches that matter.
 */
class EdgeHopPanel : public QFrame
{
  Q_OBJECT
public:
  explicit EdgeHopPanel(QWidget *parent = nullptr);

  void setRole(PairingService::Role role);
  PairingService *pairing() const
  {
    return m_pairing;
  }
  void setConnectionText(const QString &text);
  static bool rippleEnabled();
  static bool showAdvanced();
  static QString peerSide();
  static bool swapModifiers();

Q_SIGNALS:
  //! Server: the layout or key mapping changed (or a computer just paired); rebuild the screen layout.
  void arrangeRequested();
  //! Client: connect the core to this server address.
  void connectRequested(const QHostAddress &address);
  void advancedChanged(bool show);

private:
  void refresh();
  void onPeerFound(const PeerInfo &peer);
  void onPaired(const PeerInfo &peer);
  void onPairFailed(const QString &reason);
  void startPairing();
  void setHint(const QString &text, bool error = false);

  PairingService *m_pairing;
  PairingService::Role m_role = PairingService::Role::None;
  QList<PeerInfo> m_found;
  QList<QHostAddress> m_pairedSeen; // addresses our paired server answered from in this round
  QTimer *m_decideTimer = nullptr;

  QLabel *m_title = nullptr;
  QLabel *m_status = nullptr;
  QStackedWidget *m_pages = nullptr;
  QLabel *m_hint = nullptr;

  // server page
  QLabel *m_code = nullptr;
  QPushButton *m_copyCode = nullptr;
  QPushButton *m_newCode = nullptr;
  QComboBox *m_side = nullptr;
  QLabel *m_pairedServer = nullptr;

  // client page
  QWidget *m_clientUnpaired = nullptr;
  QWidget *m_clientPaired = nullptr;
  QLabel *m_pairedClient = nullptr;
  QComboBox *m_computers = nullptr;
  QPushButton *m_search = nullptr;
  QLineEdit *m_codeInput = nullptr;
  QPushButton *m_pairButton = nullptr;
  QPushButton *m_repair = nullptr;

  // options
  QCheckBox *m_swap = nullptr;
  QCheckBox *m_ripple = nullptr;
  QCheckBox *m_login = nullptr;
  QCheckBox *m_advanced = nullptr;
};

} // namespace edgehop
