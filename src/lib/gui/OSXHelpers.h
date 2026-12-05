/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2015 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QImage>
#include <QRect>
#include <QString>

#include <functional>

void requestOSXNotificationPermission();
bool isOSXDevelopmentBuild();
bool showOSXNotification(const QString &title, const QString &body);
bool isOSXInterfaceStyleDark();
void forceAppActive();
void macOSNativeHide();
void installQuitHandler(std::function<bool()> shouldQuit);

// EdgeHop additions
void makeOverlayWindow(void *nsView);
bool isMacLoginItemEnabled();
bool setMacLoginItemEnabled(bool enabled);

//! Screen Recording permission (needed to refract the screen under the liquid glass).
bool macScreenCaptureAllowed();
void macRequestScreenCapture();
/**
 * @brief Grabs a rectangle of the screen (global, logical coordinates) without the given
 * overlay window. Asynchronous; `done` runs on the main thread with a null image on failure.
 */
void macCaptureScreenRect(const QRect &rect, void *overlayNsView, std::function<void(const QImage &)> done);
