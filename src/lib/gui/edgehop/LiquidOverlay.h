/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QPointF>
#include <QTransform>
#include <QWidget>

class QTimer;

namespace edgehop {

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
 *                  bubble that trails it, wobbles and bursts into an iridescent ring.
 *
 * The goo is rendered per pixel as metaballs with a thin-film (rainbow) rim, fresnel edge,
 * specular hot spot and colored bloom; rings and edge light use QPainter gradients.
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

  bool anchorAtCursor();
  void begin(Phase phase);
  void tick();
  QPointF cursorInFrame() const;
  void renderGoo(QPainter &p, const QList<Ball> &balls, qreal iridescence, qreal alpha);
  void paintRing(QPainter &p, const QPointF &c, qreal radius, qreal width, qreal alpha) const;
  void paintEdgeLight(QPainter &p, qreal halfLength, qreal alpha) const;

  QTimer *m_timer = nullptr;
  QElapsedTimer m_clock;
  Phase m_phase = Phase::Idle;
  qreal m_elapsed = 0;    // ms in the current phase
  qreal m_pressMs = 340;  // how long the edge resists
  qreal m_pressLevel = 0; // tension reached when the press ended (for cancel / pop)
  qint64 m_anchorTime = 0;

  QTransform m_frame;   // edge frame -> window
  QTransform m_inverse; // window -> edge frame
  QPointF m_bubble;     // emerge: bubble position (edge frame)
  QPointF m_bubbleVel;
  bool m_nativeConfigured = false;
};

} // namespace edgehop
