import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Window {
    id: root
    objectName: "mainWindow"
    readonly property int laneCount: drum.laneCount
    readonly property int stepCount: drum.stepCount
    readonly property var laneNames: drum.laneNames
    readonly property var laneKeys: drum.laneKeys
    readonly property var laneLabels: ["K", "S", "H", "C", "T", "R", "O"]
    readonly property var laneColors: ["#f7768e", "#e0af68", "#9ece6a", "#bb9af7", "#7aa2f7", "#7dcfff", "#ff9e64"]
    readonly property var padNames: ["KICK", "SNARE", "HAT", "CRASH", "TOM", "RIDE", "OPHAT", "DELAY"]
    readonly property var padKeys: ["A", "W/F", "S", "D", "Q", "E", "X", "RET"]
    readonly property int panelRadius: theme.radius > 0 ? Math.min(theme.radius, 14) : 10
    property int paintState: 0
    // True while a mouse button is held on a grid cell, so entering other
    // cells paints them too (the pressed button belongs to the origin cell).
    property bool strokeActive: false

    function stateOf(ch) {
        if (ch === " ")
            return 0;
        return ch === ch.toLowerCase() ? 1 : 2;
    }

    function fmtDb(v) { return (v <= -119.5 ? "−∞" : v.toFixed(1)) + " dB" }

    width: 1040
    height: 880
    minimumWidth: 920
    minimumHeight: 700
    title: "autodrums"
    visible: true
    color: theme.darkerBackground

    // Feed the theme into the Basic-style controls (buttons, sliders,
    // combos, popups). Bound to the live theme, so an Omarchy theme switch
    // recolors the widgets too, not just the hand-drawn parts.
    palette.window: theme.darkerBackground
    palette.windowText: theme.brightForeground
    palette.base: theme.darkBackground
    palette.alternateBase: theme.background
    palette.text: theme.foreground
    palette.button: theme.lighterBackground
    palette.buttonText: theme.brightForeground
    palette.highlight: theme.accent
    palette.highlightedText: theme.darkerBackground
    palette.mid: theme.muted
    palette.placeholderText: theme.muted

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 8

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
            Rectangle {
                width: 8
                height: 8
                radius: 4
                color: (drum.clockLinked ? drum.clockPlaying : drum.playing) ? theme.green : theme.muted
            }
            Text {
                objectName: "transportStatus"
                text: drum.clockLinked
                      ? ("RACK SYNC · " + Math.round(drum.clockBpm) + " BPM · "
                         + (drum.clockPlaying ? "PLAYING" : "PAUSED"))
                      : (drum.playing ? "PLAYING" : "PAUSED")
                color: drum.clockLinked ? theme.accent
                       : (drum.playing ? theme.green : theme.muted)
                font.family: theme.fontFamily
                font.pointSize: 11
            }
            Text {
                objectName: "statusText"
                text: drum.status
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 10
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.maximumWidth: 420
            }
        }

        // No library found: the built-in synth kit is playing instead.
        Rectangle {
            visible: drum.usingSynthFallback
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 36 : 0
            radius: root.panelRadius
            color: theme.darkBackground
            border.width: 1
            border.color: theme.yellow
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                spacing: 10
                Text {
                    text: drum.sampleCount === 0
                          ? "No samples in " + drum.samplesDirPath + " — synthetic kit active. Fetch samples or put WAV/OGG files there, then reload."
                          : drum.sampleCount + " samples loaded, but some lanes have none — synthetic kit fills the rest. Add samples for those lanes, then reload."
                    color: theme.yellow
                    font.family: theme.fontFamily
                    font.pointSize: 9
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Button {
                    text: "RELOAD SAMPLES"
                    focusPolicy: Qt.NoFocus
                    font.pointSize: 9
                    onClicked: drum.reloadSamples()
                }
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
                    readonly property bool hit: (drum.hitMask & (1 << padLane)) !== 0

                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 118
                    Layout.preferredHeight: 66
                    radius: root.panelRadius
                    color: padMouse.pressed || hit ? theme.lighterBackground : theme.darkBackground
                    border.width: hit ? 2 : 1
                    border.color: index === 7 ? theme.muted : laneColors[padLane]
                    MouseArea {
                        id: padMouse
                        anchors.fill: parent
                        onClicked: drum.playPad(pad.index)
                    }
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 6
                        spacing: 2
                        Text {
                            Layout.fillWidth: true
                            text: padNames[pad.index]
                            color: theme.brightForeground
                            font.family: theme.fontFamily
                            font.pointSize: 10
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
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
            Layout.preferredHeight: 248
            radius: root.panelRadius
            color: theme.darkBackground
            border.width: 1
            border.color: theme.muted

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 4

                RowLayout {
                    spacing: 4
                    Layout.fillWidth: true
                    Text {
                        text: "STEP"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                        Layout.preferredWidth: 52
                    }
                    Repeater {
                        model: stepCount
                        delegate: Text {
                            required property int index
                            text: index + 1
                            color: index === drum.currentStep ? theme.accent
                                  : index % 4 === 0 ? theme.foreground : theme.muted
                            font.family: theme.fontFamily
                            font.pointSize: 9
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                        }
                    }
                }

                Repeater {
                    model: laneCount
                    delegate: RowLayout {
                        id: laneRow
                        required property int index
                        readonly property int lane: index
                        spacing: 4
                        Layout.fillWidth: true

                        Text {
                            text: laneLabels[laneRow.lane]
                            color: laneColors[laneRow.lane]
                            font.family: theme.fontFamily
                            font.pointSize: 11
                            font.bold: true
                            Layout.preferredWidth: 52
                        }
                        Repeater {
                            model: stepCount
                            delegate: Rectangle {
                                id: cell
                                objectName: "cell" + laneRow.lane + "_" + index
                                required property int index
                                readonly property int step: index
                                readonly property string ch: drum.grid[laneRow.lane][step]
                                readonly property int state: root.stateOf(ch)
                                readonly property bool current: step === drum.currentStep
                                readonly property bool hit: drum.hitStep === step
                                                            && (drum.hitMask & (1 << laneRow.lane)) !== 0

                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredHeight: 24
                                radius: 5
                                color: hit ? theme.lighterBackground
                                     : state === 2 ? laneColors[laneRow.lane]
                                     : state === 1 ? laneColors[laneRow.lane]
                                     : theme.darkerBackground
                                opacity: state === 1 ? 0.75 : 1.0
                                border.width: current ? 2 : 1
                                border.color: current ? theme.accent
                                            : state > 0 ? theme.darkerBackground
                                            : theme.muted
                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onPressed: function (mouse) {
                                        root.paintState = (root.stateOf(cell.ch) + 1) % 3;
                                        root.strokeActive = true;
                                        drum.beginStroke();
                                        drum.setCellState(laneRow.lane, cell.step, root.paintState);
                                        if (root.paintState > 0)
                                            drum.playPad(laneRow.lane);
                                        mouse.accepted = true;
                                    }
                                    onEntered: {
                                        if (root.strokeActive)
                                            drum.setCellState(laneRow.lane, cell.step, root.paintState);
                                    }
                                    onReleased: {
                                        if (root.strokeActive) {
                                            root.strokeActive = false;
                                            drum.endStroke();
                                        }
                                    }
                                    onCanceled: {
                                        if (root.strokeActive) {
                                            root.strokeActive = false;
                                            drum.endStroke();
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Transport: play, tempo (musical bpm), tap, swing
        RowLayout {
            Layout.fillWidth: true
            spacing: 16

            Button {
                objectName: "playButton"
                text: drum.clockLinked ? "RACK CLOCK" : (drum.playing ? "PAUSE" : "▶ PLAY")
                enabled: !drum.clockLinked
                focusPolicy: Qt.NoFocus
                Layout.preferredWidth: 120
                Layout.preferredHeight: 40
                font.pointSize: 11
                font.bold: true
                onClicked: drum.togglePlay()
            }

            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                RowLayout {
                    spacing: 8
                    Text {
                        text: "TEMPO"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Text {
                        text: Math.round(drum.bpm) + " steps/min"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 8
                    }
                }
                RowLayout {
                    spacing: 8
                    Slider {
                        id: tempoSlider
                        from: 20
                        to: 250
                        stepSize: 1
                        enabled: !drum.clockLinked
                        focusPolicy: Qt.NoFocus
                        value: drum.musicalBpm
                        onMoved: drum.musicalBpm = value
                        Layout.fillWidth: true
                    }
                    Text {
                        text: Math.round(drum.musicalBpm) + " BPM"
                        color: theme.brightForeground
                        font.family: theme.fontFamily
                        font.pointSize: 13
                        font.bold: true
                        Layout.preferredWidth: 86
                    }
                    Button {
                        text: "TAP"
                        focusPolicy: Qt.NoFocus
                        onClicked: drum.tapTempo()
                    }
                }
            }

            ColumnLayout {
                spacing: 2
                Layout.preferredWidth: 190
                RowLayout {
                    spacing: 8
                    Text {
                        text: "SWING"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Text {
                        text: Math.round(drum.swing * 100) + "%"
                        color: theme.brightForeground
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                }
                Slider {
                    from: 0
                    to: 50
                    stepSize: 1
                    enabled: !drum.clockLinked
                    focusPolicy: Qt.NoFocus
                    value: drum.clockLinked ? Math.round(drum.clockSwing * 100)
                                            : Math.round(drum.swing * 100)
                    onMoved: drum.swing = value / 100
                    Layout.fillWidth: true
                }
            }
        }

        // Randomness amounts
        RowLayout {
            Layout.fillWidth: true
            spacing: 24

            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                RowLayout {
                    spacing: 8
                    Text {
                        text: "RANDOM SKIP"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Text {
                        text: Math.round(drum.skipAmount * 100) + "%"
                        color: theme.brightForeground
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: "shift"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 8
                    }
                }
                Slider {
                    from: 0
                    to: 100
                    focusPolicy: Qt.NoFocus
                    value: Math.round(drum.skipAmount * 100)
                    onMoved: drum.skipAmount = value / 100
                    Layout.fillWidth: true
                }
            }

            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                RowLayout {
                    spacing: 8
                    Text {
                        text: "RANDOM SILENCE"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Text {
                        text: (drum.silenceAmount * 100).toFixed(1) + "%"
                        color: theme.brightForeground
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: "rest"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 8
                    }
                }
                Slider {
                    from: 0
                    to: 25
                    stepSize: 0.1
                    focusPolicy: Qt.NoFocus
                    value: drum.silenceAmount * 100
                    onMoved: drum.silenceAmount = value / 100
                    Layout.fillWidth: true
                }
            }

            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                RowLayout {
                    spacing: 8
                    Text {
                        text: "RANDOM SAMPLES"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Text {
                        text: Math.round(drum.samplesAmount * 100) + "%"
                        color: theme.brightForeground
                        font.family: theme.fontFamily
                        font.pointSize: 9
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: "swap"
                        color: theme.muted
                        font.family: theme.fontFamily
                        font.pointSize: 8
                    }
                }
                Slider {
                    from: 0
                    to: 100
                    focusPolicy: Qt.NoFocus
                    value: Math.round(drum.samplesAmount * 100)
                    onMoved: drum.samplesAmount = value / 100
                    Layout.fillWidth: true
                }
            }
        }

        // Pattern actions + presets
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Button {
                text: "UNDO"
                focusPolicy: Qt.NoFocus
                enabled: drum.canUndo
                onClicked: drum.undo()
            }
            Button {
                text: "REDO"
                focusPolicy: Qt.NoFocus
                enabled: drum.canRedo
                onClicked: drum.redo()
            }
            Button {
                text: "RANDOM PATTERN"
                focusPolicy: Qt.NoFocus
                onClicked: drum.randomizePattern()
            }
            Button {
                text: "CLEAR"
                focusPolicy: Qt.NoFocus
                onClicked: drum.clearGrid()
            }
            Button {
                text: "RANDOM SAMPLES"
                focusPolicy: Qt.NoFocus
                onClicked: drum.randomizeSamples()
            }
            Button {
                text: "FIX SAMPLES"
                focusPolicy: Qt.NoFocus
                onClicked: drum.fixSamples()
            }
            Item { Layout.fillWidth: true }
            Button {
                text: "RELOAD SAMPLES"
                focusPolicy: Qt.NoFocus
                onClicked: drum.reloadSamples()
            }
        }

        // Built-in styles (hip hop / drum & bass): pattern, tempo, swing
        // and randomness amounts. Samples and lane volumes are untouched,
        // and a style can be undone like any other grid edit.
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: "STYLE"
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 9
            }
            ComboBox {
                id: styleCombo
                model: drum.styleNames
                focusPolicy: Qt.NoFocus
                currentIndex: drum.styleNames.indexOf(drum.style)
                onActivated: drum.loadStyle(textAt(currentIndex))
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                font.pointSize: 9
            }
            Text {
                text: "built-in: pattern, tempo, swing & randomness"
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 8
                elide: Text.ElideRight
            }
        }

        // Presets
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: "PRESET"
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 9
            }
            ComboBox {
                id: presetCombo
                model: drum.presets
                focusPolicy: Qt.NoFocus
                currentIndex: drum.presets.indexOf(drum.preset)
                onActivated: drum.loadPreset(textAt(currentIndex))
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                font.pointSize: 9
            }
            TextField {
                id: presetField
                placeholderText: "new preset name"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                font.pointSize: 9
                selectByMouse: true
                onAccepted: {
                    if (text.trim() !== "")
                        drum.savePreset(text);
                }
            }
            Button {
                text: "SAVE"
                focusPolicy: Qt.NoFocus
                onClicked: drum.savePreset(presetField.text)
            }
            Button {
                text: "DELETE"
                focusPolicy: Qt.NoFocus
                enabled: presetCombo.currentIndex >= 0
                onClicked: drum.deletePreset(presetCombo.textAt(presetCombo.currentIndex))
            }
        }

        // Current sample per lane
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: "SOUND"
                color: theme.muted
                font.family: theme.fontFamily
                font.pointSize: 9
            }
            Item {
                Layout.fillWidth: true
                implicitHeight: outputText.implicitHeight
                Text {
                    id: outputText
                    anchors.fill: parent
                    text: drum.output
                    color: theme.foreground
                    font.family: theme.fontFamily
                    font.pointSize: 9
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                }
                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    ToolTip.visible: containsMouse
                    ToolTip.text: drum.output
                    ToolTip.delay: 400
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
                columnSpacing: 8
                rowSpacing: 8
                width: laneScroll.width

                Repeater {
                    model: laneCount
                    delegate: ColumnLayout {
                        id: laneSettings
                        required property int index
                        readonly property int lane: index
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredWidth: 120
                        spacing: 4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Text {
                                text: laneNames[laneSettings.lane]
                                color: laneColors[laneSettings.lane]
                                font.family: theme.fontFamily
                                font.pointSize: 9
                                font.bold: true
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                            Text {
                                text: Math.round(drum.volumes[laneSettings.lane] * 100) + "%"
                                color: theme.muted
                                font.family: theme.fontFamily
                                font.pointSize: 8
                            }
                        }
                        Slider {
                            from: 0
                            to: 1
                            stepSize: 0.01
                            focusPolicy: Qt.NoFocus
                            value: drum.volumes[laneSettings.lane]
                            onMoved: drum.setVolume(laneSettings.lane, value)
                            Layout.fillWidth: true
                        }
                        ComboBox {
                            id: sampleCombo
                            model: drum.sampleOptions[laneSettings.lane]
                            currentIndex: drum.sampleIndices[laneSettings.lane]
                            focusPolicy: Qt.NoFocus
                            onActivated: drum.setSample(laneSettings.lane, currentIndex)
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            font.pointSize: 8
                        }
                    }
                }
            }
        }

        // Suite footer: chain on/off, bypass, in/out pickers, rack lock,
        // chain-live state and in/out levels (like the other windows).
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 60
            color: theme.darkerBackground
            radius: root.panelRadius
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 32
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    spacing: 8
                    Text { text: "in"; font.family: theme.fontFamily; font.pointSize: 11; color: theme.muted }
                    ComboBox {
                        id: inputPicker
                        objectName: "inputPicker"
                        enabled: !drum.racked
                        opacity: drum.racked ? 0.45 : 1.0
                        Layout.preferredWidth: 250
                        model: drum.inputLabels
                        // The widget writes currentIndex itself on
                        // activation, which kills a plain `currentIndex:`
                        // binding — then a failed switch (or a change made
                        // from the CLI) could never be reflected back. A
                        // Binding object survives that write, so the picker
                        // keeps tracking the model.
                        Binding {
                            target: inputPicker
                            property: "currentIndex"
                            value: drum.inputIndex
                            restoreMode: Binding.RestoreNone
                        }
                        onActivated: drum.setInputIndex(currentIndex)
                        font.family: theme.fontFamily; font.pointSize: 12
                        background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                        contentItem: Text { leftPadding: 8; verticalAlignment: Text.AlignVCenter; text: inputPicker.displayText; font.family: theme.fontFamily; font.pointSize: 12; color: theme.brightForeground; elide: Text.ElideRight }
                        popup: Popup { y: inputPicker.height; width: inputPicker.width; padding: 1
                            background: Rectangle { color: theme.darkBackground; border.color: theme.muted }
                            contentItem: ListView { implicitHeight: Math.min(360, contentHeight); clip: true; model: inputPicker.delegateModel; currentIndex: inputPicker.highlightedIndex; ScrollIndicator.vertical: ScrollIndicator {} } }
                    }
                    Text { text: "out"; font.family: theme.fontFamily; font.pointSize: 11; color: theme.muted }
                    ComboBox {
                        id: outputPicker
                        objectName: "outputPicker"
                        enabled: !drum.racked
                        opacity: drum.racked ? 0.45 : 1.0
                        Layout.preferredWidth: 250
                        model: drum.outputLabels
                        Binding {
                            target: outputPicker
                            property: "currentIndex"
                            value: drum.outputIndex
                            restoreMode: Binding.RestoreNone
                        }
                        onActivated: drum.setOutputIndex(currentIndex)
                        font.family: theme.fontFamily; font.pointSize: 12
                        background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                        contentItem: Text { leftPadding: 8; verticalAlignment: Text.AlignVCenter; text: outputPicker.displayText; font.family: theme.fontFamily; font.pointSize: 12; color: theme.brightForeground; elide: Text.ElideRight }
                        popup: Popup { y: outputPicker.height; width: outputPicker.width; padding: 1
                            background: Rectangle { color: theme.darkBackground; border.color: theme.muted }
                            contentItem: ListView { implicitHeight: Math.min(360, contentHeight); clip: true; model: outputPicker.delegateModel; currentIndex: outputPicker.highlightedIndex; ScrollIndicator.vertical: ScrollIndicator {} } }
                    }
                    Rectangle {
                        objectName: "devicesRefresh"
                        enabled: !drum.racked
                        opacity: drum.racked ? 0.45 : 1.0
                        Layout.preferredWidth: 74; Layout.preferredHeight: 24; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "refresh"; font.family: theme.fontFamily; font.pointSize: 11; color: theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: drum.refreshDevices() }
                    }
                    Item { Layout.fillWidth: true }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 28
                    Layout.leftMargin: 12; Layout.rightMargin: 12
                    spacing: 14
                    Rectangle {
                        id: chainButton
                        objectName: "chainButton"
                        // Layout.preferred*, not width/height: a plain width
                        // is not layout-notifying, so the row would not
                        // re-layout when the bypass button appears.
                        Layout.preferredWidth: 98; Layout.preferredHeight: 22; radius: 3
                        color: drum.chainOn ? theme.accent : theme.lighterBackground
                        opacity: drum.chainBusy ? 0.6 : 1
                        Text { anchors.centerIn: parent
                               text: "chain: " + (drum.chainBusy ? "…" : (drum.chainOn ? "on" : "off"))
                               font.family: theme.fontFamily; font.pointSize: 10
                               color: drum.chainOn ? theme.darkBackground : theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: drum.toggleChain() }
                    }
                    Text {
                        visible: drum.racked
                        objectName: "rackHint"
                        Layout.preferredWidth: visible ? implicitWidth : 0
                        text: "slot " + (drum.rackSlot + 1) + " — in/out follow the chain (routing is set in hururack)"
                        font.family: theme.fontFamily; font.pointSize: 10
                        color: theme.yellow
                    }
                    Rectangle {
                        id: bypassButton
                        objectName: "bypassButton"
                        visible: drum.chainOn
                        Layout.preferredWidth: visible ? 104 : 0; Layout.preferredHeight: 22; radius: 3
                        color: drum.chainBypassed ? theme.yellow : theme.lighterBackground
                        opacity: drum.chainBusy ? 0.6 : 1
                        Text { anchors.centerIn: parent
                               text: "bypass: " + (drum.chainBypassed ? "on" : "off")
                               font.family: theme.fontFamily; font.pointSize: 11
                               color: drum.chainBypassed ? theme.darkBackground : theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: drum.toggleChainBypass() }
                    }
                    Text {
                        text: drum.pluginRunning ? "● chain live" : "○ chain idle"
                        font.family: theme.fontFamily; font.pointSize: 10
                        color: drum.pluginRunning ? theme.green : theme.muted
                    }
                    Text {
                        text: "in " + root.fmtDb(drum.levelIn) + "   out " + root.fmtDb(drum.levelOut)
                        font.family: "monospace"; font.pointSize: 10; color: theme.foreground
                    }
                    Item { Layout.fillWidth: true }
                }
            }
        }

        Text {
            text: "click cell: hit → accent → off · drag to paint · space play · M/N tempo · ctrl+z undo · ctrl+r random pattern · esc quit"
            color: theme.muted
            font.family: theme.fontFamily
            font.pointSize: 8
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
    }

    // Keyboard shortcuts (disabled while a preset name is being typed, so
    // letters and space reach the text field instead of triggering drums)
    Shortcut { sequence: "Space"; enabled: !presetField.activeFocus; onActivated: drum.togglePlay() }
    Shortcut { sequence: "P"; enabled: !presetField.activeFocus; onActivated: drum.togglePlay() }
    Shortcut { sequence: "M"; enabled: !presetField.activeFocus; onActivated: drum.musicalBpm = Math.min(250, drum.musicalBpm + 1) }
    Shortcut { sequence: "N"; enabled: !presetField.activeFocus; onActivated: drum.musicalBpm = Math.max(20, drum.musicalBpm - 1) }
    Shortcut { sequence: "A"; enabled: !presetField.activeFocus; onActivated: drum.playPad(0) }
    Shortcut { sequence: "W"; enabled: !presetField.activeFocus; onActivated: drum.playPad(1) }
    Shortcut { sequence: "F"; enabled: !presetField.activeFocus; onActivated: drum.playPad(1) }
    Shortcut { sequence: "S"; enabled: !presetField.activeFocus; onActivated: drum.playPad(2) }
    Shortcut { sequence: "D"; enabled: !presetField.activeFocus; onActivated: drum.playPad(3) }
    Shortcut { sequence: "Q"; enabled: !presetField.activeFocus; onActivated: drum.playPad(4) }
    Shortcut { sequence: "E"; enabled: !presetField.activeFocus; onActivated: drum.playPad(5) }
    Shortcut { sequence: "X"; enabled: !presetField.activeFocus; onActivated: drum.playPad(6) }
    Shortcut { sequence: "Return"; enabled: !presetField.activeFocus; onActivated: drum.playPad(7) }
    Shortcut { sequence: "I"; enabled: !presetField.activeFocus; onActivated: drum.randomSkip = !drum.randomSkip }
    Shortcut { sequence: "J"; enabled: !presetField.activeFocus; onActivated: drum.randomSilence = !drum.randomSilence }
    Shortcut { sequence: "R"; enabled: !presetField.activeFocus; onActivated: drum.randomizeSamples() }
    Shortcut { sequence: "Ctrl+R"; enabled: !presetField.activeFocus; onActivated: drum.randomizePattern() }
    Shortcut { sequence: "Ctrl+Z"; enabled: !presetField.activeFocus; onActivated: drum.undo() }
    Shortcut { sequence: "Ctrl+Y"; enabled: !presetField.activeFocus; onActivated: drum.redo() }
    Shortcut { sequence: "Ctrl+Shift+Z"; enabled: !presetField.activeFocus; onActivated: drum.redo() }
    Shortcut { sequence: "Y"; enabled: !presetField.activeFocus; onActivated: drum.fixSamples() }
    Shortcut { sequence: "V"; enabled: !presetField.activeFocus; onActivated: drum.playSaw() }
    Shortcut { sequence: "B"; enabled: !presetField.activeFocus; onActivated: drum.playKick() }
    Shortcut { sequence: "O"; enabled: !presetField.activeFocus; onActivated: drum.outputIndices() }
    Shortcut { sequence: "Escape"; enabled: !presetField.activeFocus; onActivated: Qt.application.quit() }
}
