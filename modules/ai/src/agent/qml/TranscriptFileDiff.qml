import Faifo
import QtQuick
import Faifo as Kit

// A file's changes under its open step, as the mock's expanded edit draws them with the kit's
// diff lines. A created or deleted file's diff is its content. The lines are bounded, so a
// large rewrite never builds thousands of rows; the diff viewer is always a click away. The code
// is coloured in the language its file name gives, when the kit knows that language.
Column {
    id: fileDiff
    required property string diff
    required property string operation
    required property string path
    required property var host
    property var resourceEventCursor: 0
    readonly property int lineLimit: 400
    // The fence language for the kit's syntax colours: the extension, with a few aliases.
    readonly property string language: {
        const name = path.split("/").pop().toLowerCase();
        if (name === "cmakelists.txt")
            return "cmake";
        const dot = name.lastIndexOf(".");
        if (dot <= 0)
            return "";
        const extension = name.slice(dot + 1);
        const aliases = { mjs: "js", cjs: "js", mts: "ts", cts: "ts", hh: "cpp", hxx: "cpp",
                          ipp: "cpp", inl: "cpp", m: "objc", mm: "objc", kts: "kt", pyw: "py" };
        return aliases[extension] || extension;
    }
    readonly property var allLines: {
        if (diff.length === 0)
            return [];
        if (operation === "Created" || operation === "Deleted") {
            const kind = operation === "Created" ? "add" : "remove";
            const content = diff.endsWith("\n") ? diff.slice(0, -1) : diff;
            return content.split("\n").map((text, index) => ({ kind: kind, number: index + 1, text: text }));
        }
        return diffLines.parseUnified(diff);
    }

    objectName: "transcriptFileDiff"
    spacing: FaifoTheme.px(6, FaifoTheme.zoom)
    visible: allLines.length > 0

    Kit.FaifoDiffView {
        id: diffLines
        objectName: "transcriptFileDiffLines"
        width: parent.width
        clip: true
        lines: fileDiff.allLines.slice(0, fileDiff.lineLimit)
        language: fileDiff.language
    }
    Kit.FaifoButton {
        id: fullDiff
        objectName: "transcriptFullDiff"
        variant: Kit.FaifoTheme.ButtonVariant.Ghost
        controlSize: Kit.FaifoTheme.ControlSize.Small
        text: fileDiff.allLines.length > fileDiff.lineLimit ? (fileDiff.allLines.length - fileDiff.lineLimit) + " more lines · Open the full diff" : "Open in the diff viewer"
        Accessible.name: text
        padding: FaifoTheme.px(6, FaifoTheme.zoom)
        contentItem: Text {
            text: fullDiff.text
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
        }
        background: Rectangle {
            color: fullDiff.hovered ? FaifoTheme.t.interactiveHover : "transparent"
            border.color: fullDiff.activeFocus ? FaifoTheme.t.colorFocus : FaifoTheme.t.panelBorder
            radius: FaifoTheme.px(4, FaifoTheme.zoom)
        }
        onClicked: fileDiff.host.requestFileDiff(fileDiff.path, fileDiff.resourceEventCursor || 0)
    }
}
