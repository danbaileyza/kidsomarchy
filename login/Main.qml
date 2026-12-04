// Kids Omarchy login screen: Omarchy's minimal look, with the people who use
// this computer shown as names to choose from. Left/Right (or a click) picks
// a name, then type the password and press Enter.
import QtQuick 2.0

Rectangle {
  id: root
  width: 1280
  height: 800
  color: "#1a1b26"

  readonly property color accent: "#7aa2f7"
  readonly property color text: "#c0caf5"
  readonly property string omarchyTheme: "file:///usr/share/sddm/themes/omarchy/"

  property int userIndex: Math.max(0, Math.min(userModel.lastIndex, userModel.count - 1))
  // While the names are still being filled in, or if the last account to log
  // in has gone, there may be no name at that place yet.
  property string currentUser: {
    var item = userList.count > 0 ? userList.itemAt(Math.min(userIndex, userList.count - 1)) : null
    return item ? item.userName : userModel.lastUser
  }
  property bool loginFailed: false
  // Omarchy's sessions are uwsm-managed; use that one when it's there.
  property int sessionIndex: {
    for (var i = 0; i < sessionModel.rowCount(); i++) {
      var name = (sessionModel.data(sessionModel.index(i, 0), Qt.DisplayRole) || "").toString()
      if (name.indexOf("uwsm") !== -1)
        return i
    }
    return sessionModel.lastIndex
  }

  function pick(i) {
    if (userList.count === 0) return
    userIndex = (i + userList.count) % userList.count
    loginFailed = false
    password.text = ""
    password.forceActiveFocus()
  }

  Connections {
    target: sddm
    function onLoginFailed() {
      root.loginFailed = true
      password.text = ""
      password.focus = true
    }
    function onLoginSucceeded() {
      root.loginFailed = false
    }
  }

  Column {
    anchors.centerIn: parent
    spacing: 44

    Image {
      source: root.omarchyTheme + "logo.png"
      width: Math.min(sourceSize.width, root.width * 0.6)
      height: sourceSize.width > 0 ? Math.round(width * sourceSize.height / sourceSize.width) : 0
      fillMode: Image.PreserveAspectFit
      anchors.horizontalCenter: parent.horizontalCenter
    }

    // Who's logging in.
    Row {
      anchors.horizontalCenter: parent.horizontalCenter
      spacing: 18

      Repeater {
        id: userList
        model: userModel

        Rectangle {
          property string userName: model.name
          readonly property bool chosen: index === root.userIndex
          width: Math.max(150, label.implicitWidth + 48)
          height: 64
          radius: 0
          color: chosen ? root.accent : "transparent"
          border.width: 2
          border.color: chosen ? root.accent : "#414868"

          Text {
            id: label
            anchors.centerIn: parent
            text: model.realName !== "" ? model.realName : model.name
            color: parent.chosen ? "#1a1b26" : root.text
            font.family: "JetBrainsMono Nerd Font"
            font.pixelSize: 26
            font.bold: parent.chosen
          }

          MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.pick(index)
          }
        }
      }
    }

    // Password, in Omarchy's style: a box of bullets.
    Row {
      anchors.horizontalCenter: parent.horizontalCenter
      spacing: 15

      Text {
        anchors.verticalCenter: parent.verticalCenter
        text: root.loginFailed ? "✗" : "🔒"
        color: root.loginFailed ? "#f7768e" : root.text
        font.pixelSize: 30
      }

      Rectangle {
        width: 420
        height: 60
        color: "transparent"
        border.width: 2
        border.color: root.loginFailed ? "#f7768e" : root.text

        Row {
          anchors.left: parent.left
          anchors.leftMargin: 20
          anchors.verticalCenter: parent.verticalCenter
          spacing: 6
          Repeater {
            model: Math.min(password.text.length, 24)
            Rectangle { width: 9; height: 9; radius: 5; color: root.text }
          }
        }

        TextInput {
          id: password
          anchors.fill: parent
          anchors.leftMargin: 20
          anchors.rightMargin: 20
          verticalAlignment: TextInput.AlignVCenter
          echoMode: TextInput.Password
          color: "transparent"
          selectionColor: "transparent"
          selectedTextColor: "transparent"
          cursorDelegate: Item {}
          font.pixelSize: 24
          focus: true

          onTextChanged: root.loginFailed = false

          Keys.onPressed: function (event) {
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
              sddm.login(root.currentUser, password.text, root.sessionIndex)
              event.accepted = true
            } else if (event.key === Qt.Key_Left || (event.key === Qt.Key_Tab && (event.modifiers & Qt.ShiftModifier))
                       || event.key === Qt.Key_Backtab) {
              root.pick(root.userIndex - 1)
              event.accepted = true
            } else if (event.key === Qt.Key_Right || event.key === Qt.Key_Tab) {
              root.pick(root.userIndex + 1)
              event.accepted = true
            }
          }
        }
      }
    }

    Text {
      anchors.horizontalCenter: parent.horizontalCenter
      text: root.loginFailed ? "That password didn't work. Try again." : "← → choose who's logging in, then type the password"
      color: root.loginFailed ? "#f7768e" : "#565f89"
      font.family: "JetBrainsMono Nerd Font"
      font.pixelSize: 18
    }
  }

  Component.onCompleted: password.forceActiveFocus()
}
