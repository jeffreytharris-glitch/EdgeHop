/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "LiquidOverlay.h"

#include "common/Settings.h"

#include <QCursor>
#include <QDateTime>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

#if defined(Q_OS_MACOS)
#include "gui/OSXHelpers.h"
#endif

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace edgehop {

namespace {

constexpr int kAlong = 720; // window length along the edge (logical px)
constexpr int kDepth = 420; // window depth into the screen (logical px)
constexpr qreal kPopMs = 600;
constexpr qreal kCancelMs = 300;
constexpr qreal kEmergePopMs = 640; // the bubble bursts here unless it is torn free sooner
constexpr qreal kBurstMs = 520;     // ripple after the burst
constexpr qreal kLeash = 78;        // how far the bubble follows the cursor into the screen
constexpr qreal kTearAt = 150;      // pull the cursor this far and the bubble lets go at once
constexpr qreal kFadeInMs = 110;    // refraction fades in once the snapshot is there
constexpr qreal kTwoPi = 6.283185307179586;

#if defined(Q_OS_MACOS)
const QString kAskedCaptureKey = QStringLiteral("edgehop/askedScreenCapture");
#endif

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
inline float gauss(float x, float mu, float sigma)
{
  const float z = (x - mu) / sigma;
  return std::exp(-z * z);
}

// The iPad-style palette: a white-hot core with warm (amber -> coral) fringes on one side and
// cool (blue -> violet) fringes on the other, drifting along the curve.
struct Rgb
{
  float r, g, b;
};
inline Rgb mix(const Rgb &a, const Rgb &b, float t)
{
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}
inline Rgb warmAt(float var)
{
  return mix({1.00f, 0.76f, 0.26f}, {1.00f, 0.46f, 0.20f}, var);
}
inline Rgb coolAt(float var)
{
  return mix({0.22f, 0.58f, 1.00f}, {0.47f, 0.38f, 1.00f}, var);
}
constexpr Rgb kWhiteHot{1.0f, 0.985f, 0.95f};

//! Premultiplied "over" accumulation.
struct Acc
{
  float r = 0, g = 0, b = 0, a = 0;
  inline void over(const Rgb &c, float alpha)
  {
    if (alpha <= 0.001f)
      return;
    alpha = alpha > 1 ? 1 : alpha;
    r = c.r * alpha + r * (1 - alpha);
    g = c.g * alpha + g * (1 - alpha);
    b = c.b * alpha + b * (1 - alpha);
    a = alpha + a * (1 - alpha);
  }
};

//! The glossy, dispersed rim: t is the distance inside the surface (px), s scales the profile.
inline void rimLight(Acc &acc, float t, float s, float intensity, float var)
{
  if (t < -3 * s || t > 8 * s || intensity <= 0.001f)
    return;
  // warm fringe on the outside, a thick glossy white core, cool fringe on the inside
  acc.over(warmAt(var), 0.85f * intensity * gauss(t, 0.35f * s, 0.55f * s));
  acc.over(coolAt(var), 0.80f * intensity * gauss(t, 3.2f * s, 0.9f * s));
  acc.over(kWhiteHot, 0.28f * intensity * gauss(t, 1.9f * s, 2.0f * s));
  acc.over(kWhiteHot, 1.00f * intensity * gauss(t, 1.65f * s, 0.7f * s));
}

//! Bilinear fetch from the (premultiplied, opaque) screen snapshot.
struct Backdrop
{
  const uchar *bits = nullptr;
  qsizetype bpl = 0;
  int w = 0, h = 0;
  float scale = 1;      // snapshot px per logical px
  float offX = 0, offY = 0; // window origin inside the snapshot (logical)

  inline void sample(float lx, float ly, float out[3]) const
  {
    float x = (lx + offX) * scale - 0.5f, y = (ly + offY) * scale - 0.5f;
    x = std::clamp(x, 0.0f, float(w) - 1.001f);
    y = std::clamp(y, 0.0f, float(h) - 1.001f);
    const int x0 = int(x), y0 = int(y);
    const float fx = x - x0, fy = y - y0;
    const auto *row0 = reinterpret_cast<const QRgb *>(bits + y0 * bpl);
    const auto *row1 = reinterpret_cast<const QRgb *>(bits + (y0 + 1) * bpl);
    const QRgb p00 = row0[x0], p10 = row0[x0 + 1], p01 = row1[x0], p11 = row1[x0 + 1];
    const float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
    out[0] = (qRed(p00) * w00 + qRed(p10) * w10 + qRed(p01) * w01 + qRed(p11) * w11) / 255.0f;
    out[1] = (qGreen(p00) * w00 + qGreen(p10) * w10 + qGreen(p01) * w01 + qGreen(p11) * w11) / 255.0f;
    out[2] = (qBlue(p00) * w00 + qBlue(p10) * w10 + qBlue(p01) * w01 + qBlue(p11) * w11) / 255.0f;
  }
};

template <typename Fn> void parallelRows(int rows, Fn &&fn)
{
  const int hw = int(std::thread::hardware_concurrency());
  const int workers = std::clamp(std::min(hw, rows / 24), 1, 8);
  if (workers <= 1) {
    fn(0, rows);
    return;
  }
  std::vector<std::thread> pool;
  pool.reserve(workers - 1);
  const int chunk = (rows + workers - 1) / workers;
  for (int i = 1; i < workers; ++i) {
    const int y0 = i * chunk, y1 = std::min(rows, y0 + chunk);
    if (y0 < y1)
      pool.emplace_back([&fn, y0, y1] { fn(y0, y1); });
  }
  fn(0, std::min(rows, chunk));
  for (auto &t : pool)
    t.join();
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
  m_timer->setInterval(8);
  connect(m_timer, &QTimer::timeout, this, &LiquidOverlay::tick);
}

void LiquidOverlay::requestCapturePermissionOnce()
{
#if defined(Q_OS_MACOS)
  if (macScreenCaptureAllowed() || Settings::value(kAskedCaptureKey).toBool())
    return;
  Settings::setValue(kAskedCaptureKey, true);
  macRequestScreenCapture();
#endif
}

// ---------------------------------------------------------------- public API

void LiquidOverlay::pressStart(int durationMs)
{
  if (!anchorAtCursor())
    return;
  m_pressMs = std::clamp<qreal>(durationMs, 120, 1500);
  ensureNative();
  captureBackdrop();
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
  // The cursor has already been moved away (Deskflow parks it), so reuse where it pressed,
  // and the snapshot taken then.
  const bool recent = QDateTime::currentMSecsSinceEpoch() - m_anchorTime < 3000;
  if (!recent) {
    if (!anchorAtCursor())
      return;
    ensureNative();
    captureBackdrop();
  }
  m_pressLevel = m_phase == Phase::Press ? easeInOut(m_elapsed / m_pressMs) : 1.0;
  begin(Phase::PopOut);
}

void LiquidOverlay::emerge()
{
  if (!anchorAtCursor())
    return;
  m_bubble = QPointF(0, -6);
  m_bubbleVel = QPointF(0, 0);
  m_popMs = kEmergePopMs;
  ensureNative();
  captureBackdrop();
  begin(Phase::Emerge);
}

// ---------------------------------------------------------------- geometry & snapshot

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

void LiquidOverlay::ensureNative()
{
  if (m_nativeConfigured)
    return;
  m_nativeConfigured = true;
#if defined(Q_OS_MACOS)
  makeOverlayWindow(reinterpret_cast<void *>(winId()));
#elif defined(Q_OS_WIN)
  // keep the glass out of our own snapshots (Windows 10 2004+; older versions just ignore it)
  constexpr DWORD kExcludeFromCapture = 0x00000011;
  SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()), kExcludeFromCapture);
#else
  winId();
#endif
}

void LiquidOverlay::captureBackdrop()
{
  const QRect rect = geometry();
  const quint64 id = ++m_captureId;
  m_backdrop = QImage();
  m_backdropRect = rect;

#if defined(Q_OS_MACOS)
  QPointer<LiquidOverlay> self(this);
  macCaptureScreenRect(rect, reinterpret_cast<void *>(winId()), [self, id](const QImage &image) {
    if (!self || self->m_captureId != id || image.isNull())
      return;
    self->m_backdrop = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    self->m_backdropAge.restart();
  });
#else
  QScreen *screen = QGuiApplication::screenAt(rect.center());
  if (!screen)
    return;
  const QRect sg = screen->geometry();
  const QPixmap shot = screen->grabWindow(0, rect.x() - sg.x(), rect.y() - sg.y(), rect.width(), rect.height());
  if (shot.isNull())
    return;
  m_backdrop = shot.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
  m_backdropAge.restart();
#endif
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
  ensureNative();
  if (!isVisible())
    show();
  raise();
  m_timer->start();
  update();
}

void LiquidOverlay::tick()
{
  const qreal previous = m_elapsed;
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
    if (m_elapsed < m_popMs) {
      // the bubble follows the cursor on a short, syrupy leash; pull too far and it tears free
      QPointF target = cursorInFrame();
      const qreal dist = std::hypot(target.x(), target.y());
      if (m_elapsed > 80 && dist > kTearAt)
        m_popMs = m_elapsed;
      if (m_elapsed < 70)
        target = QPointF(0, 10);
      else if (dist > kLeash)
        target *= kLeash / dist;
      target.setY(std::max<qreal>(target.y(), 0));
      // fixed 8 ms steps so the spring feels the same at any frame rate
      int steps = std::clamp(int(std::lround((m_elapsed - previous) / 8.0)), 1, 6);
      while (steps-- > 0) {
        m_bubbleVel = (m_bubbleVel + (target - m_bubble) * 0.13) * 0.80;
        m_bubble += m_bubbleVel;
      }
    }
    done = m_elapsed > m_popMs + kBurstMs;
    break;
  }
  case Phase::Idle:
    done = true;
    break;
  }

  if (done) {
    m_phase = Phase::Idle;
    m_timer->stop();
    m_backdrop = QImage();
    hide();
    return;
  }
  update();
}

// ---------------------------------------------------------------- choreography

LiquidOverlay::Scene LiquidOverlay::buildScene() const
{
  Scene s;
  const qreal e = m_elapsed;

  switch (m_phase) {
  case Phase::Press: {
    // thick goo: the edge bulges into a wide lip, the cursor bead sinks slowly into it,
    // and at full tension the whole membrane shivers
    const qreal t = easeInOut(e / m_pressMs);
    const qreal strain = e > m_pressMs ? 0.9 * std::sin(e * 0.075) : 0.0;
    s.gooAlpha = smoothstep(0, 80, e);
    s.iridescence = 0.45 + 0.55 * t;
    s.balls << Ball{0, -12, 46 + 58 * t, 26 + 12 * t};
    s.balls << Ball{-(34 + 34 * t), -6, 6 + 16 * t, 6 + 10 * t};
    s.balls << Ball{34 + 34 * t, -6, 6 + 16 * t, 6 + 10 * t};
    s.balls << Ball{strain, 30 - 20 * t, 16 + 9 * t + strain, 17 - 6 * t};
    s.lightLength = 50 + 150 * t;
    s.lightAlpha = 0.25 + 0.45 * t;
    break;
  }
  case Phase::Cancel: {
    const qreal k = 1 - easeOut(e / kCancelMs);
    const qreal t = m_pressLevel * k;
    s.gooAlpha = k;
    s.iridescence = 0.45 + 0.55 * t;
    s.balls << Ball{0, -12, 46 + 58 * t, 26 + 12 * t};
    s.balls << Ball{-(34 + 34 * t), -6, 6 + 16 * t, 6 + 10 * t};
    s.balls << Ball{34 + 34 * t, -6, 6 + 16 * t, 6 + 10 * t};
    s.balls << Ball{0, 30 - 20 * t + 8 * (1 - k), 16 + 9 * t, 17 - 6 * t};
    s.lightLength = 50 + 150 * t;
    s.lightAlpha = (0.25 + 0.45 * t) * k;
    break;
  }
  case Phase::PopOut: {
    // snap: the cursor is through, the goo recoils and flings droplets back into the screen
    const qreal tau = e / kPopMs;
    const qreal snap = easeIn(tau / 0.22);
    s.gooAlpha = 1 - smoothstep(0.55, 1.0, tau);
    s.balls << Ball{
        0, -12, 80 * (1 - 0.35 * easeOut(tau)), 30 * (1 - easeOut(tau / 0.6)) + 4 * std::sin(tau * 18) * (1 - tau)
    };
    if (tau < 0.3)
      s.balls << Ball{0, 7 - 40 * snap, 22 * (1 - snap * 0.6), 11 * (1 - snap)};
    const qreal fling = easeOut(tau / 0.8);
    const qreal dr = 8.0 * std::pow(clamp01(1 - tau * 1.15), 0.8);
    s.balls << Ball{-20 - 26 * fling, 6 + 40 * fling, dr, dr};
    s.balls << Ball{3 + 6 * fling, 8 + 64 * fling, dr * 1.15, dr * 1.15};
    s.balls << Ball{24 + 30 * fling, 6 + 36 * fling, dr * 0.85, dr * 0.85};
    s.ring.center = QPointF(0, 0);
    s.ring.radius = 16 + 200 * easeOut(tau);
    s.ring.halfWidth = 9 * (1 - tau) + 2.5;
    s.ring.alpha = std::pow(1 - tau, 1.5);
    s.lightLength = 90 + 330 * easeOut(tau);
    s.lightAlpha = 0.95 * std::pow(1 - tau, 1.2);
    break;
  }
  case Phase::Emerge: {
    // pop out of the edge inside a bubble, stretch a neck of goo, pinch off, wobble, burst
    const qreal P = m_popMs;
    const qreal grow = easeOutBack(e / 240);
    const qreal wob = 0.16 * std::sin(e * 0.0284) * std::exp(-e / 255);
    const qreal r = (6 + 22 * grow) * (e > P ? 1 + 0.35 * easeOut((e - P) / 140) : 1.0);
    const qreal pool = 1 - easeIn((e - 0.2 * P) / (0.68 * P));
    const qreal neck = 1 - smoothstep(0.28 * P, 0.72 * P, e);
    s.gooAlpha = 1 - smoothstep(P, P + 140, e);
    if (pool > 0)
      s.balls << Ball{m_bubble.x() * 0.15, -8, 58 * pool + 6, 26 * pool + 2};
    for (int i = 1; i <= 3 && neck > 0.02; ++i) {
      const qreal f = i / 4.0;
      const qreal rr = (10.5 - 2.0 * i) * neck + 0.5;
      s.balls << Ball{m_bubble.x() * (0.15 + 0.85 * f), m_bubble.y() * f, rr, rr};
    }
    s.balls << Ball{m_bubble.x(), m_bubble.y(), r * (1 + wob), r * (1 - wob)};
    if (e > P) {
      const qreal k = (e - P) / kBurstMs;
      s.ring.center = m_bubble;
      s.ring.radius = r + 180 * easeOut(k);
      s.ring.halfWidth = 9 * (1 - k) + 2.5;
      s.ring.alpha = std::pow(clamp01(1 - k), 1.3);
    }
    const qreal tau = e / (P + kBurstMs);
    s.lightLength = 40 + 380 * easeOut(tau / 0.8);
    s.lightAlpha = 0.9 * std::pow(clamp01(1 - tau * 1.1), 1.3);
    break;
  }
  case Phase::Idle:
    break;
  }
  return s;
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

  if (m_phase == Phase::Idle)
    return;
  const Scene scene = buildScene();

  // light racing along the screen edge, under the glass
  if (scene.lightAlpha > 0.01) {
    p.setTransform(m_frame);
    paintEdgeLight(p, scene.lightLength, scene.lightAlpha);
    p.resetTransform();
  }
  renderGlass(p, scene);
}

void LiquidOverlay::paintEdgeLight(QPainter &p, qreal halfLength, qreal alpha) const
{
  // a glossy line along the edge: white-hot at the crossing, warm and cool fringes either side
  const qreal drift = 0.5 + 0.5 * std::sin(m_elapsed / 380.0);
  auto line = [&](qreal v, qreal width, qreal reach, qreal opacity, bool warm) {
    QLinearGradient g(QPointF(-halfLength * reach, 0), QPointF(halfLength * reach, 0));
    constexpr int kStops = 16;
    for (int i = 0; i <= kStops; ++i) {
      const qreal s = qreal(i) / kStops;
      const qreal u = (s - 0.5) * 2; // -1..1
      const qreal envelope = std::exp(-u * u * 2.4);
      const Rgb c = warm ? warmAt(float(clamp01(drift + u * 0.5))) : coolAt(float(clamp01(drift - u * 0.5)));
      g.setColorAt(s, QColor::fromRgbF(c.r, c.g, c.b, float(clamp01(alpha * opacity * envelope))));
    }
    p.setPen(QPen(QBrush(g), width, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(-halfLength * reach, v), QPointF(halfLength * reach, v));
  };
  line(4.5, 9, 1.0, 0.22, false); // cool bloom deeper in
  line(2.6, 3.2, 0.95, 0.75, false);
  line(1.0, 2.4, 0.9, 0.9, true);

  QLinearGradient core(QPointF(-halfLength * 0.45, 0), QPointF(halfLength * 0.45, 0));
  core.setColorAt(0.0, QColor(255, 255, 255, 0));
  core.setColorAt(0.5, QColor(255, 251, 242, int(240 * clamp01(alpha))));
  core.setColorAt(1.0, QColor(255, 255, 255, 0));
  p.setPen(QPen(QBrush(core), 1.5, Qt::SolidLine, Qt::RoundCap));
  p.drawLine(QPointF(-halfLength * 0.45, 1.6), QPointF(halfLength * 0.45, 1.6));
}

void LiquidOverlay::renderGlass(QPainter &p, const Scene &scene)
{
  const bool goo = scene.gooAlpha > 0.01 && !scene.balls.isEmpty();
  const bool ring = scene.ring.alpha > 0.01 && scene.ring.radius > 1;
  if (!goo && !ring)
    return;

  // bounding box (edge frame) of everything that can draw, with room for glow and shadow
  qreal u0 = 1e9, u1 = -1e9, v0 = 1e9, v1 = -1e9;
  if (goo) {
    for (const auto &b : scene.balls) {
      u0 = std::min(u0, b.u - b.ru * 1.9 - 18);
      u1 = std::max(u1, b.u + b.ru * 1.9 + 18);
      v0 = std::min(v0, b.v - b.rv * 1.9 - 18);
      v1 = std::max(v1, b.v + b.rv * 1.9 + 18);
    }
  }
  if (ring) {
    const qreal R = scene.ring.radius + scene.ring.halfWidth + 16;
    u0 = std::min(u0, scene.ring.center.x() - R);
    u1 = std::max(u1, scene.ring.center.x() + R);
    v0 = std::min(v0, scene.ring.center.y() - R);
    v1 = std::max(v1, scene.ring.center.y() + R);
  }
  v0 = std::max<qreal>(v0, 0);
  if (u1 <= u0 || v1 <= v0)
    return;
  const QRect box = m_frame.mapRect(QRectF(QPointF(u0, v0), QPointF(u1, v1))).toAlignedRect().intersected(rect());
  if (box.isEmpty())
    return;

  const qreal dpr = std::min<qreal>(2.0, devicePixelRatioF());
  const int w = int(std::ceil(box.width() * dpr));
  const int h = int(std::ceil(box.height() * dpr));
  QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
  img.setDevicePixelRatio(dpr);

  // snapshot of the screen under the glass, if we have one yet
  Backdrop bd;
  float refract = 0;
  if (!m_backdrop.isNull()) {
    bd.bits = m_backdrop.constBits();
    bd.bpl = m_backdrop.bytesPerLine();
    bd.w = m_backdrop.width();
    bd.h = m_backdrop.height();
    bd.scale = float(m_backdrop.width()) / float(std::max(1, m_backdropRect.width()));
    bd.offX = float(geometry().x() - m_backdropRect.x());
    bd.offY = float(geometry().y() - m_backdropRect.y());
    refract = float(clamp01(qreal(m_backdropAge.elapsed()) / kFadeInMs));
  }
  const bool haveBackdrop = refract > 0 && bd.w > 1 && bd.h > 1;

  // frame <-> window maps, and a light from the top left (window space)
  const float i11 = float(m_inverse.m11()), i12 = float(m_inverse.m12()), i21 = float(m_inverse.m21()),
              i22 = float(m_inverse.m22()), idx = float(m_inverse.dx()), idy = float(m_inverse.dy());
  const float m11 = float(m_frame.m11()), m12 = float(m_frame.m12()), m21 = float(m_frame.m21()),
              m22 = float(m_frame.m22());
  const float lx = -0.55f, ly = -0.83f;
  const float shimmer = float(m_elapsed / 2600.0);
  const float gooAlpha = float(scene.gooAlpha), irid = float(scene.iridescence);

  struct B
  {
    float u, v, iu, iv, rmin;
  };
  std::vector<B> balls;
  balls.reserve(scene.balls.size());
  for (const auto &b : scene.balls)
    balls.push_back(
        {float(b.u), float(b.v), float(1 / (b.ru * b.ru)), float(1 / (b.rv * b.rv)), float(std::min(b.ru, b.rv))}
    );
  const float rcU = float(scene.ring.center.x()), rcV = float(scene.ring.center.y());
  const float rR = float(scene.ring.radius), rHW = float(scene.ring.halfWidth), rA = float(scene.ring.alpha);

  uchar *pixels = img.bits(); // detach once here, not from the worker threads
  const qsizetype stride = img.bytesPerLine();
  auto shadeRows = [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      auto *line = reinterpret_cast<QRgb *>(pixels + y * stride);
      const float wy = float(box.top() + (y + 0.5) / dpr);
      for (int x = 0; x < w; ++x) {
        const float wx = float(box.left() + (x + 0.5) / dpr);
        const float u = i11 * wx + i21 * wy + idx;
        const float v = i12 * wx + i22 * wy + idy;

        Acc light;       // highlights, glow, shadow (premultiplied)
        float cov = 0;   // how much of this pixel is glass
        float ox = 0, oy = 0, disp = 0, wsum = 0;

        // ------------------------------------------------ goo (metaballs)
        if (goo) {
          float F = 0, gu = 0, gv = 0, strongest = 0, domRadius = 1, cu = 0, cv = 0;
          for (const auto &b : balls) {
            const float du = u - b.u, dv = v - b.v;
            const float q = du * du * b.iu + dv * dv * b.iv + 1e-6f;
            const float f = 1 / q;
            F += f;
            if (f > strongest) {
              strongest = f;
              domRadius = b.rmin;
              cu = b.u;
              cv = b.v;
            }
            const float k = -f * f;
            gu += k * 2 * du * b.iu;
            gv += k * 2 * dv * b.iv;
          }
          const float glen = std::sqrt(gu * gu + gv * gv) + 1e-6f;
          float d = (F - 1) / glen;
          if (F > 1)
            d = std::max(d, domRadius * (1 - 1 / std::sqrt(F)));

          if (d > -22) {
            const float nu = -gu / glen, nv = -gv / glen;
            const float nx = m11 * nu + m21 * nv, ny = m12 * nu + m22 * nv;
            const float facing = std::max(0.0f, nx * lx + ny * ly);
            const float back = std::max(0.0f, -(nx * lx + ny * ly));
            const float var = 0.5f + 0.5f * std::sin(float(kTwoPi) * (std::atan2(ny, nx) / float(kTwoPi) + shimmer));
            const float size = float(smoothstep(3.0, 12.0, domRadius));
            const float intensity = (0.42f + 0.58f * std::pow(facing, 1.6f) + 0.38f * std::pow(back, 3.0f)) *
                                    (0.4f + 0.6f * irid) * gooAlpha;

            if (d < 0.5f) {
              // contact shadow and a soft colored bloom just outside the glass
              light.over({0.0f, 0.0f, 0.02f}, 0.11f * size * std::exp(d / 2.2f) * gooAlpha);
              light.over(
                  mix(warmAt(var), coolAt(var), 0.5f + 0.5f * (ny * 0.7f + nx * 0.3f)),
                  0.30f * irid * (0.3f + 0.7f * size) * std::exp(d / 6.5f) * (0.6f + 0.4f * facing) * gooAlpha
              );
            }
            if (d > 0) {
              const float c = std::min(1.0f, d + 0.5f) * gooAlpha;
              const float rimW = 0.30f * domRadius + 1.5f;
              const float rim = std::exp(-d / rimW);
              // lens: strong bending at the rim, gentle magnification in the middle
              const float bend = (4.0f + 0.62f * domRadius) * rim * (0.6f + 0.4f * size);
              const float mag = 0.20f * size * (1 - rim);
              const float fu = -nu * bend + (cu - u) * mag, fv = -nv * bend + (cv - v) * mag;
              ox += (m11 * fu + m21 * fv) * c;
              oy += (m12 * fu + m22 * fv) * c;
              disp += (0.03f + 0.13f * rim) * irid * c;
              wsum += c;
              cov = std::max(cov, c);

              // inner glints: a soft dome reflection towards the light, a warm caustic opposite
              light.over(
                  kWhiteHot, 0.22f * size * std::pow(facing, 5.0f) *
                                 gauss(d, 0.42f * domRadius, 0.22f * domRadius + 1.0f) * gooAlpha
              );
              light.over(
                  warmAt(var), 0.14f * size * back * back * gauss(d, 0.30f * domRadius, 0.20f * domRadius + 1.0f) *
                                   gooAlpha
              );
            }
            rimLight(light, d, 0.55f + 0.45f * size, intensity, var);
          }
        }

        // ------------------------------------------------ ripple (a glass ring that expands)
        if (ring) {
          const float du = u - rcU, dv = v - rcV;
          const float r = std::sqrt(du * du + dv * dv) + 1e-6f;
          const float xr = r - rR;
          if (std::abs(xr) < rHW + 16) {
            const float nu = du / r, nv = dv / r;
            const float nx = m11 * nu + m21 * nv, ny = m12 * nu + m22 * nv;
            const float facing = std::max(0.0f, nx * lx + ny * ly);
            const float back = std::max(0.0f, -(nx * lx + ny * ly));
            const float var = 0.5f + 0.5f * std::sin(float(kTwoPi) * (std::atan2(ny, nx) / float(kTwoPi) - shimmer));
            const float intensity = (0.45f + 0.55f * std::pow(facing, 1.4f) + 0.35f * std::pow(back, 2.0f)) * rA;
            if (std::abs(xr) < rHW) {
              const float s = xr / rHW;
              const float c = std::min(1.0f, (rHW - std::abs(xr)) * 1.2f) * rA;
              const float amp = 0.55f * rHW + 2.0f;
              const float bend = amp * s * (1 - s * s) * 2.6f;
              const float fu = -nu * bend, fv = -nv * bend;
              ox += (m11 * fu + m21 * fv) * c;
              oy += (m12 * fu + m22 * fv) * c;
              disp += 0.28f * c;
              wsum += c;
              cov = std::max(cov, c);
              // faint inner edge
              light.over(kWhiteHot, 0.30f * rA * gauss(xr + rHW, 0.8f, 0.6f));
            } else if (xr > 0) {
              light.over(mix(warmAt(var), coolAt(var), 0.5f), 0.18f * rA * std::exp(-(xr - rHW) / 6.0f));
            }
            rimLight(light, rHW - xr, 0.8f, intensity, var);
          }
        }

        // ------------------------------------------------ compose: refracted screen + light
        float R = 0, G = 0, Bc = 0, A = 0;
        if (cov > 0.001f) {
          if (haveBackdrop) {
            const float ax = ox / wsum, ay = oy / wsum, k = disp / wsum;
            float sr[3], sg[3], sb[3];
            bd.sample(wx + ax * (1 + k), wy + ay * (1 + k), sr);
            bd.sample(wx + ax, wy + ay, sg);
            bd.sample(wx + ax * (1 - k), wy + ay * (1 - k), sb);
            const float a = cov * refract;
            // super clear glass: the screen, bent, with the faintest lift
            R = (sr[0] * 0.965f + 0.03f) * a;
            G = (sg[1] * 0.965f + 0.03f) * a;
            Bc = (sb[2] * 0.965f + 0.035f) * a;
            A = a;
          }
          if (!haveBackdrop || refract < 1) {
            // no snapshot (yet): barely-there clear glass
            const float a = 0.06f * cov * (1 - refract);
            R += 0.92f * a * (1 - A);
            G += 0.95f * a * (1 - A);
            Bc += 1.00f * a * (1 - A);
            A += a * (1 - A);
          }
        }
        R = light.r + R * (1 - light.a);
        G = light.g + G * (1 - light.a);
        Bc = light.b + Bc * (1 - light.a);
        A = light.a + A * (1 - light.a);
        if (A <= 0.002f) {
          line[x] = 0;
          continue;
        }
        A = std::min(A, 1.0f);
        line[x] = qRgba(
            int(std::min(R, A) * 255 + 0.5f), int(std::min(G, A) * 255 + 0.5f), int(std::min(Bc, A) * 255 + 0.5f),
            int(A * 255 + 0.5f)
        );
      }
    }
  };
  parallelRows(h, shadeRows);

  p.drawImage(QRectF(box), img);
}

} // namespace edgehop
