// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

import QtQuick 2.11

Item {
    id: root
    implicitWidth: 121
    implicitHeight: implicitWidth
    signal finished()

    function play() { shrink.restart() }
    function stop() { shrink.stop() }

    Rectangle {
        id: ring
        anchors.centerIn: parent
        width: root.implicitWidth - 1
        height: width
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: "#353535"
        antialiasing: true

        Rectangle {
            anchors.fill: parent
            anchors.margins: 2
            radius: width / 2
            color: "transparent"
            border.color: "#c0ffffff"
            antialiasing: true
        }
    }

    SequentialAnimation {
        id: shrink
        NumberAnimation {
            target: ring
            property: "width"
            from: root.implicitWidth - 1
            to: 6
            duration: 350
        }
        ScriptAction { script: root.finished() }
    }
}
