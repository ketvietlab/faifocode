#pragma once

#import <Cocoa/Cocoa.h>

#include <QPointer>

namespace faifocode {
class TerminalPaneArea;
class TerminalTab;
class TerminalWindow;
struct ScriptError;
} // namespace faifocode

// The classes of FaifoTerm.sdef, which names them, their properties and their methods. Cocoa makes
// a script's references from them and finds the objects again by id, so each call gets new ones.
// One whose window, tab or pane is gone answers nothing.

@class FaifoTermTab;
@class FaifoTermWindow;

@interface NSApplication (FaifoTermScripting)
- (NSArray<FaifoTermWindow*>*)faifoTermWindows; // The front one first.
@end

@interface FaifoTermWindow : NSObject
- (instancetype)initWithWindow:(faifocode::TerminalWindow*)window;
- (faifocode::TerminalWindow*)window;
- (FaifoTermTab*)currentTab;
@end

@interface FaifoTermTab : NSObject
- (instancetype)initWithTab:(faifocode::TerminalPaneArea*)tab
                   inWindow:(faifocode::TerminalWindow*)window;
- (faifocode::TerminalPaneArea*)tab;
@end

@interface FaifoTermPane : NSObject
- (instancetype)initWithPane:(faifocode::TerminalTab*)pane
                       inTab:(faifocode::TerminalPaneArea*)tab
                    ofWindow:(faifocode::TerminalWindow*)window;
- (faifocode::TerminalTab*)pane;
- (FaifoTermTab*)container;
@end

namespace faifocode {

// The script gets `error` as the command's error.
void refuse(NSScriptCommand* command, const ScriptError& error);

} // namespace faifocode
