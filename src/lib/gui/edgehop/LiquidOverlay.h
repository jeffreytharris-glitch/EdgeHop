/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QTransform>
#include <QWidget>

class QTimer;

namespace edgehop {

//! How long the screen edge holds the cursor back (the "thick goo"), in ms.
constexpr int kGooMs = 470;

/**
 * @brief Click-through, always-on-top window that draws the "liquid glass" screen crossing.
 *
 * Coordinates for the effect live in an "edge frame": u runs along the screen edge (0 = where
 * the cursor meets it) and v runs into the screen (0 = the edge itself). A QTransform maps that
 * frame onto the window, so the same choreography works on all four edges.
 *
 *  - pressStart(): the cursor presses into the edge; a glass membrane stretches and strains.
 *  - popOut():     the membrane snaps; the cursor is gone through it, droplets fling back.
 *  - emerge():     on the other computer the cursor pops out of the edge inside a glass
 *                  bubble that follows it on a short leash, tears free and bursts into a
 *                  glass ripple.
 *
 * The glass is clear: a snapshot of the screen under the window is refracted through it per
 * pixel (with a little chromatic dispersion), and the rim carries an iPad-style glossy white
 * edge with warm and cool spectral fringes. The snapshot is taken without this window.
 */
class LiquidOverlay : public QWidget
{
  Q_OBJECT
public:
  LiquidOverlay();

  void pressStart(int durationMs);
  void pressCancel();
  void popOut();
  void emerge();

  //! Asks for Screen Recording on macOS once, so the glass can refract the screen.
  static void requestCapturePermissionOnce();

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  enum class Phase
  {
    Idle,
    Press,
    Cancel,
    PopOut,
    Emerge
  };

  struct Ball
  {
    qreal u, v;   // center in the edge frame
    qreal ru, rv; // radii along u and v
  };

  struct Ring
  {
    QPointF center;
    qreal radius = 0;
    qreal halfWidth = 0;
    qreal alpha = 0;
  };

  struct Scene
  {
    QList<Ball> balls;
    qreal gooAlpha = 0;
    qreal iridescence = 1;
    Ring ring;
    qreal lightLength = 0;
    qreal lightAlpha = 0;
  };

  bool anchorAtCursor();
  void ensureNative();
  void captureBackdrop();
  void begin(Phase phase);
  void tick();
  QPointF cursorInFrame() const;
  Scene buildScene() const;
  void renderGlass(QPainter &p, const Scene &scene);
  void paintEdgeLight(QPainter &p, qreal halfLength, qreal alpha) const;

  QTimer *m_timer = nullptr;
  QElapsedTimer m_clock;
  Phase m_phase = Phase::Idle;
  qreal m_elapsed = 0;    // ms in the current phase
  qreal m_pressMs = kGooMs; // how long the edge resists
  qreal m_pressLevel = 0; // tension reached when the press ended (for cancel / pop)
  qint64 m_anchorTime = 0;

  QTransform m_frame;   // edge frame -> window
  QTransform m_inverse; // window -> edge frame
  QPointF m_bubble;     // emerge: bubble position (edge frame)
  QPointF m_bubbleVel;
  qreal m_popMs = 0;    // emerge: when the bubble tears free and bursts
  bool m_nativeConfigured = false;

  // what was on screen under the window, refracted through the glass
  QImage m_backdrop;
  QRect m_backdropRect;      // global, logical
  QElapsedTimer m_backdropAge; // fades the refraction in when the snapshot arrives late
  quint64 m_captureId = 0;
};

} // namespace edgehop
