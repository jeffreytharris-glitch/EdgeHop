/*
 * EdgeHop -- one mouse and keyboard for your Mac and PC (based on Deskflow)
 * SPDX-FileCopyrightText: (C) 2026 EdgeHop
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QPoint>
#include <QWidget>

class QVariantAnimation;

namespace edgehop {

/**
 * @brief A click-through, always-on-top window that plays a "liquid glass" ripple
 * where the cursor arrives after crossing from the other computer.
 */
class RippleOverlay : public QWidget
{
  Q_OBJECT
public:
  explicit RippleOverlay();
  void play(const QPoint &globalPos);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  void paintRing(QPainter &p, const QPointF &c, qreal radius, qreal width, qreal alpha) const;

  QVariantAnimation *m_animation = nullptr;
  qreal m_t = 0.0;
  bool m_nativeConfigured = false;
};

} // namespace edgehop
