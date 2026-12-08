// Compiled with -fobjc-arc (see apps/desktop/CMakeLists.txt).
#include "update/AppUpdater.h"

#import <Foundation/Foundation.h>
#import <Sparkle/Sparkle.h>

#include <QMetaObject>
#include <QPointer>
#include <QtLogging>

namespace {
NSString* updateArchitectureChannel() {
#if defined(__arm64__)
    return @"faifocode-arm64";
#elif defined(__x86_64__)
    return @"faifocode-x86_64";
#else
#error Unrecognized Sparkle update architecture
#endif
}
} // namespace

namespace faifocode {
class SparkleAppUpdater;
}

// Sparkle calls delegates on the main thread, which is also Qt's GUI thread.
@interface FaifoCodeSparkleDelegate : NSObject <SPUUpdaterDelegate, SPUStandardUserDriverDelegate>
- (instancetype)initWithOwner:(faifocode::SparkleAppUpdater*)owner;
- (void)detach;
@end

namespace faifocode {

class SparkleAppUpdater final : public AppUpdater {
  public:
    explicit SparkleAppUpdater(QObject* parent) : AppUpdater(parent) {
        delegate_ = [[FaifoCodeSparkleDelegate alloc] initWithOwner:this];
        controller_ = [[SPUStandardUpdaterController alloc] initWithStartingUpdater:NO
                                                                    updaterDelegate:delegate_
                                                                 userDriverDelegate:delegate_];
        [controller_.updater addObserver:delegate_
                              forKeyPath:@"canCheckForUpdates"
                                 options:NSKeyValueObservingOptionNew
                                 context:nullptr];
    }

    ~SparkleAppUpdater() override {
        [controller_.updater removeObserver:delegate_ forKeyPath:@"canCheckForUpdates"];
        [delegate_ detach];
    }

    void start() override {
        if (started_)
            return;
        started_ = true;
        [controller_ startUpdater];
        emit stateChanged();
    }
    [[nodiscard]] bool isConfigured() const override { return true; }
    [[nodiscard]] bool canCheckForUpdates() const override {
        return started_ && controller_.updater.canCheckForUpdates;
    }
    void checkForUpdates() override {
        start();
        [controller_ checkForUpdates:nil];
    }
    [[nodiscard]] bool automaticallyChecksForUpdates() const override {
        return controller_.updater.automaticallyChecksForUpdates;
    }
    void setAutomaticallyChecksForUpdates(const bool enabled) override {
        controller_.updater.automaticallyChecksForUpdates = enabled;
        emit stateChanged();
    }
    [[nodiscard]] bool automaticallyDownloadsUpdates() const override {
        return controller_.updater.automaticallyDownloadsUpdates;
    }
    void setAutomaticallyDownloadsUpdates(const bool enabled) override {
        controller_.updater.automaticallyDownloadsUpdates = enabled;
        emit stateChanged();
    }
    [[nodiscard]] QDateTime lastUpdateCheck() const override {
        NSDate* date = controller_.updater.lastUpdateCheckDate;
        return date == nil ? QDateTime() : QDateTime::fromNSDate(date);
    }

    void notifyStateChanged() { emit stateChanged(); }
    void remindLater(const QString& version, const bool downloaded = false) {
        setPendingVersion(version, downloaded);
    }

  private:
    FaifoCodeSparkleDelegate* delegate_{nil};
    SPUStandardUpdaterController* controller_{nil};
    bool started_{false};
};

AppUpdater* createPlatformAppUpdater(QObject* parent) { return new SparkleAppUpdater(parent); }

bool sparkleQaBundleAllowed(NSString* bundleIdentifier) {
    // Keep the installed Desktop's Sparkle preference domain outside QA. If macOS
    // cannot identify the running bundle, leave the updater disabled.
    return bundleIdentifier.length > 0 &&
           [bundleIdentifier caseInsensitiveCompare:@"dev.faifocode.pro"] != NSOrderedSame;
}

bool platformAppUpdaterAllowedInQa() {
    return sparkleQaBundleAllowed(NSBundle.mainBundle.bundleIdentifier);
}

} // namespace faifocode

@implementation FaifoCodeSparkleDelegate {
    QPointer<faifocode::SparkleAppUpdater> _owner;
}

- (instancetype)initWithOwner:(faifocode::SparkleAppUpdater*)owner {
    if ((self = [super init]))
        _owner = owner;
    return self;
}

// The immutable build configuration owns channel selection. Sparkle otherwise prefers a
// restored SUFeedURL user default, which can silently redirect a release to a test feed.
- (NSString*)feedURLStringForUpdater:(SPUUpdater*)updater {
    id feed = [updater.hostBundle objectForInfoDictionaryKey:@"SUFeedURL"];
    return [feed isKindOfClass:[NSString class]] ? feed : @"";
}

// The Sparkle item channel identifies the executable slice. The release channel is
// independent and is pinned by the build's feed URL.
- (NSSet<NSString*>*)allowedChannelsForUpdater:(SPUUpdater*)updater {
    (void)updater;
    return [NSSet setWithObject:updateArchitectureChannel()];
}

- (void)updater:(SPUUpdater*)updater didFinishLoadingAppcast:(SUAppcast*)appcast {
    (void)updater;
    for (SUAppcastItem* item in appcast.items) {
        if (item.channel == nil)
            qWarning("Sparkle ignored an update with missing or invalid architecture metadata");
        else if (![item.channel isEqualToString:updateArchitectureChannel()])
            qWarning("Sparkle ignored an update for a different architecture");
    }
}

- (BOOL)updater:(SPUUpdater*)updater
    shouldProceedWithUpdate:(SUAppcastItem*)item
                updateCheck:(SPUUpdateCheck)updateCheck
                      error:(NSError* __autoreleasing*)error {
    (void)updater;
    (void)updateCheck;
    // Sparkle always includes untagged items in its default channel selection.
    if ([item.channel isEqualToString:updateArchitectureChannel()])
        return YES;
    if (error != nullptr) {
        NSString* reason = item.channel == nil
                               ? @"This update does not declare a supported architecture."
                               : @"This update is for a different architecture.";
        *error = [NSError errorWithDomain:@"dev.faifocode.updates"
                                     code:1
                                 userInfo:@{NSLocalizedDescriptionKey : reason}];
    }
    return NO;
}

- (void)detach {
    _owner = nullptr;
}

- (void)observeValueForKeyPath:(NSString*)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id>*)change
                       context:(void*)context {
    (void)keyPath;
    (void)object;
    (void)change;
    (void)context;
    // KVO may fire inside Sparkle's own state transitions; let it finish first.
    QPointer<faifocode::SparkleAppUpdater> owner = _owner;
    QMetaObject::invokeMethod(
        owner.data(),
        [owner] {
            if (owner)
                owner->notifyStateChanged();
        },
        Qt::QueuedConnection);
}

- (void)updater:(SPUUpdater*)updater
    didFinishUpdateCycleForUpdateCheck:(SPUUpdateCheck)updateCheck
                                 error:(NSError*)error {
    (void)updater;
    (void)updateCheck;
    (void)error;
    if (_owner)
        _owner->notifyStateChanged();
}

// Gentle reminders: a scheduled check never interrupts with a modal alert while the user is
// working (agent turns may be running). The sidebar shows "Update ready" instead.
- (BOOL)supportsGentleScheduledUpdateReminders {
    return YES;
}

- (BOOL)standardUserDriverShouldHandleShowingScheduledUpdate:(SUAppcastItem*)update
                                         andInImmediateFocus:(BOOL)immediateFocus {
    (void)update;
    return immediateFocus;
}

- (void)standardUserDriverWillHandleShowingUpdate:(BOOL)handleShowingUpdate
                                        forUpdate:(SUAppcastItem*)update
                                            state:(SPUUserUpdateState*)state {
    if (!_owner || handleShowingUpdate || state.userInitiated)
        return;
    // A downloaded update installs on restart, as the mock's "Restart to install" says.
    _owner->remindLater(QString::fromNSString(update.displayVersionString),
                        state.stage != SPUUserUpdateStageNotDownloaded);
}

- (void)standardUserDriverDidReceiveUserAttentionForUpdate:(SUAppcastItem*)update {
    (void)update;
    if (_owner)
        _owner->remindLater({});
}

- (void)standardUserDriverWillFinishUpdateSession {
    if (_owner) {
        _owner->remindLater({});
        _owner->notifyStateChanged();
    }
}

@end
