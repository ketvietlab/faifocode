// The commands of FaifoTerm.sdef that do not belong to one window, tab or pane.
#import "terminal_app/scripting/ScriptingObjects.h"

#include "terminal_app/TerminalWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/scripting/ScriptingBridge.h"
#include "terminal_app/scripting/TerminalScripting.h"

using faifocode::ScriptError;
using faifocode::TerminalPaneArea;
using faifocode::TerminalScripting;
using faifocode::TerminalTab;
using faifocode::TerminalWindow;

@interface FaifoTermCreateWindowCommand : NSScriptCommand
@end
@interface FaifoTermCreateTabCommand : NSScriptCommand
@end
@interface FaifoTermDoScriptCommand : NSScriptCommand
@end
@interface FaifoTermOpenWindowGroupCommand : NSScriptCommand
@end

namespace {

// Reads "with profile" and "at folder", which Cocoa has checked against the dictionary.
TerminalScripting::Start startOf(NSScriptCommand* command) {
    TerminalScripting::Start start;
    if (NSString* profile = command.evaluatedArguments[@"profile"])
        start.profile = QString::fromNSString(profile);
    id folder = command.evaluatedArguments[@"folder"];
    if ([folder isKindOfClass:NSURL.class])
        start.folder = QString::fromNSString([folder path]);
    else if (folder != nil)
        start.folder = QString::fromNSString(folder);
    return start;
}

FaifoTermTab* tabOf(TerminalWindow* window) {
    return [[FaifoTermTab alloc] initWithTab:window->currentPanes() inWindow:window];
}

// Answers a command: `result`, or `error` when there is none.
id answer(NSScriptCommand* command, id result, const ScriptError& error) {
    if (result == nil)
        faifocode::refuse(command, error);
    return result;
}

} // namespace

@implementation FaifoTermCreateWindowCommand
- (id)performDefaultImplementation {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    if (scripting == nullptr)
        return nil;
    ScriptError error;
    TerminalWindow* window = scripting->createWindow(startOf(self), error);
    return answer(self, window == nullptr ? nil : [[FaifoTermWindow alloc] initWithWindow:window],
                  error);
}
@end

@implementation FaifoTermCreateTabCommand
- (id)performDefaultImplementation {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    if (scripting == nullptr)
        return nil;
    ScriptError error{ScriptError::wrongType,
                      QStringLiteral("“create tab” opens a tab in one window.")};
    id chosen = self.evaluatedArguments[@"window"];
    if (chosen == nil)
        chosen = [NSApp faifoTermWindows].firstObject;
    if (chosen == nil) {
        TerminalWindow* opened = scripting->createWindow(startOf(self), error);
        return answer(self, opened == nullptr ? nil : tabOf(opened), error);
    }
    TerminalWindow* window =
        [chosen isKindOfClass:FaifoTermWindow.class] ? ((FaifoTermWindow*)chosen).window : nullptr;
    TerminalPaneArea* tab =
        window == nullptr ? nullptr : scripting->createTab(*window, startOf(self), error);
    return answer(
        self, tab == nullptr ? nil : [[FaifoTermTab alloc] initWithTab:tab inWindow:window], error);
}
@end

@implementation FaifoTermDoScriptCommand
- (id)performDefaultImplementation {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    if (scripting == nullptr)
        return nil;
    const QString text = QString::fromNSString(self.directParameter);
    ScriptError error{ScriptError::wrongType,
                      QStringLiteral("“do script” types in one tab, pane or window.")};
    id where = self.evaluatedArguments[@"target"];
    if (where == nil) {
        TerminalWindow* window = scripting->run(text, error);
        return answer(self, window == nullptr ? nil : tabOf(window), error);
    }
    FaifoTermTab* tab = nil;
    TerminalTab* pane = nullptr;
    if ([where isKindOfClass:FaifoTermPane.class]) {
        pane = [where pane];
        tab = [where container];
    } else {
        tab = [where isKindOfClass:FaifoTermWindow.class] ? [where currentTab]
              : [where isKindOfClass:FaifoTermTab.class]  ? where
                                                          : nil;
        if (TerminalPaneArea* panes = [tab tab])
            pane = panes->focusedPane();
    }
    const bool typed = pane != nullptr && scripting->run(text, *pane, error);
    return answer(self, typed ? tab : nil, error);
}
@end

@implementation FaifoTermOpenWindowGroupCommand
- (id)performDefaultImplementation {
    const TerminalScripting* scripting = faifocode::scriptingTarget();
    ScriptError error;
    if (scripting != nullptr &&
        !scripting->openGroup(QString::fromNSString(self.directParameter), error))
        faifocode::refuse(self, error);
    return nil;
}
@end
