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

    function refreshPairing() {
        if (visible && !ViewerConsole.paired && !ViewerConsole.busy && !ViewerConsole.remaining)
            ViewerConsole.startOffering()
        else if (!visible)
            ViewerConsole.stopOffering()
    }
    Component.onCompleted: refreshPairing()
    Component.onDestruction: ViewerConsole.stopOffering()
    onVisibleChanged: refreshPairing()

    function statusLabel(state) {
        switch (state) {
        case ViewerConsole.NotPaired: return qsTr("Not paired")
        case ViewerConsole.Paused: return qsTr("Paused")
        case ViewerConsole.Pairing: return qsTr("Pairing…")
        case ViewerConsole.Connecting: return qsTr("Connecting…")
        case ViewerConsole.Online: return qsTr("Connected")
        case ViewerConsole.Retrying: return qsTr("Offline. Reconnecting…")
        case ViewerConsole.Rejected: return qsTr("Device credentials expired. Pair again.")
        case ViewerConsole.InvalidPairing: return qsTr("Check the address and the invitation code.")
        case ViewerConsole.ProfileError:
            return qsTr("Cannot read or save the web pairing. Check your account and folder permissions.")
        case ViewerConsole.PairingFailed:
            return qsTr("Pairing failed. Generate a new code and try again.")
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
        title: qsTr("Web remote · This PC receives commands")
        searchCategory: "viewer"
        subtitle: qsTr("Use your phone or tablet as the remote. In its web console, open Discover devices, select this PC and enter the code shown here.")
        SettingsRow {
            title: qsTr("Pairing code for this PC")
            description: ViewerConsole.remaining > 0
                ? qsTr("Valid for %1 s. The code expires after 3 incorrect attempts or when you leave this page.").arg(ViewerConsole.remaining)
                : qsTr("Generate a 4-digit code to let the web remote find this PC.")
            applicable: !ViewerConsole.paired && ViewerConsole.status !== ViewerConsole.ProfileError
            Row {
                spacing: Theme.spaceMd
                Label {
                    visible: ViewerConsole.pairingCode !== ""
                    anchors.verticalCenter: parent.verticalCenter
                    text: ViewerConsole.pairingCode
                    color: Theme.accentStrong
                    font.family: Theme.fontMono
                    font.pointSize: Theme.fontCardTitle
                    font.bold: true
                    Accessible.name: qsTr("Pairing code for this PC")
                }
                HardButton {
                    text: ViewerConsole.busy ? qsTr("Pairing") :
                          ViewerConsole.remaining > 0 ? qsTr("New code") : qsTr("Show code")
                    enabled: !ViewerConsole.busy
                    onClicked: ViewerConsole.startOffering()
                }
            }
        }
        SettingsRow {
            title: qsTr("This PC · Discovery port UDP %1").arg(ViewerConsole.discoveryPort)
            description: ViewerConsole.localEndpoints
            applicable: ViewerConsole.discoveryPort > 0
        }
        ToggleRow {
            title: qsTr("Allow web control")
            applicable: ViewerConsole.paired
            checked: ViewerConsole.enabled
            description: qsTr("Turning this off keeps the pairing. You can still stream independently.")
            onToggled: function(value) { ViewerConsole.enabled = value }
        }
        ToggleRow {
            title: qsTr("Allow typing this PC's clipboard on the host")
            description: qsTr("Only in control mode with the stream in front. The web remote never receives clipboard text.")
            checked: ViewerConsole.allowPaste
            onToggled: function(value) { ViewerConsole.allowPaste = value }
        }
        SettingsRow {
            title: page.statusLabel(ViewerConsole.status)
            description: ViewerConsole.paired ? qsTr("Paired web remote · %1").arg(ViewerConsole.address)
                : qsTr("Use HTTP on a trusted LAN only. This computer runs Moonlight, not the web console.")
            HardButton {
                visible: ViewerConsole.paired
                text: qsTr("Unpair")
                onClicked: ViewerConsole.forget()
            }
        }
    }
}
