// One app of the library (the W10M shell's AppDetailScreen): open it, put it on the home screen, its settings, its
// data, take it away; what Megler read of its APK.
import bb.cascades 1.3
import bb.cascades.pickers 1.0
import bb.system 1.2

Page {
    id: page
    property string pkg
    property variant nav
    property variant a: ({})

    function update() {
        a = megler.app(pkg);
        if (!a.package) {
            title.title = megler.t("app.gone.title");
            sizesBox.removeAll();
            restoreBox.removeAll();
            return;
        }
        title.title = a.label;
        sizesBox.fill();
        restoreBox.fill();
        aboutBox.fill();
    }

    // (Not "add": that is the Container's own, which puts the row in.)
    function addRow(box, name, value, nameWidth) {
        if (!value) return;
        var r = kvRow.createObject();
        r.name = name;
        r.value = value;
        r.nameWidth = nameWidth || 220;
        box.add(r);
    }

    // Two of the Space used figures side by side: each its label on the left, its number on the right.
    function addSizeRow(box, leftName, leftValue, rightName, rightValue) {
        var r = sizeRow.createObject();
        r.leftName = leftName;
        r.leftValue = leftValue || "";
        r.rightName = rightName;
        r.rightValue = rightValue || "";
        box.add(r);
    }

    onPkgChanged: update()

    titleBar: TitleBar {
        id: title
    }
    actions: [
        ActionItem {
            title: a.home ? megler.t("bb10.open") : megler.t("install.button")
            imageSource: a.home ? "asset:///images/open.png" : "asset:///images/install.png"
            ActionBar.placement: ActionBarPlacement.Signature
            enabled: a.brought ? !megler.busy : a.runnable == true
            onTriggered: a.brought ? megler.installBrought(pkg) : megler.open(pkg)
        },
        ActionItem {
            title: megler.t("bb10.settings")
            imageSource: "asset:///images/settings.png"
            ActionBar.placement: ActionBarPlacement.OnBar
            enabled: !a.brought
            onTriggered: {
                var p = appSettingsDef.createObject();
                p.pkg = pkg;
                p.appLabel = a.label;
                p.ready = true;
                nav.push(p);
            }
        },
        // (The rest of what the page does is its own buttons: the overflow carries what is not on the page.)
        ActionItem {
            title: megler.t("bb10.log")
            imageSource: "asset:///images/log.png"
            onTriggered: {
                var p = logDef.createObject();
                p.pkg = pkg;
                nav.push(p);
            }
        }
    ]

    ScrollView {
        Container {
            leftPadding: 30
            rightPadding: 30
            topPadding: 20
            bottomPadding: 40
            Container {
                layout: StackLayout {
                    orientation: LayoutOrientation.LeftToRight
                }
                ImageView {
                    imageSource: a.icon || "asset:///images/android.png"
                    preferredWidth: 144
                    preferredHeight: 144
                    scalingMethod: ScalingMethod.AspectFit
                }
                Container {
                    leftPadding: 20
                    verticalAlignment: VerticalAlignment.Center
                    Label {
                        text: a.label || ""
                        textStyle.base: SystemDefaults.TextStyles.TitleText
                    }
                    Label {
                        text: a.package || ""
                        textStyle.base: SystemDefaults.TextStyles.SubtitleText
                    }
                    Label {
                        text: a.version || ""
                        textStyle.base: SystemDefaults.TextStyles.SubtitleText
                        topMargin: -20
                    }
                }
            }
            Label {
                text: megler.busy && megler.busyApp == pkg ? megler.status : (a.home ? megler.tf("app.state.installed", { "version": (a.homeVersion || "").split(" ").pop() || megler.version }) : megler.t("app.state.notInstalled"))
                multiline: true
            }
            Label {
                visible: a.read && !a.runnable
                text: megler.tf("app.footer.cannotRun", { "why": a.reason || "" })
                multiline: true
                textStyle.color: Color.Red
            }
            // An app that Megler brings and the library has not (Android's Settings): there is nothing to do with it but this.
            Button {
                visible: a.brought == true
                text: megler.t("install.button")
                horizontalAlignment: HorizontalAlignment.Fill
                enabled: !megler.busy
                onClicked: megler.installBrought(pkg)
            }
            Header {
                visible: !a.brought
                title: megler.t("app.manage.section")
            }
            // What its files take, as its own app last measured them going out of sight (the player's storage.txt);
            // filled anew after Clear Storage and Clear Cache, and as the library is read again.
            Container {
                id: sizesBox
                function fill() {
                    removeAll();
                    var s = megler.storageSizes(pkg);
                    if (s.total == undefined) return;
                    addSizeRow(sizesBox, megler.t("bb10.app.appSize"), s.app, megler.t("bb10.app.data"), s.data);
                    addSizeRow(sizesBox, megler.t("bb10.app.total"), s.total, megler.t("bb10.app.cache"), s.cache);
                }
            }
            Container {
                visible: !a.brought
                layout: StackLayout {
                    orientation: LayoutOrientation.LeftToRight
                }
                Button {
                    text: megler.t("app.clearData")
                    focusAutoShow: FocusAutoShow.None
                    enabled: a.home == true
                    horizontalAlignment: HorizontalAlignment.Fill
                    layoutProperties: StackLayoutProperties {
                        spaceQuota: 1
                    }
                    onClicked: {
                        ask.what = "data";
                        ask.confirmButton.label = megler.t("common.ok");
                        ask.title = megler.tf("app.clearData.title", { "app": a.label });
                        ask.body = megler.t("app.clearData.message");
                        ask.show();
                    }
                }
                Container {
                    preferredWidth: 16
                    preferredHeight: 1
                }
                Button {
                    text: megler.t("app.clearCache")
                    focusAutoShow: FocusAutoShow.None
                    enabled: a.home == true
                    horizontalAlignment: HorizontalAlignment.Fill
                    layoutProperties: StackLayoutProperties {
                        spaceQuota: 1
                    }
                    onClicked: {
                        ask.what = "cache";
                        ask.confirmButton.label = megler.t("common.ok");
                        ask.title = megler.tf("app.clearCache.title", { "app": a.label });
                        ask.body = megler.tf("app.clearCache.message", { "package": pkg });
                        ask.show();
                    }
                }
            }
            Button {
                visible: !a.brought
                text: a.home != true && a.archived == true ? megler.t("bb10.unarchive") : megler.t("bb10.uninstallHome")
                focusAutoShow: FocusAutoShow.None
                enabled: a.home == true || a.archived == true
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: {
                    if (a.home != true && a.archived == true) {
                        megler.installHome(pkg);
                        return;
                    }
                    ask.what = "uninstall";
                    ask.confirmButton.label = megler.t("bb10.archive");
                    ask.title = megler.tf("bb10.archive.title", { "app": a.label });
                    ask.body = megler.t("bb10.archive.message");
                    ask.show();
                }
            }
            Button {
                visible: !a.brought
                text: megler.t("app.uninstallApp")
                focusAutoShow: FocusAutoShow.None
                enabled: a.home == true
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: {
                    ask.what = "uninstall-app";
                    ask.confirmButton.label = megler.t("common.ok");
                    ask.title = megler.tf("app.uninstallApp.title", { "app": a.label });
                    ask.body = megler.tf("app.uninstallApp.message", { "app": a.label });
                    ask.show();
                }
            }
            Header {
                visible: !a.brought
                title: megler.t("app.restore.section")
            }
            Label {
                visible: !a.brought
                multiline: true
                text: megler.tf("app.restore.description", { "app": a.label })
                textStyle.base: SystemDefaults.TextStyles.SubtitleText
            }
            Container {
                id: restoreBox
                visible: !a.brought
                function fill() {
                    removeAll();
                    addRow(restoreBox, megler.t("app.restore.internal"), "/data/data/" + pkg + "/", 150);
                    addRow(restoreBox, megler.t("app.restore.obb"), "Android/obb/" + pkg + "/", 150);
                    addRow(restoreBox, megler.t("app.restore.external"), "Android/data/" + pkg + "/", 150);
                }
            }
            Label {
                visible: !a.brought
                multiline: true
                text: megler.t("app.restore.note")
                textStyle.base: SystemDefaults.TextStyles.SubtitleText
            }
            // The app's own data from a ZIP (the W10M shell's installDataZip): its private files under data/data (kept
            // in put-data and laid in at its next start), and its Android/obb and Android/data on the shared storage.
            Button {
                visible: !a.brought
                text: megler.t("app.restore")
                focusAutoShow: FocusAutoShow.None
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: {
                    ask.what = "data-zip";
                    ask.confirmButton.label = megler.t("common.ok");
                    ask.title = megler.tf("app.restore.title", { "app": a.label });
                    ask.body = megler.tf("app.restore.message", { "package": pkg });
                    ask.show();
                }
            }
            Header {
                visible: !a.brought
                title: megler.t("app.about")
            }
            Container {
                id: aboutBox
                visible: !a.brought
                function fill() {
                    removeAll();
                    addRow(aboutBox, megler.t("app.about.version"), (a.version || "") + " (" + (a.versionCode || "") + ")");
                    addRow(aboutBox, megler.t("app.about.abi"), a.abi || megler.t("app.about.noAbi"));
                    addRow(aboutBox, megler.t("app.about.engine"), a.engine || "");
                    addRow(aboutBox, megler.t("app.about.sdk"), megler.tf("app.about.sdkLevels", { "min": a.minSdk || "?", "target": a.targetSdk || "?" }));
                    addRow(aboutBox, megler.t("app.about.activity"), a.activity || "");
                    addRow(aboutBox, megler.t("app.about.nativeLibrary"), a.nativeLibrary || "");
                    addRow(aboutBox, megler.t("app.about.splits"), a.splits ? megler.t("bb10.yes") : "");
                }
                onCreationCompleted: fill()
            }
            Label {
                visible: !a.brought
                multiline: true
                text: megler.t("bb10.home.footer")
                textStyle.base: SystemDefaults.TextStyles.SubtitleText
            }
        }
    }

    attachedObjects: [
        ComponentDefinition {
            id: appSettingsDef
            source: "AppSettingsPage.qml"
        },
        ComponentDefinition {
            id: logDef
            source: "LogPage.qml"
        },
        SystemDialog {
            id: ask
            property string what
            confirmButton.label: megler.t("common.ok")
            cancelButton.label: megler.t("common.cancel")
            onFinished: {
                if (value != SystemUiResult.ConfirmButtonSelection) return;
                if (what == "cache") megler.clearCache(pkg);
                else if (what == "data") megler.clearData(pkg);
                else if (what == "uninstall") megler.uninstall(pkg);
                else if (what == "uninstall-app") {
                    askData.title = megler.tf("app.uninstallApp.data.title", { "app": a.label });
                    askData.body = megler.tf("app.uninstallApp.data.message", { "app": a.label });
                    askData.show();
                } else if (what == "data-zip") zipPicker.open();
            }
        },
        SystemDialog {
            id: askData
            confirmButton.label: megler.t("app.uninstallApp.removeData")
            cancelButton.label: megler.t("app.uninstallApp.keepData")
            onFinished: {
                if (value == SystemUiResult.ConfirmButtonSelection) {
                    megler.remove(pkg);
                    megler.clearDataNow(pkg);
                } else if (value == SystemUiResult.CancelButtonSelection) megler.remove(pkg);
            }
        },
        FilePicker {
            id: zipPicker
            type: FileType.Other
            title: megler.t("app.pickZip")
            mode: FilePickerMode.Picker
            filter: [ "*.zip", "*.ZIP" ]
            directories: [ "/accounts/1000/shared/downloads" ]
            onFileSelected: {
                if (selectedFiles.length > 0) megler.dataZip(pkg, selectedFiles[0], "data", "");
            }
        },
        SystemDialog {
            id: told
            confirmButton.label: megler.t("common.ok")
            cancelButton.label: ""
        },
        ComponentDefinition {
            id: kvRow
            Container {
                property string name
                property string value
                property real nameWidth: 220
                layout: StackLayout {
                    orientation: LayoutOrientation.LeftToRight
                }
                topPadding: 4
                bottomPadding: 4
                Label {
                    text: name
                    preferredWidth: nameWidth
                    multiline: true
                    textStyle.base: SystemDefaults.TextStyles.SubtitleText
                }
                Label {
                    text: value
                    multiline: true
                    layoutProperties: StackLayoutProperties {
                        spaceQuota: 1
                    }
                }
            }
        },
        ComponentDefinition {
            id: sizeRow
            Container {
                property string leftName
                property string leftValue
                property string rightName
                property string rightValue
                layout: StackLayout {
                    orientation: LayoutOrientation.LeftToRight
                }
                topPadding: 4
                bottomPadding: 4
                Container {
                    layout: DockLayout {}
                    layoutProperties: StackLayoutProperties {
                        spaceQuota: 1
                    }
                    Label {
                        text: leftName
                        horizontalAlignment: HorizontalAlignment.Left
                        verticalAlignment: VerticalAlignment.Center
                        multiline: true
                        textStyle.base: SystemDefaults.TextStyles.SubtitleText
                    }
                    Label {
                        text: leftValue
                        horizontalAlignment: HorizontalAlignment.Right
                        verticalAlignment: VerticalAlignment.Center
                        multiline: true
                    }
                }
                Container {
                    preferredWidth: 40
                    preferredHeight: 1
                }
                Container {
                    layout: DockLayout {}
                    layoutProperties: StackLayoutProperties {
                        spaceQuota: 1
                    }
                    Label {
                        text: rightName
                        horizontalAlignment: HorizontalAlignment.Left
                        verticalAlignment: VerticalAlignment.Center
                        multiline: true
                        textStyle.base: SystemDefaults.TextStyles.SubtitleText
                    }
                    Label {
                        text: rightValue
                        horizontalAlignment: HorizontalAlignment.Right
                        verticalAlignment: VerticalAlignment.Center
                        multiline: true
                    }
                }
            }
        }
    ]

    // What the ZIP step did, said as the W10M shell says it (the core's JSON after "result: "); the step's package is
    // what comes before the first '|' of its argument.
    function zipDone(what, p, ok, message) {
        if (what != "data-zip" || p.split("|")[0] != pkg) return;
        var at = message.indexOf("result: "), r = null;
        if (at >= 0) {
            try { r = JSON.parse(message.substring(at + 8).split("\n")[0]); } catch (e) { r = null; }
        }
        if (!ok || !r || !r.ok) {
            told.title = megler.t("app.data.failed");
            told.body = r && r.error ? r.error : (ok ? megler.t("app.data.zipUnreadable") : message);
        } else {
            told.title = megler.t("app.data.installed");
            told.body = megler.tn("app.data.done", r.files, { "size": Math.round(r.bytes / 1048576) + " MB", "obbs": r.obbs, "app": a.label })
                + (r["private"] ? " " + megler.tn("app.data.private", r["private"], { "app": a.label }) : "");
        }
        told.show();
    }

    onCreationCompleted: {
        megler.appsChanged.connect(update);
        megler.finished.connect(zipDone);
        megler.finished.connect(function (what, pkg2, ok, message) {
            if (pkg2 != pkg) return;
            if (what == "clear-data" || what == "clear-cache" || what == "data-zip") update();
        });
        megler.cacheCleared.connect(function (pkg2, done) {
            if (pkg2 == pkg) update();
        });
    }
}
