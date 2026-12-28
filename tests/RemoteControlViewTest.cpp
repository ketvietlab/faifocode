#include "remote/RemoteControlView.h"
#include "FakeRelayLink.h"
#include "control/ControlV2Client.h"
#include "daemon/FakeSshLink.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxMachinesSection.h"
#include "remote/RemoteActivitySection.h"
#include "remote/RemoteConnectionsIntro.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"

#include "FaifoAppearance.h"
#include "FaifoAvatar.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoEmptyState.h"
#include "FaifoFieldRow.h"
#include "FaifoRecipes.h"
#include "FaifoSegmentedControl.h"

#include <QAccessible>
#include <QJsonArray>
#include <QTimeZone>

#include <QAbstractButton>
#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QGridLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace faifocode::remote {
// Signs a client in for this process only; nothing reaches the keychain.
class RemoteControlTestAccess {
  public:
    static void signIn(ControlV2Client& client) {
        client.credential_.insert(QStringLiteral("deviceId"), QStringLiteral("test-desktop"));
        // A FaifoCode Pro session: the Relay is entitled (AccountEntitlements.h).
        client.credential_.insert(QStringLiteral("entitlements"),
                                  QJsonArray{QStringLiteral("ketplus.relay")});
    }
};
} // namespace faifocode::remote

namespace faifocode {

class RemoteControlViewTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void thisComputerIsNamedForItsSystem();
    void theDesktopCaptureNamesThisComputer();
    void opensOnSignInPrompt();
    void sectionsFollowTheMock();
    void linuxPairingStaysReachableWithoutThePhoneRelay();
    void linuxMachineIconsFollowTheTheme();
    void signedOutIntroFollowsTheMockAtEveryWidth();
    void signInFormIsAnExplicitSecondaryFlow();
    void demoSignInOpensAddDeviceQr();
    void demoSignOutReturnsToSingleAction();
    void aClaimIsShownConnectingWithNothingToApproveAndAFinishedTicketIsForgotten();
    void activityWordsFollowTheAudit();
    void activityRowsAreReadableFromTheKeyboardAndScreenReaders();
    void activityDropsRepliesFromBeforeSignOut();
    void aStatusAfterTheSharedMachinesAreGoneIsShown_data();
    void aStatusAfterTheSharedMachinesAreGoneIsShown();
};

// The view reads the account, host pins and daemon socket under the daemon's data directory.
// A temporary one keeps a signed-in Mac's own account and daemon out of these tests.
namespace {
// The application's theme, as main() has it: the palette and stylesheet follow faifo::Appearance.
ThemeManager* appTheme = nullptr;

// How the screens call this computer, spelled out here so the test checks the words themselves.
#if defined(Q_OS_MACOS)
const QString thisComputerNoun = QStringLiteral("Mac");
#elif defined(Q_OS_WIN)
const QString thisComputerNoun = QStringLiteral("PC");
#else
const QString thisComputerNoun = QStringLiteral("computer");
#endif
} // namespace

void RemoteControlViewTest::initTestCase() {
    static QTemporaryDir data;
    QVERIFY(data.isValid());
    qputenv("FAIFOCODE_DAEMON_DATA_DIR", data.path().toUtf8());
    qputenv("FAIFOCODE_DAEMON_SOCKET", data.filePath(QStringLiteral("no-daemon")).toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, data.path());
    // Before any widget: a view built first keeps the palette it was polished with.
    appTheme = new ThemeManager(*qApp, qApp);
}

namespace {
// FAIFOCODE_CONNECTIONS_CAPTURE=<dir> also saves each dialog over the window in both themes,
// for the side by side with `FaifoCodeMock --screen=connections --open=pair|linux|signin`.
void captureWindow(QWidget& view, const QString& name) {
    const auto dir = qEnvironmentVariable("FAIFOCODE_CONNECTIONS_CAPTURE");
    if (dir.isEmpty() || appTheme == nullptr)
        return;
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        appTheme->previewMode(mode);
        QTest::qWait(50);
        view.window()->grab().save(QDir(dir).filePath(name + (mode == ThemeManager::Mode::Light
                                                                  ? QStringLiteral("-light.png")
                                                                  : QStringLiteral("-dark.png"))));
    }
    appTheme->cancelPreview();
    QTest::qWait(50);
}

QJsonObject auditEntry(const QString& id, const QString& kind, const QString& device,
                       const QString& result, const QDateTime& at, const QString& session = {},
                       const bool exists = true, const QString& title = {}) {
    return {{QStringLiteral("command_id"), id},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("device_id"), device},
            {QStringLiteral("device_key_version"), 1},
            {QStringLiteral("session_id"), session},
            {QStringLiteral("session_exists"), exists},
            {QStringLiteral("session_title"), title},
            {QStringLiteral("result_code"), result},
            {QStringLiteral("recorded_at"), at.toUTC().toString(Qt::ISODateWithMs)}};
}
} // namespace

void RemoteControlViewTest::activityWordsFollowTheAudit() {
    using namespace remote_activity;
    QCOMPARE(action(QStringLiteral("session.start_turn")), QStringLiteral("Sent a message"));
    QCOMPARE(action(QStringLiteral("session.create")), QStringLiteral("Started a conversation"));
    // A kind this build does not know is still named.
    QCOMPARE(action(QStringLiteral("future.kind")), QStringLiteral("Sent a future.kind request"));

    QCOMPARE(outcome(QStringLiteral("ok")).text, QStringLiteral("Done"));
    QVERIFY(outcome(QStringLiteral("ok")).reason.isEmpty());
    QCOMPARE(outcome(QStringLiteral("worktree_quota_exceeded")).reason,
             QStringLiteral("Worktree limit reached"));
    QCOMPARE(outcome(QStringLiteral("worktree_quota_exceeded")).tone, QStringLiteral("warning"));
    // A sender that did not verify is only the device it claimed to be.
    QCOMPARE(outcome(QStringLiteral("invalid_encrypted_command")).tone, QStringLiteral("danger"));
    QCOMPARE(outcome(QStringLiteral("sender_key_unavailable")).reason,
             QStringLiteral("Sender not verified"));
    QCOMPARE(outcome(QStringLiteral("branch_exists")).reason, QStringLiteral("branch_exists"));

    const QDateTime now(QDate(2026, 11, 6), QTime(15, 30), QTimeZone::LocalTime);
    QCOMPARE(when(now.addSecs(-20), now), QStringLiteral("Just now"));
    QCOMPARE(when(now.addSecs(-12 * 60), now), QStringLiteral("12 min ago"));
    QCOMPARE(when(now.addSecs(-3 * 3600), now), QStringLiteral("3 hours ago"));
    QCOMPARE(when(QDateTime(QDate(2026, 11, 5), QTime(21, 14), QTimeZone::LocalTime), now),
             QStringLiteral("Yesterday, 21:14"));
    QCOMPARE(when(QDateTime(QDate(2026, 11, 2), QTime(9, 2), QTimeZone::LocalTime), now),
             QStringLiteral("Mon, 09:02"));
    QCOMPARE(when(QDateTime(QDate(2026, 10, 28), QTime(17, 55), QTimeZone::LocalTime), now),
             QStringLiteral("28 Oct, 17:55"));

    QCOMPARE(target(auditEntry("a", "session.start_turn", "d", "ok", now, "s", true, "Fix login")),
             QStringLiteral("Fix login"));
    QCOMPARE(target(auditEntry("a", "session.delete", "d", "ok", now, "s", false)),
             QStringLiteral("Deleted conversation"));
    QCOMPARE(target(auditEntry("a", "session.rename", "d", "ok", now, "s", true, {})),
             QStringLiteral("Untitled conversation"));
    // A refused new conversation names none.
    QVERIFY(
        target(auditEntry("a", "session.create", "d", "worktree_quota_exceeded", now)).isEmpty());
    const QHash<QString, QString> names{{QStringLiteral("phone-1"), QStringLiteral("iPhone 16")}};
    QCOMPARE(device(auditEntry("a", "k", "phone-1", "ok", now), names),
             QStringLiteral("iPhone 16"));
    QCOMPARE(device(auditEntry("a", "k", "phone-9", "ok", now), names),
             QStringLiteral("Unknown device"));
}

void RemoteControlViewTest::activityRowsAreReadableFromTheKeyboardAndScreenReaders() {
    RemoteActivitySection section(nullptr);
    section.setDeviceNames({{QStringLiteral("phone-1"), QStringLiteral("iPhone 16")}});
    section.resize(900, 600);
    section.show();
    const auto rows = [&section] {
        QList<QFrame*> found;
        for (QFrame* frame : section.findChildren<QFrame*>()) {
            if (frame->property("remoteRole").toString() == QStringLiteral("activityRow"))
                found.append(frame);
        }
        return found;
    };
    auto* showAll = section.findChild<QAbstractButton*>(QStringLiteral("remoteActivityShowAll"));
    QVERIFY(showAll);

    section.render({});
    QTest::qWait(1);
    QVERIFY(section.findChild<QLabel*>(QStringLiteral("remoteActivityEmpty")));
    QVERIFY(!showAll->isVisible());

    const QDateTime now = QDateTime::currentDateTimeUtc();
    QJsonArray entries;
    entries.append(auditEntry("c0", "session.create", "phone-1", "worktree_quota_exceeded",
                              now.addSecs(-120)));
    for (int index = 1; index < 7; ++index)
        entries.append(auditEntry(QStringLiteral("c%1").arg(index), "session.start_turn", "phone-1",
                                  "ok", now.addSecs(-120 - index * 600), "session-1", true,
                                  QStringLiteral("A conversation title long enough to be cut "
                                                 "short in a narrow window %1")
                                      .arg(index)));
    section.render(entries);
    QTest::qWait(1);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const QList<QFrame*> shown = rows();
    // The newest five; the sixth entry asked for says there are more.
    QCOMPARE(shown.size(), RemoteActivitySection::shownRows);
    QVERIFY(showAll->isVisible());

    QFrame* first = shown.first();
    QCOMPARE(first->accessibleName(),
             QStringLiteral("Started a conversation, 2 min ago. Refused: Worktree limit reached. "
                            "iPhone 16."));
    QVERIFY(first->focusPolicy() & Qt::TabFocus);
    QAccessibleInterface* item = QAccessible::queryAccessibleInterface(first);
    QVERIFY(item);
    QCOMPARE(item->role(), QAccessible::ListItem);
    QAccessibleInterface* list =
        QAccessible::queryAccessibleInterface(section.findChild<QFrame*>("remoteActivityPanel"));
    QVERIFY(list);
    QCOMPARE(list->role(), QAccessible::List);

    // The arrow keys move between rows.
    first->setFocus(Qt::TabFocusReason);
    QTest::keyClick(first, Qt::Key_Down);
    QCOMPARE(QApplication::focusWidget(), shown.at(1));

    // Cut short, a row offers its whole entry; whole, it needs no tooltip.
    QFrame* second = shown.at(1);
    QVERIFY(second->toolTip().isEmpty());
    section.resize(360, 600);
    QTest::qWait(1);
    QApplication::processEvents();
    QCOMPARE(second->toolTip(), second->accessibleName());
    QVERIFY(second->accessibleName().contains(QStringLiteral("narrow window 1.")));

    // A refresh rebuilds the rows but keeps the one being read focused...
    const auto focusedCommand = [] {
        QWidget* focused = QApplication::focusWidget();
        return focused ? focused->property("remoteCommandId").toString() : QString();
    };
    second->setFocus(Qt::TabFocusReason);
    section.render(entries);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(focusedCommand(), QStringLiteral("c1"));
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
    QCOMPARE(focusedCommand(), QStringLiteral("c2"));
    // ...or, when its entry is gone, the row now in its place.
    QJsonArray without = entries;
    without.removeAt(2);
    section.render(without);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(focusedCommand(), QStringLiteral("c3"));
    // A new request arriving above it does not move focus off the entry.
    QJsonArray newer{auditEntry("c-new", "session.interrupt", "phone-1", "ok", now)};
    for (const QJsonValue& entry : std::as_const(without))
        newer.append(entry);
    section.render(newer);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(focusedCommand(), QStringLiteral("c3"));
}

void RemoteControlViewTest::activityDropsRepliesFromBeforeSignOut() {
    RemoteActivitySection section(nullptr);
    section.setDeviceNames({{QStringLiteral("phone-1"), QStringLiteral("iPhone 16")}});
    const auto shownRows = [&section] {
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        int count = 0;
        for (QFrame* frame : section.findChildren<QFrame*>())
            count += frame->property("remoteRole").toString() == QStringLiteral("activityRow");
        return count;
    };
    const QJsonObject reply{
        {QStringLiteral("entries"), QJsonArray{auditEntry("c0", "session.start_turn", "phone-1",
                                                          "ok", QDateTime::currentDateTimeUtc())}}};

    // A request is outstanding when the account signs out.
    section.requestInFlight_ = true;
    const quint64 beforeSignOut = section.generation_;
    section.clear();
    QVERIFY(!section.requestInFlight_);
    QVERIFY(section.names_.isEmpty());
    section.received(beforeSignOut, reply, {});
    QCOMPARE(shownRows(), 0);
    QVERIFY(section.entries_.isEmpty());

    // The next account's own reply is shown.
    section.received(section.generation_, reply, {});
    QCOMPARE(shownRows(), 1);
}

// ADR "Pairing without a second approval": the daemon approves the claim, the dialog only shows it.
void RemoteControlViewTest::
    aClaimIsShownConnectingWithNothingToApproveAndAFinishedTicketIsForgotten() {
    RemoteControlView view;
    const QJsonObject claimed{
        {QStringLiteral("status"), QStringLiteral("claimed")},
        {QStringLiteral("claimDigest"), QStringLiteral("digest")},
        {QStringLiteral("claimedDevice"),
         QJsonObject{{QStringLiteral("displayName"), QStringLiteral("Phone")}}}};
    const auto approvable = [&view] {
        return view.approveButton_->property("pairAction").toString() == QStringLiteral("approve");
    };
    view.ticketId_ = QStringLiteral("ticket");
    view.pairingCode_->setText(QStringLiteral("ketplus://pair?ticket=t&secret=s"));
    view.showPairing({{QStringLiteral("status"), QStringLiteral("open")},
                      {QStringLiteral("expiresAt"),
                       QDateTime::currentDateTimeUtc().addSecs(125).toString(Qt::ISODateWithMs)}});
    QVERIFY(view.pairingTimer_->text().startsWith(QStringLiteral("Code expires in 2:0")));

    // A claim the daemon could not verify (no code) is not shown as connecting.
    view.showPairing(claimed);
    QVERIFY(!approvable());
    QVERIFY(view.pairingDialogTitle_->text() != QStringLiteral("Connecting device"));
    QVERIFY(view.pairingCode_->text().isEmpty());

    view.ticketId_.clear(); // nothing to revoke
    view.closePairing();
    view.ticketId_ = QStringLiteral("next");
    view.showPairing(claimed, QStringLiteral("ABC123"));
    QCOMPARE(view.pairingDialogTitle_->text(), QStringLiteral("Connecting device"));
    QVERIFY(!approvable());
    QVERIFY(view.deviceClaim_->text().contains(QStringLiteral("Phone")));
    QVERIFY(!view.deviceClaim_->text().contains(QStringLiteral("Account")));
    QVERIFY(view.pairingNotice_->isHidden());

    // A refused approval says so and offers a new code; the next good answer clears it.
    view.showPairing(claimed, QStringLiteral("ABC123"), QStringLiteral("pairing_claim_mismatch"));
    QVERIFY(!view.pairingNotice_->isHidden());
    QVERIFY(view.pairingNotice_->text().contains(QStringLiteral("pairing_claim_mismatch")));
    QVERIFY(!view.approveButton_->isHidden());
    QCOMPARE(view.approveButton_->property("pairAction").toString(), QStringLiteral("retry"));
    view.showPairing(claimed, QStringLiteral("ABC123"));
    QVERIFY(view.pairingNotice_->isHidden());
    QVERIFY(view.approveButton_->isHidden());

    view.pairingCode_->setText(QStringLiteral("ketplus://pair?ticket=t&secret=s"));
    // The relay keeps the claim's digest on a finished ticket.
    view.showPairing({{QStringLiteral("status"), QStringLiteral("revoked")},
                      {QStringLiteral("claimDigest"), QStringLiteral("digest")}});
    QCOMPARE(view.pairingDialogTitle_->text(), QStringLiteral("Pairing cancelled"));
    QVERIFY(view.pairingCode_->text().isEmpty());
    view.showPairing({{QStringLiteral("status"), QStringLiteral("expired")},
                      {QStringLiteral("claimDigest"), QStringLiteral("digest")}});
    QCOMPARE(view.pairingDialogTitle_->text(), QStringLiteral("Pairing code expired"));

    view.pairingCode_->setText(QStringLiteral("ketplus://pair?ticket=t&secret=s"));
    view.ticketId_.clear(); // nothing to revoke
    view.closePairing();
    QVERIFY(view.pairingCode_->text().isEmpty());
}

void RemoteControlViewTest::sectionsFollowTheMock() {
    RemoteControlView view;
    view.resize(840, 720);
    view.show();
    QStringList titles;
    for (auto* label : view.findChildren<QLabel*>())
        if (label->property("remoteRole").toString() == QStringLiteral("sectionTitle"))
            titles.append(label->text());
    QVERIFY(titles.contains(QStringLiteral("Phones & tablets")));
    QVERIFY(titles.contains(QStringLiteral("Linux machines")));
    QVERIFY(!titles.contains(QStringLiteral("Your devices")));

    // Linux machines read "N trusted", and the page's Add menu starts pairing.
    auto* linux = view.findChild<QWidget*>(QStringLiteral("linuxMachinesSection"));
    QVERIFY(linux);
    QCOMPARE(linux->findChild<QLabel*>(QStringLiteral("linuxMachinesCount"))->text(),
             QStringLiteral("0 trusted"));
    for (auto* button : linux->findChildren<QAbstractButton*>())
        QVERIFY2(!button->text().contains(QStringLiteral("Connect Linux machine")),
                 qPrintable(button->text()));
    // The account and history close the page, below Linux machines.
    auto* footer = view.findChild<QWidget*>(QStringLiteral("remoteLinkedFooter"));
    QVERIFY(footer);
    auto* column = linux->parentWidget();
    QCOMPARE(column->objectName(), QStringLiteral("linuxMachinesColumn"));
    auto* body = column->parentWidget();
    QCOMPARE(footer->parentWidget(), body);
    QVERIFY(body->layout()->indexOf(footer) > body->layout()->indexOf(column));
    QVERIFY(footer->isAncestorOf(view.findChild<QWidget*>(QStringLiteral("remoteAccountStrip"))));

    // The strip names the account the daemon reports, never a fixture (ADR 0109).
    const auto text = [&view](const char* name) {
        return view.findChild<QLabel*>(QLatin1String(name))->text();
    };
    QSignalSpy accounts(&view, &faifocode::RemoteControlView::accountChanged);
    view.applyStatus({{QStringLiteral("configured"), true},
                      {QStringLiteral("account"),
                       QJsonObject{{QStringLiteral("display_name"), QStringLiteral("Minh Tran")},
                                   {QStringLiteral("username"), QStringLiteral("minh")}}}});
    QCOMPARE(text("remoteAccountName"), QStringLiteral("Minh Tran"));
    QCOMPARE(accounts.constLast().at(0).toString(), QStringLiteral("Minh Tran")); // the sidebar
    QCOMPARE(text("remoteAccountMeta"), QStringLiteral("minh · FaifoCode"));
    QCOMPARE(view.findChild<faifo::Avatar*>(QStringLiteral("remoteAccountAvatar"))->initials(),
             QStringLiteral("MT"));
    // A name that looks like markup is shown as typed.
    view.applyStatus({{QStringLiteral("configured"), true},
                      {QStringLiteral("account"),
                       QJsonObject{{QStringLiteral("display_name"), QStringLiteral("<b>Lan</b>")},
                                   {QStringLiteral("username"), QStringLiteral("<i>lan</i>")}}}});
    for (const char* name : {"remoteAccountName", "remoteAccountMeta"})
        QCOMPARE(view.findChild<QLabel*>(QLatin1String(name))->textFormat(), Qt::PlainText);
    QCOMPARE(text("remoteAccountName"), QStringLiteral("<b>Lan</b>"));
    // An enrollment from before the daemon kept the name.
    view.applyStatus({{QStringLiteral("configured"), true}});
    QCOMPARE(text("remoteAccountName"), QStringLiteral("Signed in"));
    QCOMPARE(accounts.constLast().at(0).toString(), QString()); // the sidebar keeps "FaifoCode"
    view.applyStatus({{QStringLiteral("configured"), false},
                      {QStringLiteral("account"),
                       QJsonObject{{QStringLiteral("display_name"), QStringLiteral("Stale")}}}});
    QCOMPARE(accounts.constLast().at(0).toString(), QString());
    view.applyStatus({{QStringLiteral("configured"), true}});
    QVERIFY(view.findChild<faifo::Avatar*>(QStringLiteral("remoteAccountAvatar"))->isHidden());
    for (auto* label : view.findChildren<QLabel*>())
        QVERIFY2(!label->text().contains(QStringLiteral("example.test")),
                 qPrintable(label->text()));
}

void RemoteControlViewTest::linuxPairingStaysReachableWithoutThePhoneRelay() {
    RemoteControlView view;
    view.resize(840, 720);
    view.show();
    auto* linux = view.linuxMachines_;
    remote::RemoteControlTestAccess::signIn(*linux->machines()->client_);
    linux->machines()->syncEntitlement();
    linux->render();
    const auto connectButton = [linux] {
        return linux->findChild<QAbstractButton*>(QStringLiteral("linuxMachinesConnect"));
    };

    // This Mac's relay is not linked: the page has no Add menu, so the section offers its own.
    view.applyStatus({{QStringLiteral("configured"), false}});
    QVERIFY(!view.pageHeader_->isVisible());
    // A widget added to a shown layout becomes visible on the next event loop pass.
    QTRY_VERIFY(connectButton() && connectButton()->isVisible());
    QTest::mouseClick(connectButton(), Qt::LeftButton);
    // The card covers the window it opened in, as the mock's modal does (#422).
    auto* pairing = view.findChild<faifo::Dialog*>(QStringLiteral("linuxPairingDialog"));
    QVERIFY(pairing && pairing->isOpen());
    QCOMPARE(pairing->parentWidget(), view.window());
    QCOMPARE(pairing->title(), QStringLiteral("Connect a Linux machine"));
    // The link field sits in the kit's field row, as the mock's dialog.
    auto* pairingRow = pairing->findChild<faifo::FieldRow*>(QStringLiteral("linuxPairingRow"));
    QVERIFY(pairingRow);
    QCOMPARE(pairingRow->control()->objectName(), QStringLiteral("linuxPairingLink"));
    // The feedback line takes no room until there is something to say.
    auto* pairingFeedback = pairing->findChild<QLabel*>(QStringLiteral("linuxPairingFeedback"));
    QVERIFY(pairingFeedback && pairingFeedback->isHidden());
    QCOMPARE(pairing->card()->width(), 500); // the mock's dialog width
    captureWindow(view, QStringLiteral("linux-pairing"));
    // No Check link or approval buttons: Enter (or a pasted link) pairs.
    for (auto* button : pairing->findChildren<QAbstractButton*>())
        QVERIFY(button->text() != QStringLiteral("Check link") &&
                button->text() != QStringLiteral("Check approval"));
    emit qobject_cast<QLineEdit*>(pairingRow->control())->returnPressed();
    QVERIFY(!pairingFeedback->isHidden());
    QVERIFY(pairingFeedback->text().contains(QStringLiteral("pairing link")));
    pairing->reject();
    QTRY_VERIFY(!view.findChild<faifo::Dialog*>(QStringLiteral("linuxPairingDialog")));

    // Linked but offline: phones wait for the relay, Linux pairing does not.
    view.applyStatus({{QStringLiteral("configured"), true},
                      {QStringLiteral("last_error"), QStringLiteral("Relay unreachable")}});
    QVERIFY(!connectButton());
    auto* add = view.pairButton_;
    QVERIFY(add->isVisible() && add->isEnabled());
    bool checked = false;
    QTimer::singleShot(0, add, [add, &checked] {
        auto* menu = add->findChild<QMenu*>();
        QVERIFY(menu && menu->isVisible());
        const auto actions = menu->actions();
        QCOMPARE(actions.size(), 2);
        QCOMPARE(actions.at(0)->text(), QStringLiteral("Pair a phone or tablet"));
        QVERIFY(!actions.at(0)->isEnabled());
        QCOMPARE(actions.at(1)->text(), QStringLiteral("Connect a Linux machine"));
        QVERIFY(actions.at(1)->isEnabled());
        checked = true;
        menu->close();
    });
    QTest::mouseClick(add, Qt::LeftButton);
    QVERIFY(checked);

    // An engine without TLS says so, and that sessions go on: nothing here can repair it.
    const auto says = [&view](const QString& text) {
        const auto labels = view.findChildren<QLabel*>();
        return std::any_of(labels.cbegin(), labels.cend(), [&text](const QLabel* label) {
            return !label->isHidden() && label->text().contains(text);
        });
    };
    const QString noTls = QStringLiteral("FaifoEngine cannot make secure connections");
    QVERIFY(!says(noTls));
    view.applyStatus({{QStringLiteral("configured"), true},
                      {QStringLiteral("tls_unavailable"), true},
                      {QStringLiteral("last_error"), QStringLiteral("unavailable")}});
    QVERIFY(says(noTls));
    QVERIFY(says(QStringLiteral("Your local sessions keep running")));
    view.applyStatus({{QStringLiteral("configured"), true}, {QStringLiteral("online"), true}});
    QVERIFY(!says(noTls));

    // Refused names leave the machine online, with the reason.
    const QString refused = QStringLiteral("Readable names are not sent");
    view.applyStatus(
        {{QStringLiteral("configured"), true}, {QStringLiteral("names_refused"), true}});
    QVERIFY(says(refused));
    view.applyStatus({{QStringLiteral("configured"), true}});
    QVERIFY(!says(refused));
}

void RemoteControlViewTest::linuxMachineIconsFollowTheTheme() {
    auto& appearance = faifo::Appearance::instance();
    appearance.setMode(faifo::Appearance::Mode::Light);
    LinuxMachinesSection section;
    section.resize(640, 320);
    section.show();
    remote::RemoteControlTestAccess::signIn(*section.machines()->client_);
    section.model()->setRelayMachines({{QStringLiteral("build-box"), {}, {}, {}}});
    // The darkest drawn pixel of the row's terminal icon (an 18 px glyph has no fully opaque one).
    const auto iconInk = [&section] {
        auto* row = section.findChild<QFrame*>(QStringLiteral("linuxMachineRow"));
        QLabel* icon = nullptr;
        for (auto* label : row ? row->findChildren<QLabel*>() : QList<QLabel*>{})
            if (!label->pixmap().isNull())
                icon = label;
        if (!icon)
            return QColor();
        const QImage image = icon->pixmap().toImage();
        QColor ink;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const QColor pixel = image.pixelColor(x, y);
                if (pixel.alpha() >= 160 && (!ink.isValid() || pixel.lightness() < ink.lightness()))
                    ink = pixel;
            }
        return ink;
    };
    const QColor light = iconInk();
    QVERIFY(light.isValid());
    QVERIFY2(light.lightness() < 128, qPrintable(light.name()));
    appearance.setMode(faifo::Appearance::Mode::Dark);
    const QColor dark = iconInk();
    QVERIFY(dark.isValid());
    QVERIFY2(dark.lightness() > 128, qPrintable(dark.name()));
    appearance.setMode(faifo::Appearance::Mode::Light);
}

void RemoteControlViewTest::thisComputerIsNamedForItsSystem() {
    RemoteControlView view;
    auto* steps = view.findChild<QLabel*>(QStringLiteral("remotePairingSteps"));
    QVERIFY(steps);
    QCOMPARE(steps->text(), QStringLiteral("1.  Scan this code.\n"
                                           "2.  Keep FaifoCode open on your phone.\n"
                                           "3.  This %1 connects it by itself.")
                                .arg(thisComputerNoun));
#if !defined(Q_OS_MACOS)
    // Nothing on the page, its pairing dialog or its introduction calls this computer a Mac.
    static const QRegularExpression mac(QStringLiteral("\\bMac\\b"));
    for (const QWidget* widget : view.findChildren<QWidget*>()) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        const QString shown = label != nullptr ? label->text() : widget->accessibleName();
        QVERIFY2(!shown.contains(mac), qPrintable(shown));
    }
#endif
}

// The introduction's desktop capture was taken on macOS: elsewhere its machine name and quick
// search keys are repainted, and nothing else changes.
void RemoteControlViewTest::theDesktopCaptureNamesThisComputer() {
    for (const bool dark : {false, true}) {
        const QString path = QStringLiteral(":/connections/desktop-question-%1.png")
                                 .arg(dark ? QStringLiteral("dark") : QStringLiteral("light"));
        const QImage taken = QImage(path).convertToFormat(QImage::Format_RGB32);
        const QImage shown = RemoteConnectionsIntro::desktopCapture(dark, QApplication::font())
                                 .convertToFormat(QImage::Format_RGB32);
        QVERIFY(!taken.isNull());
        QCOMPARE(shown.size(), taken.size());
        const QRect areas[] = {RemoteConnectionsIntro::captureMachineArea,
                               RemoteConnectionsIntro::captureShortcutArea};
        // Each area holds its whole label: its outline is plain background. A new capture that
        // moves a label fails here.
        for (const QRect& area : areas) {
            const QRgb background = taken.pixel(area.topLeft());
            for (int x = area.left(); x <= area.right(); ++x) {
                QCOMPARE(taken.pixel(x, area.top()), background);
                QCOMPARE(taken.pixel(x, area.bottom()), background);
            }
            for (int y = area.top(); y <= area.bottom(); ++y) {
                QCOMPARE(taken.pixel(area.left(), y), background);
                QCOMPARE(taken.pixel(area.right(), y), background);
            }
        }
#if defined(Q_OS_MACOS)
        QCOMPARE(shown, taken);
#else
        for (const QRect& area : areas)
            QVERIFY(shown.copy(area) != taken.copy(area));
        QImage elsewhere = shown;
        QPainter painter(&elsewhere);
        for (const QRect& area : areas)
            painter.drawImage(area.topLeft(), taken.copy(area));
        painter.end();
        QCOMPARE(elsewhere, taken);
#endif
        if (const QString out = qEnvironmentVariable("FAIFOCODE_CONNECTIONS_CAPTURE");
            !out.isEmpty())
            QVERIFY(shown.save(QDir(out).filePath(
                QStringLiteral("intro-desktop-capture-%1.png")
                    .arg(dark ? QStringLiteral("dark") : QStringLiteral("light")))));
    }
    // The page the capture is shown on, for the screenshots.
    RemoteControlView view;
    view.resize(1100, 900);
    view.show();
    QTest::qWait(1);
    captureWindow(view, QStringLiteral("signed-out-page"));
}

void RemoteControlViewTest::opensOnSignInPrompt() {
    RemoteControlView view;
    view.resize(840, 720);
    view.show();
    QTest::qWait(1);

    auto* signInPrompt =
        view.findChild<QAbstractButton*>(QStringLiteral("remoteSignInPromptButton"));
    QVERIFY(signInPrompt);
    QVERIFY(signInPrompt->isVisible());
    const auto buttons = view.findChildren<QAbstractButton*>();
    QVERIFY(std::count_if(buttons.cbegin(), buttons.cend(),
                          [](const QAbstractButton* button) { return button->isVisible(); }) >= 2);
    QVERIFY(view.findChild<QWidget*>(QStringLiteral("linuxMachinesSection")));
    auto* pair = view.findChild<QAbstractButton*>(QStringLiteral("remotePairButton"));
    QVERIFY(pair);
    QVERIFY(!pair->isVisible());
    QVERIFY(!pair->isEnabled());
    auto* title = view.findChild<QLabel*>(QStringLiteral("remoteWelcomeTitle"));
    auto* text = view.findChild<QLabel*>(QStringLiteral("remoteWelcomeText"));
    QVERIFY(title && text);
    QCOMPARE(title->text(), QStringLiteral("Connections"));
    QVERIFY(text->text().startsWith(QStringLiteral("Continue a conversation from your phone")));
    auto* headline = view.findChild<QLabel*>(QStringLiteral("remoteWelcomeHeadline"));
    QVERIFY(headline);
    QCOMPARE(headline->font().pixelSize(),
             InterfaceZoomMetrics::geometry(40, InterfaceZoomMetrics::current()));
    QCOMPARE(signInPrompt->text(), QStringLiteral("Sign in"));
    QVERIFY(!view.findChild<QWidget*>(QStringLiteral("remotePageTitle"))->isVisible());
}

void RemoteControlViewTest::signedOutIntroFollowsTheMockAtEveryWidth() {
#if defined(Q_OS_WIN)
    QSKIP("Font and text metrics on Windows differ from the layout this test was written for; "
          "check on a real Windows desktop");
#endif
    for (const auto* name : {"desktop-question", "mobile-question"})
        for (const auto* theme : {"light", "dark"})
            QVERIFY2(!QPixmap(QStringLiteral(":/connections/%1-%2.png")
                                  .arg(QLatin1String(name), QLatin1String(theme)))
                          .isNull(),
                     name);

    RemoteControlView view;
    view.resize(1100, 900);
    view.show();
    QTest::qWait(1);
    RemoteConnectionsIntro* intro = view.intro_;
    QVERIFY(intro && intro->isVisible());
    auto* linux = view.linuxMachines();
    QVERIFY(linux);
    QTRY_COMPARE(linux->mapTo(&view, QPoint()).x(), intro->mapTo(&view, QPoint()).x());
    QTRY_COMPARE(linux->width(), intro->width());
    QCOMPARE(linux->x(), InterfaceZoomMetrics::geometry(24, InterfaceZoomMetrics::current()));
    captureWindow(view, QStringLiteral("signed-out-alignment"));
    QVERIFY(!intro->narrow_);
    auto* scene = intro->findChild<QWidget*>(QStringLiteral("remoteConnectionsScene"));
    QVERIFY(scene);
    QCOMPARE(scene->height(), 400);
    QVERIFY(scene->x() > intro->copy_->x());
    const auto position = [](QGridLayout* grid, QWidget* widget) {
        int row = 0;
        int column = 0;
        int rowSpan = 0;
        int columnSpan = 0;
        grid->getItemPosition(grid->indexOf(widget), &row, &column, &rowSpan, &columnSpan);
        return QPoint(column, row);
    };
    for (int index = 0; index < 3; ++index)
        QCOMPARE(position(intro->steps_, intro->stepCells_[index]), QPoint(index, 0));
    QCOMPARE(position(intro->stepsHeader_, intro->stepsNote_), QPoint(1, 0));
    QCOMPARE(intro->stepCells_[1]->accessibleName(),
             QStringLiteral("Step 2: Scan with FaifoCode App. Open the app on your phone and "
                            "scan the pairing code."));

    // Below 860 px the scene goes under the copy and the steps stack.
    view.resize(760, 900);
    QTest::qWait(1);
    QTRY_COMPARE(linux->mapTo(&view, QPoint()).x(), intro->mapTo(&view, QPoint()).x());
    QTRY_COMPARE(linux->width(), intro->width());
    QVERIFY(intro->narrow_);
    QCOMPARE(scene->height(), 380);
    QVERIFY(scene->width() <= 500);
    QVERIFY(scene->width() >= 400);
    QVERIFY(scene->y() > intro->copy_->y() + intro->copy_->height() - 1);
    for (int index = 0; index < 3; ++index)
        QCOMPARE(position(intro->steps_, intro->stepCells_[index]), QPoint(0, index));
    QCOMPARE(position(intro->stepsHeader_, intro->stepsNote_), QPoint(0, 1));
    view.resize(1100, 900);
    QTest::qWait(1);
    QVERIFY(!intro->narrow_);
    QCOMPARE(position(intro->steps_, intro->stepCells_[2]), QPoint(2, 0));

    // An expired login says so above the introduction; signing in again hides it.
    auto* expired = view.findChild<QWidget*>(QStringLiteral("remoteExpiredBanner"));
    QVERIFY(expired && !expired->isVisible());
    view.applyStatus({{QStringLiteral("configured"), false},
                      {QStringLiteral("last_error"), QStringLiteral("token expired")}});
    QVERIFY(expired->isVisible());
    QVERIFY(!view.findChild<QWidget*>(QStringLiteral("remoteWelcomeNotice"))->isVisible());
    view.applyStatus({{QStringLiteral("configured"), false}});
    QVERIFY(!expired->isVisible());
}

void RemoteControlViewTest::signInFormIsAnExplicitSecondaryFlow() {
#if defined(Q_OS_WIN)
    QSKIP("Font and text metrics on Windows differ from the layout this test was written for; "
          "check on a real Windows desktop");
#endif
    // Inside a window, as in the app: the dialogs then belong to the window, not the view.
    QWidget window;
    auto* windowLayout = new QVBoxLayout(&window);
    windowLayout->setContentsMargins(0, 0, 0, 0);
    auto* hosted = new RemoteControlView(&window);
    windowLayout->addWidget(hosted);
    RemoteControlView& view = *hosted;
    window.resize(1100, 720);
    window.show();
    QTest::qWait(1);

    auto* signInPrompt =
        view.findChild<QAbstractButton*>(QStringLiteral("remoteSignInPromptButton"));
    auto* signIn = window.findChild<QAbstractButton*>(QStringLiteral("remoteSignInButton"));
    auto* dialog = window.findChild<faifo::Dialog*>(QStringLiteral("remoteSignInDialog"));
    QVERIFY(signInPrompt);
    QVERIFY(signIn);
    QVERIFY(dialog);
    QCOMPARE(dialog->parentWidget(), &window);
    // The mock's sign-in is a plain dialog: the card's close, the action in its footer.
    QAbstractButton* back = nullptr;
    for (auto* button : dialog->card()->findChildren<QAbstractButton*>())
        if (button->accessibleName() == QStringLiteral("Close"))
            back = button;
    QVERIFY(back && !back->icon().isNull());
    QVERIFY(!dialog->body()->isAncestorOf(signIn));
    QVERIFY(!signIn->isVisible());

    QTest::mouseClick(signInPrompt, Qt::LeftButton);
    QVERIFY(signIn->isVisible());
    QVERIFY(dialog->isOpen() && !dialog->isChromeless());
    QCOMPARE(dialog->focusWidget(), signIn);
    QCOMPARE(dialog->card()->width(), 500);
    // The view's stylesheet reaches the card; the kit's title keeps its own type.
    QLabel* signInTitle = nullptr;
    for (auto* candidate : dialog->card()->findChildren<QLabel*>())
        if (candidate->text() == QStringLiteral("Sign in"))
            signInTitle = candidate;
    QVERIFY(signInTitle);
    const auto recipe = faifo::dialogRecipe(faifo::Appearance::instance().theme());
    QCOMPARE(QFontInfo(signInTitle->font()).pixelSize(),
             qRound(faifo::Appearance::instance().scaled(recipe.titlePixels)));
    QCOMPARE(int(signInTitle->font().weight()), int(recipe.titleWeight));
    captureWindow(view, QStringLiteral("sign-in"));
    // The page and its cards change theme together, both ways.
    appTheme->previewMode(ThemeManager::Mode::Light);
    const QString lightSheet = view.styleSheet();
    appTheme->previewMode(ThemeManager::Mode::Dark);
    QVERIFY(view.styleSheet() != lightSheet);
    QVERIFY(dialog->body()->styleSheet().startsWith(view.styleSheet()));
    appTheme->previewMode(ThemeManager::Mode::Light);
    QCOMPARE(view.styleSheet(), lightSheet);
    appTheme->cancelPreview();
    QCOMPARE(signIn->text(), QStringLiteral("Continue in browser"));
    // The password is typed only on the tenant's own sign-in page, never into FaifoCode.
    QVERIFY(dialog->findChildren<QLineEdit*>().isEmpty());
    QTest::mouseClick(back, Qt::LeftButton);
    QVERIFY(signInPrompt->isVisible());
}

void RemoteControlViewTest::demoSignInOpensAddDeviceQr() {
#if !defined(FAIFOCODE_REMOTE_DEMO_AVAILABLE)
    QSKIP("Synthetic remote data is compiled only into opted-in Debug builds.");
#else
    qputenv("FAIFOCODE_REMOTE_DEMO", "1");
    RemoteControlView view;
    view.resize(840, 720);
    view.show();
    QTest::qWait(1);

    auto* prompt = view.findChild<QAbstractButton*>(QStringLiteral("remoteSignInPromptButton"));
    auto* signIn = view.findChild<QAbstractButton*>(QStringLiteral("remoteSignInButton"));
    auto* add = view.findChild<QAbstractButton*>(QStringLiteral("remotePairButton"));
    auto* dialog = view.findChild<faifo::Dialog*>(QStringLiteral("remotePairingDialog"));
    auto* qr = view.findChild<QLabel*>(QStringLiteral("remotePairingQr"));
    auto* close = view.findChild<QAbstractButton*>(QStringLiteral("remotePairingCloseButton"));
    auto* pairTitle = view.findChild<QLabel*>(QStringLiteral("remotePairingState"));
    auto* pairDialogTitle = view.findChild<QLabel*>(QStringLiteral("remotePairingDialogTitle"));
    auto* pairHelp = view.findChild<QLabel*>(QStringLiteral("remotePairingHelp"));
    auto* pairTimer = view.findChild<QLabel*>(QStringLiteral("remotePairingTimer"));
    auto* pairSteps = view.findChild<QLabel*>(QStringLiteral("remotePairingSteps"));
    auto* pairAction = view.findChild<QAbstractButton*>(QStringLiteral("remoteApproveButton"));
    auto* pairCancel =
        view.findChild<QAbstractButton*>(QStringLiteral("remotePairingCancelButton"));
    // The page's own close draws a glyph (the icon name was wrong, so it was blank).
    QVERIFY(close && !close->icon().isNull());
    QVERIFY(prompt && signIn && add && dialog && qr && close && pairTitle && pairDialogTitle &&
            pairHelp && pairTimer && pairSteps && pairAction && pairCancel);
    QCOMPARE(add->text(), QStringLiteral("Add"));
    QCOMPARE(qr->size(), QSize(204, 204));
    // Chooses the Add menu's first entry once it opens. The menu is found through its button,
    // since an offscreen platform reports no active popup, and Return closes it as a click does.
    const auto chooseFirstAdd = [add] {
        QTimer::singleShot(0, add, [add] {
            auto* menu = add->findChild<QMenu*>();
            QVERIFY(menu && menu->isVisible());
            menu->setActiveAction(menu->actions().first());
            QTest::keyClick(menu, Qt::Key_Return);
        });
    };

    QTest::mouseClick(prompt, Qt::LeftButton);
    QTest::mouseClick(signIn, Qt::LeftButton);
    QVERIFY(add->isVisible());
    QVERIFY(add->isEnabled());
    auto* pageTitle = view.findChild<QLabel*>(QStringLiteral("remotePageTitle"));
    auto* pageSubtitle = view.findChild<QLabel*>(QStringLiteral("remotePageSubtitle"));
    auto* overviewDescription =
        view.findChild<QLabel*>(QStringLiteral("remoteOverviewDescription"));
    QVERIFY(pageTitle && pageSubtitle && overviewDescription);
    QVERIFY(pageTitle->isVisible());
    QCOMPARE(pageSubtitle->text(),
             QStringLiteral("Phones that access this %1 and Linux machines this desktop can use.")
                 .arg(thisComputerNoun));
    QCOMPARE(overviewDescription->text(), QStringLiteral("Ready for your connected devices"));
    auto* overview = view.findChild<QWidget*>(QStringLiteral("remoteConnectionOverview"));
    QVERIFY(overview && overview->isVisible());
    // The mock's empty Phones & tablets, with the way to start pairing.
    auto* emptyDevices = view.findChild<faifo::EmptyState*>(QStringLiteral("remoteDevicesEmpty"));
    QVERIFY(emptyDevices && emptyDevices->isVisible());
    QCOMPARE(emptyDevices->title(), QStringLiteral("No phone paired"));
    QVERIFY(emptyDevices->action() && emptyDevices->action()->isEnabled());
    auto* devices = view.findChild<QWidget*>(QStringLiteral("remoteDevicesPanel"));
    QVERIFY(devices);
    QVERIFY(devices->width() >= 650);
    QVERIFY(devices->width() < view.width());
    // FAIFOCODE_CONNECTIONS_CAPTURE=<dir> saves the signed-in page in both themes, at the mock's
    // 1280 × 820, for the side by side with `FaifoCodeMock --screen=connections`.
    if (const auto dir = qEnvironmentVariable("FAIFOCODE_CONNECTIONS_CAPTURE"); !dir.isEmpty()) {
        const QSize size = view.size();
        view.resize(1280 - 240, 820);
        // The mock's page: one paired phone, its activity and one trusted Linux machine.
        view.renderDevices({QJsonObject{{"id", "phone-1"}, {"displayName", "iPhone 16"}}});
        view.activity_->setDeviceNames({{"phone-1", "iPhone 16"}, {"tablet-1", "iPad Air"}});
        const QDateTime now = QDateTime::currentDateTimeUtc();
        view.activity_->render(
            {auditEntry("m1", "session.start_turn", "phone-1", "ok", now.addSecs(-120), "s1", true,
                        "Fix login timeout"),
             auditEntry("m2", "session.create", "phone-1", "ok", now.addSecs(-18 * 60), "s2", true,
                        "New worktree feature/offline-cache"),
             auditEntry("m3", "session.interrupt", "phone-1", "ok", now.addSecs(-3600), "s3", true,
                        "Refactor sync engine"),
             auditEntry("m4", "session.create", "phone-1", "worktree_quota_exceeded",
                        now.addDays(-1), "s4", true, "New worktree experiment/parser"),
             auditEntry("m5", "session.configuration.apply", "tablet-1", "ok", now.addDays(-3),
                        "s5", true, "Release notes draft")});
        remote::RemoteControlTestAccess::signIn(*view.linuxMachines_->machines()->client_);
        // The evidence shows the UI as it will be with T-6's backends attached.
        view.linuxMachines_->model()->setBackendsAttached(true);
        // The mock's Linux machines: SSH connected, Relay offline, SSH with a changed host key.
        const auto machine = [](const QString& name, const QString& detail,
                                LinuxMachine::Route route, LinuxMachine::State state,
                                const QString& fingerprint, LinuxMachine::Error error) {
            LinuxMachine value;
            value.id = name;
            value.name = name;
            value.detail = detail;
            value.route = route;
            value.state = state;
            value.fingerprint = fingerprint;
            value.error = error;
            return value;
        };
        view.linuxMachines_->model()->setMachines(
            {machine("build-node-01", "Ubuntu 24.04 LTS · Ready for remote work",
                     LinuxMachine::Route::Ssh, LinuxMachine::State::Connected,
                     "SHA256:9f2cQx0aA1bB2cC3dD4eE5fF6gG7hH8iI9jJ0kKa41e",
                     LinuxMachine::Error::None),
             machine("build-node-02", "Linux · Trusted", LinuxMachine::Route::Relay,
                     LinuxMachine::State::Offline,
                     "SHA256:Lp4uT0cN8mVq2rXs6yZa1bC5dE9fG3hJ7kM2nP6qR0s",
                     LinuxMachine::Error::None),
             machine("old-host", "Ubuntu 22.04", LinuxMachine::Route::Ssh,
                     LinuxMachine::State::Offline, {}, LinuxMachine::Error::HostKeyMismatch)});
        QTest::qWait(50);
        for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
            appTheme->previewMode(mode);
            QTest::qWait(50);
            // The whole page, not the scrolled viewport.
            auto* page = view.findChild<QScrollArea*>()->widget();
            page->grab().save(QDir(dir).filePath(mode == ThemeManager::Mode::Light
                                                     ? QStringLiteral("connections-light.png")
                                                     : QStringLiteral("connections-dark.png")));
        }
        appTheme->cancelPreview();
        // The Linux dialogs, as `--open=linux-hostkey`, `--open=linux-relay` and
        // `--open=linux-details`.
        view.resize(1280 - 240, 900);
        auto* linuxModel = view.linuxMachines_->model();
        view.linuxMachines_->beginPairing();
        if (auto* connect = view.findChild<faifo::Dialog*>(QStringLiteral("linuxPairingDialog"))) {
            connect->findChild<QLineEdit*>(QStringLiteral("linuxSshHost"))
                ->setText(QStringLiteral("build-node-03"));
            connect->findChild<QAbstractButton*>(QStringLiteral("linuxSshConnect"))->click();
            linuxModel->presentHostKey(
                QStringLiteral("build-node-03"),
                QStringLiteral("SHA256:Zx9yW8vU7tS6rQ5pO4nM3lK2jI1hG0fE9dC8bA7"));
            captureWindow(view, QStringLiteral("linux-hostkey"));
            auto* modes =
                connect->findChild<faifo::SegmentedControl*>(QStringLiteral("linuxConnectMode"));
            modes->setCurrentIndex(1);
            emit modes->currentChanged(1);
            captureWindow(view, QStringLiteral("linux-relay"));
            connect->reject();
            QTRY_VERIFY(!view.findChild<faifo::Dialog*>(QStringLiteral("linuxPairingDialog")));
        }
        for (auto* row : view.findChildren<QFrame*>(QStringLiteral("linuxMachineRow")))
            if (row->property("machineId").toString() == QStringLiteral("build-node-01"))
                row->findChild<QAbstractButton*>(QStringLiteral("linuxMachineDetails"))->click();
        if (auto* details =
                view.findChild<faifo::Dialog*>(QStringLiteral("linuxMachineDetailsDialog"))) {
            captureWindow(view, QStringLiteral("linux-details"));
            details->reject();
        }
        // The wired Connections (T-13), as `connections-wired-*.png`: an SSH machine on a fake
        // daemon behind a fake link, connected through LinuxSshMachines, and a Relay host on a
        // fake relay link through LinuxRelayMachines, connected but last seen 9 minutes ago.
        {
            auto* section = view.linuxMachines_;
            section->model()->setMachines({});
            QTemporaryDir store;
            const auto socket =
                QStringLiteral("faifocode-capture-%1").arg(QCoreApplication::applicationPid());
            remote::ssh::testing::FakeDaemon daemon(socket);
            daemon.fingerprint =
                QStringLiteral("SHA256:9f2cQx0aA1bB2cC3dD4eE5fF6gG7hH8iI9jJ0kKa41e");
            const QString known = store.filePath(QStringLiteral("known_hosts"));
            section->attachSshBackend(
                store.filePath(QStringLiteral("machines.json")),
                [socket,
                 known](const remote::ssh::SshTarget&) -> std::unique_ptr<remote::ssh::SshLink> {
                    auto link = std::make_unique<remote::ssh::testing::FakeLink>(socket);
                    link->knownHosts = known;
                    link->hostKey =
                        QStringLiteral("SHA256:9f2cQx0aA1bB2cC3dD4eE5fF6gG7hH8iI9jJ0kKa41e");
                    return link;
                });
            section->attachRelayBackend(
                [](const QString& relayId) -> std::unique_ptr<LinuxRelayLink> {
                    return std::make_unique<testing::FakeRelayLink>(relayId);
                });
            section->machines()->syncEntitlement();
            section->model()->requestSshConnect(QStringLiteral("build-node-01"));
            QTRY_VERIFY(section->model()->machines().size() == 1 &&
                        section->model()->machines().first().state ==
                            LinuxMachine::State::Connected);
            section->machines()->relay_->setListed(
                {{QStringLiteral("relay-build-node-02"),
                  QStringLiteral("SHA256:Lp4uT0cN8mVq2rXs6yZa1bC5dE9fG3hJ7kM2nP6qR0s"),
                  QStringLiteral("build-node-02"),
                  QDateTime::currentDateTimeUtc().addSecs(-9 * 60)}});
            QTest::qWait(50);
            for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
                appTheme->previewMode(mode);
                QTest::qWait(50);
                view.findChild<QScrollArea*>()->widget()->grab().save(
                    QDir(dir).filePath(mode == ThemeManager::Mode::Light
                                           ? QStringLiteral("connections-wired-light.png")
                                           : QStringLiteral("connections-wired-dark.png")));
            }
            appTheme->cancelPreview();
            // The Details cards over the whole page, as the page capture above.
            view.resize(1280 - 240, 1300);
            QTest::qWait(100);
            const QString relayId =
                QStringLiteral("SHA256:Lp4uT0cN8mVq2rXs6yZa1bC5dE9fG3hJ7kM2nP6qR0s");
            const QString sshId = daemon.fingerprint;
            for (const auto& [id, name] :
                 {std::pair{relayId, QStringLiteral("linux-wired-relay-details")},
                  std::pair{sshId, QStringLiteral("linux-wired-ssh-details")}}) {
                for (auto* row : view.findChildren<QFrame*>(QStringLiteral("linuxMachineRow")))
                    if (row->property("machineId").toString() == id)
                        row->findChild<QAbstractButton*>(QStringLiteral("linuxMachineDetails"))
                            ->click();
                if (auto* details = view.findChild<faifo::Dialog*>(
                        QStringLiteral("linuxMachineDetailsDialog"))) {
                    QTest::qWait(100); // the card settles its height
                    captureWindow(view, name);
                    details->reject();
                    QTRY_VERIFY(!view.findChild<faifo::Dialog*>(
                        QStringLiteral("linuxMachineDetailsDialog")));
                }
            }
            view.resize(1280 - 240, 900);
            delete section->machines()->relay_;
            section->machines()->relay_ = nullptr;
            delete section->machines()->ssh_;
            section->machines()->ssh_ = nullptr;
            section->model()->setMachines({});
        }
        view.renderDevices({});
        view.activity_->render({});
        view.linuxMachines_->model()->setRelayMachines({});
        view.resize(size);
    }

    chooseFirstAdd();
    QTest::mouseClick(add, Qt::LeftButton);
    QVERIFY(dialog->isOpen() && dialog->isChromeless());
    QCOMPARE(dialog->card()->width(), 500);
    captureWindow(view, QStringLiteral("pairing"));
    QVERIFY(!qr->pixmap().isNull());
    // The white surface has whole corners: a border under a rounded radius left notches.
    // Grabbed from the window, so that what is behind the label shows through them.
    const QImage surface =
        qr->window()->grab(QRect(qr->mapTo(qr->window(), QPoint()), qr->size())).toImage();
    QVERIFY(surface.pixelColor(0, 0) != QColor(Qt::white));
    const int inset = qRound(2 * surface.devicePixelRatio());
    for (const QPoint corner : {QPoint(inset, inset), QPoint(surface.width() - 1 - inset, inset),
                                QPoint(inset, surface.height() - 1 - inset),
                                QPoint(surface.width() - 1 - inset, surface.height() - 1 - inset)})
        QCOMPARE(surface.pixelColor(corner), QColor(Qt::white));
    QCOMPARE(pairTitle->text(), QStringLiteral("Take your workspace with you."));
    QCOMPARE(pairHelp->text(), QStringLiteral("In FaifoCode on your phone, choose Scan QR code."));
    QVERIFY(pairTimer->isVisible());
    QVERIFY(pairSteps->isVisible());
    QCOMPARE(pairAction->text(), QStringLiteral("Simulate scan"));
    QTest::mouseClick(pairAction, Qt::LeftButton);
    // A scan connects the phone: no code to compare and nothing to approve.
    QCOMPARE(pairTitle->text(), QStringLiteral("Your phone scanned the code."));
    captureWindow(view, QStringLiteral("pairing-connecting"));
    const QJsonObject claimed{
        {QStringLiteral("status"), QStringLiteral("claimed")},
        {QStringLiteral("claimedDevice"),
         QJsonObject{{QStringLiteral("displayName"), QStringLiteral("Pixel 9")}}}};
    view.showPairing(claimed, {}, QStringLiteral("pairing_claim_mismatch"));
    captureWindow(view, QStringLiteral("pairing-refused"));
    view.showPairing(claimed);
    QVERIFY(!qr->isVisible());
    QVERIFY(!pairAction->isVisible());
    QTRY_COMPARE(pairTitle->text(), QStringLiteral("Your phone is ready"));
    QTRY_VERIFY(!dialog->isVisible());
    QTest::mouseClick(close, Qt::LeftButton);
    QVERIFY(!dialog->isVisible());
    chooseFirstAdd();
    QTest::mouseClick(add, Qt::LeftButton);
    QVERIFY(dialog->isVisible());
    QCOMPARE(pairCancel->text(), QStringLiteral("Expire code"));
    QTest::mouseClick(pairCancel, Qt::LeftButton);
    QCOMPARE(pairDialogTitle->text(), QStringLiteral("Pairing code expired"));
    QCOMPARE(pairAction->text(), QStringLiteral("Generate new code"));
    QTest::keyClick(dialog, Qt::Key_Escape);
    QVERIFY(!dialog->isVisible());
    qunsetenv("FAIFOCODE_REMOTE_DEMO");
#endif
}

void RemoteControlViewTest::demoSignOutReturnsToSingleAction() {
#if !defined(FAIFOCODE_REMOTE_DEMO_AVAILABLE)
    QSKIP("Synthetic remote data is compiled only into opted-in Debug builds.");
#else
    qputenv("FAIFOCODE_REMOTE_DEMO", "1");
    RemoteControlView view;
    view.resize(840, 720);
    view.show();
    auto* prompt = view.findChild<QAbstractButton*>(QStringLiteral("remoteSignInPromptButton"));
    auto* signIn = view.findChild<QAbstractButton*>(QStringLiteral("remoteSignInButton"));
    auto* signOut = view.findChild<QAbstractButton*>(QStringLiteral("remoteSignOutButton"));
    QVERIFY(prompt && signIn && signOut);
    QTest::mouseClick(prompt, Qt::LeftButton);
    QTest::mouseClick(signIn, Qt::LeftButton);
    QVERIFY(signOut->isVisible());
    QTimer::singleShot(0, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            dialog->accept();
    });
    QTest::mouseClick(signOut, Qt::LeftButton);
    QVERIFY(prompt->isVisible());
    QVERIFY(!signOut->isVisible());
    qunsetenv("FAIFOCODE_REMOTE_DEMO");
#endif
}

// Takes the sign-in page the daemon names, so that no browser opens.
class SignInPages final : public QObject {
    Q_OBJECT
  public slots:
    void open(const QUrl& page) { opened.append(page); }

  public:
    QList<QUrl> opened;
};

void RemoteControlViewTest::aStatusAfterTheSharedMachinesAreGoneIsShown_data() {
    QTest::addColumn<bool>("signingIn");
    QTest::newRow("linked") << false;
    QTest::newRow("sign-in finished") << true;
}

// While the app quits, main()'s machine set goes before the windows do. A remote.status that was
// asked before that and answered after it must not reach for the set.
void RemoteControlViewTest::aStatusAfterTheSharedMachinesAreGoneIsShown() {
    QFETCH(const bool, signingIn);
    const QString status = QStringLiteral("remote.status");
    const QString socket =
        QStringLiteral("faifocode-quit-%1").arg(QCoreApplication::applicationPid());
    remote::ssh::testing::FakeDaemon daemon(socket);
    QVERIFY2(daemon.server.isListening(), qPrintable(daemon.server.errorString()));
    QTemporaryDir directory;
    QFile tokenFile(directory.filePath(QStringLiteral("local.token")));
    QVERIFY(tokenFile.open(QIODevice::WriteOnly));
    QVERIFY(tokenFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
    const QByteArray token(remote::ssh::testing::token);
    QCOMPARE(tokenFile.write(token), token.size());
    tokenFile.close();
    const auto previousSocket = qgetenv("FAIFOCODE_DAEMON_SOCKET");
    qputenv("FAIFOCODE_DAEMON_SOCKET", socket.toUtf8());
    qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", tokenFile.fileName().toUtf8());
    SignInPages pages;
    QDesktopServices::setUrlHandler(QStringLiteral("faifocode-test"), &pages, "open");
    const auto restore = qScopeGuard([&] {
        qputenv("FAIFOCODE_DAEMON_SOCKET", previousSocket);
        qunsetenv("FAIFOCODE_DAEMON_TOKEN_FILE");
        QDesktopServices::unsetUrlHandler(QStringLiteral("faifocode-test"));
    });
    daemon.answers.insert(QStringLiteral("remote.sign_in"),
                          {{"ok", true}, {"authorization_url", "faifocode-test://sign-in"}});
    if (!signingIn)
        daemon.heldOperation = status;

    auto shared = std::make_unique<LinuxMachines>();
    RemoteControlView view;
    view.linuxMachines()->setMachines(shared.get());
    QTRY_COMPARE(daemon.requests.count(status), 1); // asked once the daemon is ready
    if (signingIn) {
        view.signIn();
        QTRY_VERIFY(view.signInWaiting_);
        QCOMPARE(pages.opened.size(), 1);
        daemon.heldOperation = status;
        view.refreshStatus();
    }
    QTRY_COMPARE(daemon.held.size(), 1);

    shared.reset();
    QVERIFY(!view.linuxMachines()->machines());
    daemon.answers.insert(status, {{"ok", true},
                                   {"configured", true},
                                   {"machine_id", "this-machine"},
                                   {"account", QJsonObject{{"display_name", "An Nguyen"}}}});
    daemon.release();
    QTRY_VERIFY(view.configured_);
    QVERIFY(!view.signInWaiting_);
    QCOMPARE(view.accountName_->text(), QStringLiteral("An Nguyen"));
    // The section's other readers stand on an empty model, and nothing opens.
    QVERIFY(view.linuxMachines()->machineIds().isEmpty());
    QVERIFY(!view.linuxMachines()->model()->backendsAttached());
    view.linuxMachines()->beginPairing();
    QVERIFY(!view.findChild<faifo::Dialog*>(QStringLiteral("linuxPairingDialog")));
}

} // namespace faifocode

QTEST_MAIN(faifocode::RemoteControlViewTest)
#include "RemoteControlViewTest.moc"
