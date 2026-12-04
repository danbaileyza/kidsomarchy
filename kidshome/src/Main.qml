import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window
    width: 1100
    height: 720
    // At login, stay hidden until kidsd says this is a kid's account.
    visible: !waitForKid || home.status === "ready"
    title: qsTr("Home")
    color: "#121212"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    readonly property bool young: home.age > 0 && home.age <= 7
    // "home" or "sites"
    property string page: startPage === "sites" ? "sites" : "home"

    readonly property string workshopNote:
        home.workshop === "open" ? qsTr("Build games and toys")
        : home.workshop === "closed" ? (home.opens !== "" && home.opens !== "00:00"
            ? qsTr("Closed now. Opens at %1").arg(home.opens) : qsTr("Closed now"))
        : home.workshop === "used_up" ? qsTr("All done for today")
        : home.workshop === "not_ready" ? qsTr("Not ready yet")
        : qsTr("Turned off")

    component Tile: Button {
        id: tile
        property string emoji
        property string label
        property string note
        property bool dim: false
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredWidth: 1 // equal widths, whatever the text
        Layout.minimumHeight: 160
        flat: true
        hoverEnabled: true
        opacity: dim ? 0.55 : 1
        background: Rectangle {
            radius: Math.max(theme.radius, 18)
            color: tile.down ? Qt.darker(theme.accent, 1.6) : tile.hovered || tile.activeFocus ? "#2a2f3a" : "#1d2129"
            border.width: tile.activeFocus ? 3 : 0
            border.color: theme.accent
        }
        contentItem: Item {
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 24
                spacing: 10
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: tile.emoji
                    font.pixelSize: window.young ? 84 : 72
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: tile.label
                    font.pixelSize: window.young ? 34 : 30
                    font.bold: true
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: parent.width
                    visible: tile.note !== ""
                    text: tile.note
                    font.pixelSize: window.young ? 20 : 18
                    opacity: 0.75
                    elide: Text.ElideRight
                }
            }
        }
        Keys.onReturnPressed: clicked()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Math.min(48, window.width * 0.04)
        spacing: 28

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: home.status === "ready" ? (window.page === "sites" ? qsTr("Websites") : qsTr("Hi %1!").arg(home.kidName))
                : home.status === "loading" ? qsTr("Getting ready...")
                : home.status === "not_a_kid" ? qsTr("Home is for kids' accounts.")
                : qsTr("Something isn't working. Ask a grown-up.")
            font.pixelSize: window.young ? 56 : 48
            font.bold: true
            wrapMode: Text.WordWrap
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: window.width > 900 ? 3 : 2
            rowSpacing: 20
            columnSpacing: 20
            visible: home.status === "ready" && window.page === "home"

            Tile {
                id: tvTile
                emoji: "📺"
                label: qsTr("Kids TV")
                note: qsTr("Videos picked for you")
                focus: true
                onClicked: home.open("tv")
            }
            Tile {
                emoji: "🛠️"
                label: qsTr("Workshop")
                note: window.workshopNote
                dim: home.workshop !== "open"
                onClicked: home.open("workshop")
            }
            Tile {
                emoji: "🌐"
                label: qsTr("Websites")
                note: qsTr("Sites picked for you")
                onClicked: {
                    window.page = "sites"
                    sitesView.forceActiveFocus()
                }
            }
        }

        // The websites page: one tile per site, a click opens it.
        GridView {
            id: sitesView
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: home.status === "ready" && window.page === "sites"
            clip: true
            readonly property int perRow: Math.max(2, Math.floor(width / 260))
            cellWidth: Math.floor(width / perRow)
            cellHeight: window.young ? 220 : 200
            model: home.sites
            keyNavigationEnabled: true
            // Shown whenever there are more sites below, so kids know to scroll.
            ScrollBar.vertical: ScrollBar {
                policy: sitesView.contentHeight > sitesView.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                width: 14
            }
            delegate: Item {
                id: cell
                required property var modelData
                required property int index
                width: sitesView.cellWidth
                height: sitesView.cellHeight
                Button {
                    id: site
                    anchors.fill: parent
                    anchors.margins: 10
                    flat: true
                    hoverEnabled: true
                    focus: cell.index === sitesView.currentIndex
                    background: Rectangle {
                        radius: Math.max(theme.radius, 18)
                        color: site.down ? Qt.darker(theme.accent, 1.6)
                             : site.hovered || (sitesView.activeFocus && cell.index === sitesView.currentIndex) ? "#2a2f3a" : "#1d2129"
                        border.width: sitesView.activeFocus && cell.index === sitesView.currentIndex ? 3 : 0
                        border.color: theme.accent
                    }
                    contentItem: Item {
                        ColumnLayout {
                            anchors.centerIn: parent
                            width: parent.width - 20
                            spacing: 12
                            Item {
                                Layout.alignment: Qt.AlignHCenter
                                implicitWidth: 72
                                implicitHeight: 72
                                // The site's own icon when it loads; the emoji until then, or instead.
                                Image {
                                    id: siteIcon
                                    anchors.fill: parent
                                    source: "https://" + cell.modelData.host + "/apple-touch-icon.png"
                                    sourceSize: Qt.size(144, 144)
                                    fillMode: Image.PreserveAspectFit
                                    asynchronous: true
                                    smooth: true
                                    onStatusChanged: if (status === Image.Error && source.toString().indexOf("apple-touch-icon") !== -1)
                                        source = "https://" + cell.modelData.host + "/favicon.ico"
                                }
                                Label {
                                    anchors.centerIn: parent
                                    visible: siteIcon.status !== Image.Ready
                                    text: cell.modelData.emoji
                                    font.pixelSize: 60
                                }
                            }
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                Layout.maximumWidth: parent.width
                                text: cell.modelData.name
                                font.pixelSize: window.young ? 26 : 22
                                font.bold: true
                                elide: Text.ElideRight
                            }
                        }
                    }
                    onClicked: {
                        sitesView.currentIndex = cell.index
                        home.openSite(cell.modelData.host)
                    }
                }
            }
            Keys.onReturnPressed: if (currentIndex >= 0) home.openSite(home.sites[currentIndex].host)
            Keys.onEscapePressed: window.page = "home"
        }

        RowLayout {
            Layout.fillWidth: true
            visible: home.status === "ready"
            Button {
                visible: window.page === "sites"
                text: qsTr("← Home")
                flat: true
                font.pixelSize: 20
                onClicked: {
                    window.page = "home"
                    tvTile.forceActiveFocus()
                }
            }
            Button {
                visible: window.page === "sites"
                text: qsTr("🌐  Open the browser")
                flat: true
                font.pixelSize: 20
                onClicked: home.open("browser")
            }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("👋  Log out")
                flat: true
                font.pixelSize: 20
                onClicked: home.open("logout")
            }
        }
    }

    Component.onCompleted: tvTile.forceActiveFocus()
}
