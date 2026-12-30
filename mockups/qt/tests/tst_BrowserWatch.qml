// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtTest
import "../qml/workflows"

TestCase {
    name: "BrowserWatch"
    BrowserWatchModel { id: browser }
    SignalSpy { id: opened; target: browser; signalName: "opened" }
    SignalSpy { id: finished; target: browser; signalName: "finished" }
    function init() { browser.start("4583", "idle"); browser.playing = false; opened.clear(); finished.clear() }

    function test_each_page_opens_once() {
        browser.open("trails")
        browser.open("ridge")
        browser.open("trails")
        compare(opened.count, 2)
        compare(browser.agentPage, "trails")
        browser.end()
        compare(finished.count, 2)
        browser.open("trails")
        compare(opened.count, 2)
        browser.nextTurn()
        browser.open("trails")
        compare(opened.count, 3)
        compare(browser.openPages.length, 1)
    }
    function test_the_agent_goes_back_to_an_open_page() {
        browser.open("trails")
        browser.open("ridge")
        browser.close("ridge")
        compare(browser.agentPage, "trails")
        browser.close("trails")
        compare(browser.agentPage, "")
    }
    function test_only_the_last_tab_of_an_open_page_dismisses() {
        browser.open("trails")
        browser.open("ridge")
        browser.closedByUser("ridge", 1)
        verify(!browser.dismissed)
        browser.closedByUser("trails", 0)
        verify(browser.dismissed)
        browser.end()
        browser.nextTurn()
        verify(!browser.dismissed)
        browser.open("trails")
        browser.close("trails")
        browser.closedByUser("trails", 0)
        verify(!browser.dismissed)
    }
    function test_last_picture_stays_with_its_reason_data() {
        return [
            { tag: "closed", run: () => browser.close("trails"), reason: "closed" },
            { tag: "ended", run: () => browser.end(), reason: "turn_ended" },
            { tag: "stopped", run: () => browser.stop(), reason: "turn_ended" },
            { tag: "crashed", run: () => browser.crash(), reason: "browser_exited" }
        ]
    }
    function test_last_picture_stays_with_its_reason(data) {
        browser.open("trails")
        browser.picture("trails")
        browser.type()
        data.run()
        const page = browser.page("trails")
        compare(page.ended, data.reason)
        verify(page.picture && page.filtered)
        compare(browser.pointer, null)
        compare(browser.openPages.length, 0)
        browser.nextTurn()
        verify(browser.page("trails").filtered)
    }
    function test_refused_page_has_no_picture() {
        browser.open("tiles")
        browser.picture("tiles")
        verify(!browser.page("tiles").picture)
        compare(browser.nameOf("tiles"), "tiles.example.com")
        compare(browser.steps[0].status, "failed")
    }
    function test_chrome_action_requires_an_open_windowed_page() {
        browser.open("trails")
        compare(browser.windowPage, null)

        browser.start("4583", "idle", true)
        browser.playing = false
        browser.open("tiles")
        compare(browser.windowPage, null)
        browser.open("trails")
        browser.open("ridge")
        compare(browser.windowPage.id, "ridge")
        browser.open("tiles")
        compare(browser.windowPage.id, "ridge")
        browser.closeAll("closed")
        compare(browser.windowPage, null)
    }
    function test_no_call_names_the_typed_text() {
        browser.open("trails")
        browser.picture("trails")
        browser.type()
        browser.click()
        verify(!JSON.stringify([browser.steps, browser.pointer]).includes("ridge"))
    }
}
