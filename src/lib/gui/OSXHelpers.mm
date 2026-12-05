/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2015 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#import "OSXHelpers.h"

#import <Cocoa/Cocoa.h>
#import <CoreData/CoreData.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <UserNotifications/UNNotification.h>
#import <UserNotifications/UNNotificationContent.h>
#import <UserNotifications/UNNotificationTrigger.h>
#import <UserNotifications/UNUserNotificationCenter.h>
#import <objc/message.h>
#import <objc/runtime.h>

#import <QtGlobal>

#include <cmath>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace {
std::function<bool()> s_shouldQuit;
IMP s_originalShouldTerminate = nullptr;
BOOL s_isSystemShuttingDown = NO;
} // namespace

void requestOSXNotificationPermission()
{
#if OSX_DEPLOYMENT_TARGET >= 1014
  if (isOSXDevelopmentBuild()) {
    qWarning("Not requesting notification permission in dev build");
    return;
  }

  UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];
  [center requestAuthorizationWithOptions:(UNAuthorizationOptionAlert + UNAuthorizationOptionSound)
                        completionHandler:^(BOOL granted, NSError *_Nullable error) {
                          if (error != nil) {
                            qWarning(
                                "Notification permission request error: %s",
                                [[NSString stringWithFormat:@"%@", error] UTF8String]
                            );
                          }
                        }];
#endif
}

bool isOSXDevelopmentBuild()
{
  std::string bundleURL = [[[NSBundle mainBundle] bundleURL].absoluteString UTF8String];
  return (bundleURL.find("Applications/Deskflow.app") == std::string::npos);
}

bool showOSXNotification(const QString &title, const QString &body)
{
#if OSX_DEPLOYMENT_TARGET >= 1014
  // accessing notification center on unsigned build causes an immidiate
  // application shutodown (in this case, server) and cannot be caught
  // to avoid issues with it need to first check if this is a dev build
  if (isOSXDevelopmentBuild()) {
    qWarning("Not showing notification in dev build");
    return false;
  }

  requestOSXNotificationPermission();

  UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];

  UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
  content.title = title.toNSString();
  content.body = body.toNSString();

  // Create the request object.
  UNNotificationRequest *request = [UNNotificationRequest requestWithIdentifier:@"SecureInput"
                                                                        content:content
                                                                        trigger:nil];

  [center
      addNotificationRequest:request
       withCompletionHandler:^(NSError *_Nullable error) {
         if (error != nil) {
           qWarning("Notification display request error: %s", [[NSString stringWithFormat:@"%@", error] UTF8String]);
         }
       }];
#else
  NSUserNotification *notification = [[NSUserNotification alloc] init];
  notification.title = title.toNSString();
  notification.informativeText = body.toNSString();
  notification.soundName = NSUserNotificationDefaultSoundName; // Will play a default sound
  [[NSUserNotificationCenter defaultUserNotificationCenter] deliverNotification:notification];
  [notification autorelease];
#endif
  return true;
}

bool isOSXInterfaceStyleDark()
{
  // Implementation from http://stackoverflow.com/a/26472651
  NSDictionary *dict = [[NSUserDefaults standardUserDefaults] persistentDomainForName:NSGlobalDomain];
  id style = [dict objectForKey:@"AppleInterfaceStyle"];
  return (style && [style isKindOfClass:[NSString class]] && NSOrderedSame == [style caseInsensitiveCompare:@"dark"]);
}

void forceAppActive()
{
  [[NSApplication sharedApplication] activateIgnoringOtherApps:YES];
  [[NSApplication sharedApplication] setActivationPolicy:NSApplicationActivationPolicyRegular];
}

void macOSNativeHide()
{
  [NSApp hide:nil];
  [[NSApplication sharedApplication] setActivationPolicy:NSApplicationActivationPolicyAccessory];
}

static NSApplicationTerminateReply deskflow_applicationShouldTerminate(id self, SEL _cmd, NSApplication *sender)
{
  // Don't intercept a system shutdown (or logoff/restart)
  if (!s_isSystemShuttingDown && s_shouldQuit && !s_shouldQuit()) {
    return NSTerminateCancel;
  }

  // Execute Qt's applicationShouldTerminate
  if (s_originalShouldTerminate) {
    using ShouldTerminateFn = NSApplicationTerminateReply (*)(id, SEL, NSApplication *);
    return reinterpret_cast<ShouldTerminateFn>(s_originalShouldTerminate)(self, _cmd, sender);
  }

  return NSTerminateNow;
}

void installQuitHandler(std::function<bool()> shouldQuit)
{
  s_shouldQuit = std::move(shouldQuit);

  Class cls = [[NSApp delegate] class];
  SEL selector = @selector(applicationShouldTerminate:);

  Method method = class_getInstanceMethod(cls, selector);
  if (method) {
    s_originalShouldTerminate = method_getImplementation(method);
    method_setImplementation(method, (IMP)deskflow_applicationShouldTerminate);
  } else {
    class_addMethod(cls, selector, (IMP)deskflow_applicationShouldTerminate, "l@:@");
  }

  // shutdown is also triggered for logout/restart
  [[[NSWorkspace sharedWorkspace] notificationCenter] addObserverForName:NSWorkspaceWillPowerOffNotification
                                                                  object:nil
                                                                   queue:[NSOperationQueue mainQueue]
                                                              usingBlock:^(NSNotification *note) {
                                                                Q_UNUSED(note)
                                                                s_isSystemShuttingDown = YES;
                                                              }];
}

// ---- EdgeHop additions --------------------------------------------------

void makeOverlayWindow(void *nsView)
{
  NSView *view = (__bridge NSView *)nsView;
  NSWindow *window = view.window;
  if (window == nil)
    return;
  window.level = NSScreenSaverWindowLevel;
  window.ignoresMouseEvents = YES;
  window.hasShadow = NO;
  window.opaque = NO;
  window.backgroundColor = [NSColor clearColor];
  window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                              NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
  if ([window respondsToSelector:@selector(setHidesOnDeactivate:)])
    [(NSPanel *)window setHidesOnDeactivate:NO];
}

// SMAppService (macOS 13+) is looked up at runtime so no extra framework needs linking.
static id edgehopMainAppService()
{
  Class cls = NSClassFromString(@"SMAppService");
  if (cls == nil || ![cls respondsToSelector:@selector(mainAppService)])
    return nil;
  return ((id(*)(id, SEL))objc_msgSend)(cls, @selector(mainAppService));
}

bool isMacLoginItemEnabled()
{
  id service = edgehopMainAppService();
  if (service == nil)
    return false;
  const NSInteger status = ((NSInteger(*)(id, SEL))objc_msgSend)(service, @selector(status));
  return status == 1; // SMAppServiceStatusEnabled
}

bool setMacLoginItemEnabled(bool enabled)
{
  id service = edgehopMainAppService();
  if (service == nil)
    return false;
  NSError *error = nil;
  SEL sel = enabled ? @selector(registerAndReturnError:) : @selector(unregisterAndReturnError:);
  const BOOL ok = ((BOOL(*)(id, SEL, NSError **))objc_msgSend)(service, sel, &error);
  if (!ok && error != nil)
    qWarning("edgehop: login item change failed: %s", error.localizedDescription.UTF8String);
  return ok;
}

// ---------------------------------------------------------------- EdgeHop screen capture

bool macScreenCaptureAllowed()
{
  return CGPreflightScreenCaptureAccess();
}

void macRequestScreenCapture()
{
  CGRequestScreenCaptureAccess();
}

namespace {
void finishCapture(std::function<void(const QImage &)> *done, const QImage &image)
{
  QImage copy = image;
  dispatch_async(dispatch_get_main_queue(), ^{
    (*done)(copy);
    delete done;
  });
}
} // namespace

void macCaptureScreenRect(const QRect &rect, void *overlayNsView, std::function<void(const QImage &)> done)
{
  if (@available(macOS 14.0, *)) {
    if (!CGPreflightScreenCaptureAccess() || rect.isEmpty()) {
      done(QImage());
      return;
    }
    const CGRect r = CGRectMake(rect.x(), rect.y(), rect.width(), rect.height());
    CGDirectDisplayID displayId = 0;
    uint32_t count = 0;
    if (CGGetDisplaysWithRect(r, 1, &displayId, &count) != kCGErrorSuccess || count == 0) {
      done(QImage());
      return;
    }
    const CGRect bounds = CGDisplayBounds(displayId);
    CGFloat scale = 2.0;
    for (NSScreen *screen in [NSScreen screens]) {
      NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
      if (number != nil && number.unsignedIntValue == displayId)
        scale = screen.backingScaleFactor;
    }
    CGWindowID exclude = 0;
    if (overlayNsView != nullptr) {
      NSWindow *window = ((__bridge NSView *)overlayNsView).window;
      if (window != nil)
        exclude = CGWindowID(window.windowNumber);
    }

    auto *callback = new std::function<void(const QImage &)>(std::move(done));
    [SCShareableContent
        getShareableContentExcludingDesktopWindows:NO
                               onScreenWindowsOnly:YES
                                 completionHandler:^(SCShareableContent *content, NSError *error) {
                                   SCDisplay *display = nil;
                                   for (SCDisplay *d in content.displays) {
                                     if (d.displayID == displayId)
                                       display = d;
                                   }
                                   if (error != nil || display == nil) {
                                     finishCapture(callback, QImage());
                                     return;
                                   }
                                   NSMutableArray<SCWindow *> *excluded = [NSMutableArray array];
                                   for (SCWindow *w in content.windows) {
                                     if (exclude != 0 && w.windowID == exclude)
                                       [excluded addObject:w];
                                   }
                                   SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:display
                                                                                     excludingWindows:excluded];
                                   SCStreamConfiguration *config = [[SCStreamConfiguration alloc] init];
                                   config.sourceRect = CGRectMake(
                                       r.origin.x - bounds.origin.x, r.origin.y - bounds.origin.y, r.size.width,
                                       r.size.height
                                   );
                                   config.width = size_t(std::lround(r.size.width * scale));
                                   config.height = size_t(std::lround(r.size.height * scale));
                                   config.showsCursor = NO;
                                   config.colorSpaceName = kCGColorSpaceSRGB;
                                   [SCScreenshotManager
                                       captureImageWithFilter:filter
                                                configuration:config
                                            completionHandler:^(CGImageRef image, NSError *captureError) {
                                              QImage out;
                                              if (image != nullptr && captureError == nil) {
                                                const size_t w = CGImageGetWidth(image);
                                                const size_t h = CGImageGetHeight(image);
                                                out = QImage(int(w), int(h), QImage::Format_ARGB32_Premultiplied);
                                                out.fill(Qt::black);
                                                CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                                                CGContextRef ctx = CGBitmapContextCreate(
                                                    out.bits(), w, h, 8, size_t(out.bytesPerLine()), space,
                                                    kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host
                                                );
                                                if (ctx != nullptr) {
                                                  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
                                                  CGContextRelease(ctx);
                                                } else {
                                                  out = QImage();
                                                }
                                                CGColorSpaceRelease(space);
                                                if (!out.isNull())
                                                  out.setDevicePixelRatio(double(scale));
                                              }
                                              finishCapture(callback, out);
                                            }];
#if !__has_feature(objc_arc)
                                   [filter release];
                                   [config release];
#endif
                                 }];
    return;
  }
  done(QImage());
}

