#import "terminal_app/scripting/ScriptingObjects.h"

#include "terminal/TerminalTab.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/scripting/ScriptingBridge.h"
#include "terminal_app/scripting/TerminalScripting.h"

#include <QCoreApplication>
#include <QGuiApplication>

#include <algorithm>

using faifocode::ScriptError;
using faifocode::TerminalPaneArea;
using faifocode::TerminalScripting;
using faifocode::TerminalTab;
using faifocode::TerminalWindow;

namespace {

faifocode::TerminalScripting* target = nullptr;

constexpr FourCharCode splitDown = 'FTsb'; // FaifoTerm.sdef, "split direction"

// Names an object by its id inside `container`, or inside the application when that is null.
NSScriptObjectSpecifier* specifier(Class containerClass, NSScriptObjectSpecifier* container,
                                   NSString* key, NSNumber* uniqueID) {
    auto* description = static_cast<NSScriptClassDescription*>(
        [NSScriptClassDescription classDescriptionForClass:containerClass]);
    return [[NSUniqueIDSpecifier alloc] initWithContainerClassDescription:description
                                                       containerSpecifier:container
                                                                      key:key
                                                                 uniqueID:uniqueID];
}

// The front window first, as scripts count them.
QList<TerminalWindow*> frontFirst(QList<TerminalWindow*> windows) {
    if (QGuiApplication::platformName() != QLatin1String("cocoa"))
        return windows;
    NSArray<NSWindow*>* order = NSApp.orderedWindows;
    const auto place = [order](const TerminalWindow* window) {
        auto* view = (__bridge NSView*)reinterpret_cast<void*>(window->winId());
        return [order indexOfObjectIdenticalTo:view.window]; // NSNotFound is the largest number.
    };
    std::stable_sort(windows.begin(), windows.end(), [&](const auto* left, const auto* right) {
        return place(left) < place(right);
    });
    return windows;
}

NSArray<NSString*>* list(const QStringList& names) {
    NSMutableArray<NSString*>* result = [NSMutableArray array];
    for (const QString& name : names)
        [result addObject:name.toNSString()];
    return result;
}

} // namespace

namespace faifocode {

void setScriptingTarget(TerminalScripting* scripting) { target = scripting; }

// Everything a script can reach goes through here: each command, and each reference, which starts
// at the application's windows.
TerminalScripting* scriptingTarget() {
    if (target != nullptr)
        target->finishLaunch(); // By the first call, if the app has not yet.
    else
        refuse(NSScriptCommand.currentCommand,
               {ScriptError::failed, QStringLiteral("FaifoTerm does not take scripts now.")});
    return target;
}

void refuse(NSScriptCommand* command, const ScriptError& error) {
    command.scriptErrorNumber = error.number;
    command.scriptErrorString = error.message.toNSString();
}

} // namespace faifocode

@implementation NSApplication (FaifoTermScripting)

- (NSArray<FaifoTermWindow*>*)faifoTermWindows {
    NSMutableArray<FaifoTermWindow*>* result = [NSMutableArray array];
    if (const TerminalScripting* scripting = faifocode::scriptingTarget())
        for (TerminalWindow* window : frontFirst(scripting->windows()))
            [result addObject:[[FaifoTermWindow alloc] initWithWindow:window]];
    return result;
}

- (NSString*)faifoTermVersion {
    return QCoreApplication::applicationVersion().toNSString();
}

- (NSArray<NSString*>*)faifoTermProfileNames {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    return scripting == nullptr ? @[] : list(scripting->profileNames());
}

- (NSArray<NSString*>*)faifoTermWindowGroupNames {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    return scripting == nullptr ? @[] : list(scripting->groupNames());
}

@end

@implementation FaifoTermWindow {
    QPointer<TerminalWindow> window_;
    NSNumber* uniqueID_;
}

- (instancetype)initWithWindow:(TerminalWindow*)window {
    if ((self = [super init]) != nil) {
        window_ = window;
        uniqueID_ = @(TerminalScripting::idOf(window));
    }
    return self;
}

- (TerminalWindow*)window {
    return window_.data();
}

- (NSNumber*)uniqueID {
    return uniqueID_;
}

- (NSScriptObjectSpecifier*)objectSpecifier {
    return specifier(NSApplication.class, nil, @"faifoTermWindows", uniqueID_);
}

- (NSString*)title {
    return window_ == nullptr ? nil : window_->windowTitle().toNSString();
}

- (NSString*)customTitle {
    return window_ == nullptr ? nil : window_->customTitle().toNSString();
}

- (void)setCustomTitle:(NSString*)title {
    if (window_ != nullptr)
        window_->setCustomTitle(QString::fromNSString(title));
}

- (NSArray<FaifoTermTab*>*)tabs {
    NSMutableArray<FaifoTermTab*>* result = [NSMutableArray array];
    if (window_ != nullptr)
        for (TerminalPaneArea* tab : window_->tabs())
            [result addObject:[[FaifoTermTab alloc] initWithTab:tab inWindow:window_]];
    return result;
}

- (FaifoTermTab*)currentTab {
    TerminalPaneArea* tab = window_ == nullptr ? nullptr : window_->currentPanes();
    return tab == nullptr ? nil : [[FaifoTermTab alloc] initWithTab:tab inWindow:window_];
}

- (id)closeForScript:(NSScriptCommand*)command {
    ScriptError error;
    if (!TerminalScripting::mayClose(error))
        faifocode::refuse(command, error);
    else if (window_ != nullptr)
        window_->close();
    return nil;
}

@end

@implementation FaifoTermPane {
    QPointer<TerminalWindow> window_;
    QPointer<TerminalPaneArea> tab_;
    QPointer<TerminalTab> pane_;
    NSNumber* uniqueID_;
}

- (instancetype)initWithPane:(TerminalTab*)pane
                       inTab:(TerminalPaneArea*)tab
                    ofWindow:(TerminalWindow*)window {
    if ((self = [super init]) != nil) {
        window_ = window;
        tab_ = tab;
        pane_ = pane;
        uniqueID_ = @(TerminalScripting::idOf(pane));
    }
    return self;
}

- (TerminalTab*)pane {
    return pane_.data();
}

- (NSNumber*)uniqueID {
    return uniqueID_;
}

- (FaifoTermTab*)container {
    return tab_ == nullptr ? nil : [[FaifoTermTab alloc] initWithTab:tab_ inWindow:window_];
}

- (NSScriptObjectSpecifier*)objectSpecifier {
    NSScriptObjectSpecifier* tab = self.container.objectSpecifier;
    return tab == nil ? nil : specifier(FaifoTermTab.class, tab, @"panes", uniqueID_);
}

- (NSString*)title {
    return pane_ == nullptr ? nil : pane_->title().toNSString();
}

- (NSString*)workingDirectory {
    return pane_ == nullptr ? nil : pane_->session().currentDirectory().toNSString();
}

- (BOOL)isBusy {
    return pane_ != nullptr && TerminalScripting::isBusy(*pane_);
}

- (NSString*)profile {
    return pane_ == nullptr ? nil : TerminalScripting::profileOf(*pane_).toNSString();
}

- (NSString*)screenText {
    return pane_ == nullptr ? nil : TerminalScripting::screenText(pane_->session()).toNSString();
}

- (NSString*)historyText {
    return pane_ == nullptr ? nil : TerminalScripting::historyText(pane_->session()).toNSString();
}

- (id)splitForScript:(NSScriptCommand*)command {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    if (scripting == nullptr || tab_ == nullptr || pane_ == nullptr)
        return nil;
    NSNumber* direction = command.evaluatedArguments[@"direction"];
    const bool down = direction.unsignedIntValue == splitDown;
    ScriptError error;
    TerminalTab* added =
        scripting->split(*tab_, *pane_, down ? Qt::Vertical : Qt::Horizontal, error);
    if (added == nullptr) {
        faifocode::refuse(command, error);
        return nil;
    }
    return [[FaifoTermPane alloc] initWithPane:added inTab:tab_ ofWindow:window_];
}

- (id)closeForScript:(NSScriptCommand*)command {
    ScriptError error;
    if (!TerminalScripting::mayClose(error))
        faifocode::refuse(command, error);
    else if (window_ != nullptr && pane_ != nullptr)
        window_->closePane(pane_);
    return nil;
}

@end

@implementation FaifoTermTab {
    QPointer<TerminalWindow> window_;
    QPointer<TerminalPaneArea> tab_;
    NSNumber* uniqueID_;
}

- (instancetype)initWithTab:(TerminalPaneArea*)tab inWindow:(TerminalWindow*)window {
    if ((self = [super init]) != nil) {
        window_ = window;
        tab_ = tab;
        uniqueID_ = @(TerminalScripting::idOf(tab));
    }
    return self;
}

- (TerminalPaneArea*)tab {
    return tab_.data();
}

- (NSNumber*)uniqueID {
    return uniqueID_;
}

- (NSScriptObjectSpecifier*)objectSpecifier {
    if (window_ == nullptr)
        return nil;
    FaifoTermWindow* window = [[FaifoTermWindow alloc] initWithWindow:window_];
    return specifier(FaifoTermWindow.class, window.objectSpecifier, @"tabs", uniqueID_);
}

- (NSString*)title {
    return window_ == nullptr || tab_ == nullptr ? nil : window_->tabTitle(tab_).toNSString();
}

- (NSString*)customTitle {
    return tab_ == nullptr ? nil : tab_->titleSettings().customTitle.toNSString();
}

- (void)setCustomTitle:(NSString*)title {
    if (tab_ == nullptr)
        return;
    faifocode::TerminalTitleSettings settings = tab_->titleSettings();
    settings.customTitle = faifocode::terminalTitleText(QString::fromNSString(title));
    tab_->setTitleSettings(settings);
}

- (NSArray<FaifoTermPane*>*)panes {
    NSMutableArray<FaifoTermPane*>* result = [NSMutableArray array];
    if (tab_ != nullptr)
        for (TerminalTab* pane : tab_->panes())
            [result addObject:[self objectFor:pane]];
    return result;
}

- (FaifoTermPane*)currentPane {
    return tab_ == nullptr ? nil : [self objectFor:tab_->focusedPane()];
}

- (FaifoTermPane*)objectFor:(TerminalTab*)pane {
    return [[FaifoTermPane alloc] initWithPane:pane inTab:tab_ ofWindow:window_];
}

- (NSString*)workingDirectory {
    return self.currentPane.workingDirectory;
}

- (BOOL)isBusy {
    return self.currentPane.isBusy;
}

- (NSString*)profile {
    return self.currentPane.profile;
}

- (NSString*)screenText {
    return self.currentPane.screenText;
}

- (NSString*)historyText {
    return self.currentPane.historyText;
}

- (id)splitForScript:(NSScriptCommand*)command {
    return [self.currentPane splitForScript:command];
}

- (id)closeForScript:(NSScriptCommand*)command {
    ScriptError error;
    if (!TerminalScripting::mayClose(error))
        faifocode::refuse(command, error);
    else if (window_ != nullptr && tab_ != nullptr)
        window_->closeTab(tab_);
    return nil;
}

@end
