#include "terminal_app/MacDesktopNotifier.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>

#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>

// The framework calls back on a thread of its own.
@interface FaifoTermNotificationDelegate : NSObject <UNUserNotificationCenterDelegate>
@property(nonatomic, copy) void (^activated)(NSString* identifier);
@end

@implementation FaifoTermNotificationDelegate

// Also while FaifoTerm is in front: the command ended in another tab or window.
- (void)userNotificationCenter:(UNUserNotificationCenter*)center
       willPresentNotification:(UNNotification*)notification
         withCompletionHandler:
             (void (^)(UNNotificationPresentationOptions options))completionHandler {
    completionHandler(UNNotificationPresentationOptionBanner |
                      UNNotificationPresentationOptionList);
}

- (void)userNotificationCenter:(UNUserNotificationCenter*)center
    didReceiveNotificationResponse:(UNNotificationResponse*)response
             withCompletionHandler:(void (^)(void))completionHandler {
    if ([response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier])
        self.activated(response.notification.request.identifier);
    completionHandler();
}

@end

namespace faifocode {

MacDesktopNotifier* MacDesktopNotifier::create(QObject* parent) {
    // currentNotificationCenter raises an exception without a bundle.
    return NSBundle.mainBundle.bundleIdentifier == nil ? nullptr : new MacDesktopNotifier(parent);
}

MacDesktopNotifier::MacDesktopNotifier(QObject* parent) : DesktopNotifier(parent) {
    auto* delegate = [[FaifoTermNotificationDelegate alloc] init];
    const QPointer<MacDesktopNotifier> notifier(this);
    delegate.activated = ^(NSString* identifier) {
      const QString id = QString::fromNSString(identifier);
      QMetaObject::invokeMethod(
          qApp,
          [notifier, id] {
              if (notifier)
                  emit notifier->activated(id);
          },
          Qt::QueuedConnection);
    };
    // The center keeps only a weak reference.
    delegate_ = const_cast<void*>(CFBridgingRetain(delegate));
    UNUserNotificationCenter.currentNotificationCenter.delegate = delegate;
}

MacDesktopNotifier::~MacDesktopNotifier() {
    UNUserNotificationCenter.currentNotificationCenter.delegate = nil;
    CFBridgingRelease(delegate_);
}

void MacDesktopNotifier::post(const QString& id, const CommandNotice& notice) {
    posted_.insert(id);
    UNMutableNotificationContent* content = [[UNMutableNotificationContent alloc] init];
    content.title = notice.title.toNSString();
    content.body = (notice.command.isEmpty() ? notice.result
                                             : notice.command + QLatin1Char('\n') + notice.result)
                       .toNSString();
    UNNotificationRequest* request = [UNNotificationRequest requestWithIdentifier:id.toNSString()
                                                                          content:content
                                                                          trigger:nil];
    const QPointer<MacDesktopNotifier> notifier(this);
    // Asks the user the first time; later it only says what they answered.
    [UNUserNotificationCenter.currentNotificationCenter
        requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                      completionHandler:^(BOOL granted, NSError*) {
                        if (!granted)
                            return;
                        QMetaObject::invokeMethod(
                            qApp,
                            [notifier, id, request] {
                                // The user may have looked at the pane while macOS was asking.
                                if (notifier && notifier->posted_.contains(id))
                                    [UNUserNotificationCenter.currentNotificationCenter
                                        addNotificationRequest:request
                                         withCompletionHandler:nil];
                            },
                            Qt::QueuedConnection);
                      }];
}

void MacDesktopNotifier::withdraw(const QString& id) {
    if (!posted_.remove(id))
        return;
    UNUserNotificationCenter* center = UNUserNotificationCenter.currentNotificationCenter;
    NSArray<NSString*>* identifiers = @[ id.toNSString() ];
    [center removePendingNotificationRequestsWithIdentifiers:identifiers];
    [center removeDeliveredNotificationsWithIdentifiers:identifiers];
}

} // namespace faifocode
