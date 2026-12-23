// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native

// T-40: how a team reviews, in New team and in the team's Review settings. The review passes
// a pull request gets before the leader decides on findings left (one to five, two by default:
// the count is per PR and counts every reviewer's pass), and where the review is written: on
// the board, or as a review comment on the task's pull request with the board keeping the
// verdict and the comment's link. Two cells of the form's grid, and under them whether the
// developer's fixes of minor findings need another pass, in the words of the app's Review dialog.
TeamFieldGrid {
    id: fields
    property string language: "en"
    function copy(source) { return Mock.teamText(language, source) }

    // 1 to 5.
    property int rounds: 2
    // "board" or "pull_request".
    property string place: "board"
    // Whether p2 and nit findings are fixed without another pass. The owner sets it on opening.
    property alias developerFixesMinor: minor.checked
    // Shown under both in the team's settings: when a change applies.
    property string note: ""

    most: 2

    TeamField {
        objectName: "teamReviewPasses"
        Layout.preferredWidth: fields.span(1)
        Layout.alignment: Qt.AlignTop
        label: fields.copy("Review passes per PR")
        help: fields.copy("After pass %1, the leader decides.").arg(fields.rounds)
        moreName: fields.copy("About review passes")
        more: fields.rounds === 1
              ? fields.copy("Findings in the only pass go to the leader, who decides.")
              : fields.copy("Findings go back to the developer until pass ") + fields.rounds
                + fields.copy("; findings in pass ") + fields.rounds + fields.copy(" go to the leader, who decides.")
        TeamFitSelect {
            objectName: "teamReviewRounds"
            Accessible.name: fields.copy("Review passes per PR")
            model: ["1", "2", "3", "4", "5"]
            currentIndex: Math.max(0, Math.min(4, fields.rounds - 1))
            onActivated: index => fields.rounds = index + 1
        }
    }
    TeamField {
        Layout.preferredWidth: fields.span(1)
        Layout.alignment: Qt.AlignTop
        label: fields.copy("Review on")
        help: fields.place === "pull_request"
              ? fields.copy("Findings become a PR comment; the board keeps the verdict and link. Without a PR, they stay on the board.")
              : fields.copy("Findings stay on the task.")
        TeamSegments {
            objectName: "teamReviewPlace"
            Accessible.name: fields.copy("Review on")
            options: [fields.copy("Board"), fields.copy("Pull request")]
            chosen: fields.place === "pull_request" ? 1 : 0
            onActivated: index => fields.place = index === 1 ? "pull_request" : "board"
        }
    }
    Text {
        visible: fields.note !== ""
        Layout.columnSpan: fields.cells(2)
        Layout.preferredWidth: fields.span(2)
        text: fields.note
        wrapMode: Text.WordWrap
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: fields.px(12)
    }
    Column {
        objectName: "teamReviewMinorRow"
        Layout.columnSpan: fields.cells(2)
        Layout.preferredWidth: fields.span(2)
        Layout.alignment: Qt.AlignTop
        spacing: minor.recipe.helpGap
        // New team's other checkboxes have no label, so only the settings show it.
        Text {
            objectName: "teamFieldLabel"
            visible: fields.note !== ""
            width: parent.width
            text: fields.copy("Minor findings")
            wrapMode: Text.WordWrap
            color: minor.recipe.label
            font.family: FaifoTheme.fontFamily
            font.pixelSize: minor.recipe.labelPixels
        }
        TeamCheck {
            id: minor
            boxName: "teamReviewDeveloperFixesMinor"
            width: parent.width
            checked: true
            text: fields.copy("Developers fix p2 findings without another pass")
            description: fields.copy("When a review finds only p2 or nit findings, the developer fixes them, checks the work again and the task is ready to merge. Any p0 or p1 finding still goes back to the reviewer.")
        }
    }
}
