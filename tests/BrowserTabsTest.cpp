// SPDX-License-Identifier: MPL-2.0
// The desktop side of browser_tab.view/1 against a stand-in daemon: which pages have a tab, what is
// watched, and what a page's tab shows.
#include "browser/BrowserTabs.h"
#include "browser/BrowserPageView.h"
#include "browser/BrowserPageWidgets.h"

#include "DaemonClient.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"

#include <QAbstractButton>
#include <QBuffer>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

using faifocode::browser::AgentPointer;
using faifocode::browser::BrowserPageView;
using faifocode::browser::BrowserTabs;

namespace {

const QString feature = QStringLiteral("browser_tab.view/1");

class FakeDaemon final : public QObject {
  public:
    explicit FakeDaemon(const QString& path) {
        connect(&server, &QLocalServer::newConnection, this, [this] {
            while ((socket = server.nextPendingConnection()) != nullptr) {
                auto* accepted = socket.data();
                connect(accepted, &QLocalSocket::readyRead, this,
                        [this, accepted] { answer(accepted); });
                break;
            }
        });
        listening = server.listen(path);
    }

    [[nodiscard]] int count(const QString& type) const {
        return static_cast<int>(
            std::count_if(requests.cbegin(), requests.cend(), [&type](const QJsonObject& request) {
                return request.value("message_type").toString() == type;
            }));
    }
    [[nodiscard]] int browserRequests() const {
        return static_cast<int>(
            std::count_if(requests.cbegin(), requests.cend(), [](const QJsonObject& request) {
                return request.value("message_type").toString().startsWith("browser_tab.");
            }));
    }
    [[nodiscard]] QJsonObject last(const QString& type) const {
        for (auto request = requests.crbegin(); request != requests.crend(); ++request)
            if (request->value("message_type").toString() == type)
                return request->value("payload").toObject();
        return {};
    }
    void send(const QString& type, const QJsonObject& payload) {
        write(socket, {{"message_type", type}, {"payload", payload}});
    }

    QLocalServer server;
    QPointer<QLocalSocket> socket;
    bool listening{false};
    QJsonArray features{feature};
    QJsonArray capabilities;
    QJsonArray conversations;
    QList<QJsonObject> requests;
    int watches{0};

  private:
    static void write(QLocalSocket* target, const QJsonObject& envelope) {
        const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        QByteArray frame(4, Qt::Uninitialized);
        qToBigEndian<quint32>(static_cast<quint32>(body.size()), frame.data());
        target->write(frame + body);
    }
    void answer(QLocalSocket* from) {
        buffer.append(from->readAll());
        while (buffer.size() >= 4) {
            const auto size = qsizetype(qFromBigEndian<quint32>(buffer.constData()));
            if (buffer.size() < size + 4)
                return;
            const auto request = QJsonDocument::fromJson(buffer.mid(4, size)).object();
            buffer.remove(0, size + 4);
            requests.append(request);
            const auto type = request.value("message_type").toString();
            QJsonObject payload{{"ok", true}};
            if (type == "daemon.hello") {
                payload.insert("protocol_minor", 1);
                payload.insert("features", features);
                payload.insert("capabilities", capabilities);
            } else if (type == "browser_tab.subscribe") {
                payload.insert("conversations", conversations);
            } else if (type == "browser_tab.watch") {
                payload.insert("watch_id", QStringLiteral("watch-%1").arg(++watches));
            }
            write(from, {{"correlation_id", request.value("message_id")}, {"payload", payload}});
        }
    }
    QByteArray buffer;
};

QJsonObject page(const QString& id, const QString& title, const QString& state = "open") {
    return {{"page_id", id},
            {"title", title},
            {"origin", "https://example.test"},
            {"address", "https://example.test/" + id},
            {"width", 1280},
            {"height", 800},
            {"state", state}};
}

QJsonObject pages(const QString& session, const QString& active, const QJsonArray& list,
                  const QJsonArray& closed = {}) {
    return {
        {"session_id", session}, {"active_page_id", active}, {"pages", list}, {"closed", closed}};
}

QString picture() {
    // A plain page, so that a capture shows how the picture is scaled.
    QImage image(1280, 800, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.fillRect(0, 0, 1280, 72, QColor("#1f2937"));
    painter.fillRect(80, 140, 520, 36, QColor("#111827"));
    for (int row = 0; row < 7; ++row)
        painter.fillRect(80, 220 + row * 56, 1120, 2, QColor("#d1d5db"));
    painter.fillRect(560, 372, 160, 56, QColor("#e5e7eb"));
    painter.end();
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPEG");
    return QString::fromLatin1(bytes.toBase64());
}

// A window with a composer and the details pane's tabs, and the Report tab already in front.
struct Window {
    explicit Window(faifocode::remote::DaemonClient* daemon) {
        auto* layout = new QHBoxLayout(&widget);
        composer = new QLineEdit;
        tabs = new QTabWidget;
        report = new QWidget;
        tabs->addTab(report, "Report");
        layout->addWidget(composer);
        layout->addWidget(tabs, 1);
        BrowserTabs::Window window;
        window.tabs = [this] { return tabs; };
        window.tabsKeepingPane = [this] {
            ++paneNeeded;
            return tabs;
        };
        window.showPane = [this] {
            if (!paneHeld)
                tabs->show();
        };
        window.paneVisible = [this] { return tabs->isVisible(); };
        window.session = [this] { return session; };
        window.agentName = [] { return QStringLiteral("Claude"); };
        window.openSettings = [this] { ++settingsOpened; };
        browser = std::make_unique<BrowserTabs>(daemon, std::move(window), nullptr);
        widget.resize(1000, 640);
        widget.show();
        widget.activateWindow();
        composer->setFocus();
        browser->selectionChanged();
    }
    [[nodiscard]] QList<BrowserPageView*> views() const {
        QList<BrowserPageView*> found;
        for (int index = 0; index < tabs->count(); ++index)
            if (auto* view = qobject_cast<BrowserPageView*>(tabs->widget(index)))
                found.append(view);
        return found;
    }
    [[nodiscard]] BrowserPageView* view(const QString& id) const {
        for (auto* candidate : views())
            if (candidate->pageId() == id)
                return candidate;
        return nullptr;
    }
    // Show Browser, then back to the Report tab before any page has been in view.
    void showBrowser() {
        paneHeld = true;
        tabs->hide();
        browser->showPages();
        tabs->setCurrentWidget(report);
        paneHeld = false;
        tabs->show();
        composer->setFocus();
    }
    void close(BrowserPageView* view) {
        browser->closedByUser(view);
        tabs->removeTab(tabs->indexOf(view));
        view->deleteLater();
    }

    QWidget widget;
    QLineEdit* composer{nullptr};
    QTabWidget* tabs{nullptr};
    QWidget* report{nullptr};
    QString session{QStringLiteral("one")};
    int settingsOpened{0};
    int paneNeeded{0};
    bool paneHeld{false};
    std::unique_ptr<BrowserTabs> browser;
};

} // namespace

class BrowserTabsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(directory_.isValid());
        const QString token = directory_.filePath("local.token");
        QFile file(token);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QCOMPARE(file.write(QByteArray(43, 'k')), qint64(43));
        file.close();
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void init() {
        socket_ = directory_.filePath(QStringLiteral("fake-%1.sock").arg(++sockets_));
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket_.toUtf8());
    }

    void featureNamedOnlyInCapabilitiesIsNotSupported() {
        FakeDaemon daemon(socket_);
        QVERIFY(daemon.listening);
        daemon.features = {};
        daemon.capabilities = {feature};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(client.isReady());
        daemon.send("browser_tab.pages", pages("one", "a", {page("a", "First")}));
        QTest::qWait(100);
        QVERIFY(!window.browser->client().isAvailable());
        QVERIFY(window.views().isEmpty());
        QVERIFY(!window.browser->isOffered());
        window.browser->showPages();
        QTest::qWait(50);
        QCOMPARE(daemon.browserRequests(), 0);
    }

    void noPageGetsATabBeforeShowBrowser() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First")}),
                                pages("two", "z", {page("z", "Other")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());

        daemon.send("browser_tab.pages",
                    pages("one", "b", {page("a", "First"), page("b", "Second")}));
        for (const auto* session : {"two", "one"}) {
            window.session = session;
            window.browser->selectionChanged();
            QTest::qWait(100);
            QVERIFY(window.views().isEmpty());
            QVERIFY(window.browser->isOffered());
        }
        daemon.send(
            "browser_tab.pages",
            pages("one", "c", {page("a", "First"), page("b", "Second"), page("c", "Third")}));
        QTest::qWait(100);
        QVERIFY(window.views().isEmpty());
        QCOMPARE(window.paneNeeded, 0);
        QCOMPARE(daemon.count("browser_tab.watch"), 0);

        // The click opens only the page the agent used last.
        window.browser->showPages();
        QCOMPARE(window.views().size(), 1);
        QCOMPARE(window.tabs->currentWidget(), window.view("c"));
        QVERIFY(!window.browser->isOffered());

        const QJsonArray all{page("a", "First"), page("b", "Second"), page("c", "Third")};
        daemon.send("browser_tab.pages", pages("one", "b", all));
        QTRY_VERIFY(window.browser->isOffered());
        window.browser->showPages();
        QCOMPARE(window.views().size(), 2);
        QCOMPARE(window.tabs->currentWidget(), window.view("b"));
        daemon.send("browser_tab.pages", pages("one", "c", all));
        QTRY_VERIFY(window.browser->isOffered());
        window.browser->showPages();
        QCOMPARE(window.views().size(), 2);
        QCOMPARE(window.tabs->currentWidget(), window.view("c"));

        // Without an active page, offer and open an available page.
        daemon.send("browser_tab.pages", pages("one", {}, all));
        QTRY_VERIFY(window.browser->isOffered());
        window.browser->showPages();
        QCOMPARE(window.views().size(), 3);
        QCOMPARE(window.tabs->currentWidget(), window.view("a"));
        QVERIFY(!window.browser->isOffered());
        // The other conversation has not been asked for.
        window.session = "two";
        window.browser->selectionChanged();
        QVERIFY(window.views().isEmpty());
    }

    void newPagesNeverAddTabsEvenAfterShowBrowser() {
        FakeDaemon daemon(socket_);
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(daemon.count("browser_tab.subscribe"), 1);
        QTRY_VERIFY(window.composer->hasFocus());

        daemon.send("browser_tab.pages", pages("one", "a", {page("a", "First")}));
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        QTRY_VERIFY(window.composer->hasFocus());
        QCOMPARE(window.views().size(), 1);

        const QString longTitle = "Orders & invoices of the northern warehouse <b>";
        QJsonArray opened{page("a", "First"), page("b", longTitle)};
        daemon.send("browser_tab.pages", pages("one", "b", opened));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("b"));
        QCOMPARE(window.views().size(), 1);
        QCOMPARE(window.tabs->currentWidget(), window.report);
        QVERIFY(window.composer->hasFocus());
        QVERIFY(window.browser->isOffered());

        // A hidden pane stays hidden through an update and a conversation switch.
        window.tabs->hide();
        opened.append(page("c", "Third"));
        daemon.send("browser_tab.pages", pages("one", "c", opened));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("c"));
        QCOMPARE(window.views().size(), 1);
        QVERIFY(!window.tabs->isVisible());
        window.session = "two";
        window.browser->selectionChanged();
        opened.append(page("d", "Fourth"));
        daemon.send("browser_tab.pages", pages("one", "d", opened));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("d"));
        QVERIFY(window.views().isEmpty());
        window.session = "one";
        window.browser->selectionChanged();
        QCOMPARE(window.views().size(), 1);
        QCOMPARE(window.tabs->currentWidget(), window.report);
        QVERIFY(!window.tabs->isVisible());
        QCOMPARE(daemon.count("browser_tab.watch"), 0);

        // The title is formatted when that page is explicitly requested.
        daemon.send("browser_tab.pages", pages("one", "b", opened));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("b"));
        window.browser->showPages();
        QCOMPARE(window.views().size(), 2);
        auto* second = window.view("b");
        QVERIFY(second != nullptr);
        QCOMPARE(window.tabs->currentWidget(), second);
        QVERIFY(window.tabs->isVisible());
        const int index = window.tabs->indexOf(second);
        QVERIFY(window.tabs->tabText(index).size() < longTitle.size());
        QVERIFY(window.tabs->tabText(index).contains("&&"));
        QCOMPARE(
            window.tabs->tabToolTip(index),
            QStringLiteral("<qt>%1<br>https://example.test/b</qt>").arg(longTitle.toHtmlEscaped()));
    }

    void theVisiblePageIsWatchedAndAskedAfterPainting() {
        FakeDaemon daemon(socket_);
        const QJsonArray opened{page("a", "First"), page("b", "Second")};
        daemon.conversations = {pages("one", "b", opened)};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        daemon.send("browser_tab.pages", pages("one", "a", opened));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("a"));
        window.showBrowser();
        QCOMPARE(window.views().size(), 2);

        auto* first = window.view("a");
        window.tabs->setCurrentWidget(first);
        QTRY_COMPARE(daemon.count("browser_tab.watch"), 1);
        QCOMPARE(daemon.last("browser_tab.watch").value("page_id").toString(), QString("a"));
        QCOMPARE(first->findChild<QWidget*>("browserWaiting")->isVisible(), true);
        QTRY_VERIFY(!window.browser->isOffered());

        QTest::qWait(50);
        const QString data = picture();
        const auto frame = [&data](const QString& watch, const QString& id, const int number) {
            return QJsonObject{{"watch_id", watch}, {"page_id", id}, {"frame", number},
                               {"width", 1280},     {"height", 800}, {"format", "jpeg"},
                               {"data", data}};
        };
        // Late ones of another watch or page are dropped.
        daemon.send("browser_tab.frame", frame("watch-0", "a", 7));
        daemon.send("browser_tab.frame", frame("watch-1", "b", 8));
        QTest::qWait(100);
        QVERIFY(!first->hasPicture());
        QCOMPARE(daemon.count("browser_tab.next"), 0);

        daemon.send("browser_tab.frame", frame("watch-1", "a", 1));
        QTRY_VERIFY(first->hasPicture());
        QTRY_COMPARE(daemon.count("browser_tab.next"), 1);
        QCOMPARE(daemon.last("browser_tab.next").value("frame").toInt(), 1);
        QVERIFY(!first->findChild<QWidget*>("browserWaiting")->isVisible());

        // The pointer is on the point used, at whatever scale the picture is drawn.
        for (const QSize& size : {QSize(1000, 640), QSize(700, 500), QSize(1900, 1100)}) {
            window.widget.resize(size);
            QTest::qWait(50);
            const QRect drawn = first->pictureRect();
            QVERIFY(drawn.width() <= first->width() && drawn.height() <= first->height());
            QVERIFY(drawn.width() <= 1280);
            QVERIFY(qAbs(drawn.width() * 800.0 / 1280 - drawn.height()) <= 1.5);
            daemon.send("browser_tab.activity", {{"watch_id", "watch-1"},
                                                 {"page_id", "a"},
                                                 {"action", "click"},
                                                 {"x", 640},
                                                 {"y", 400}});
            auto* pointer =
                static_cast<AgentPointer*>(first->findChild<QWidget*>("browserPointer"));
            QTRY_VERIFY(pointer->isVisible());
            const qreal scale = qMin(1.0, qMin(first->width() / 1280.0, first->height() / 800.0));
            QTRY_COMPARE(pointer->target(), QPointF(drawn.topLeft()) + QPointF(640, 400) * scale);
            QCOMPARE(pointer->text(), QStringLiteral("Claude · Click"));
        }

        // Out of view, the watch ends.
        window.tabs->setCurrentWidget(window.report);
        QTRY_COMPARE(daemon.count("browser_tab.unwatch"), 1);
        QCOMPARE(daemon.last("browser_tab.unwatch").value("watch_id").toString(),
                 QString("watch-1"));
    }

    void windowedPagesKeepTheirPicturesAndOnlyRaiseOnRequest() {
        FakeDaemon daemon(socket_);
        auto windowed = page("window", "Chrome");
        windowed.insert("windowed", true);
        daemon.conversations = {pages("one", "window", {windowed})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        QSignalSpy chrome(window.browser.get(), &BrowserTabs::chromePageChanged);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(chrome.size(), 1);
        QCOMPARE(chrome.first().first().toString(), QStringLiteral("window"));

        window.browser->showChrome("old-page");
        window.browser->showPages();
        auto* preview = window.view("window");
        QVERIFY(preview && preview->page().windowed);
        QTRY_COMPARE(daemon.count("browser_tab.watch"), 1);
        QCOMPARE(daemon.count("browser_tab.show_window"), 0);

        QImage picture(80, 60, QImage::Format_RGB32);
        picture.fill(Qt::red);
        preview->setFrame(1, picture);
        QVERIFY(preview->hasPicture());
        preview->setActivity("click", QPointF(20, 20), "Claude");
        QVERIFY(!preview->findChild<QWidget*>("browserPointer")->isVisible());
        window.browser->showChrome("window");
        QTRY_COMPARE(daemon.count("browser_tab.show_window"), 1);
        const auto request = daemon.last("browser_tab.show_window");
        QCOMPARE(request.value("session_id").toString(), QStringLiteral("one"));
        QCOMPARE(request.value("page_id").toString(), QStringLiteral("window"));
        QCOMPARE(window.tabs->currentWidget(), preview);
    }

    void fallbackFollowsTheSelectedConversationAcrossReconnects() {
        FakeDaemon daemon(socket_);
        auto headless = pages("one", "a", {page("a", "First")});
        headless.insert("window",
                        QJsonObject{{"mode", "headless"}, {"fallback_reason", "no-display"}});
        auto windowedPage = page("b", "Second");
        windowedPage.insert("windowed", true);
        auto windowed = pages("two", "b", {windowedPage});
        windowed.insert("window", QJsonObject{{"mode", "window"}});
        daemon.conversations = {headless};

        faifocode::remote::DaemonClient client;
        Window window(&client);
        QSignalSpy reasons(window.browser.get(), &BrowserTabs::windowFallbackReasonChanged);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_COMPARE(window.browser->windowFallbackReason(), QStringLiteral("no-display"));
        QCOMPARE(reasons.size(), 1);
        daemon.send("browser_tab.pages", windowed);
        QTRY_VERIFY(window.browser->client().conversation("two").page("b") != nullptr);
        QCOMPARE(window.browser->windowFallbackReason(), QStringLiteral("no-display"));
        QCOMPARE(reasons.size(), 1);

        window.session = "two";
        window.browser->selectionChanged();
        QVERIFY(window.browser->windowFallbackReason().isEmpty());
        window.session = "one";
        window.browser->selectionChanged();
        QCOMPARE(window.browser->windowFallbackReason(), QStringLiteral("no-display"));

        // A subscription can return the conversations in either order. Neither snapshot
        // should change the reason for the selected conversation.
        for (const auto& state : {QJsonArray{headless, windowed}, QJsonArray{windowed, headless}}) {
            daemon.conversations = state;
            const int subscriptions = daemon.count("browser_tab.subscribe");
            daemon.socket->disconnectFromServer();
            QTRY_VERIFY(!client.isReady());
            QSignalSpy received(&window.browser->client(),
                                &faifocode::remote::BrowserTabClient::conversationChanged);
            client.call("remote.status", {}, {}, -1, {});
            QTRY_COMPARE(daemon.count("browser_tab.subscribe"), subscriptions + 1);
            QTRY_COMPARE(received.size(), 2);
            QCOMPARE(window.browser->windowFallbackReason(), QStringLiteral("no-display"));
            QCOMPARE(reasons.size(), 3);
        }

        daemon.send("browser_tab.pages",
                    pages("one", {}, {}, {QJsonObject{{"page_id", "a"}, {"reason", "closed"}}}));
        QTRY_VERIFY(window.browser->client().conversation("one").closed.contains("a"));
        QCOMPARE(window.browser->windowFallbackReason(), QStringLiteral("no-display"));

        windowed.insert("session_id", QStringLiteral("one"));
        daemon.send("browser_tab.pages", windowed);
        QTRY_COMPARE(reasons.size(), 4);
        QVERIFY(window.browser->windowFallbackReason().isEmpty());
    }

    void anOverPageStaysInFrontAndTheNextOneTakesItsPlace() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First"), page("b", "Second")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        QCOMPARE(window.views().size(), 1);
        auto* first = window.view("a");
        window.tabs->setCurrentWidget(first);
        QTRY_COMPARE(daemon.count("browser_tab.watch"), 1);
        QTest::qWait(50);
        daemon.send("browser_tab.frame",
                    {{"watch_id", "watch-1"}, {"page_id", "a"}, {"frame", 1}, {"data", picture()}});
        QTRY_VERIFY(first->hasPicture());

        const QJsonArray closed{QJsonObject{{"page_id", "a"}, {"reason", "closed"}}};
        daemon.send("browser_tab.pages", pages("one", "b", {page("b", "Second")}, closed));
        QTRY_VERIFY(first->isOver());
        QCOMPARE(window.views().size(), 1);
        QVERIFY(first->hasPicture());
        QCOMPARE(first->findChild<QLabel*>("browserEndedReason")->text(),
                 QStringLiteral("The agent closed this page"));

        daemon.send("browser_tab.pages",
                    pages("one", "c", {page("b", "Second"), page("c", "Third")}, closed));
        QTRY_COMPARE(first->pageId(), QString("c"));
        QCOMPARE(window.views().size(), 1);
        QVERIFY(!first->isOver());
        QVERIFY(!first->hasPicture());
    }

    void onlyTheTabInFrontStaysForPagesThatAreOver() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First"), page("b", "Second")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        daemon.send("browser_tab.pages",
                    pages("one", "b", {page("a", "First"), page("b", "Second")}));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("b"));
        window.showBrowser();
        QCOMPARE(window.views().size(), 2);
        auto* first = window.view("a");
        auto* second = window.view("b");
        const QString data = picture();
        int watch = 0;
        for (auto* view : {second, first}) {
            window.tabs->setCurrentWidget(view);
            ++watch;
            QTRY_COMPARE(daemon.count("browser_tab.watch"), watch);
            QTest::qWait(50);
            daemon.send("browser_tab.frame", {{"watch_id", QStringLiteral("watch-%1").arg(watch)},
                                              {"page_id", view->pageId()},
                                              {"frame", 1},
                                              {"data", data}});
            QTRY_VERIFY(view->hasPicture());
        }

        const QJsonObject firstClosed{{"page_id", "a"}, {"reason", "closed"}};
        daemon.send("browser_tab.pages", pages("one", "b", {page("b", "Second")}, {firstClosed}));
        QTRY_VERIFY(first->isOver());
        QCOMPARE(window.views().size(), 2);

        window.tabs->setCurrentWidget(second);
        daemon.send("browser_tab.pages",
                    pages("one", {}, {},
                          {firstClosed, QJsonObject{{"page_id", "b"}, {"reason", "closed"}}}));
        QTRY_COMPARE(window.views().size(), 1);
        QCOMPARE(window.views().constFirst(), second);
        QVERIFY(second->isOver());
        QCOMPARE(window.tabs->currentWidget(), second);
    }

    void aDaemonWithoutTheFeatureAfterAReconnectLeavesNoPageTab() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First")}),
                                pages("two", "z", {page("z", "Other")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        QCOMPARE(window.views().size(), 1);
        auto* first = window.view("a");
        window.tabs->setCurrentWidget(first);
        QTRY_COMPARE(daemon.count("browser_tab.watch"), 1);
        QTest::qWait(50);
        daemon.send("browser_tab.frame",
                    {{"watch_id", "watch-1"}, {"page_id", "a"}, {"frame", 1}, {"data", picture()}});
        QTRY_VERIFY(first->hasPicture());

        daemon.features = {};
        daemon.socket->disconnectFromServer();
        QTRY_VERIFY(!client.isReady());
        // A lost connection alone takes no tab away.
        QCOMPARE(window.views().size(), 1);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(client.isReady());
        QTRY_VERIFY(window.views().isEmpty());
        QCOMPARE(window.tabs->count(), 1);
        QVERIFY(!window.browser->isOffered());
        window.session = "two";
        window.browser->selectionChanged();
        QVERIFY(window.views().isEmpty());
    }

    // A closing window destroys the pane, with its tabs, before the object that filled it.
    void closingTheWindowWithPageTabsIsSafe() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First"), page("b", "Second")}),
                                pages("two", "z", {page("z", "Other")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        QCOMPARE(window.views().size(), 1);
        window.session = "two";
        window.browser->selectionChanged();
        window.showBrowser();
        window.session = "one";
        window.browser->selectionChanged();
        QPointer<BrowserPageView> view = window.view("a");
        delete std::exchange(window.tabs, nullptr);
        QVERIFY(view.isNull());
        window.browser.reset();
    }

    void closingTheLastTabWaitsForShowBrowser() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        window.close(window.view("a"));

        const QJsonArray two{page("a", "First"), page("b", "Second")};
        daemon.send("browser_tab.pages", pages("one", "b", two));
        QTest::qWait(100);
        QVERIFY(window.views().isEmpty());
        QVERIFY(window.browser->isOffered());

        window.tabs->hide();
        window.browser->showPages();
        QVERIFY(window.tabs->isVisible());
        QCOMPARE(window.views().size(), 1);
        QCOMPARE(window.tabs->currentWidget(), window.view("b"));
    }

    void aLastTabThatGoesWithItsPageWaitsForShowBrowser() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        QCOMPARE(window.views().size(), 1);

        // The page ends behind the Report tab, so its tab has nothing to keep.
        daemon.send("browser_tab.pages",
                    pages("one", {}, {}, {QJsonObject{{"page_id", "a"}, {"reason", "closed"}}}));
        QTRY_VERIFY(window.views().isEmpty());
        daemon.send("browser_tab.pages", pages("one", "c", {page("c", "Third")}));
        QTRY_VERIFY(window.browser->isOffered());
        QTest::qWait(100);
        QVERIFY(window.views().isEmpty());

        window.browser->showPages();
        QCOMPARE(window.views().size(), 1);
        QCOMPARE(window.views().constFirst()->pageId(), QString("c"));
    }

    void onlyTheSelectedConversationHasPageTabs() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "First"), page("b", "Second")}),
                                pages("two", "z", {page("z", "Other")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        daemon.send("browser_tab.pages",
                    pages("one", "b", {page("a", "First"), page("b", "Second")}));
        QTRY_COMPARE(window.browser->client().conversation("one").activePageId, QString("b"));
        window.showBrowser();
        QCOMPARE(window.views().size(), 2);
        window.tabs->setCurrentWidget(window.view("b"));
        window.tabs->tabBar()->moveTab(window.tabs->indexOf(window.view("b")),
                                       window.tabs->indexOf(window.view("a")));
        const auto order = window.views();

        window.session = "two";
        window.browser->selectionChanged();
        window.browser->showPages();
        QCOMPARE(window.views().size(), 1);
        QCOMPARE(window.views().constFirst()->pageId(), QString("z"));
        QVERIFY(window.tabs->indexOf(window.report) >= 0);

        window.session = "one";
        window.browser->selectionChanged();
        QCOMPARE(window.views(), order);
        QCOMPARE(window.tabs->currentWidget(), window.view("b"));
    }

    void aRefusedPageSaysSoAndOpensTheSettings() {
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages("one", "a", {page("a", "", "refused")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        QCOMPARE(window.views().size(), 1);
        auto* view = window.view("a");
        window.tabs->setCurrentWidget(view);
        auto* refused = view->findChild<QWidget*>("browserRefused");
        QVERIFY(refused->isVisible());
        QVERIFY(!view->findChild<QWidget*>("browserWaiting")->isVisible());
        QTest::qWait(50);
        QCOMPARE(daemon.count("browser_tab.watch"), 0);
        // The whole title shows, on as many lines as its width needs.
        for (auto* label : refused->findChildren<QLabel*>())
            if (label->text() == "This website is not allowed") {
                QTest::qWait(50);
                QVERIFY(label->height() >= label->heightForWidth(label->width()));
            }
        auto* open = refused->findChild<QAbstractButton*>();
        QVERIFY(open != nullptr);
        open->click();
        QCOMPARE(window.settingsOpened, 1);
    }

    void reducedMotionMovesThePointerAtOnce() {
        qputenv("FAIFOCODE_REDUCED_MOTION", "1");
        const auto restore = qScopeGuard([] { qunsetenv("FAIFOCODE_REDUCED_MOTION"); });
        BrowserPageView view;
        view.setPage({"a", "First", "https://example.test", {}, QSize(1280, 800), false});
        view.resize(640, 400);
        view.show();
        QImage frame(1280, 800, QImage::Format_RGB32);
        frame.fill(Qt::white);
        view.setFrame(1, frame);
        view.setActivity("type", QPointF(100, 100), "Claude");
        view.setActivity("hover", QPointF(1000, 600), "Claude");
        auto* pointer = static_cast<AgentPointer*>(view.findChild<QWidget*>("browserPointer"));
        QVERIFY(!pointer->isAnimated());
        QCOMPARE(pointer->target(), QPointF(500, 300));
        // The label is text to a screen reader, not paint.
        auto* label = pointer->findChild<QLabel*>("browserPointerLabel");
        QVERIFY(label != nullptr);
        QCOMPARE(label->text(), QStringLiteral("Claude · Hover"));
    }

    // Pictures to lay beside the mock (mockups/qt/evidence/workflows/browser-*.png).
    void captures() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_BROWSER_TAB_CAPTURE_DIR");
        if (folder.isEmpty())
            QSKIP("Set FAIFOCODE_BROWSER_TAB_CAPTURE_DIR to write the captures.");
        auto& appearance = faifo::Appearance::instance();
        const auto mode = appearance.mode();
        const auto restore = qScopeGuard([&appearance, mode] {
            appearance.setMode(mode);
            appearance.setZoom(1.0);
        });
        FakeDaemon daemon(socket_);
        daemon.conversations = {pages(
            "one", "a", {page("a", "Orders"), page("b", "Waiting"), page("c", "", "refused")})};
        faifocode::remote::DaemonClient client;
        Window window(&client);
        client.call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY(window.browser->isOffered());
        window.showBrowser();
        const QJsonArray opened{page("a", "Orders"), page("b", "Waiting"),
                                page("c", "", "refused")};
        for (const auto* active : {"b", "c"}) {
            daemon.send("browser_tab.pages", pages("one", active, opened));
            QTRY_COMPARE(window.browser->client().conversation("one").activePageId,
                         QString(active));
            window.showBrowser();
        }
        QCOMPARE(window.views().size(), 3);
        auto* live = window.view("a");
        window.tabs->setCurrentWidget(live);
        QTRY_COMPARE(daemon.count("browser_tab.watch"), 1);
        QTest::qWait(50);
        daemon.send("browser_tab.frame",
                    {{"watch_id", "watch-1"}, {"page_id", "a"}, {"frame", 1}, {"data", picture()}});
        QTRY_VERIFY(live->hasPicture());
        daemon.send("browser_tab.activity", {{"watch_id", "watch-1"},
                                             {"page_id", "a"},
                                             {"action", "click"},
                                             {"x", 640},
                                             {"y", 400}});
        QTest::qWait(600);

        const auto capture = [&](const QString& state, BrowserPageView* view) {
            window.tabs->setCurrentWidget(view);
            for (const auto theme :
                 {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
                appearance.setMode(theme);
                const bool dark = theme == faifo::Appearance::Mode::Dark;
                QPalette palette = window.widget.palette();
                palette.setColor(QPalette::Window,
                                 faifo::Tokens::color(u"panel-bg", appearance.theme()));
                window.widget.setPalette(palette);
                for (const auto& [width, zoom] :
                     {std::pair{1200, 1.0}, std::pair{760, 1.0}, std::pair{1200, 1.25}}) {
                    appearance.setZoom(zoom);
                    window.widget.resize(width, 640);
                    QTest::qWait(80);
                    QVERIFY(
                        window.widget.grab().save(QStringLiteral("%1/%2-%3-%4-%5.png")
                                                      .arg(folder, state, dark ? "dark" : "light")
                                                      .arg(width)
                                                      .arg(qRound(zoom * 100))));
                }
            }
        };
        capture("live", live);
        capture("waiting", window.view("b"));
        capture("refused", window.view("c"));
        window.tabs->setCurrentWidget(live);
        QTRY_COMPARE(daemon.count("browser_tab.watch"), 3);
        QTest::qWait(50);
        daemon.send("browser_tab.frame",
                    {{"watch_id", "watch-3"}, {"page_id", "a"}, {"frame", 2}, {"data", picture()}});
        QTest::qWait(100);
        daemon.send("browser_tab.pages",
                    pages("one", {}, {}, {QJsonObject{{"page_id", "a"}, {"reason", "closed"}}}));
        QTRY_VERIFY(live->isOver());
        capture("over", live);
    }

  private:
    QTemporaryDir directory_;
    QString socket_;
    int sockets_{0};
};

QTEST_MAIN(BrowserTabsTest)
#include "BrowserTabsTest.moc"
