/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "RippleOverlay.h"

#include <QEasingCurve>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QVariantAnimation>
#include <QtMath>

#if defined(Q_OS_MACOS)
#include "gui/OSXHelpers.h"
#endif

namespace edgehop {

namespace {
constexpr int kSize = 440;        // logical pixels
constexpr int kDurationMs = 820;
constexpr int kRings = 3;
constexpr qreal kRingDelay = 0.13; // fraction of the animation between rings

qreal clamp01(qreal v)
{
  return v < 0 ? 0 : (v > 1 ? 1 : v);
}

qreal easeOut(qreal t)
{
  return 1.0 - qPow(1.0 - t, 3.0);
}
} // namespace

RippleOverlay::RippleOverlay() : QWidget(nullptr), m_animation{new QVariantAnimation(this)}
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
  resize(kSize, kSize);

  m_animation->setStartValue(0.0);
  m_animation->setEndValue(1.0);
  m_animation->setDuration(kDurationMs);
  m_animation->setEasingCurve(QEasingCurve::Linear);
  connect(m_animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    m_t = v.toReal();
    update();
  });
  connect(m_animation, &QVariantAnimation::finished, this, &QWidget::hide);
}

void RippleOverlay::play(const QPoint &globalPos)
{
  m_animation->stop();
  m_t = 0.0;
  move(globalPos - QPoint(kSize / 2, kSize / 2));

#if defined(Q_OS_MACOS)
  if (!m_nativeConfigured) {
    // keep it above full-screen apps, on every Space, and visible while EdgeHop is in the background
    makeOverlayWindow(reinterpret_cast<void *>(winId()));
    m_nativeConfigured = true;
  }
#endif

  show();
  raise();
  m_animation->start();
}

void RippleOverlay::paintRing(QPainter &p, const QPointF &c, qreal r, qreal w, qreal a) const
{
  if (r <= 1 || a <= 0.01)
    return;

  // 1) soft outer glow
  QPen glow(QColor(255, 255, 255, int(40 * a)), w * 3.2);
  p.setPen(glow);
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(c, r, r);

  // 2) chromatic fringes, like light bending through the edge of a water drop
  p.setPen(QPen(QColor(64, 214, 255, int(150 * a)), qMax<qreal>(1.0, w * 0.35)));
  p.drawEllipse(c, r - w * 0.55, r - w * 0.55);
  p.setPen(QPen(QColor(255, 92, 214, int(120 * a)), qMax<qreal>(1.0, w * 0.35)));
  p.drawEllipse(c, r + w * 0.55, r + w * 0.55);

  // 3) the glass body of the ring: bright in the middle, clear at both edges
  const qreal inner = qMax<qreal>(0.0, r - w);
  const qreal outer = r + w;
  QPainterPath ring;
  ring.addEllipse(c, outer, outer);
  QPainterPath hole;
  hole.addEllipse(c, inner, inner);
  ring = ring.subtracted(hole);

  QRadialGradient g(c, outer);
  const qreal s0 = inner / outer;
  const qreal s1 = r / outer;
  g.setColorAt(0.0, QColor(255, 255, 255, 0));
  g.setColorAt(s0, QColor(255, 255, 255, 0));
  g.setColorAt((s0 + s1) / 2, QColor(210, 240, 255, int(70 * a)));
  g.setColorAt(s1, QColor(255, 255, 255, int(170 * a)));
  g.setColorAt((s1 + 1.0) / 2, QColor(190, 225, 255, int(60 * a)));
  g.setColorAt(1.0, QColor(255, 255, 255, 0));
  p.setPen(Qt::NoPen);
  p.setBrush(g);
  p.drawPath(ring);

  // 4) specular highlight along the upper-left of the ring
  QPen spec(QColor(255, 255, 255, int(235 * a)), qMax<qreal>(1.2, w * 0.45), Qt::SolidLine, Qt::RoundCap);
  p.setPen(spec);
  p.setBrush(Qt::NoBrush);
  const QRectF box(c.x() - r, c.y() - r, 2 * r, 2 * r);
  p.drawArc(box, 100 * 16, 65 * 16);
  QPen spec2(QColor(255, 255, 255, int(110 * a)), qMax<qreal>(1.0, w * 0.3), Qt::SolidLine, Qt::RoundCap);
  p.setPen(spec2);
  p.drawArc(box, 285 * 16, 30 * 16);
}

void RippleOverlay::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setCompositionMode(QPainter::CompositionMode_Source);
  p.fillRect(rect(), Qt::transparent);
  p.setCompositionMode(QPainter::CompositionMode_SourceOver);

  const QPointF c(width() / 2.0, height() / 2.0);
  const qreal maxR = kSize / 2.0 - 18.0;

  // the drop: a small glass lens that swells and dissolves where the cursor lands
  const qreal lt = clamp01(m_t / 0.55);
  if (lt < 1.0) {
    const qreal lr = 10.0 + 30.0 * easeOut(lt);
    const qreal la = qPow(1.0 - lt, 1.4);
    QRadialGradient lens(c, lr, QPointF(c.x() - lr * 0.35, c.y() - lr * 0.4));
    lens.setColorAt(0.0, QColor(255, 255, 255, int(200 * la)));
    lens.setColorAt(0.25, QColor(220, 245, 255, int(90 * la)));
    lens.setColorAt(0.75, QColor(160, 215, 255, int(40 * la)));
    lens.setColorAt(0.93, QColor(255, 255, 255, int(150 * la)));
    lens.setColorAt(1.0, QColor(255, 255, 255, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(lens);
    p.drawEllipse(c, lr, lr);
  }

  // expanding rings, each a little behind the last
  for (int i = 0; i < kRings; ++i) {
    const qreal start = i * kRingDelay;
    const qreal t = clamp01((m_t - start) / (1.0 - start));
    if (t <= 0.0)
      continue;
    const qreal e = easeOut(t);
    const qreal radius = 14.0 + e * (maxR - 14.0) * (1.0 - i * 0.12);
    const qreal w = 11.0 * (1.0 - t) + 2.0;
    const qreal alpha = qPow(1.0 - t, 1.5) * (1.0 - i * 0.22);
    paintRing(p, c, radius, w, alpha);
  }
}

} // namespace edgehop
