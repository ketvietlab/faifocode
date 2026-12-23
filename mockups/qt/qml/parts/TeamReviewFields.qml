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
// verdict and the comment's link. Two cells of the form's grid.
TeamFieldGrid {
    id: fields
    property string language: "en"
    function copy(source) { return Mock.teamText(language, source) }

    // 1 to 5.
    property int rounds: 2
    // "board" or "pull_request".
    property string place: "board"
    // Shown under both in the team's settings: when a change applies.
    property string note: ""

    most: 2

    TeamField {
        objectName: "teamReviewPasses"
        Layout.preferredWidth: fields.span(1)
        Layout.alignment: Qt.AlignTop
        label: fields.copy("Max review passes per PR")
        help: fields.copy("After pass %1, the leader decides.").arg(fields.rounds)
        moreName: fields.copy("About review passes")
        more: fields.rounds === 1
              ? fields.copy("Findings in the only pass go to the leader, who decides.")
              : fields.copy("Findings go back to the developer until pass ") + fields.rounds
                + fields.copy("; findings in pass ") + fields.rounds + fields.copy(" go to the leader, who decides.")
        TeamFitSelect {
            objectName: "teamReviewRounds"
            Accessible.name: fields.copy("Max review passes per PR")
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
}
