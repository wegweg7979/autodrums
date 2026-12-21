import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Window {
    id: root
    readonly property int laneCount: drum.laneCount
    readonly property int stepCount: drum.stepCount
    readonly property var laneLabels: ["K", "S", "H", "C", "T", "R", "O"]
    readonly property var laneNames: ["KICK", "SNARE", "HAT", "CRASH", "TOM", "RIDE", "OPHAT"]
    readonly property var laneKeys: ["A", "W/F", "S", "D", "Q", "E", "X"]
    readonly property var laneColors: ["#f7768e", "#e0af68", "#9ece6a", "#bb9af7", "#7aa2f7", "#7dcfff", "#ff9e64"]
    readonly property var padNames: ["KICK", "SNARE", "HAT", "CRASH", "TOM", "RIDE", "OPHAT", "DELAY"]
    readonly property var padKeys: ["A", "W/F", "S", "D", "Q", "E", "X", "RET"]

    width: 1040
    height: 700
    minimumWidth: 900
    minimumHeight: 620
    title: "autodrums"
    visible: true
    color: theme.darkerBackground

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Text {
                text: "AUTODRUMS"
                color: theme.red
                font.family: theme.pixelFontFamily
                font.pointSize: 20
                elide: Text.ElideRight
            }
            Text {
                text: appVersion
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 10
            }
            Item { Layout.fillWidth: true }
            Text {
                text: drum.playing ? "PLAYING" : "PAUSED"
                color: drum.playing ? theme.green : theme.muted
                font.family: theme.fontFamily
                font.pointSize: 11
            }
            Text {
                text: drum.status
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 10
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.maximumWidth: 420
            }
        }

        // Pads
        RowLayout {
            id: padRow
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: 8
                delegate: Rectangle {
                    id: pad
                    required property int index
                    readonly property int padLane: index === 7 ? 1 : index
                    readonly property bool hit: drum.hitLane === padLane

                    Layout.preferredWidth: 118
                    Layout.preferredHeight: 72
                    radius: 10
                    color: hit ? theme.lighterBackground : theme.darkBackground
                    border.width: hit ? 2 : 1
                    border.color: index === 7 ? theme.muted : laneColors[padLane]
                    MouseArea {
                        anchors.fill: parent
                        onClicked: drum.playPad(pad.index)
                    }
                    ColumnLayout {
                        anchors.centerIn: parent
                        width: 110
                        spacing: 2
                        Text {
                            width: parent.width
                            text: padNames[pad.index]
                            color: theme.brightForeground
                            font.family: theme.fontFamily
                            font.pointSize: 10
                            horizontalAlignment: Text.AlignHCenter
                        }
                        Text {
                            width: parent.width
                            text: padKeys[pad.index]
                            color: pad.index === 7 ? theme.muted : laneColors[pad.padLane]
                            font.family: theme.fontFamily
                            font.pointSize: 9
                            horizontalAlignment: Text.AlignHCenter
                        }
                    }
                }
            }
        }

        // Step grid
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 300
            radius: 12
            color: theme.darkBackground
            border.width: 1
            border.color: theme.muted

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 4

                RowLayout {
                    spacing: 4
                    Text {
                        text: "STEP"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                        Layout.preferredWidth: 36
                    }
                    Repeater {
                        model: stepCount
                        delegate: Text {
                            required property int index
                            text: index + 1
                            color: index === drum.currentStep ? theme.accent : theme.muted
                            font.family: theme.fontFamily
                            font.pointSize: 9
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                    }
                }

                Repeater {
                    model: laneCount
                    delegate: ColumnLayout {
                        id: laneCol
                        required property int index
                        readonly property int lane: index
                        Layout.fillWidth: true
                        spacing: 2

                        RowLayout {
                            spacing: 4
                            Text {
                                text: laneLabels[laneCol.lane]
                                color: laneColors[laneCol.lane]
                                font.family: theme.fontFamily
                                font.pointSize: 10
                                Layout.preferredWidth: 36
                            }
                            Repeater {
                                model: stepCount
                                delegate: Rectangle {
                                    id: cell
                                    required property int index
                                    readonly property int step: index
                                    readonly property bool lit: drum.grid[laneCol.lane][step] !== " "
                                    readonly property bool current: step === drum.currentStep
                                    readonly property bool hit: drum.hitLane === laneCol.lane && drum.hitStep === step

                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 22
                                    radius: 4
                                    color: hit ? theme.lighterBackground : (lit ? laneColors[laneCol.lane] : theme.darkerBackground)
                                    border.width: 1
                                    border.color: current ? theme.accent : (lit ? laneColors[laneCol.lane] : theme.muted)
                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: drum.toggleCell(laneCol.lane, cell.step)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Transport + settings
        RowLayout {
            Layout.fillWidth: true
            spacing: 16

            ColumnLayout {
                spacing: 6
                Layout.preferredWidth: 440
                Text {
                    text: "TEMPO"
                    color: theme.muted
                    font.family: theme.fontFamily
                    font.pointSize: 9
                }
                RowLayout {
                    spacing: 8
                    Slider {
                        id: tempoSlider
                        from: 20
                        to: 1000
                        value: drum.bpm
                        onValueChanged: {
                            if (Math.abs(drum.bpm - value) > 1e-6)
                                drum.bpm = value
                        }
                        Layout.fillWidth: true
                    }
                    Text {
                        text: drum.bpm.toFixed(0)
                        color: theme.brightForeground
                        font.family: theme.fontFamily
                        font.pointSize: 11
                        Layout.preferredWidth: 44
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
                RowLayout {
                    spacing: 8
                    Button {
                        text: drum.playing ? "PAUSE" : "PLAY"
                        onClicked: drum.togglePlay()
                        Layout.fillWidth: true
                    }
                    Button {
                        text: "RANDOM SAMPLES"
                        onClicked: drum.randomizeSamples()
                    }
                    Button {
                        text: "FIX SAMPLES"
                        onClicked: drum.fixSamples()
                    }
                }
            }

            ColumnLayout {
                spacing: 4
                Layout.fillWidth: true
                Text {
                    text: "OUTPUT (SAMPLES)"
                    color: theme.muted
                    font.family: theme.fontFamily
                    font.pointSize: 9
                }
                Text {
                    text: drum.output
                    color: theme.brightForeground
                    font.family: theme.fontFamily
                    font.pointSize: 10
                    elide: Text.ElideRight
                    wrapMode: Text.WordWrap
                }
                RowLayout {
                    spacing: 8
                    Button {
                        text: "UNDO"
                        enabled: drum.canUndo
                        onClicked: drum.undo()
                    }
                    Button {
                        text: "REDO"
                        enabled: drum.canRedo
                        onClicked: drum.redo()
                    }
                    Button {
                        text: "RANDOM PATTERN"
                        onClicked: drum.randomizePattern()
                    }
                    Button {
                        text: "CLEAR GRID"
                        onClicked: drum.clearGrid()
                    }
                }
            }
        }

        // Randomisation options
        RowLayout {
            Layout.fillWidth: true
            spacing: 32

            Item {
                id: chkSkip
                width: 210
                height: 24
                property bool checked: drum.randomSkip
                Rectangle {
                    x: 0
                    y: 4
                    width: 16
                    height: 16
                    radius: 3
                    color: chkSkip.checked ? theme.accent : "transparent"
                    border.width: 1
                    border.color: theme.muted
                    Text {
                        text: chkSkip.checked ? "✓" : ""
                        color: theme.background
                        anchors.centerIn: parent
                        font.pointSize: 10
                    }
                }
                Text {
                    text: "random skip"
                    color: theme.brightForeground
                    font.family: theme.fontFamily
                    font.pointSize: 10
                    x: 24
                    y: 4
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: drum.randomSkip = !drum.randomSkip
                }
            }

            Item {
                id: chkSilence
                width: 230
                height: 24
                property bool checked: drum.randomSilence
                Rectangle {
                    x: 0
                    y: 4
                    width: 16
                    height: 16
                    radius: 3
                    color: chkSilence.checked ? theme.accent : "transparent"
                    border.width: 1
                    border.color: theme.muted
                    Text {
                        text: chkSilence.checked ? "✓" : ""
                        color: theme.background
                        anchors.centerIn: parent
                        font.pointSize: 10
                    }
                }
                Text {
                    text: "random silence"
                    color: theme.brightForeground
                    font.family: theme.fontFamily
                    font.pointSize: 10
                    x: 24
                    y: 4
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: drum.randomSilence = !drum.randomSilence
                }
            }

            Item {
                id: chkSamples
                width: 220
                height: 24
                property bool checked: drum.randomSamples
                Rectangle {
                    x: 0
                    y: 4
                    width: 16
                    height: 16
                    radius: 3
                    color: chkSamples.checked ? theme.accent : "transparent"
                    border.width: 1
                    border.color: theme.muted
                    Text {
                        text: chkSamples.checked ? "✓" : ""
                        color: theme.background
                        anchors.centerIn: parent
                        font.pointSize: 10
                    }
                }
                Text {
                    text: "random samples"
                    color: theme.brightForeground
                    font.family: theme.fontFamily
                    font.pointSize: 10
                    x: 24
                    y: 4
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: drum.randomSamples = !drum.randomSamples
                }
            }
        }

        // Per-lane settings: volumes and sample selection
        ScrollView {
            id: laneScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            GridLayout {
                columns: 7
                columnSpacing: 6
                rowSpacing: 8
                width: laneScroll.width

                Repeater {
                    model: laneCount
                    delegate: ColumnLayout {
                        id: laneSettings
                        required property int index
                        readonly property int lane: index
                        Layout.preferredWidth: 140
                        Layout.minimumWidth: 130
                        spacing: 4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Text {
                                text: laneLabels[laneSettings.lane] + " " + laneNames[laneSettings.lane]
                                color: laneColors[laneSettings.lane]
                                font.family: theme.fontFamily
                                font.pointSize: 9
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                text: laneKeys[laneSettings.lane]
                                color: theme.muted
                                font.family: theme.fontFamily
                                font.pointSize: 8
                            }
                        }
                        Slider {
                            from: 0
                            to: 1
                            value: drum.volumes[laneSettings.lane]
                            onValueChanged: {
                                if (Math.abs(drum.volumes[laneSettings.lane] - value) > 1e-6)
                                    drum.setVolume(laneSettings.lane, value)
                            }
                            Layout.fillWidth: true
                        }
                        ComboBox {
                            id: sampleCombo
                            model: drum.sampleOptions[laneSettings.lane]
                            currentIndex: drum.sampleIndices[laneSettings.lane]
                            onActivated: drum.setSample(laneSettings.lane, currentIndex)
                            Layout.preferredWidth: 136
                            Layout.fillWidth: true
                            font.pointSize: 8
                        }
                        Connections {
                            target: drum
                            function onSampleIndicesChanged() {
                                sampleCombo.currentIndex = drum.sampleIndices[laneSettings.lane]
                            }
                        }
                    }
                }
            }
        }
    }

    // Keyboard shortcuts (work regardless of which control has focus)
    Shortcut { sequence: "Space"; onActivated: drum.togglePlay() }
    Shortcut { sequence: "P"; onActivated: drum.togglePlay() }
    Shortcut { sequence: "M"; onActivated: drum.bpm = Math.min(1000, drum.bpm + 10) }
    Shortcut { sequence: "N"; onActivated: drum.bpm = Math.max(20, drum.bpm - 10) }
    Shortcut { sequence: "A"; onActivated: drum.playPad(0) }
    Shortcut { sequence: "W"; onActivated: drum.playPad(1) }
    Shortcut { sequence: "F"; onActivated: drum.playPad(1) }
    Shortcut { sequence: "S"; onActivated: drum.playPad(2) }
    Shortcut { sequence: "D"; onActivated: drum.playPad(3) }
    Shortcut { sequence: "Q"; onActivated: drum.playPad(4) }
    Shortcut { sequence: "E"; onActivated: drum.playPad(5) }
    Shortcut { sequence: "X"; onActivated: drum.playPad(6) }
    Shortcut { sequence: "Return"; onActivated: drum.playPad(7) }
    Shortcut { sequence: "I"; onActivated: drum.randomSkip = !drum.randomSkip }
    Shortcut { sequence: "J"; onActivated: drum.randomSilence = !drum.randomSilence }
    Shortcut { sequence: "R"; onActivated: drum.randomizeSamples() }
    Shortcut { sequence: "Ctrl+R"; onActivated: drum.randomizePattern() }
    Shortcut { sequence: "Y"; onActivated: drum.fixSamples() }
    Shortcut { sequence: "V"; onActivated: drum.playSaw() }
    Shortcut { sequence: "B"; onActivated: drum.playKick() }
    Shortcut { sequence: "O"; onActivated: drum.outputIndices() }
    Shortcut { sequence: "Escape"; onActivated: Qt.application.quit() }
}
