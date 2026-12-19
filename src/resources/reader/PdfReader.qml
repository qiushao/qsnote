import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Pdf

Item {
    id: root
    property bool restored: false
    // Older sessions stored only the scale. Their default was 100%.
    property bool fitWidth: savedState.fitWidth ?? (!savedState.zoom || savedState.zoom === 1)
    property bool fitting: false
    readonly property int pageCount: doc.pageCount
    readonly property int currentPage: view.currentPage
    property alias zoomFactor: view.renderScale
    onZoomFactorChanged: {
        if (restored && !fitting) fitWidth = false
        readerSettings.viewChanged()
    }
    onPageCountChanged: readerSettings.viewChanged()
    onCurrentPageChanged: readerSettings.viewChanged()
    function goToPage(page) { view.goToPage(page) }
    function goToBookmark(page, location, zoom) { view.goToLocation(page, location, zoom) }
    function showFind() {
        search.visible = true
        search.forceActiveFocus()
        search.selectAll()
    }
    // The Qt 6.4 component exposes the current page but keeps the page offset in its TableView.
    readonly property var pages: {
        for (let i = 0; i < view.children.length; ++i)
            if (view.children[i] instanceof TableView) return view.children[i]
        return null
    }
    function fitToViewport() {
        if (!fitWidth || !pages || doc.status !== PdfDocument.Ready) return
        const width = pages.width - pages.ScrollBar.vertical.width
        if (width <= 0) return
        fitting = true
        preservePage(() => view.scaleToWidth(width, view.height))
        fitting = false
    }
    function setZoom(scale) {
        preservePage(() => { view.renderScale = scale })
    }
    function preservePage(changeScale) {
        const page = pages ? pages.topRow : -1
        const item = page >= 0 ? pages.itemAtCell(0, page) : null
        const offset = item ? (pages.contentY - item.y) / view.renderScale : 0
        changeScale()
        if (restored && item) {
            pages.forceLayout()
            pages.positionViewAtRow(page, TableView.AlignTop, offset * view.renderScale)
        }
    }
    function savePosition() {
        if (!restored || !pages || pages.topRow < 0) return
        const item = pages.itemAtCell(0, pages.topRow)
        if (item) readerSettings.savePdf(pages.topRow, pages.contentX - item.x,
                                         pages.contentY - item.y, view.renderScale, fitWidth)
    }
    function selectResult(index) {
        view.searchModel.currentResult = index
        const link = view.searchModel.currentResultLink
        // Position after the model's own navigation and any pending scale/layout changes.
        Qt.callLater(function() {
            if (!pages || !link.valid) return
            pages.forceLayout()
            pages.positionViewAtRow(link.page, TableView.AlignTop,
                                    Math.max(0, link.location.y * view.renderScale - 10))
            pages.forceLayout()
            pages.positionViewAtColumn(0, TableView.AlignLeft,
                                       Math.max(0, link.location.x * view.renderScale - 10))
        })
    }
    PdfDocument { id: doc; source: bookUrl }
    PdfBookmarkModel { objectName: "pdfBookmarks"; document: doc }
    ColumnLayout {
        anchors.fill: parent
        TextField {
            id: search
            Layout.fillWidth: true
            visible: false
            placeholderText: qsTranslate("EbookReader", "输入关键词，按回车搜索整本书")
            onAccepted: view.searchString = text
            Keys.onEscapePressed: { visible = false; view.searchString = "" }
        }
        ListView {
            id: results
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(root.height / 3, contentHeight)
            visible: search.visible && count > 0
            clip: true
            model: view.searchModel
            delegate: ItemDelegate {
                width: results.width
                text: (model.page + 1) + "   " + model.contextBefore + view.searchString + model.contextAfter
                onClicked: root.selectResult(index)
            }
        }
        PdfMultiPageView {
            id: view
            Layout.fillWidth: true
            Layout.fillHeight: true
            document: doc
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.NoButton
                scrollGestureEnabled: false
                onWheel: function(event) {
                    if (!pages || event.modifiers !== Qt.NoModifier || !event.angleDelta.y || event.angleDelta.x) {
                        event.accepted = false
                        return
                    }
                    const bar = pages.ScrollBar.vertical
                    // Use Qt's single-notch distance without accumulating flick velocity.
                    const distance = event.angleDelta.y / 120 * Qt.styleHints.wheelScrollLines * 24
                    if (!distance || pages.contentHeight <= pages.height) return
                    const previousStep = bar.stepSize
                    bar.stepSize = Math.abs(distance) / pages.contentHeight
                    if (distance < 0) bar.increase()
                    else bar.decrease()
                    bar.stepSize = previousStep
                }
            }
            onWidthChanged: if (root.restored && root.fitWidth) Qt.callLater(root.fitToViewport)
            onCurrentPageRenderingStatusChanged: {
                if (!root.restored && currentPageRenderingStatus === Image.Ready) {
                    const savedScale = savedState.zoom || 1
                    if (root.fitWidth) root.fitToViewport()
                    else renderScale = savedScale
                    root.restored = true
                    if (savedState.zoom) {
                        Qt.callLater(function() {
                            pages.forceLayout()
                            goToLocation(savedState.page || 0,
                                         Qt.point((savedState.x || 0) / savedScale + 10 / renderScale,
                                                  (savedState.y || 0) / savedScale + 10 / renderScale), renderScale)
                        })
                    }
                }
            }
        }
    }
    Label {
        anchors.centerIn: parent
        visible: doc.status === PdfDocument.Error
        text: doc.error || qsTranslate("EbookReader", "无法打开此 PDF。")
    }
}
