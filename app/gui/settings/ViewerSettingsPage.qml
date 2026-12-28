import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ViewerConsole 1.0
import "."
import "../theme"

Column {
    id: page
    width: parent ? parent.width : 0
    spacing: Theme.spaceLg

    function statusLabel(state) {
        switch (state) {
        case ViewerConsole.NotPaired: return qsTr("Not paired")
        case ViewerConsole.Paused: return qsTr("Paused")
        case ViewerConsole.Pairing: return qsTr("Pairing…")
        case ViewerConsole.Connecting: return qsTr("Connecting…")
        case ViewerConsole.Online: return qsTr("Connected")
        case ViewerConsole.Retrying: return qsTr("Offline. Reconnecting…")
        case ViewerConsole.Rejected: return qsTr("Device credentials expired. Pair again.")
        case ViewerConsole.InvalidPairing: return qsTr("Check the address and the 12-character pairing code.")
        case ViewerConsole.PairingFailed:
            return qsTr("Pairing failed. Check the address or get a new code.")
        default: return ""
        }
    }

    SettingsCard {
        title: qsTr("View-only mode")
        searchCategory: "viewer"
        subtitle: qsTr("Watch video and listen to audio. Changing modes sends no shortcuts to the game.")
        ToggleRow {
            title: qsTr("Start new streams in view-only mode")
            description: qsTr("Pause mouse, keyboard, gamepad, touch, clipboard, microphone and USB forwarding. Right-click an app to set a preference for that PC.")
            searchKeywords: "Viewer Watch only"
            checked: ViewerConsole.autoWatch
            onToggled: function(value) { ViewerConsole.autoWatch = value }
        }
        SettingsRow {
            title: qsTr("Hide the local pointer")
            description: qsTr("Hide the pointer when idle over the stream. Move it to show it again. Set to 0 to keep it visible.")
            Row {
                spacing: Theme.spaceSm
                HardTextField {
                    id: delayField
                    width: 84
                    text: ViewerConsole.delay.toString()
                    maximumLength: 3
                    validator: IntValidator { bottom: 0; top: 120 }
                    inputMethodHints: Qt.ImhDigitsOnly
                    onEditingFinished: {
                        if (acceptableInput) ViewerConsole.delay = Number(text)
                        text = Qt.binding(function() { return ViewerConsole.delay.toString() })
                    }
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("seconds")
                    color: Theme.text
                }
            }
        }
        SettingsRow {
            title: qsTr("View-only shortcuts")
            description: qsTr("F6 Disconnect    F7 Displays    F8 Resume control    F9 Pin    F10 Stats    F11 Fullscreen\nResuming control releases these keys. Use the overlay menu or web console to return to view-only mode.")
            searchKeywords: "F6 F7 F8 F9 F10 F11"
        }
    }

    SettingsCard {
        title: qsTr("LAN remote control")
        searchCategory: "viewer"
        subtitle: qsTr("Get a single-use code in Devices → Add a computer on the web console. Use HTTP only on a trusted network.")
        SettingsRow {
            title: qsTr("Console address")
            description: qsTr("Enter the LAN IP address and port. The default port is 18796.")
            HardTextField {
                id: server
                width: Math.min(320, page.width - 68)
                enabled: !ViewerConsole.paired && !ViewerConsole.busy
                placeholderText: "http://192.168.x.x:18796"
                text: ViewerConsole.address
                maximumLength: 80
                selectByMouse: true
                Accessible.name: qsTr("Console address")
            }
        }
        SettingsRow {
            title: qsTr("Single-use pairing code")
            description: qsTr("After pairing, select Discover devices in the web console and add this PC.")
            applicable: !ViewerConsole.paired
            Row {
                spacing: Theme.spaceSm
                HardTextField {
                    id: code
                    width: Math.min(194, page.width - 184)
                    maximumLength: 18
                    echoMode: TextInput.PasswordEchoOnEdit
                    placeholderText: "XXXX-XXXX-XXXX"
                    Accessible.name: qsTr("Single-use pairing code")
                    enabled: !ViewerConsole.busy
                    onAccepted: connectButton.clicked()
                }
                HardButton {
                    id: connectButton
                    anchors.verticalCenter: parent.verticalCenter
                    primary: true
                    text: ViewerConsole.busy ? qsTr("Pairing") : qsTr("Pair")
                    enabled: !ViewerConsole.busy && server.text.trim() !== "" && code.text.trim() !== ""
                    onClicked: {
                        if (!enabled) return
                        ViewerConsole.enroll(server.text, code.text)
                        code.clear()
                    }
                }
            }
        }
        ToggleRow {
            title: qsTr("Allow web control")
            applicable: ViewerConsole.paired
            checked: ViewerConsole.enabled
            description: qsTr("Turning this off keeps the pairing. You can still stream independently.")
            onToggled: function(value) { ViewerConsole.enabled = value }
        }
        SettingsRow {
            title: page.statusLabel(ViewerConsole.status)
            description: ViewerConsole.discoveryPort > 0
                ? qsTr("Discovery port UDP %1").arg(ViewerConsole.discoveryPort)
                : qsTr("This client initiates the connection to the web console.")
            HardButton {
                visible: ViewerConsole.paired
                text: qsTr("Unpair")
                onClicked: {
                    ViewerConsole.forget()
                    code.clear()
                }
            }
        }
    }
}
