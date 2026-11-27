import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtWebEngine

ApplicationWindow {
    id: window
    width: 1100
    height: 720
    visible: true
    title: qsTr("Kids TV")
    color: "#121212"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    property string playing: ""      // video id on screen, or "" for the shelf
    property string playerState: "loading" // loading | playing | paused | buffering
    property real position: 0
    property real duration: 0
    property string notice: ""
    property string pendingPlay: autoPlay

    function play(id) {
        const html = backend.playerHtml(id)
        if (html === "") { notice = qsTr("That video isn't on your shelf."); return }
        notice = ""
        position = 0
        duration = 0
        playerState = "loading"
        playing = id
        web.loadHtml(html, backend.pageOrigin())
    }

    function backToShelf(message) {
        // Replace the player page at once, so nothing YouTube shows after a
        // video ends (suggestions, the end screen) ever reaches the screen.
        web.loadHtml(backend.blankHtml(), backend.pageOrigin())
        playing = ""
        notice = message || ""
        grid.forceActiveFocus()
    }

    function togglePause() {
        if (playing === "") return
        web.runJavaScript(playerState === "playing" ? "ktvPause()" : "ktvPlay()")
    }

    // Development only (kidstv --dev --play ID): start one video once the
    // shelf has loaded, so playback can be checked without clicking.
    Connections {
        target: backend
        function onChanged() {
            if (pendingPlay !== "" && backend.status === "ready" && playing === "") { const id = pendingPlay; pendingPlay = ""; window.play(id) }
        }
    }

    // Development only (--dev --play ID --check-end DIR): jump to 25 seconds
    // before the end, pause for a few seconds, resume, and save the window
    // every two seconds until a while after the video ends. This is how the
    // end-of-video and pause behaviour is checked by eye.
    property int checkStep: 0
    readonly property string overlayProbe: "(function(){function vis(e){var s=getComputedStyle(e);var r=e.getBoundingClientRect();return s.display!='none'&&s.visibility!='hidden'&&parseFloat(s.opacity)>0&&r.width>0&&r.height>0&&r.bottom>0&&r.right>0&&r.top<innerHeight&&r.left<innerWidth;}var out={};['ytmCustomControlHost','ytFullscreenVideoRecommendationsHost','ytFullscreenVideoRecommendationsRecommendation','ytmFullscreenRelatedVideosEntryPointViewModelHost','ytmSlimMetadataButtonRendererHost','ytp-chrome-top','ytp-ce-element','ytp-pause-overlay','ytp-endscreen-content'].forEach(function(c){var all=document.getElementsByClassName(c);if(!all.length)return;var v=0;for(var k=0;k<all.length;k++)if(vis(all[k]))v++;out[c]=v+'/'+all.length;});return JSON.stringify(out);})()"
    Timer {
        interval: 2000
        repeat: true
        running: checkEndDir !== "" && checkStep < 40
        onTriggered: {
            checkStep++
            const name = checkEndDir + "/" + String(checkStep).padStart(2, "0") + "-" + (playing === "" ? "shelf" : playerState) + ".png"
            backend.saveWindow(window, name)
            // Count YouTube's own overlays inside the player frame (end-screen
            // tiles, cards, title bar, pause overlay) and how many are visible.
            console.info("KTV frames " + web.mainFrame.children.length)
            const frames = web.mainFrame.children
            for (let i = 0; i < frames.length; i++)
                frames[i].runJavaScript(window.overlayProbe, r => console.info("KTV overlays " + checkStep + " " + r))
            if (playing !== "" && checkStep === 4) web.runJavaScript("player.seekTo(player.getDuration() - 25, true)")
            if (playing !== "" && checkStep === 6) web.runJavaScript("ktvPause()")
            if (playing !== "" && checkStep === 8) web.runJavaScript("ktvPlay()")
        }
    }

    Shortcut { sequences: ["Escape", "Backspace"]; context: Qt.ApplicationShortcut; enabled: playing !== ""; onActivated: backToShelf() }
    Shortcut { sequence: "Space"; context: Qt.ApplicationShortcut; enabled: playing !== ""; onActivated: togglePause() }

    // The shelf: only the videos a grown-up approved for this kid.
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 32
        spacing: 24
        visible: playing === ""

        Label {
            text: backend.kidName ? qsTr("Hi %1! Pick a video").arg(backend.kidName) : qsTr("Kids TV")
            font.pixelSize: 40
            font.bold: true
        }

        Label {
            Layout.fillWidth: true
            visible: text !== ""
            wrapMode: Text.WordWrap
            font.pixelSize: 22
            color: theme.accent
            text: notice !== "" ? notice
                : backend.status === "loading" ? qsTr("Getting your videos...")
                : backend.status === "no_daemon" ? qsTr("Kids TV can't reach the computer's helper. Ask a grown-up.")
                : backend.status === "not_a_kid" ? qsTr("Kids TV is for kids' accounts.")
                : backend.status === "error" ? qsTr("Something went wrong. Ask a grown-up.")
                : backend.videos.length === 0 ? qsTr("No videos yet. Ask a grown-up to add some!")
                : ""
        }

        GridView {
            id: grid
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            focus: true
            cellWidth: 340
            cellHeight: 260
            model: backend.videos
            keyNavigationWraps: true
            Keys.onReturnPressed: if (currentIndex >= 0) window.play(backend.videos[currentIndex].id)

            delegate: Item {
                required property var modelData
                required property int index
                width: grid.cellWidth
                height: grid.cellHeight

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 10
                    radius: Math.max(theme.radius, 12)
                    color: "#1e1e1e"
                    border.width: grid.currentIndex === index ? 4 : 0
                    border.color: theme.accent

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 10
                        Image {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 170
                            fillMode: Image.PreserveAspectCrop
                            source: "https://i.ytimg.com/vi/" + modelData.id + "/hqdefault.jpg"
                            asynchronous: true
                        }
                        Label {
                            Layout.fillWidth: true
                            text: modelData.title
                            font.pixelSize: 20
                            elide: Text.ElideRight
                            maximumLineCount: 2
                            wrapMode: Text.WordWrap
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: { grid.currentIndex = index; window.play(modelData.id) }
                    }
                }
            }
        }
    }

    // The player. The web view takes no input at all; everything the kid can
    // press is drawn by the app on top of it.
    Item {
        anchors.fill: parent
        visible: playing !== ""

        WebEngineView {
            id: web
            anchors.fill: parent
            enabled: false
            profile: kidsProfile
            settings.playbackRequiresUserGesture: false
            settings.javascriptCanOpenWindows: false
            settings.localContentCanAccessRemoteUrls: false
            onContextMenuRequested: (request) => request.accepted = true
            Component.onCompleted: {
                // Runs inside YouTube's player frame, in an isolated world,
                // and hides the player's own suggestions and overlays.
                const script = WebEngine.script()
                script.name = "kidstv-hide-overlays"
                script.sourceUrl = "qrc:/hide-overlays.js"
                script.injectionPoint = WebEngineScript.DocumentCreation
                script.worldId = WebEngineScript.ApplicationWorld
                script.runsOnSubFrames = true
                web.userScripts.insert(script)
            }
            onJavaScriptConsoleMessage: (level, message) => {
                if (debugLog) console.info(message)
                if (!message.startsWith("KTV ") || playing === "") return
                const parts = message.split(" ")
                if (parts[1] === "state") {
                    const s = parseInt(parts[2])
                    if (s === 0) window.backToShelf()
                    else if (s === 1) playerState = "playing"
                    else if (s === 2) playerState = "paused"
                    else if (s === 3) playerState = "buffering"
                } else if (parts[1] === "time") {
                    position = parseInt(parts[2])
                    duration = parseInt(parts[3])
                } else if (parts[1] === "error") {
                    window.backToShelf(qsTr("That video can't play here. Pick another one!"))
                }
            }
        }

        // Covers the player whenever it isn't playing, so YouTube's pause
        // screen and its suggestions are never visible.
        Rectangle {
            anchors.fill: parent
            color: "#000000"
            visible: playerState === "paused" || playerState === "loading"
            Image {
                anchors.fill: parent
                opacity: 0.35
                fillMode: Image.PreserveAspectCrop
                source: playing ? "https://i.ytimg.com/vi/" + playing + "/hqdefault.jpg" : ""
            }
            Label {
                anchors.centerIn: parent
                text: playerState === "loading" ? qsTr("Loading...") : "▶"
                font.pixelSize: playerState === "loading" ? 32 : 140
            }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: window.togglePause()
        }

        RoundButton {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: 20
            width: 84
            height: 84
            text: "←"
            font.pixelSize: 40
            Material.background: theme.accent
            Material.foreground: theme.accentForeground
            onClicked: window.backToShelf()
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 10
            color: "#33ffffff"
            Rectangle {
                height: parent.height
                width: duration > 0 ? parent.width * Math.min(1, position / duration) : 0
                color: theme.accent
            }
        }
    }
}
