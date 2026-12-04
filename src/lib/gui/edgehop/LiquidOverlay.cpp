/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "LiquidOverlay.h"

#include <QConicalGradient>
#include <QCursor>
#include <QDateTime>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <cmath>

#if defined(Q_OS_MACOS)
#include "gui/OSXHelpers.h"
#endif

namespace edgehop {

namespace {

constexpr int kAlong = 720; // window length along the edge (logical px)
constexpr int kDepth = 420; // window depth into the screen (logical px)
constexpr qreal kPopMs = 560;
constexpr qreal kCancelMs = 280;
constexpr qreal kEmergeMs = 1150;
constexpr qreal kTwoPi = 6.283185307179586;

qreal clamp01(qreal v)
{
  return v < 0 ? 0 : (v > 1 ? 1 : v);
}
qreal easeOut(qreal t)
{
  t = clamp01(t);
  return 1 - std::pow(1 - t, 3);
}
qreal easeIn(qreal t)
{
  t = clamp01(t);
  return t * t * t;
}
qreal easeInOut(qreal t)
{
  t = clamp01(t);
  return t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2;
}
qreal easeOutBack(qreal t)
{
  t = clamp01(t);
  const qreal c1 = 1.70158, c3 = c1 + 1;
  return 1 + c3 * std::pow(t - 1, 3) + c1 * std::pow(t - 1, 2);
}
qreal smoothstep(qreal a, qreal b, qreal x)
{
  const qreal t = clamp01((x - a) / (b - a));
  return t * t * (3 - 2 * t);
}

//! Saturated spectral color for a hue in turns (0..1, wraps), like thin-film interference.
void spectral(qreal h, qreal &r, qreal &g, qreal &b)
{
  h -= std::floor(h);
  r = 0.5 + 0.5 * std::cos(kTwoPi * (h + 0.00));
  g = 0.5 + 0.5 * std::cos(kTwoPi * (h - 0.33));
  b = 0.5 + 0.5 * std::cos(kTwoPi * (h - 0.67));
  // push towards vivid, keep it bright
  r = clamp01((r - 0.5) * 1.5 + 0.58);
  g = clamp01((g - 0.5) * 1.5 + 0.58);
  b = clamp01((b - 0.5) * 1.5 + 0.58);
}

QColor spectralColor(qreal h, qreal alpha)
{
  qreal r, g, b;
  spectral(h, r, g, b);
  return QColor::fromRgbF(float(r), float(g), float(b), float(clamp01(alpha)));
}

} // namespace

LiquidOverlay::LiquidOverlay() : QWidget(nullptr), m_timer{new QTimer(this)}
{
  setWindowFlags(
      Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowTransparentForInput |
      Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint
  );
  setAttribute(Qt::WA_TranslucentBackground);
  setAttribute(Qt::WA_ShowWithoutActivating);
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setAttribute(Qt::WA_NoSystemBackground);
  setFocusPolicy(Qt::NoFocus);

  m_timer->setTimerType(Qt::PreciseTimer);
  m_timer->setInterval(15);
  connect(m_timer, &QTimer::timeout, this, &LiquidOverlay::tick);
}

// ---------------------------------------------------------------- public API

void LiquidOverlay::pressStart(int durationMs)
{
  if (!anchorAtCursor())
    return;
  m_pressMs = std::clamp<qreal>(durationMs, 120, 1500);
  begin(Phase::Press);
}

void LiquidOverlay::pressCancel()
{
  if (m_phase != Phase::Press)
    return;
  m_pressLevel = easeInOut(m_elapsed / m_pressMs);
  begin(Phase::Cancel);
}

void LiquidOverlay::popOut()
{
  // The cursor has already been moved away (Deskflow parks it), so reuse where it pressed.
  const bool recent = QDateTime::currentMSecsSinceEpoch() - m_anchorTime < 3000;
  if (!recent && !anchorAtCursor())
    return;
  m_pressLevel = m_phase == Phase::Press ? easeInOut(m_elapsed / m_pressMs) : 1.0;
  begin(Phase::PopOut);
}

void LiquidOverlay::emerge()
{
  if (!anchorAtCursor())
    return;
  m_bubble = QPointF(0, -6);
  m_bubbleVel = QPointF(0, 0);
  begin(Phase::Emerge);
}

// ---------------------------------------------------------------- geometry

bool LiquidOverlay::anchorAtCursor()
{
  const QPoint p = QCursor::pos();
  QScreen *screen = QGuiApplication::screenAt(p);
  if (!screen)
    screen = QGuiApplication::primaryScreen();
  if (!screen)
    return false;
  const QRect g = screen->geometry();

  const int dl = p.x() - g.left();
  const int dr = g.right() - p.x();
  const int dt = p.y() - g.top();
  const int db = g.bottom() - p.y();
  const int best = std::min({dl, dr, dt, db});

  QRect win;
  if (best == dl || best == dr) {
    const int top = std::clamp(p.y() - kAlong / 2, g.top(), std::max(g.top(), g.bottom() + 1 - kAlong));
    const int a = p.y() - top;
    if (best == dl) {
      win = QRect(g.left(), top, kDepth, kAlong);
      m_frame = QTransform(0, 1, 1, 0, 0, a);
    } else {
      win = QRect(g.right() + 1 - kDepth, top, kDepth, kAlong);
      m_frame = QTransform(0, 1, -1, 0, kDepth, a);
    }
  } else {
    const int left = std::clamp(p.x() - kAlong / 2, g.left(), std::max(g.left(), g.right() + 1 - kAlong));
    const int a = p.x() - left;
    if (best == dt) {
      win = QRect(left, g.top(), kAlong, kDepth);
      m_frame = QTransform(1, 0, 0, 1, a, 0);
    } else {
      win = QRect(left, g.bottom() + 1 - kDepth, kAlong, kDepth);
      m_frame = QTransform(1, 0, 0, -1, a, kDepth);
    }
  }
  m_inverse = m_frame.inverted();
  setGeometry(win);
  m_anchorTime = QDateTime::currentMSecsSinceEpoch();
  return true;
}

QPointF LiquidOverlay::cursorInFrame() const
{
  return m_inverse.map(QPointF(QCursor::pos() - geometry().topLeft()));
}

void LiquidOverlay::begin(Phase phase)
{
  m_phase = phase;
  m_elapsed = 0;
  m_clock.restart();

#if defined(Q_OS_MACOS)
  if (!m_nativeConfigured) {
    makeOverlayWindow(reinterpret_cast<void *>(winId()));
    m_nativeConfigured = true;
  }
#endif

  if (!isVisible())
    show();
  raise();
  m_timer->start();
  update();
}

void LiquidOverlay::tick()
{
  m_elapsed = qreal(m_clock.elapsed());

  bool done = false;
  switch (m_phase) {
  case Phase::Press:
    done = m_elapsed > m_pressMs + 2500; // the switch never came (e.g. locked); give up quietly
    break;
  case Phase::Cancel:
    done = m_elapsed > kCancelMs;
    break;
  case Phase::PopOut:
    done = m_elapsed > kPopMs;
    break;
  case Phase::Emerge: {
    done = m_elapsed > kEmergeMs;
    // the bubble chases the cursor on a soft spring, stretching the goo behind it
    QPointF target = cursorInFrame();
    target.setX(std::clamp<qreal>(target.x(), -kAlong / 2.0 + 40, kAlong / 2.0 - 40));
    target.setY(std::clamp<qreal>(target.y(), 0, kDepth - 40));
    if (m_elapsed < 70)
      target = QPointF(0, 10);
    m_bubbleVel = (m_bubbleVel + (target - m_bubble) * 0.38) * 0.58;
    m_bubble += m_bubbleVel;
    break;
  }
  case Phase::Idle:
    done = true;
    break;
  }

  if (done) {
    m_phase = Phase::Idle;
    m_timer->stop();
    hide();
    return;
  }
  update();
}

// ---------------------------------------------------------------- painting

void LiquidOverlay::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setCompositionMode(QPainter::CompositionMode_Source);
  p.fillRect(rect(), Qt::transparent);
  p.setCompositionMode(QPainter::CompositionMode_SourceOver);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);

  const qreal shimmer = m_elapsed / 1000.0;
  QList<Ball> balls;
  qreal iridescence = 1.0, gooAlpha = 1.0;
  qreal lightLength = 0, lightAlpha = 0;
  QPointF ringCenter;
  qreal ringRadius = 0, ringWidth = 0, ringAlpha = 0;

  switch (m_phase) {
  case Phase::Press: {
    // tension builds while the edge resists; at full tension the glass strains and shivers
    const qreal t = easeInOut(m_elapsed / m_pressMs);
    const qreal strain = m_elapsed > m_pressMs ? 0.8 * std::sin(m_elapsed * 0.09) : 0.0;
    gooAlpha = smoothstep(0, 70, m_elapsed);
    iridescence = 0.35 + 0.65 * t;
    balls << Ball{0, -10, 40 + 50 * t, 24 + 8 * t};                        // meniscus on the edge
    balls << Ball{strain, 26 - 16 * t, 17 + 7 * t + strain, 17 - 6 * t};   // cursor sinking into it
    lightLength = 50 + 140 * t;
    lightAlpha = 0.22 + 0.45 * t;
    break;
  }
  case Phase::Cancel: {
    // the membrane relaxes and lets go
    const qreal k = 1 - easeOut(m_elapsed / kCancelMs);
    const qreal t = m_pressLevel * k;
    gooAlpha = k;
    iridescence = 0.35 + 0.65 * t;
    balls << Ball{0, -10, 40 + 50 * t, 24 + 8 * t};
    balls << Ball{0, 26 - 16 * t + 8 * (1 - k), 17 + 7 * t, 17 - 6 * t};
    lightLength = 50 + 140 * t;
    lightAlpha = (0.22 + 0.45 * t) * k;
    break;
  }
  case Phase::PopOut: {
    // snap: the cursor is through, the goo recoils and flings droplets back into the screen
    const qreal tau = m_elapsed / kPopMs;
    const qreal snap = easeIn(tau / 0.22);
    gooAlpha = 1 - smoothstep(0.55, 1.0, tau);
    balls << Ball{0, -10, 70 * (1 - 0.35 * easeOut(tau)), 26 * (1 - easeOut(tau / 0.6)) + 4 * std::sin(tau * 18) * (1 - tau)};
    if (tau < 0.3)
      balls << Ball{0, 7 - 40 * snap, 21 * (1 - snap * 0.6), 10 * (1 - snap)};
    const qreal fling = easeOut(tau / 0.8);
    const qreal dr = 7.5 * std::pow(clamp01(1 - tau * 1.15), 0.8);
    balls << Ball{-20 - 26 * fling, 6 + 40 * fling, dr, dr};
    balls << Ball{3 + 6 * fling, 8 + 64 * fling, dr * 1.15, dr * 1.15};
    balls << Ball{24 + 30 * fling, 6 + 36 * fling, dr * 0.85, dr * 0.85};
    ringCenter = QPointF(0, 0);
    ringRadius = 14 + 190 * easeOut(tau);
    ringWidth = 5 * (1 - tau) + 1.4;
    ringAlpha = std::pow(1 - tau, 1.5);
    lightLength = 90 + 330 * easeOut(tau);
    lightAlpha = 0.95 * std::pow(1 - tau, 1.2);
    break;
  }
  case Phase::Emerge: {
    // pop out of the edge inside a bubble, stretch a neck of goo, pinch off, wobble, burst
    const qreal tau = m_elapsed / kEmergeMs;
    const qreal grow = easeOutBack(tau / 0.2);
    const qreal popAt = 0.56;
    const qreal wob = 0.16 * std::sin(tau * kTwoPi * 5.2) * std::exp(-4.5 * tau);
    const qreal r = (6 + 22 * grow) * (tau > popAt ? 1 + 0.35 * easeOut((tau - popAt) / 0.12) : 1.0);
    const qreal pool = 1 - easeIn((tau - 0.12) / 0.38);
    const qreal neck = 1 - smoothstep(0.16, 0.40, tau);
    gooAlpha = 1 - smoothstep(popAt, popAt + 0.12, tau);
    if (pool > 0)
      balls << Ball{m_bubble.x() * 0.15, -8, 58 * pool + 6, 26 * pool + 2};
    for (int i = 1; i <= 3 && neck > 0.02; ++i) {
      const qreal s = i / 4.0;
      const qreal rr = (10.5 - 2.0 * i) * neck + 0.5;
      balls << Ball{m_bubble.x() * (0.15 + 0.85 * s), m_bubble.y() * s, rr, rr};
    }
    balls << Ball{m_bubble.x(), m_bubble.y(), r * (1 + wob), r * (1 - wob)};
    if (tau > popAt) {
      const qreal k = (tau - popAt) / (1 - popAt);
      ringCenter = m_bubble;
      ringRadius = r + 175 * easeOut(k);
      ringWidth = 5 * (1 - k) + 1.2;
      ringAlpha = std::pow(1 - k, 1.4);
    }
    lightLength = 40 + 380 * easeOut(tau / 0.8);
    lightAlpha = 0.9 * std::pow(clamp01(1 - tau * 1.1), 1.3);
    break;
  }
  case Phase::Idle:
    return;
  }

  // light racing along the screen edge
  if (lightAlpha > 0.01) {
    p.setTransform(m_frame);
    paintEdgeLight(p, lightLength, lightAlpha);
    p.resetTransform();
  }

  if (gooAlpha > 0.01 && !balls.isEmpty())
    renderGoo(p, balls, iridescence, gooAlpha);

  if (ringAlpha > 0.01) {
    p.setTransform(m_frame);
    paintRing(p, ringCenter, ringRadius, ringWidth, ringAlpha);
    p.resetTransform();
  }
  Q_UNUSED(shimmer)
}

void LiquidOverlay::paintEdgeLight(QPainter &p, qreal halfLength, qreal alpha) const
{
  // a spectral gradient that slides along the edge, brightest where the cursor crossed
  const qreal phase = m_elapsed / 1400.0;
  QLinearGradient g(QPointF(-halfLength, 0), QPointF(halfLength, 0));
  constexpr int kStops = 24;
  for (int i = 0; i <= kStops; ++i) {
    const qreal s = qreal(i) / kStops;
    const qreal u = (s - 0.5) * 2; // -1..1
    const qreal envelope = std::exp(-u * u * 2.6);
    g.setColorAt(s, spectralColor(0.55 + u * 0.45 + phase, alpha * envelope));
  }
  const qreal widths[] = {16, 7, 2.2};
  const qreal alphas[] = {0.18, 0.38, 1.0};
  for (int i = 0; i < 3; ++i) {
    QPen pen(QBrush(g), widths[i], Qt::SolidLine, Qt::RoundCap);
    p.setPen(pen);
    p.setOpacity(alphas[i]);
    p.drawLine(QPointF(-halfLength, 1.2), QPointF(halfLength, 1.2));
  }
  // white-hot core right at the crossing point
  QLinearGradient core(QPointF(-halfLength * 0.35, 0), QPointF(halfLength * 0.35, 0));
  core.setColorAt(0.0, QColor(255, 255, 255, 0));
  core.setColorAt(0.5, QColor(255, 250, 240, int(230 * alpha)));
  core.setColorAt(1.0, QColor(255, 255, 255, 0));
  p.setOpacity(1.0);
  p.setPen(QPen(QBrush(core), 1.6, Qt::SolidLine, Qt::RoundCap));
  p.drawLine(QPointF(-halfLength * 0.35, 0.8), QPointF(halfLength * 0.35, 0.8));
}

void LiquidOverlay::paintRing(QPainter &p, const QPointF &c, qreal radius, qreal width, qreal alpha) const
{
  if (radius <= 1)
    return;
  const qreal phase = m_elapsed / 1100.0;
  QConicalGradient g(c, 90 + phase * 160);
  constexpr int kStops = 12;
  for (int i = 0; i <= kStops; ++i) {
    const qreal s = qreal(i) / kStops;
    g.setColorAt(s, spectralColor(s * 2 + 0.08, 1.0));
  }
  // bloom, then the crisp iridescent band
  const qreal widths[] = {width * 4.0, width * 2.0, width};
  const qreal alphas[] = {0.08, 0.22, 0.92};
  p.setBrush(Qt::NoBrush);
  for (int i = 0; i < 3; ++i) {
    p.setOpacity(alpha * alphas[i]);
    p.setPen(QPen(QBrush(g), widths[i]));
    p.drawEllipse(c, radius, radius);
  }
  // inner glass edge and a white-hot highlight like light catching the rim
  p.setOpacity(alpha * 0.55);
  p.setPen(QPen(QColor(255, 255, 255, 200), std::max<qreal>(0.8, width * 0.25)));
  p.drawEllipse(c, radius - width * 0.75, radius - width * 0.75);
  const QRectF box(c.x() - radius, c.y() - radius, radius * 2, radius * 2);
  p.setOpacity(alpha);
  p.setPen(QPen(QColor(255, 252, 245, 245), std::max<qreal>(1.2, width * 0.55), Qt::SolidLine, Qt::RoundCap));
  p.drawArc(box, 70 * 16, 40 * 16);
  p.setPen(QPen(QColor(255, 255, 255, 120), std::max<qreal>(1.0, width * 0.35), Qt::SolidLine, Qt::RoundCap));
  p.drawArc(box, 250 * 16, 25 * 16);
  p.setOpacity(1.0);
}

void LiquidOverlay::renderGoo(QPainter &p, const QList<Ball> &balls, qreal iridescence, qreal alpha)
{
  // bounding box of the goo (edge frame), with room for the glow
  qreal u0 = 1e9, u1 = -1e9, v0 = 1e9, v1 = -1e9;
  for (const auto &b : balls) {
    u0 = std::min(u0, b.u - b.ru * 1.9 - 14);
    u1 = std::max(u1, b.u + b.ru * 1.9 + 14);
    v0 = std::min(v0, b.v - b.rv * 1.9 - 14);
    v1 = std::max(v1, b.v + b.rv * 1.9 + 14);
  }
  v0 = std::max<qreal>(v0, 0);
  if (u1 <= u0 || v1 <= v0)
    return;
  const QRectF frameBox(QPointF(u0, v0), QPointF(u1, v1));
  const QRect winBox = m_frame.mapRect(frameBox).toAlignedRect().intersected(rect());
  if (winBox.isEmpty())
    return;

  const qreal dpr = std::min<qreal>(2.0, devicePixelRatioF());
  const int w = int(std::ceil(winBox.width() * dpr));
  const int h = int(std::ceil(winBox.height() * dpr));
  QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
  img.setDevicePixelRatio(dpr);

  // window-space light direction (from the top left), and the edge-frame -> window rotation
  const qreal lx = -0.55, ly = -0.83;
  const qreal m11 = m_frame.m11(), m12 = m_frame.m12(), m21 = m_frame.m21(), m22 = m_frame.m22();
  const qreal phase = m_elapsed / 900.0;

  for (int y = 0; y < h; ++y) {
    auto *line = reinterpret_cast<QRgb *>(img.scanLine(y));
    for (int x = 0; x < w; ++x) {
      const QPointF wp(winBox.left() + (x + 0.5) / dpr, winBox.top() + (y + 0.5) / dpr);
      const QPointF fp = m_inverse.map(wp);
      const qreal u = fp.x(), v = fp.y();

      // metaball field and its gradient
      qreal F = 0, gu = 0, gv = 0, strongest = 0, domRadius = 1;
      for (const auto &b : balls) {
        const qreal du = u - b.u, dv = v - b.v;
        const qreal iu = 1 / (b.ru * b.ru), iv = 1 / (b.rv * b.rv);
        const qreal q = du * du * iu + dv * dv * iv + 1e-6;
        const qreal f = 1 / q;
        F += f;
        if (f > strongest) {
          strongest = f;
          domRadius = std::min(b.ru, b.rv);
        }
        const qreal k = -f * f; // d(1/q) = -dq / q^2
        gu += k * 2 * du * iu;
        gv += k * 2 * dv * iv;
      }
      const qreal glen = std::sqrt(gu * gu + gv * gv) + 1e-6;
      // ~signed distance in px (positive inside). The gradient estimate is good near the surface
      // but collapses at blob centers, so inside we also use the per-blob radial estimate.
      qreal d = (F - 1) / glen;
      if (F > 1)
        d = std::max(d, domRadius * (1 - 1 / std::sqrt(F)));

      if (d < -16) {
        line[x] = 0;
        continue;
      }

      // outward normal, in window space for consistent lighting on every edge
      const qreal nu = -gu / glen, nv = -gv / glen;
      const qreal nx = m11 * nu + m21 * nv, ny = m12 * nu + m22 * nv;
      const qreal angle = std::atan2(ny, nx) / kTwoPi;

      qreal R = 0, G = 0, B = 0, A = 0; // premultiplied accumulation
      auto over = [&](qreal r, qreal g, qreal b, qreal a) {
        a = clamp01(a);
        R = r * a + R * (1 - a);
        G = g * a + G * (1 - a);
        B = b * a + B * (1 - a);
        A = a + A * (1 - a);
      };

      // tiny droplets read as clear beads: less film, and no hue sweep around them
      const qreal size = smoothstep(3.5, 10.0, domRadius);
      qreal hr, hg, hb;
      spectral(angle * 2 * size + phase + d * 0.055, hr, hg, hb);

      if (d < 0) {
        // colored bloom just outside the glass
        over(hr, hg, hb, (0.3 + 0.7 * smoothstep(3.5, 10.0, domRadius)) * iridescence * 0.42 * std::exp(d / 5.5));
      } else {
        const qreal coverage = clamp01(d + 0.5);
        const qreal rim = clamp01(1 - d / 13);
        // body: barely-there glass with a fresnel brightening towards the rim
        over(0.92, 0.96, 1.0, (0.05 + 0.16 * rim * rim) * coverage);
        // depth: a soft inner shadow band, like light bending inside a drop
        over(0.02, 0.03, 0.08, 0.16 * std::exp(-std::pow((d - 7) / 3.5, 2)) * coverage);
        // thin-film rainbow along the rim
        over(hr, hg, hb, (0.25 + 0.75 * size) * iridescence * 0.92 * std::exp(-std::pow((d - 2.2) / 2.7, 2)) * coverage);
        // white-hot specular where the rim faces the light, plus a faint counter-light
        const qreal facing = std::max<qreal>(0, nx * lx + ny * ly);
        const qreal spec = std::pow(facing, 14) * std::exp(-std::pow((d - 2.6) / 2.8, 2));
        over(1.0, 0.99, 0.96, 0.95 * spec * coverage);
        const qreal back = std::pow(std::max<qreal>(0, -(nx * lx + ny * ly)), 8);
        over(1.0, 1.0, 1.0, 0.28 * back * rim * coverage);
        // a small glint on the inside of the dome
        const qreal glint = std::pow(facing, 3) * std::exp(-std::pow((d - 10) / 2.5, 2));
        over(1.0, 1.0, 1.0, 0.18 * glint * coverage);
      }

      A *= alpha;
      R *= alpha;
      G *= alpha;
      B *= alpha;
      line[x] = qRgba(int(R * 255 + 0.5), int(G * 255 + 0.5), int(B * 255 + 0.5), int(A * 255 + 0.5));
    }
  }

  p.drawImage(QRectF(winBox), img);
}

} // namespace edgehop
