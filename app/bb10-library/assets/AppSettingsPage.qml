// An app's own settings (the W10M shell's per-app SettingsScreen): "As in Megler" follows Megler's.
import bb.cascades 1.3

Page {
    id: page
    property string pkg
    property string appLabel
    // (Nothing is written until the page has its app and shows what is set, which is when AppPage.qml says so: SettingsPage.qml.)
    property bool ready: false

    function key(name) { return "app." + pkg + "." + name; }
    function pick(name, value) { megler.setSetting(key(name), value == "megler" ? "" : value); }

    titleBar: TitleBar {
        title: megler.t("app.settings")
    }

    onPkgChanged: {
        folderBox.fill();
        permBox.fill();
        linksBox.fill();
    }

    attachedObjects: [
        ComponentDefinition {
            id: folderDef
            CheckBox {
                property string name
                property string pkg
                property bool ready: false
                onCheckedChanged: if (ready) megler.setFolder(pkg, name, checked)
            }
        },
        ComponentDefinition {
            id: permDef
            DropDown {
                id: dd
                property string group
                property string cur
                property bool ready: false
                options: [
                    Option { text: megler.t("bb10.permission.default"); value: "default"; selected: dd.cur == "" || dd.cur == "granted-asked" },
                    Option { text: megler.t("permissions.allow"); value: "granted"; selected: dd.cur == "granted" },
                    Option { text: megler.t("bb10.permission.everyTime"); value: "ask"; selected: dd.cur == "ask" },
                    Option { text: megler.t("permissions.deny"); description: megler.t("permissions.deny.detail"); value: "denied-fixed"; selected: dd.cur == "denied-fixed" || dd.cur == "denied" }
                ]
                onSelectedValueChanged: if (ready && selectedValue) megler.setPermission(page.pkg, group, selectedValue == "default" ? "" : selectedValue)
            }
        },
        ComponentDefinition {
            id: hostDef
            Label { multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }
        },
        ComponentDefinition {
            id: noneDef
            Label { text: megler.t("bb10.permission.none"); multiline: true }
        }
    ]

    ScrollView {
        Container {
            leftPadding: 30
            rightPadding: 30
            topPadding: 10
            bottomPadding: 40
            Label { text: megler.tf("settings.appIntro", { "app": page.appLabel }); multiline: true }

            Header { title: megler.t("settings.locale") }
            DropDown {
                id: locale
                property string cur: page.pkg ? megler.setting(page.key("locale")) : ""
                title: megler.t("settings.locale")
                options: [
                    Option { text: megler.t("settings.asInMegler"); value: "megler"; selected: locale.cur == "" },
                    Option { text: megler.t("settings.locale.phone"); value: "phone"; selected: locale.cur == value },
                    Option { text: "Русский (Россия)"; value: "ru-RU"; selected: locale.cur == value },
                    Option { text: "English (United States)"; value: "en-US"; selected: locale.cur == value },
                    Option { text: "Українська"; value: "uk-UA"; selected: locale.cur == value },
                    Option { text: "Deutsch"; value: "de-DE"; selected: locale.cur == value },
                    Option { text: "Français"; value: "fr-FR"; selected: locale.cur == value },
                    Option { text: "Español"; value: "es-ES"; selected: locale.cur == value },
                    Option { text: "Português (Brasil)"; value: "pt-BR"; selected: locale.cur == value },
                    Option { text: "中文 (简体)"; value: "zh-CN"; selected: locale.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("locale", selectedValue)
            }

            Header { title: megler.t("settings.theme") }
            DropDown {
                id: theme
                property string cur: page.pkg ? megler.setting(page.key("night")) : ""
                title: megler.t("settings.theme")
                options: [
                    Option { text: megler.t("settings.asInMegler"); value: "megler"; selected: theme.cur == "" },
                    Option { text: megler.t("settings.theme.light"); value: "0"; selected: theme.cur == "0" },
                    Option { text: megler.t("settings.theme.dark"); value: "1"; selected: theme.cur == "1" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("night", selectedValue)
            }

            Header { title: megler.t("bb10.density") }
            DropDown {
                id: density
                property string cur: page.pkg ? megler.setting(page.key("density")) : ""
                title: megler.t("bb10.density")
                options: [
                    Option { text: megler.t("settings.asInMegler"); value: "megler"; selected: density.cur == "" },
                    Option { text: "240 dpi"; value: "240"; selected: density.cur == value },
                    Option { text: "280 dpi"; value: "280"; selected: density.cur == value },
                    Option { text: "320 dpi"; value: "320"; selected: density.cur == value },
                    Option { text: "360 dpi"; value: "360"; selected: density.cur == value },
                    Option { text: "400 dpi"; value: "400"; selected: density.cur == value },
                    Option { text: "480 dpi"; value: "480"; selected: density.cur == value }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("density", selectedValue)
            }
            Header { title: megler.t("settings.services") }
            DropDown {
                id: services
                property string cur: page.pkg ? megler.setting(page.key("googleServices")) : ""
                title: megler.t("settings.services")
                options: [
                    Option { text: megler.t("settings.asInMegler"); value: "megler"; selected: services.cur == "" },
                    Option { text: megler.t("settings.services.google"); value: "google"; selected: services.cur == "google" },
                    Option { text: megler.t("settings.services.mgcagent.label"); value: "microg"; selected: services.cur == "microg" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("googleServices", selectedValue)
            }

            Header { title: megler.t("settings.folders") }
            Container {
                id: folderBox
                function fill() {
                    removeAll();
                    var list = megler.folders(page.pkg);
                    for (var i = 0; i < list.length; i++) {
                        var c = folderDef.createObject();
                        c.pkg = page.pkg;
                        c.name = list[i].name;
                        c.text = list[i].name;
                        c.checked = list[i].on;
                        c.ready = true;
                        add(c);
                    }
                }
            }

            Header { title: megler.t("settings.render") }
            DropDown {
                id: render
                property string cur: page.pkg ? megler.setting(page.key("renderCap")) : ""
                title: megler.t("settings.render")
                options: [
                    Option { text: megler.t("settings.asInMegler"); value: "megler"; selected: render.cur == "" },
                    Option { text: "960"; description: megler.t("settings.render.960"); value: "960"; selected: render.cur == "960" },
                    Option { text: "1280"; description: megler.t("settings.render.1280"); value: "1280"; selected: render.cur == "1280" || render.cur == "-" },
                    Option { text: "1600"; description: megler.t("settings.render.1600"); value: "1600"; selected: render.cur == "1600" },
                    Option { text: megler.t("settings.render.native"); description: megler.t("settings.render.native.detail"); value: "0"; selected: render.cur == "0" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue) page.pick("renderCap", selectedValue)
            }

            Header { title: megler.t("settings.background") }
            DropDown {
                id: background
                property string cur: page.pkg ? megler.setting(page.key("background")) : ""
                title: megler.t("settings.background")
                options: [
                    Option { text: megler.t("settings.asInMegler"); description: megler.t(megler.setting("megler.background") == "rest" ? "settings.background.rests.short" : "settings.background.runs.short"); value: "megler"; selected: background.cur == "" },
                    Option { text: megler.t("settings.background.runs"); description: megler.t("bb10.background.runs.detail"); value: "run"; selected: background.cur == "run" },
                    Option { text: megler.t("settings.background.rests"); description: megler.t("bb10.background.rests.detail"); value: "rest"; selected: background.cur == "rest" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && page.pkg && (selectedValue == "megler" ? "" : selectedValue) != background.cur) {
                    background.cur = selectedValue == "megler" ? "" : selectedValue;
                    megler.setBackground(page.pkg, background.cur);
                }
            }

            // Google's messages for it while it is closed (ClosedApps.cpp; megler-push reads it). Google Play's own wait unless it is said otherwise.
            Header { title: megler.t("bb10.push.app") }
            DropDown {
                id: push
                property string cur: page.pkg ? (megler.setting(page.key("push")) || (page.pkg == "com.android.vending" ? "off" : "on")) : "on"
                title: megler.t("bb10.push.app")
                options: [
                    Option { text: megler.t("bb10.push.on"); description: megler.t("bb10.push.app.on.detail"); value: "on"; selected: push.cur != "off" },
                    Option { text: megler.t("bb10.push.off"); description: megler.t("bb10.push.app.off.detail"); value: "off"; selected: push.cur == "off" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && page.pkg && selectedValue != push.cur) {
                    push.cur = selectedValue;
                    megler.setSetting(page.key("push"), page.pkg == "com.android.vending" ? (push.cur == "on" ? "on" : "") : (push.cur == "off" ? "off" : ""));
                }
            }

            // What of the phone's an app whose manifest asks for it may have (app/bb10/phonewatch.c); not unless given here.
            Header { title: megler.t("bb10.phone"); visible: phone.visible }
            DropDown {
                id: phone
                property string cur: page.pkg ? megler.setting(page.key("phone")) : ""
                visible: page.pkg ? megler.phoneWanted(page.pkg) : false
                title: megler.t("bb10.phone")
                options: [
                    Option { text: megler.t("bb10.phone.no"); description: megler.t("bb10.phone.no.detail"); value: "no"; selected: phone.cur != "on" },
                    Option { text: megler.t("bb10.phone.yes"); description: megler.t("bb10.phone.yes.detail"); value: "on"; selected: phone.cur == "on" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && page.pkg && (selectedValue == "on") != (phone.cur == "on")) {
                    phone.cur = selectedValue == "on" ? "on" : "";
                    megler.setPhone(page.pkg, phone.cur == "on");
                }
            }

            // Which web links the app opens itself (Defaults.cpp: links.<package>), as Android's "Open supported links".
            Header { title: megler.t("settings.links") }
            DropDown {
                id: links
                property string cur: page.pkg ? megler.defaultOf("links." + page.pkg) : ""
                title: megler.t("settings.links")
                options: [
                    Option { text: megler.t("settings.links.verified"); description: megler.t("settings.links.verified.detail"); value: "verified"; selected: links.cur != "all" && links.cur != "off" },
                    Option { text: megler.t("settings.links.all"); description: megler.t("settings.links.all.detail"); value: "all"; selected: links.cur == "all" },
                    Option { text: megler.t("settings.links.off"); description: megler.t("settings.links.off.detail"); value: "off"; selected: links.cur == "off" }
                ]
                onSelectedValueChanged: if (page.ready && selectedValue && page.pkg) megler.setDefault("links." + page.pkg, selectedValue == "verified" ? "" : selectedValue)
            }
            Container {
                id: linksBox
                function fill() {
                    removeAll();
                    var list = megler.linkDomains(page.pkg);
                    for (var i = 0; i < list.length; i++) {
                        var l = hostDef.createObject();
                        l.text = list[i].host + " -- " + megler.t(list[i].verify ? "settings.links.asksVerify" : "settings.links.notVerified");
                        add(l);
                    }
                    clearAlways.answers = megler.alwaysAnswers(page.pkg).length;
                }
            }
            Button {
                id: clearAlways
                property int answers: 0
                visible: answers > 0
                text: megler.t("settings.links.clearDefaults")
                horizontalAlignment: HorizontalAlignment.Fill
                onClicked: {
                    megler.clearAlways(page.pkg);
                    linksBox.fill();
                }
            }
            Label { text: megler.t("settings.links.footer"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }

            Header { title: megler.t("app.permissions") }
            Container {
                id: permBox
                function fill() {
                    removeAll();
                    var list = megler.permissionsOf(page.pkg);
                    for (var i = 0; i < list.length; i++) {
                        var d = permDef.createObject();
                        d.group = list[i].group;
                        d.title = list[i].title;
                        d.cur = list[i].state;
                        d.ready = true;
                        add(d);
                    }
                    if (list.length == 0) {
                        var l = noneDef.createObject();
                        add(l);
                    }
                }
            }

            Label { text: megler.t("settings.applies.app"); multiline: true; textStyle.base: SystemDefaults.TextStyles.SubtitleText }
        }
    }
}
