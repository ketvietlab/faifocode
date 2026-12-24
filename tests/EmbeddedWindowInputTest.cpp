#include "app/EmbeddedWindowInput.h"
#include "app/LinuxDisplay.h"

#include <QInputMethodEvent>
#include <QLineEdit>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickView>
#include <QTest>
#include <QVBoxLayout>

#include <memory>

using namespace faifocode;

// The keys go to the top-level window here, which is what a Wayland compositor does.
class EmbeddedWindowInputTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        window_ = std::make_unique<QWidget>();
        auto* layout = new QVBoxLayout(window_.get());
        edit_ = new QLineEdit;
        view_ = new QQuickView;
        container_ = QWidget::createWindowContainer(view_);
        container_->setFocusPolicy(Qt::StrongFocus);
        layout->addWidget(edit_);
        layout->addWidget(container_);
        auto* component = new QQmlComponent(view_->engine(), view_);
        component->setData("import QtQuick\n"
                           "Item {\n"
                           "  TextInput { objectName: 'field'; focus: true; x: 20; y: 30\n"
                           "              width: 200; height: 30 }\n"
                           "}",
                           {});
        view_->setContent({}, component, component->create());
        QVERIFY2(view_->rootObject() != nullptr, qPrintable(component->errorString()));
        field_ = view_->rootObject()->findChild<QQuickItem*>(QStringLiteral("field"));
        window_->resize(400, 300);
        window_->show();
        window_->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(window_.get()));
        QVERIFY(QTest::qWaitForWindowExposed(view_));
        input_ = std::make_unique<EmbeddedWindowInput>(nullptr);
        edit_->setFocus();
    }

    void cleanup() {
        input_.reset();
        window_.reset();
    }

    void typingGoesToTheViewThatWasClicked() {
        type("one");
        QCOMPARE(edit_->text(), QStringLiteral("one"));

        QTest::mouseClick(view_, Qt::LeftButton, {}, {30, 40});
        QVERIFY(container_->hasFocus());
        QTRY_VERIFY(field_->hasActiveFocus());
        type("two");
        QCOMPARE(text(), QStringLiteral("two"));
        QCOMPARE(edit_->text(), QStringLiteral("one"));

        edit_->setFocus();
        type("!");
        QCOMPARE(edit_->text(), QStringLiteral("one!"));
        QCOMPARE(text(), QStringLiteral("two"));
    }

    void theInputMethodFollowsTheFocus() {
        container_->setFocus();
        QTRY_COMPARE(QGuiApplication::focusObject(), field_);
        QVERIFY(field_->hasActiveFocus());
        // Qt still counts the main window as the active one: its menus and shortcuts stay on.
        QCOMPARE(QApplication::activeWindow(), window_.get());

        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("tiếng Việt"));
        QCoreApplication::sendEvent(QGuiApplication::focusObject(), &commit);
        QCOMPARE(text(), QStringLiteral("tiếng Việt"));

        edit_->setFocus();
        QTRY_COMPARE(QGuiApplication::focusObject(), edit_);
    }

    void x11IsPreferredWhenTheSessionHasIt() {
        const auto platform = qgetenv("QT_QPA_PLATFORM");
        const auto display = qgetenv("DISPLAY");
        const auto current = [] { return qgetenv("QT_QPA_PLATFORM"); };
        qunsetenv("QT_QPA_PLATFORM");
        qputenv("DISPLAY", ":0");
        {
            const LinuxDisplay choice;
            QCOMPARE(current(), QByteArray("xcb;wayland"));
        }
        // Children the app starts do not inherit it.
        QVERIFY(!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"));
        qunsetenv("DISPLAY");
        {
            const LinuxDisplay choice;
            QVERIFY(current().isEmpty());
        }
        qputenv("DISPLAY", ":0");
        qputenv("QT_QPA_PLATFORM", "wayland");
        {
            const LinuxDisplay choice;
            QCOMPARE(current(), QByteArray("wayland"));
        }
        QCOMPARE(current(), QByteArray("wayland"));
        qputenv("QT_QPA_PLATFORM", platform);
        if (display.isNull())
            qunsetenv("DISPLAY");
        else
            qputenv("DISPLAY", display);
    }

  private:
    void type(const char* characters) const {
        for (const auto* next = characters; *next != '\0'; ++next)
            QTest::keyClick(window_->windowHandle(), *next);
    }
    [[nodiscard]] QString text() const { return field_->property("text").toString(); }

    std::unique_ptr<QWidget> window_;
    std::unique_ptr<EmbeddedWindowInput> input_;
    QLineEdit* edit_{nullptr};
    QQuickView* view_{nullptr};
    QWidget* container_{nullptr};
    QQuickItem* field_{nullptr};
};

QTEST_MAIN(EmbeddedWindowInputTest)
#include "EmbeddedWindowInputTest.moc"
