import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtWebEngine

ApplicationWindow {
    id: window
    width: 1400
    height: 860
    visible: true
    title: qsTr("Workshop")
    color: "#121212"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    // Bigger type for younger kids.
    readonly property int textSize: backend.age > 0 && backend.age <= 7 ? 22 : 18

    readonly property string statusText:
        backend.status === "loading" ? qsTr("Getting ready...")
        : backend.status === "no_daemon" ? qsTr("Workshop can't reach the computer's helper. Ask a grown-up.")
        : backend.status === "not_a_kid" ? qsTr("Workshop is for kids' accounts.")
        : backend.status === "untrusted" ? qsTr("Workshop couldn't check the computer's helper. Ask a grown-up.")
        : backend.status === "disabled" ? qsTr("Workshop is turned off right now.")
        : backend.status === "closed" ? (backend.opens !== "" && backend.opens !== "00:00"
            ? qsTr("Workshop is closed right now. It opens at %1.").arg(backend.opens)
            : qsTr("Workshop is closed right now. It opens again later!"))
        : backend.status === "used_up" ? qsTr("That's all the building for today. Come back tomorrow!")
        : backend.status === "not_configured" ? qsTr("Workshop isn't set up yet. Ask a grown-up.")
        : backend.status === "error" ? qsTr("Something went wrong. Ask a grown-up.")
        : ""

    // Development only (workshop --dev --project NAME --say TEXT --shot FILE).
    property bool devSent: false
    Connections {
        target: backend
        function onChanged() {
            if (devProject !== "" && backend.status === "ready" && backend.project === "") backend.newProject(devProject)
            if (devSay !== "" && !window.devSent && backend.status === "ready" && backend.project !== "") {
                window.devSent = true
                backend.say(devSay)
            }
        }
    }
    Timer {
        interval: 3000
        repeat: true
        running: devShot !== ""
        onTriggered: backend.saveWindow(window, devShot)
    }

    function send() {
        if (input.text.trim() === "" || backend.busy) return
        backend.say(input.text)
        input.text = ""
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // Projects
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: Math.min(230, window.width * 0.2)
            color: "#181818"

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 12

                Label {
                    text: backend.kidName ? qsTr("%1's Workshop").arg(backend.kidName) : qsTr("Workshop")
                    font.pixelSize: 24
                    font.bold: true
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }

                Button {
                    Layout.fillWidth: true
                    text: qsTr("+ New project")
                    font.pixelSize: window.textSize
                    highlighted: true
                    enabled: !backend.busy
                    onClicked: backend.newProject()
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: backend.projects
                    delegate: ItemDelegate {
                        required property string modelData
                        width: ListView.view.width
                        text: modelData
                        font.pixelSize: window.textSize - 2
                        highlighted: modelData === backend.project
                        enabled: !backend.busy
                        onClicked: backend.openProject(modelData)
                    }
                }

                // Today's building budget, shown as energy, not money.
                Label { text: qsTr("Building power"); font.pixelSize: 14; opacity: 0.8 }
                ProgressBar {
                    Layout.fillWidth: true
                    value: backend.energy
                }
            }
        }

        // Chat
        ColumnLayout {
            Layout.fillHeight: true
            // Nested layouts fill the width by default; the preview should get it.
            Layout.fillWidth: false
            Layout.preferredWidth: Math.min(520, window.width * 0.36)
            Layout.maximumWidth: Math.min(520, window.width * 0.36)
            Layout.margins: 16
            spacing: 10

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 14
                opacity: 0.75
                text: qsTr("Workshop is an AI: a computer program, not a person. A grown-up can read these chats.")
            }

            Label {
                Layout.fillWidth: true
                visible: text !== ""
                wrapMode: Text.WordWrap
                font.pixelSize: window.textSize
                color: theme.accent
                text: window.statusText !== "" ? window.statusText
                    : backend.project === "" ? qsTr("Start a new project, or pick one on the left.")
                    : ""
            }

            ListView {
                id: chat
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 10
                model: backend.messages
                onCountChanged: positionViewAtEnd()
                delegate: Item {
                    required property var modelData
                    width: chat.width
                    height: bubble.height
                    // Read this reply aloud.
                    ToolButton {
                        anchors.left: bubble.right
                        anchors.leftMargin: 4
                        anchors.verticalCenter: bubble.verticalCenter
                        visible: readAloud.available && modelData.role === "workshop"
                        text: "🔊"
                        font.pixelSize: 20
                        onClicked: readAloud.say(modelData.text)
                    }
                    Rectangle {
                        id: bubble
                        anchors.right: modelData.role === "kid" ? parent.right : undefined
                        width: Math.min(chat.width * 0.88, text.implicitWidth + 28)
                        height: text.implicitHeight + 20
                        radius: Math.max(theme.radius, 12)
                        color: modelData.role === "kid" ? theme.accent : modelData.role === "note" ? "#2a2a2a" : "#1f2a36"
                        Label {
                            id: text
                            anchors.centerIn: parent
                            width: Math.min(chat.width * 0.88 - 28, implicitWidth)
                            wrapMode: Text.WordWrap
                            textFormat: Text.PlainText
                            font.pixelSize: window.textSize
                            font.italic: modelData.role === "note"
                            color: modelData.role === "kid" ? theme.accentForeground : "white"
                            text: modelData.text
                        }
                    }
                }
            }

            Label {
                visible: backend.busy
                text: qsTr("Building...")
                font.pixelSize: window.textSize
                color: theme.accent
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ScrollView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 96
                    TextArea {
                        id: input
                        enabled: backend.project !== "" && backend.status === "ready"
                        placeholderText: qsTr("What should we make?")
                        wrapMode: TextEdit.Wrap
                        font.pixelSize: window.textSize
                        Keys.onReturnPressed: (event) => {
                            if (event.modifiers & Qt.ShiftModifier) event.accepted = false
                            else window.send()
                        }
                    }
                }
                Button {
                    text: qsTr("Send")
                    highlighted: true
                    font.pixelSize: window.textSize
                    enabled: input.enabled && !backend.busy && input.text.trim() !== ""
                    onClicked: window.send()
                }
            }

            Button {
                visible: backend.canRetry
                text: qsTr("Try again")
                highlighted: true
                font.pixelSize: window.textSize
                enabled: !backend.busy
                onClicked: backend.retry()
            }

            RowLayout {
                Layout.fillWidth: true
                Button {
                    text: qsTr("Fresh chat")
                    flat: true
                    enabled: backend.project !== "" && !backend.busy
                    onClicked: backend.freshChat()
                }
                Item { Layout.fillWidth: true }
                Button {
                    visible: readAloud.speaking
                    text: qsTr("⏹ Stop")
                    flat: true
                    onClicked: readAloud.stop()
                }
                Switch {
                    visible: readAloud.available
                    text: qsTr("Read replies aloud")
                    checked: readAloud.autoRead
                    onToggled: readAloud.autoRead = checked
                }
            }
        }

        // Preview: only this project's files, nothing from the internet.
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "#000000"

            Label {
                anchors.centerIn: parent
                visible: backend.previewUrl === ""
                text: qsTr("Your creation shows up here")
                font.pixelSize: window.textSize
                opacity: 0.6
            }

            WebEngineView {
                id: preview
                anchors.fill: parent
                visible: backend.previewUrl !== ""
                profile: previewProfile
                url: backend.previewUrl
                settings.javascriptCanOpenWindows: false
                settings.localContentCanAccessRemoteUrls: false
                settings.localContentCanAccessFileUrls: false
                settings.playbackRequiresUserGesture: false
                onNavigationRequested: (request) => {
                    if (request.isMainFrame && !backend.allowNavigation(request.url)) request.reject()
                }
                onNewWindowRequested: (request) => {} // not accepted: no new windows
                onPermissionRequested: (permission) => permission.deny()
                onContextMenuRequested: (request) => request.accepted = true
                Component.onCompleted: {
                    // Runs before the page's own scripts in every frame, and
                    // switches off the connections the request guard can't see.
                    const script = WebEngine.script()
                    script.name = "workshop-lockdown"
                    script.sourceCode = backend.lockdownScript()
                    script.injectionPoint = WebEngineScript.DocumentCreation
                    script.worldId = WebEngineScript.MainWorld
                    script.runsOnSubFrames = true
                    preview.userScripts.insert(script)
                }
            }
        }
    }
}
