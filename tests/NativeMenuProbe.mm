#include "NativeMenuProbe.h"

#import <AppKit/AppKit.h>

namespace {
void collect(NSMenu* menu, const QString& prefix, QStringList& entries) {
    [menu update];
    for (NSMenuItem* item in menu.itemArray) {
        if (item.isSeparatorItem || item.isHidden)
            continue;
        const QString path = prefix + QString::fromNSString(item.title);
        entries.append(path);
        if (item.submenu != nil)
            collect(item.submenu, path + QStringLiteral(" > "), entries);
    }
}
} // namespace

QStringList nativeMenuEntries() {
    QStringList entries;
    collect(NSApp.mainMenu, {}, entries);
    return entries;
}

bool nativeMenuPressCommand(const char key) {
    NSString* characters = [NSString stringWithFormat:@"%c", key];
    NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                      location:NSZeroPoint
                                 modifierFlags:NSEventModifierFlagCommand
                                     timestamp:0
                                  windowNumber:NSApp.keyWindow.windowNumber
                                       context:nil
                                    characters:characters
                   charactersIgnoringModifiers:characters
                                     isARepeat:NO
                                       keyCode:0];
    return [NSApp.mainMenu performKeyEquivalent:event];
}
