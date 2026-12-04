/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "EdgeHopPanel.h"

#include "common/Constants.h"
#include "common/Settings.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#if defined(Q_OS_MACOS)
#include "gui/OSXHelpers.h"
#endif

namespace edgehop {

// ---------------------------------------------------------------- login item

namespace {
const auto kRunKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");

QString sideLabel(const QString &side)
{
  if (side == QLatin1String("right"))
    return QObject::tr("right");
  if (side == QLatin1String("top"))
    return QObject::tr("top");
  if (side == QLatin1String("bottom"))
    return QObject::tr("bottom");
  return QObject::tr("left");
}
} // namespace

bool loginItemSupported()
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  return true;
#else
  return false;
#endif
}

bool loginItemEnabled()
{
#if defined(Q_OS_WIN)
  QSettings run(kRunKey, QSettings::NativeFormat);
  return run.contains(QString::fromLatin1(kAppName));
#elif defined(Q_OS_MACOS)
  return isMacLoginItemEnabled();
#else
  return false;
#endif
}

void setLoginItemEnabled(bool enabled)
{
#if defined(Q_OS_WIN)
  QSettings run(kRunKey, QSettings::NativeFormat);
  if (enabled)
    run.setValue(
        QString::fromLatin1(kAppName),
        QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()))
    );
  else
    run.remove(QString::fromLatin1(kAppName));
#elif defined(Q_OS_MACOS)
  setMacLoginItemEnabled(enabled);
#else
  Q_UNUSED(enabled)
#endif
}

// ---------------------------------------------------------------- panel

bool EdgeHopPanel::rippleEnabled()
{
  return Settings::value(keys::Ripple).toString() != QLatin1String("false");
}

bool EdgeHopPanel::showAdvanced()
{
  return Settings::value(keys::ShowAdvanced).toString() == QLatin1String("true");
}

QString EdgeHopPanel::peerSide()
{
  const auto side = Settings::value(keys::PeerSide).toString();
  if (side == QLatin1String("right") || side == QLatin1String("top") || side == QLatin1String("bottom"))
    return side;
  return QStringLiteral("left");
}

bool EdgeHopPanel::swapModifiers()
{
  return Settings::value(keys::SwapModifiers).toString() != QLatin1String("false");
}

EdgeHopPanel::EdgeHopPanel(QWidget *parent) : QFrame(parent), m_pairing{new PairingService(this)}
{
  setObjectName(QStringLiteral("EdgeHopPanel"));
  setStyleSheet(QStringLiteral(
      "#EdgeHopPanel {"
      "  border: 1px solid rgba(120, 170, 255, 110);"
      "  border-radius: 14px;"
      "  background: qlineargradient(x1:0, y1:0, x2:1, y2:1,"
      "    stop:0 rgba(64, 156, 255, 38), stop:0.55 rgba(120, 110, 255, 26), stop:1 rgba(64, 214, 255, 34));"
      "}"
      "#EdgeHopCode {"
      "  border: 1px solid rgba(255, 255, 255, 120);"
      "  border-radius: 9px;"
      "  padding: 4px 12px;"
      "  background: rgba(255, 255, 255, 40);"
      "}"
  ));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(14, 10, 14, 12);
  root->setSpacing(8);

  // header
  auto *header = new QHBoxLayout();
  m_title = new QLabel(QStringLiteral("<b>%1</b>").arg(QString::fromLatin1(kAppName)), this);
  QFont titleFont = m_title->font();
  titleFont.setPointSizeF(titleFont.pointSizeF() * 1.25);
  m_title->setFont(titleFont);
  m_status = new QLabel(this);
  m_status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
  header->addWidget(m_title);
  header->addStretch();
  header->addWidget(m_status);
  root->addLayout(header);

  m_pages = new QStackedWidget(this);
  root->addWidget(m_pages);

  // page 0: no role yet
  auto *nonePage = new QLabel(
      tr("Choose how this computer will be used below. Pick “Use this computer’s keyboard and mouse” on the computer "
         "you sit at, and “Use another computer’s mouse and keyboard” on the other one."),
      this
  );
  nonePage->setWordWrap(true);
  m_pages->addWidget(nonePage);

  // page 1: server (this computer has the keyboard and mouse)
  auto *serverPage = new QWidget(this);
  auto *sv = new QVBoxLayout(serverPage);
  sv->setContentsMargins(0, 0, 0, 0);
  auto *codeRow = new QHBoxLayout();
  codeRow->addWidget(new QLabel(tr("Pairing code:"), serverPage));
  m_code = new QLabel(serverPage);
  m_code->setObjectName(QStringLiteral("EdgeHopCode"));
  QFont codeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  codeFont.setPointSizeF(m_code->font().pointSizeF() * 1.5);
  codeFont.setBold(true);
  codeFont.setLetterSpacing(QFont::AbsoluteSpacing, 2);
  m_code->setFont(codeFont);
  m_code->setTextInteractionFlags(Qt::TextSelectableByMouse);
  codeRow->addWidget(m_code);
  m_copyCode = new QPushButton(tr("Copy"), serverPage);
  m_newCode = new QPushButton(tr("New code"), serverPage);
  codeRow->addWidget(m_copyCode);
  codeRow->addWidget(m_newCode);
  codeRow->addStretch();
  sv->addLayout(codeRow);

  auto *sideRow = new QHBoxLayout();
  sideRow->addWidget(new QLabel(tr("The other computer is"), serverPage));
  m_side = new QComboBox(serverPage);
  m_side->addItem(tr("to the left of this one"), QStringLiteral("left"));
  m_side->addItem(tr("to the right of this one"), QStringLiteral("right"));
  m_side->addItem(tr("above this one"), QStringLiteral("top"));
  m_side->addItem(tr("below this one"), QStringLiteral("bottom"));
  sideRow->addWidget(m_side);
  sideRow->addStretch();
  sv->addLayout(sideRow);
  m_pairedServer = new QLabel(serverPage);
  m_pairedServer->setWordWrap(true);
  sv->addWidget(m_pairedServer);
  m_pages->addWidget(serverPage);

  // page 2: client (controlled by the other computer)
  auto *clientPage = new QWidget(this);
  auto *cv = new QVBoxLayout(clientPage);
  cv->setContentsMargins(0, 0, 0, 0);

  m_clientUnpaired = new QWidget(clientPage);
  auto *uv = new QVBoxLayout(m_clientUnpaired);
  uv->setContentsMargins(0, 0, 0, 0);
  auto *findRow = new QHBoxLayout();
  findRow->addWidget(new QLabel(tr("Your other computer:"), m_clientUnpaired));
  m_computers = new QComboBox(m_clientUnpaired);
  m_computers->setMinimumWidth(200);
  findRow->addWidget(m_computers, 1);
  m_search = new QPushButton(tr("Search again"), m_clientUnpaired);
  findRow->addWidget(m_search);
  uv->addLayout(findRow);
  auto *pairRow = new QHBoxLayout();
  pairRow->addWidget(new QLabel(tr("Pairing code:"), m_clientUnpaired));
  m_codeInput = new QLineEdit(m_clientUnpaired);
  m_codeInput->setPlaceholderText(QStringLiteral("ABCD-2345"));
  m_codeInput->setMaxLength(16);
  pairRow->addWidget(m_codeInput, 1);
  m_pairButton = new QPushButton(tr("Pair"), m_clientUnpaired);
  m_pairButton->setDefault(true);
  pairRow->addWidget(m_pairButton);
  uv->addLayout(pairRow);
  cv->addWidget(m_clientUnpaired);

  m_clientPaired = new QWidget(clientPage);
  auto *pv = new QHBoxLayout(m_clientPaired);
  pv->setContentsMargins(0, 0, 0, 0);
  m_pairedClient = new QLabel(m_clientPaired);
  m_pairedClient->setWordWrap(true);
  pv->addWidget(m_pairedClient, 1);
  m_repair = new QPushButton(tr("Pair again…"), m_clientPaired);
  pv->addWidget(m_repair);
  cv->addWidget(m_clientPaired);
  m_pages->addWidget(clientPage);

  m_hint = new QLabel(this);
  m_hint->setWordWrap(true);
  m_hint->setVisible(false);
  root->addWidget(m_hint);

  // options
  auto *options = new QHBoxLayout();
  m_swap = new QCheckBox(tr("Swap ⌘ Command and Ctrl"), this);
  m_swap->setToolTip(tr("When the Mac and PC trade keyboards, ⌘ acts as Ctrl on the PC and Ctrl acts as ⌘ on the Mac, "
                        "so shortcuts like copy and paste work the way your fingers expect."));
  m_ripple = new QCheckBox(tr("Liquid glass crossing"), this);
  m_ripple->setToolTip(tr("The screen edge resists for a moment like thick goo, then the cursor pops through "
                          "with a rainbow liquid-glass effect."));
  m_login = new QCheckBox(tr("Start at login"), this);
  m_advanced = new QCheckBox(tr("Advanced"), this);
  options->addWidget(m_swap);
  options->addWidget(m_ripple);
  options->addWidget(m_login);
  options->addStretch();
  options->addWidget(m_advanced);
  root->addLayout(options);
  m_login->setVisible(loginItemSupported());

  // first run: start at login by default
  if (loginItemSupported() && !Settings::value(keys::LoginItemInitialized).toBool()) {
    setLoginItemEnabled(true);
    Settings::setValue(keys::LoginItemInitialized, true);
  }

  // wiring
  connect(m_copyCode, &QPushButton::clicked, this, [this] {
    QApplication::clipboard()->setText(PairingService::pairingCode());
    m_copyCode->setText(tr("Copied"));
    QTimer::singleShot(1500, this, [this] { m_copyCode->setText(tr("Copy")); });
  });
  connect(m_newCode, &QPushButton::clicked, this, [this] {
    PairingService::regenerateCode();
    refresh();
  });
  connect(m_side, &QComboBox::activated, this, [this](int) {
    Settings::setValue(keys::PeerSide, m_side->currentData().toString());
    Q_EMIT arrangeRequested();
  });
  connect(m_swap, &QCheckBox::toggled, this, [this](bool on) {
    Settings::setValue(keys::SwapModifiers, on ? QStringLiteral("true") : QStringLiteral("false"));
    Q_EMIT arrangeRequested();
  });
  connect(m_ripple, &QCheckBox::toggled, this, [this](bool on) {
    Settings::setValue(keys::Ripple, on ? QStringLiteral("true") : QStringLiteral("false"));
    Q_EMIT arrangeRequested(); // the edge's resistance comes and goes with the effect
  });
  connect(m_login, &QCheckBox::toggled, this, [](bool on) { setLoginItemEnabled(on); });
  connect(m_advanced, &QCheckBox::toggled, this, [this](bool on) {
    Settings::setValue(keys::ShowAdvanced, on ? QStringLiteral("true") : QStringLiteral("false"));
    Q_EMIT advancedChanged(on);
  });
  connect(m_search, &QPushButton::clicked, this, [this] {
    m_found.clear();
    m_computers->clear();
    setHint(tr("Looking for your other computer…"));
    m_pairing->discover();
    QTimer::singleShot(4000, this, [this] {
      if (m_found.isEmpty() && m_role == PairingService::Role::Client && !PairingService::isPaired())
        setHint(
            tr("No computer found yet. On your other computer, open %1 and choose “Use this computer’s keyboard "
               "and mouse”. Both computers need to be on the same network.")
                .arg(QString::fromLatin1(kAppName)),
            true
        );
    });
  });
  connect(m_pairButton, &QPushButton::clicked, this, &EdgeHopPanel::startPairing);
  connect(m_codeInput, &QLineEdit::returnPressed, this, &EdgeHopPanel::startPairing);
  connect(m_repair, &QPushButton::clicked, this, [this] {
    Settings::setValue(keys::PeerFingerprint, QString());
    refresh();
    m_search->click();
  });

  // Rediscovery collects every address the paired server answers from (a PC with Wi-Fi and
  // Ethernet, or a Mac with a VPN, can answer more than once) and decides once per round:
  // keep the current address if it's among them, otherwise switch to the first one.
  m_decideTimer = new QTimer(this);
  m_decideTimer->setSingleShot(true);
  m_decideTimer->setInterval(3600);
  connect(m_decideTimer, &QTimer::timeout, this, [this] {
    if (m_pairedSeen.isEmpty())
      return;
    const QHostAddress current(Settings::value(Settings::Client::RemoteHost).toString());
    const bool keep = !current.isNull() && m_pairedSeen.contains(current);
    const QHostAddress chosen = keep ? current : m_pairedSeen.first();
    m_pairedSeen.clear();
    Q_EMIT connectRequested(chosen);
  });

  connect(m_pairing, &PairingService::peerFound, this, &EdgeHopPanel::onPeerFound);
  connect(m_pairing, &PairingService::pairingSucceeded, this, &EdgeHopPanel::onPaired);
  connect(m_pairing, &PairingService::pairingFailed, this, &EdgeHopPanel::onPairFailed);

  refresh();
}

void EdgeHopPanel::setRole(PairingService::Role role)
{
  const bool changed = role != m_role;
  m_role = role;
  m_pairing->setRole(role);
  if (changed) {
    m_hint->setVisible(false);
    if (role == PairingService::Role::Client && !PairingService::isPaired())
      QTimer::singleShot(300, this, [this] { m_search->click(); });
  }
  refresh();
}

void EdgeHopPanel::setConnectionText(const QString &text)
{
  m_status->setText(text);
}

void EdgeHopPanel::setHint(const QString &text, bool error)
{
  m_hint->setText(text);
  m_hint->setStyleSheet(error ? QStringLiteral("color: #d9534f;") : QString());
  m_hint->setVisible(!text.isEmpty());
}

void EdgeHopPanel::refresh()
{
  const bool paired = PairingService::isPaired();
  const auto peerName = Settings::value(keys::PeerName).toString();

  switch (m_role) {
  case PairingService::Role::None:
    m_pages->setCurrentIndex(0);
    break;
  case PairingService::Role::Server:
    m_pages->setCurrentIndex(1);
    m_code->setText(PairingService::pairingCode());
    m_side->setCurrentIndex(qMax(0, m_side->findData(peerSide())));
    m_pairedServer->setText(
        paired ? tr("Paired with <b>%1</b>. Push the pointer off the %2 edge of this screen to move onto it.")
                     .arg(peerName.toHtmlEscaped(), sideLabel(peerSide()))
               : tr("On your other computer, open %1, choose “Use another computer’s mouse and keyboard”, and type "
                    "this code.")
                     .arg(QString::fromLatin1(kAppName))
    );
    break;
  case PairingService::Role::Client:
    m_pages->setCurrentIndex(2);
    m_clientUnpaired->setVisible(!paired);
    m_clientPaired->setVisible(paired);
    m_pairedClient->setText(
        tr("Paired with <b>%1</b>. Its keyboard and mouse can now reach this computer. Screen position is set on %1.")
            .arg(peerName.toHtmlEscaped())
    );
    break;
  }

  m_swap->setVisible(m_role == PairingService::Role::Server);
  {
    const QSignalBlocker b1(m_swap), b2(m_ripple), b3(m_login), b4(m_advanced);
    m_swap->setChecked(swapModifiers());
    m_ripple->setChecked(rippleEnabled());
    m_login->setChecked(loginItemEnabled());
    m_advanced->setChecked(showAdvanced());
  }
}

void EdgeHopPanel::onPeerFound(const PeerInfo &peer)
{
  const auto pairedFp = Settings::value(keys::PeerFingerprint).toString();
  if (!pairedFp.isEmpty() && QString::fromLatin1(peer.fingerprint.toHex()) == pairedFp) {
    // our paired server answered (possibly from a new IP address after a router restart)
    if (!m_pairedSeen.contains(peer.address))
      m_pairedSeen.append(peer.address);
    if (!m_decideTimer->isActive())
      m_decideTimer->start();
    return;
  }

  for (const auto &known : std::as_const(m_found)) {
    if (known.address == peer.address)
      return;
  }
  m_found.append(peer);
  const auto osLabel = peer.os == QLatin1String("mac")       ? QStringLiteral("Mac")
                       : peer.os == QLatin1String("windows") ? QStringLiteral("Windows")
                                                             : QStringLiteral("Linux");
  m_computers->addItem(QStringLiteral("%1 (%2, %3)").arg(peer.name, osLabel, peer.address.toString()));
  if (m_found.size() == 1) {
    setHint(QString());
    m_codeInput->setFocus();
  }
}

void EdgeHopPanel::startPairing()
{
  const int i = m_computers->currentIndex();
  if (i < 0 || i >= m_found.size()) {
    setHint(tr("No computer selected yet. Click “Search again”."), true);
    return;
  }
  m_pairButton->setEnabled(false);
  setHint(tr("Pairing with %1…").arg(m_found.at(i).name));
  m_pairing->pairWith(m_found.at(i), m_codeInput->text());
}

void EdgeHopPanel::onPaired(const PeerInfo &peer)
{
  m_pairButton->setEnabled(true);
  m_codeInput->clear();
  setHint(tr("Paired with %1.").arg(peer.name));
  QTimer::singleShot(6000, this, [this] { setHint(QString()); });
  // once paired, open quietly in the menu bar / system tray from now on
  Settings::setValue(Settings::Gui::Autohide, true);
  refresh();
  if (m_role == PairingService::Role::Server)
    Q_EMIT arrangeRequested();
  else
    Q_EMIT connectRequested(peer.address);
}

void EdgeHopPanel::onPairFailed(const QString &reason)
{
  m_pairButton->setEnabled(true);
  setHint(reason, true);
}

} // namespace edgehop
