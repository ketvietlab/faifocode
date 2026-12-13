import QtQuick
import Faifo as Kit

// Conversation-wide actions offered by a right-click anywhere in the transcript. On a link the
// menu is the link's own: open and copy a web address; open, reveal and copy a file's path.
Kit.FaifoMenu {
    id: menu
    objectName: "transcriptContextMenu"
    required property var host

    // The text item holding the reader's selection when the menu opened, if any.
    property var selectionItem: null
    property string fileTarget: ""
    // The link under the pointer, as the message wrote it, and the turn that recorded it.
    property string linkHref: ""
    property var linkCursor: 0
    readonly property bool hasLink: menu.linkHref.length > 0
    readonly property bool webLink: /^(https?|mailto):/i.test(menu.linkHref)
    readonly property var conversation: {
        const conversations = host.conversations || [];
        for (let i = 0; i < conversations.length; ++i) {
            if (conversations[i].active)
                return conversations[i];
        }
        return null;
    }
    property alias forkItem: forkConversationItem
    property alias copyConversationItem: copyConversationItem
    signal copyConversationRequested
    component Entry: Kit.FaifoMenuItem {}

    Entry {
        objectName: "openTranscriptLinkMenuItem"
        text: "Open Link"
        visible: menu.webLink
        height: visible ? implicitHeight : 0
        onTriggered: menu.host.openTranscriptFileLink(menu.linkHref, 0)
    }
    Entry {
        objectName: "copyTranscriptLinkMenuItem"
        text: "Copy Link"
        visible: menu.webLink
        height: visible ? implicitHeight : 0
        onTriggered: menu.host.copyText(menu.linkHref)
    }
    Entry {
        objectName: "openTranscriptFileMenuItem"
        text: "Open File"
        visible: menu.hasLink && !menu.webLink
        height: visible ? implicitHeight : 0
        onTriggered: menu.host.openTranscriptFileLink(menu.linkHref, menu.linkCursor)
    }
    Entry {
        objectName: "revealTranscriptFileMenuItem"
        text: menu.host.revealFileActionText()
        visible: menu.fileTarget.length > 0
        height: visible ? implicitHeight : 0
        onTriggered: menu.host.revealFile(menu.fileTarget)
    }
    Entry {
        objectName: "copyTranscriptFilePathMenuItem"
        text: "Copy Path"
        visible: menu.hasLink && !menu.webLink
        height: visible ? implicitHeight : 0
        onTriggered: menu.host.copyText(menu.fileTarget.length > 0 ? menu.fileTarget : menu.host.absoluteFilePath(menu.linkHref))
    }
    Entry {
        objectName: "copyTranscriptSelectionMenuItem"
        text: "Copy"
        visible: !menu.hasLink
        height: visible ? implicitHeight : 0
        enabled: !!menu.selectionItem && menu.selectionItem.selectedText.length > 0
        onTriggered: menu.host.copySelectedText(menu.selectionItem.selectedText)
    }
    Entry {
        id: copyConversationItem
        objectName: "copyTranscriptConversationMenuItem"
        text: menu.host.historyState.copying ? "Cancel copying conversation" : menu.host.sessionRunning ? "Copy loaded conversation" : "Copy conversation"
        visible: !menu.hasLink
        height: visible ? implicitHeight : 0
        onTriggered: menu.copyConversationRequested()
    }
    Kit.FaifoMenuSeparator {
        visible: !menu.hasLink
        height: visible ? implicitHeight : 0
    }
    Entry {
        id: forkConversationItem
        objectName: "forkTranscriptConversationMenuItem"
        text: "Fork this conversation"
        visible: !menu.hasLink
        height: visible ? implicitHeight : 0
        enabled: menu.conversation !== null && menu.conversation.forkable === true
        onTriggered: {
            const id = menu.conversation ? menu.conversation.id : "";
            Qt.callLater(function () {
                menu.host.requestForkConversation(id);
            });
        }
    }
}
