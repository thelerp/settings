// System Settings application shell and route host.
#include "SettingsBackend.hpp"
#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"
#include "lerp/kit/AppEntry.hpp"
#include <lerp/kit/UI.hpp>

#include <QHash>
#include <QKeySequence>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <vector>

using namespace lerp::kit;
using namespace lerp::settings;
using namespace lerp::settings::ui;

namespace {

struct RouteDef {
  QString id;
  QString title;
  QString group;
  QString parentId;
  bool hidden = false;
  IconId icon = IconId::Settings;
  QString keywords;
  void (*builder)(FlexItem*, PageContext&) = nullptr;
};

struct SearchEntry {
  QString label;
  QString routeId;
  QString badge;
  IconId icon = IconId::Settings;
  QString keywords;
};

struct HistoryEntry {
  QString routeId;
  QVariantMap props;
};

class SettingsApp final : public QObject {
public:
  SettingsApp(int argc, char* argv[], bool pluginMode)
      : m_pluginMode(pluginMode)
      , m_backend(new SettingsBackend(this)) {
    initRoutes();
    initSearchIndex();

    WindowConfig cfg;
    cfg.title = QStringLiteral("Settings");
    cfg.appId = QStringLiteral("org.lerp.Settings");
    cfg.width = 980;
    cfg.height = 700;
    cfg.minWidth = 680;
    cfg.minHeight = 480;
    cfg.showHeader = false; // Full-height Sidebar owns the left column from y=0 to bottom
    cfg.windowRadius = Tokens::Radius::Window;
    cfg.frameBgRole = ColorRole::Transparent; // Lets hyprlerp Kawase-blur the translucent frosted sidebar while rightCol stays solid
    m_win = new Window(cfg);
    if (m_pluginMode) setParent(m_win);

    connect(m_backend, &SettingsBackend::toastMessage, this, &SettingsApp::showToast);

    buildUi();
    installShortcuts();

    QString startRoute = QStringLiteral("appearance");
    for (int i = 1; i < argc; ++i) {
      if (!argv[i]) continue;
      const QString arg = QString::fromLocal8Bit(argv[i]);
      if ((arg == QLatin1String("--pane") || arg == QLatin1String("--page") || arg == QLatin1String("-p"))
          && i + 1 < argc && argv[i + 1]) {
        startRoute = QString::fromLocal8Bit(argv[++i]);
      } else if (!arg.startsWith(QLatin1Char('-')) && !arg.isEmpty()) {
        startRoute = arg;
      }
    }

    openRoute(startRoute, {}, true);
    m_win->relayoutIfDirty(true);
    m_uiReady = true;
  }

  ~SettingsApp() override {
    delete m_pageScope;
    m_pageScope = nullptr;
    if (!m_pluginMode) {
      delete m_win;
      m_win = nullptr;
    }
  }

  [[nodiscard]] Window* window() const noexcept { return m_win; }

private:
  void initRoutes() {
    m_routes = {
        // Connectivity
        {QStringLiteral("wifi"), QStringLiteral("Wi-Fi"), QStringLiteral("Connectivity"), {}, false, IconId::Wifi,
         QStringLiteral("wireless network internet ssid signal connect saved nearby hotspot hidden"), &buildWifiPage},
        {QStringLiteral("bluetooth"), QStringLiteral("Bluetooth"), QStringLiteral("Connectivity"), {}, false, IconId::Bluetooth,
         QStringLiteral("wireless audio headphones pairing devices adapter discoverable"), &buildBluetoothPage},
        {QStringLiteral("network"), QStringLiteral("Network"), QStringLiteral("Connectivity"), {}, false, IconId::Globe,
         QStringLiteral("ethernet wired lan ip ipv4 ipv6 dns gateway firewall airplane interfaces proxy"), &buildNetworkPage},
        {QStringLiteral("vpn"), QStringLiteral("VPN"), QStringLiteral("Connectivity"), {}, false, IconId::ShieldLock,
         QStringLiteral("wireguard openvpn tunnel private network profile import"), &buildVpnPage},

        // Personalization
        {QStringLiteral("appearance"), QStringLiteral("Appearance"), QStringLiteral("Personalization"), {}, false, IconId::Palette,
         QStringLiteral("theme dark light system scarlet accent color glass vibrancy fonts sans serif monospace icon pack cursor theme size contrast"), &buildAppearancePage},
        {QStringLiteral("wallpaper"), QStringLiteral("Wallpaper"), QStringLiteral("Personalization"), {}, false, IconId::Wallpaper,
         QStringLiteral("background desktop picture photo image gallery folder directory"), &buildWallpaperPage},
        {QStringLiteral("dock"), QStringLiteral("Desktop & Dock"), QStringLiteral("Personalization"), {}, false, IconId::Dock,
         QStringLiteral("dock size autohide magnification position windows center pinned"), &buildDockPage},
        {QStringLiteral("multitasking"), QStringLiteral("Multitasking"), QStringLiteral("Personalization"), {}, false, IconId::Layers,
         QStringLiteral("multitasking hot corner active screen edges edge tiling workspaces dynamic fixed"), &buildMultitaskingPage},
        {QStringLiteral("menubar"), QStringLiteral("Menu Bar"), QStringLiteral("Personalization"), {}, false, IconId::Menubar,
         QStringLiteral("top bar clock battery wifi icons autohide screenshot recording"), &buildMenuBarPage},
        {QStringLiteral("spotlight"), QStringLiteral("Spotlight"), QStringLiteral("Personalization"), {}, false, IconId::Search,
         QStringLiteral("search launcher files calculator clipboard commands locations providers"), &buildSpotlightPage},
        {QStringLiteral("apps"), QStringLiteral("Apps"), QStringLiteral("Personalization"), {}, false, IconId::Grid,
         QStringLiteral("apps applications installed default browser mail calendar music video photos files terminal"), &buildAppsPage},

        // Display & Sound
        {QStringLiteral("displays"), QStringLiteral("Displays"), QStringLiteral("Display & Sound"), {}, false, IconId::Monitor,
         QStringLiteral("monitors screen resolution refresh rate hz scale brightness night light shift arrangement vrr hdr bitdepth mirror color"), &buildDisplaysPage},
        {QStringLiteral("sound"), QStringLiteral("Sound"), QStringLiteral("Display & Sound"), {}, false, IconId::Volume,
         QStringLiteral("audio output input speaker microphone volume balance mute pipewire overamplification test alert levels"), &buildSoundPage},
        {QStringLiteral("notifications"), QStringLiteral("Notifications"), QStringLiteral("Display & Sound"), {}, false, IconId::Bell,
         QStringLiteral("alerts banners badges sounds previews history lock screen muted apps"), &buildNotificationsPage},
        {QStringLiteral("wellbeing"), QStringLiteral("Wellbeing"), QStringLiteral("Display & Sound"), {}, false, IconId::Moon,
         QStringLiteral("wellbeing focus do not disturb dnd quiet silence keep awake caffeine screen time grayscale break eyesight movement"), &buildWellbeingPage},

        // Power & Input
        {QStringLiteral("battery"), QStringLiteral("Battery & Power"), QStringLiteral("Power & Input"), {}, false, IconId::Battery,
         QStringLiteral("battery power profile performance balanced saver gaming charge threshold button suspend"), &buildBatteryPage},
        {QStringLiteral("keyboard"), QStringLiteral("Keyboard"), QStringLiteral("Power & Input"), {}, false, IconId::Keyboard,
         QStringLiteral("typing key repeat delay rate layouts xkb input compose shortcuts keybindings"), &buildKeyboardPage},
        {QStringLiteral("mouse"), QStringLiteral("Mouse"), QStringLiteral("Power & Input"), {}, false, IconId::Mouse,
         QStringLiteral("pointer sensitivity speed acceleration flat adaptive primary button left handed scroll wheel"), &buildMousePage},
        {QStringLiteral("trackpad"), QStringLiteral("Trackpad"), QStringLiteral("Power & Input"), {}, false, IconId::Trackpad,
         QStringLiteral("touchpad tap click natural scroll gestures swipe palm rejection"), &buildTrackpadPage},
        {QStringLiteral("printers"), QStringLiteral("Printers & Scanners"), QStringLiteral("Power & Input"), {}, false, IconId::Printer,
         QStringLiteral("cups print queue paper scanner device add discover test page"), &buildPrintersPage},

        // Privacy & Security
        {QStringLiteral("lockscreen"), QStringLiteral("Lock Screen"), QStringLiteral("Privacy & Security"), {}, false, IconId::Lock,
         QStringLiteral("lock idle sleep screen timeout clock typography material"), &buildLockScreenPage},
        {QStringLiteral("privacy"), QStringLiteral("Privacy & Security"), QStringLiteral("Privacy & Security"), {}, false, IconId::Shield,
         QStringLiteral("permissions camera microphone location firewall luks secure boot history trash temp"), &buildPrivacyPage},
        {QStringLiteral("users"), QStringLiteral("Users & Password"), QStringLiteral("Privacy & Security"), {}, false, IconId::Users,
         QStringLiteral("account user password fingerprint biometrics fprintd login enroll"), &buildUsersPage},

        // System
        {QStringLiteral("accessibility"), QStringLiteral("Accessibility"), QStringLiteral("System"), {}, false, IconId::Accessibility,
         QStringLiteral("vision seeing hearing typing pointing zoom contrast reduce motion transparency cursor mono audio orca sticky slow bounce keys invert"), &buildAccessibilityPage},
        {QStringLiteral("general"), QStringLiteral("System"), QStringLiteral("System"), {}, false, IconId::Settings,
         QStringLiteral("about hardware model firmware hostname cpu gpu memory disk storage updates lerp desktop release channel rollback doctor lerp-up date time timezone language region ssh reset"), &buildSystemAboutPage},
        {QStringLiteral("plugins"), QStringLiteral("Plugins"), QStringLiteral("System"), {}, false, IconId::Plugins,
         QStringLiteral("extensions addons modules reload widgets"), &buildPluginsPage},

        // Hidden Drill-Down Sub-Routes
        {QStringLiteral("wifi-details"), QStringLiteral("Wi-Fi Details"), QStringLiteral("Connectivity"), QStringLiteral("wifi"),
         true, IconId::Wifi, QStringLiteral("wifi ip address dns gateway mac dhcp autoconnect forget"), &buildWifiDetailsPage},
        {QStringLiteral("bt-device"), QStringLiteral("Bluetooth Device"), QStringLiteral("Connectivity"), QStringLiteral("bluetooth"),
         true, IconId::Bluetooth, QStringLiteral("bluetooth device mac address trusted pair forget"), &buildBluetoothDevicePage},
        {QStringLiteral("network-proxy"), QStringLiteral("Network Proxy"), QStringLiteral("Connectivity"), QStringLiteral("network"),
         true, IconId::Globe, QStringLiteral("proxy pac autoconfig http https socks manual network"), &buildNetworkProxyPage},
        {QStringLiteral("dock-apps"), QStringLiteral("Pinned Dock Apps"), QStringLiteral("Personalization"), QStringLiteral("dock"),
         true, IconId::Dock, QStringLiteral("dock pinned apps folders reset reorder"), &buildDockAppsPage},
        {QStringLiteral("control-center"), QStringLiteral("Control Centre"), QStringLiteral("Personalization"), QStringLiteral("menubar"),
         true, IconId::Sliders, QStringLiteral("control centre modules tiles toggles"), &buildControlCenterPage},
        {QStringLiteral("spotlight-locations"), QStringLiteral("Search Locations"), QStringLiteral("Personalization"), QStringLiteral("spotlight"),
         true, IconId::Folder, QStringLiteral("spotlight search locations folders directories indexing"), &buildSpotlightLocationsPage},
        {QStringLiteral("default-apps"), QStringLiteral("Default Apps"), QStringLiteral("Personalization"), QStringLiteral("apps"),
         true, IconId::Star, QStringLiteral("default apps web browser mail email calendar music audio video photos images files terminal"), &buildDefaultAppsPage},
        {QStringLiteral("display-monitor"), QStringLiteral("Display Arrangement"), QStringLiteral("Display & Sound"), QStringLiteral("displays"),
         true, IconId::Monitor, QStringLiteral("monitor rotation transform position arrangement hdr vrr bitdepth mirror"), &buildDisplayDetailPage},
        {QStringLiteral("color"), QStringLiteral("Color Profiles"), QStringLiteral("Display & Sound"), QStringLiteral("displays"),
         true, IconId::Palette, QStringLiteral("color profile icc calibration colord display printer"), &buildColorPage},
        {QStringLiteral("sound-levels"), QStringLiteral("Volume Levels"), QStringLiteral("Display & Sound"), QStringLiteral("sound"),
         true, IconId::Sliders, QStringLiteral("volume levels mixer per app application streams audio"), &buildSoundLevelsPage},
        {QStringLiteral("sound-alerts"), QStringLiteral("Alert Sound"), QStringLiteral("Display & Sound"), QStringLiteral("sound"),
         true, IconId::Bell, QStringLiteral("alert sound chime notification tone audio"), &buildSoundAlertsPage},
        {QStringLiteral("keyboard-shortcuts"), QStringLiteral("Keyboard Shortcuts"), QStringLiteral("Power & Input"), QStringLiteral("keyboard"),
         true, IconId::Command, QStringLiteral("keyboard shortcuts keybindings hotkeys custom bindings"), &buildKeyboardShortcutsPage},
        {QStringLiteral("privacy-history"), QStringLiteral("File History & Trash"), QStringLiteral("Privacy & Security"), QStringLiteral("privacy"),
         true, IconId::Trash, QStringLiteral("file history recent trash empty temporary temp cache cleanup delete"), &buildPrivacyHistoryPage},
        {QStringLiteral("a11y-seeing"), QStringLiteral("Seeing"), QStringLiteral("System"), QStringLiteral("accessibility"),
         true, IconId::Eye, QStringLiteral("seeing vision high contrast invert colors reduced motion screen reader orca"), &buildA11ySeeingPage},
        {QStringLiteral("a11y-hearing"), QStringLiteral("Hearing"), QStringLiteral("System"), QStringLiteral("accessibility"),
         true, IconId::Headphones, QStringLiteral("hearing mono audio visual alerts flash screen"), &buildA11yHearingPage},
        {QStringLiteral("a11y-typing"), QStringLiteral("Typing"), QStringLiteral("System"), QStringLiteral("accessibility"),
         true, IconId::Keyboard, QStringLiteral("typing sticky keys slow keys bounce keys screen keyboard osk cursor blink"), &buildA11yTypingPage},
        {QStringLiteral("a11y-pointing"), QStringLiteral("Pointing & Clicking"), QStringLiteral("System"), QStringLiteral("accessibility"),
         true, IconId::Mouse, QStringLiteral("pointing clicking locate pointer mouse keys double click"), &buildA11yPointingPage},
        {QStringLiteral("a11y-zoom"), QStringLiteral("Zoom"), QStringLiteral("System"), QStringLiteral("accessibility"),
         true, IconId::ZoomIn, QStringLiteral("zoom magnifier magnification scroll keyboard rigid"), &buildA11yZoomPage},
        {QStringLiteral("date-time"), QStringLiteral("Date & Time"), QStringLiteral("System"), QStringLiteral("general"),
         true, IconId::Clock, QStringLiteral("date time timezone time zone ntp automatic 24h clock week numbers"), &buildDateTimePage},
        {QStringLiteral("region"), QStringLiteral("Region & Language"), QStringLiteral("System"), QStringLiteral("general"),
         true, IconId::Globe, QStringLiteral("region language locale formats measurement week monday"), &buildRegionPage},
        {QStringLiteral("login-items"), QStringLiteral("Login Items & Extensions"), QStringLiteral("System"), QStringLiteral("general"),
         true, IconId::Power, QStringLiteral("autostart startup login items boot apps services systemd"), &buildLoginItemsPage},
        {QStringLiteral("diagnostics"), QStringLiteral("Configuration Health"), QStringLiteral("System"), QStringLiteral("general"),
         true, IconId::Info, QStringLiteral("diagnostics config health schema store"), &buildDiagnosticsPage},
    };
  }

  void initSearchIndex() {
    m_searchIndex = {
        {QStringLiteral("DNS & IP Configuration"), QStringLiteral("network"), QStringLiteral("Network"), IconId::Globe,
         QStringLiteral("dns ip ipv4 ipv6 dhcp static gateway subnet wired ethernet")},
        {QStringLiteral("Network Proxy"), QStringLiteral("network-proxy"), QStringLiteral("Network"), IconId::Globe,
         QStringLiteral("proxy pac autoconfig http https socks manual automatic")},
        {QStringLiteral("Hidden Wi-Fi Network"), QStringLiteral("wifi"), QStringLiteral("Wi-Fi"), IconId::Wifi,
         QStringLiteral("hidden wifi wireless ssid connect password")},
        {QStringLiteral("Import VPN Profile"), QStringLiteral("vpn"), QStringLiteral("VPN"), IconId::ShieldLock,
         QStringLiteral("vpn wireguard openvpn import tunnel profile")},
        {QStringLiteral("Overamplification"), QStringLiteral("sound"), QStringLiteral("Sound"), IconId::Volume,
         QStringLiteral("overamplification boost 150 loud volume maximum")},
        {QStringLiteral("Audio Balance"), QStringLiteral("sound"), QStringLiteral("Sound"), IconId::Volume,
         QStringLiteral("balance left right stereo channels speaker test")},
        {QStringLiteral("App Volume Levels"), QStringLiteral("sound-levels"), QStringLiteral("Sound"), IconId::Sliders,
         QStringLiteral("volume levels mixer per app streams playback recording")},
        {QStringLiteral("Alert Sound"), QStringLiteral("sound-alerts"), QStringLiteral("Sound"), IconId::Bell,
         QStringLiteral("alert sound chime notification bell tone")},
        {QStringLiteral("HDR & 10-bit Color Depth"), QStringLiteral("displays"), QStringLiteral("Displays"), IconId::Monitor,
         QStringLiteral("hdr bitdepth 10-bit 8-bit vrr variable refresh rate freesync adaptive sync mirror")},
        {QStringLiteral("Night Light & Schedule"), QStringLiteral("displays"), QStringLiteral("Displays"), IconId::Sun,
         QStringLiteral("night light shift warm color temperature schedule sunset")},
        {QStringLiteral("Color Profiles (ICC)"), QStringLiteral("color"), QStringLiteral("Displays"), IconId::Palette,
         QStringLiteral("color icc profile calibration colord display")},
        {QStringLiteral("Mouse Acceleration"), QStringLiteral("mouse"), QStringLiteral("Mouse"), IconId::Mouse,
         QStringLiteral("acceleration flat adaptive pointer speed sensitivity")},
        {QStringLiteral("Primary Mouse Button"), QStringLiteral("mouse"), QStringLiteral("Mouse"), IconId::Mouse,
         QStringLiteral("primary button left handed right mouse click")},
        {QStringLiteral("Compose Key & XKB Options"), QStringLiteral("keyboard"), QStringLiteral("Keyboard"), IconId::Keyboard,
         QStringLiteral("compose key xkb options caps lock accents special characters")},
        {QStringLiteral("Keyboard Shortcuts"), QStringLiteral("keyboard-shortcuts"), QStringLiteral("Keyboard"), IconId::Command,
         QStringLiteral("shortcuts keybindings hotkeys custom bindings")},
        {QStringLiteral("File History & Trash"), QStringLiteral("privacy-history"), QStringLiteral("Privacy"), IconId::Trash,
         QStringLiteral("trash recent files history temp temporary cache cleanup delete")},
        {QStringLiteral("Timezone & Automatic Time"), QStringLiteral("date-time"), QStringLiteral("System"), IconId::Clock,
         QStringLiteral("timezone time zone clock date 24h ntp automatic week")},
        {QStringLiteral("Region & Language"), QStringLiteral("region"), QStringLiteral("System"), IconId::Globe,
         QStringLiteral("language locale region formats calendar")},
        {QStringLiteral("Fingerprint & Biometrics"), QStringLiteral("users"), QStringLiteral("Users"), IconId::Fingerprint,
         QStringLiteral("fingerprint biometrics fprintd enroll touch id")},
        {QStringLiteral("Change Password"), QStringLiteral("users"), QStringLiteral("Users"), IconId::Key,
         QStringLiteral("password change account login credentials")},
        {QStringLiteral("Device Hostname & Hardware"), QStringLiteral("general"), QStringLiteral("System"), IconId::Info,
         QStringLiteral("hostname device name computer model firmware bios hardware about")},
        {QStringLiteral("Autostart & Login Items"), QStringLiteral("login-items"), QStringLiteral("System"), IconId::Power,
         QStringLiteral("autostart startup login items boot apps services")},
        {QStringLiteral("Screen Time & Grayscale"), QStringLiteral("wellbeing"), QStringLiteral("Wellbeing"), IconId::Moon,
         QStringLiteral("grayscale screen time limit break eyesight movement reminder focus dnd")},
        {QStringLiteral("Sticky, Slow & Bounce Keys"), QStringLiteral("a11y-typing"), QStringLiteral("Accessibility"), IconId::Keyboard,
         QStringLiteral("sticky keys slow keys bounce keys typing screen keyboard osk")},
        {QStringLiteral("Desktop Zoom & Magnifier"), QStringLiteral("a11y-zoom"), QStringLiteral("Accessibility"), IconId::ZoomIn,
         QStringLiteral("zoom magnifier magnification scroll shortcut")},
        {QStringLiteral("Invert Colors & High Contrast"), QStringLiteral("a11y-seeing"), QStringLiteral("Accessibility"), IconId::Eye,
         QStringLiteral("invert colors high contrast seeing vision screen reader orca")},
        {QStringLiteral("Visual Alerts & Mono Audio"), QStringLiteral("a11y-hearing"), QStringLiteral("Accessibility"), IconId::Headphones,
         QStringLiteral("visual alerts mono audio hearing flash screen")},
        {QStringLiteral("Locate Pointer & Mouse Keys"), QStringLiteral("a11y-pointing"), QStringLiteral("Accessibility"), IconId::Mouse,
         QStringLiteral("locate pointer mouse keys double click pointing")},
        {QStringLiteral("Default Apps"), QStringLiteral("default-apps"), QStringLiteral("Apps"), IconId::Star,
         QStringLiteral("default apps browser web mail calendar music video photos files terminal")},
        {QStringLiteral("Hot Corner & Edge Tiling"), QStringLiteral("multitasking"), QStringLiteral("Multitasking"), IconId::Layers,
         QStringLiteral("hot corner edge tiling workspaces multitasking active screen")},
        {QStringLiteral("Spotlight Search Locations"), QStringLiteral("spotlight-locations"), QStringLiteral("Spotlight"), IconId::Folder,
         QStringLiteral("search locations spotlight folders indexing")},
        {QStringLiteral("Pinned Dock Apps"), QStringLiteral("dock-apps"), QStringLiteral("Dock"), IconId::Dock,
         QStringLiteral("pinned dock apps reorder")},
        {QStringLiteral("Add Printer & Test Page"), QStringLiteral("printers"), QStringLiteral("Printers"), IconId::Printer,
         QStringLiteral("add printer discover test page cups scanner")},
        {QStringLiteral("Custom Wallpaper Folder"), QStringLiteral("wallpaper"), QStringLiteral("Wallpaper"), IconId::Wallpaper,
         QStringLiteral("wallpaper directory folder custom pictures")},
        {QStringLiteral("Power Button Action"), QStringLiteral("battery"), QStringLiteral("Power"), IconId::Power,
         QStringLiteral("power button suspend hibernate shutdown battery")},
    };
  }

  const RouteDef* findRoute(const QString& rawId) const {
    QString id = rawId.trimmed().toLower();
    if (id == QLatin1String("system") || id == QLatin1String("about")) id = QStringLiteral("general");
    else if (id == QLatin1String("password") || id == QLatin1String("touchid")) id = QStringLiteral("users");
    else if (id == QLatin1String("power")) id = QStringLiteral("battery");
    else if (id == QLatin1String("desktop")) id = QStringLiteral("dock");
    else if (id == QLatin1String("lock")) id = QStringLiteral("lockscreen");
    else if (id == QLatin1String("bar")) id = QStringLiteral("menubar");
    else if (id == QLatin1String("controlcenter")) id = QStringLiteral("control-center");
    else if (id == QLatin1String("focus")) id = QStringLiteral("wellbeing");
    else if (id == QLatin1String("shortcuts")) id = QStringLiteral("keyboard-shortcuts");
    else if (id == QLatin1String("proxy")) id = QStringLiteral("network-proxy");
    else if (id == QLatin1String("datetime")) id = QStringLiteral("date-time");
    else if (id == QLatin1String("language")) id = QStringLiteral("region");
    else if (id == QLatin1String("defaults")) id = QStringLiteral("default-apps");
    else if (id == QLatin1String("trash") || id == QLatin1String("history")) id = QStringLiteral("privacy-history");

    for (const auto& r : m_routes) {
      if (r.id == id) return &r;
    }
    return nullptr;
  }

  void buildUi() {
    // LEFT SIDEBAR: Full-height #121212 native Sidebar from y = 0
    auto* searchBtn = makeIconButton(IconId::Search, [this]() { openSearch(); },
                                     Tokens::ControlSize::Sm, 15.0, ButtonVariant::Ghost);
    m_sidebar = lerp::kit::ui::Sidebar()
                    .onSelected([this](const QString& id) {
                      const QString target = m_searchItemRouteMap.value(id, id);
                      openRoute(target, {}, true);
                      if (m_split && m_split->isCollapsed()) m_split->setShowSidebar(false);
                    })
                    .also([this, searchBtn](Sidebar* sb) {
                      m_sideRest = sb->setTitleHeader(m_win, QStringLiteral("Settings"), searchBtn);
                    })
                    .get();

    auto* closeSearchBtn = makeIconButton(IconId::X, [this]() { closeSearch(); },
                                          Tokens::ControlSize::Sm, 13.0, ButtonVariant::Ghost);
    m_sideSearchRow = lerp::kit::ui::HStack()
                          .fixedHeight(Tokens::ControlSize::Header)
                          .padding(Tokens::Space::None, Tokens::Space::Md)
                          .spacing(Tokens::Space::Xs)
                          .align(FlexAlign::Center)
                          .visible(false)
                          .also([this](FlexItem* row) { m_win->attachDragArea(row); })
                          .children(
                              lerp::kit::ui::SearchField(QStringLiteral("Search settings…"))
                                  .showNavigation(false)
                                  .onTextChanged([this](const QString& q) {
                                    m_searchQuery = q.trimmed().toLower();
                                    rebuildSidebarNav();
                                  })
                                  .ref(m_searchField)
                                  .grow(1.0),
                              lerp::kit::ui::Child(closeSearchBtn, 0.0))
                          .get();
    if (auto* hdrSlot = qobject_cast<FlexItem*>(m_sideRest->parentItem())) {
      hdrSlot->addChild(m_sideSearchRow, 0.0);
    }

    // RIGHT PANE: Native HeaderBar + PreferencesPage
    m_sidebarToggleBtn = makeIconButton(IconId::PanelLeft, [this]() {
      if (m_split) m_split->toggleSidebar();
    }, Tokens::ControlSize::Sm, 16.0, ButtonVariant::Ghost);
    m_sidebarToggleBtn->setVisibleInLayout(false);

    m_backBtn = makeIconButton(IconId::ChevL, [this]() { goToParent(); },
                               Tokens::ControlSize::Sm, 15.0, ButtonVariant::Ghost);
    m_backBtn->setVisibleInLayout(false);

    auto* rightCol = lerp::kit::ui::VStack()
                         .bg(ColorRole::WindowBg, Tokens::Radius::None)
                         .children(
                             lerp::kit::ui::HeaderBar()
                                 .heightPx(Tokens::ControlSize::Header)
                                 .attachTo(m_win, /*showControls=*/true)
                                 .left(
                                     lerp::kit::ui::Child(m_sidebarToggleBtn, 0.0),
                                     lerp::kit::ui::Child(m_backBtn, 0.0))
                                 .center(
                                     lerp::kit::ui::WindowTitle(QStringLiteral("Appearance"))
                                         .ref(m_windowTitle))
                                 .ref(m_headerBar),
                             lerp::kit::ui::PreferencesPage()
                                 .maxWidth(720.0)
                                 .ref(m_page)
                                 .grow(1.0))
                         .get();

    // RESPONSIVE SPLIT: OverlaySplitView (collapses to drawer < 720px)
    m_split = lerp::kit::ui::OverlaySplitView()
                  .collapseBreakpoint(720.0)
                  .sidebar(m_sidebar, 232.0)
                  .content(rightCol)
                  .frostedSidebar(true)
                  .onCollapsedChanged([this](bool collapsed) {
                    if (m_sidebarToggleBtn) m_sidebarToggleBtn->setVisibleInLayout(collapsed);
                  })
                  .get();
    m_win->contentRoot()->addChild(m_split, 1.0);
  }

  void showShortcuts() {
    m_win->showShortcutsSheet(QStringLiteral("Settings"), {
        {QStringLiteral("Navigation"), {
            {QStringLiteral("Ctrl+F"), QStringLiteral("Search settings")},
            {QStringLiteral("Ctrl+K"), QStringLiteral("Quick search")},
            {QStringLiteral("Alt+Left"), QStringLiteral("Go back")},
            {QStringLiteral("Alt+Right"), QStringLiteral("Go forward")},
            {QStringLiteral("Esc"), QStringLiteral("Close search or dialog")},
        }},
        {QStringLiteral("Appearance & Window"), {
            {QStringLiteral("Ctrl+D"), QStringLiteral("Toggle Dark / Light theme")},
            {QStringLiteral("F1"), QStringLiteral("Show keyboard shortcuts")},
            {QStringLiteral("Ctrl+W"), QStringLiteral("Close Settings")},
        }},
    });
  }

  void installShortcuts() {
    m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+F")), [this]() { openSearch(); });
    m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+K")), [this]() { openSearch(); });
    m_win->addShortcut(QKeySequence(QStringLiteral("Alt+Left")), [this]() { goBackOrParent(); });
    m_win->addShortcut(QKeySequence(QStringLiteral("Alt+Right")), [this]() { goForward(); });
    m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+W")), [this]() { m_win->close(); });
    m_win->addShortcut(QKeySequence(Qt::Key_F1), [this]() { showShortcuts(); });
    m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+?")), [this]() { showShortcuts(); });
    m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+D")), [this]() {
      const bool nextDark = !Theme::instance().isDark();
      QVariantMap p;
      p.insert(QStringLiteral("darkMode"), nextDark);
      p.insert(QStringLiteral("appearanceMode"), nextDark ? QStringLiteral("dark") : QStringLiteral("light"));
      m_backend->patch(QStringLiteral("appearance"), p);
    });
    m_win->addShortcut(QKeySequence(Qt::Key_Escape), [this]() {
      if (m_searchOpen || !m_searchQuery.isEmpty()) closeSearch();
    });

    // Type-to-search opens inline sidebar search cleanly.
    m_win->setKeyHandler([this](int /*key*/, Qt::KeyboardModifiers mods, const QString& text) -> bool {
      if (m_searchOpen) return false;
      if (mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) return false;
      if (text.size() == 1 && text.at(0).isLetterOrNumber()) {
        openSearch(text);
        return true;
      }
      return false;
    });
  }

  void openSearch(const QString& initial = {}) {
    const bool wasOpen = m_searchOpen;
    m_searchOpen = true;
    m_sideRest->setVisibleInLayout(false);
    m_sideSearchRow->setVisibleInLayout(true);
    if (!initial.isEmpty()) {
      m_searchField->setText(initial);
      m_searchQuery = initial.toLower();
      rebuildSidebarNav();
    }
    if (m_split && m_split->isCollapsed()) m_split->setShowSidebar(true);
    m_win->relayoutIfDirty(true);
    if (!wasOpen) Motion::fadeIn(m_sideSearchRow, 140, 0.97);
    m_searchField->focusInput();
  }

  void closeSearch() {
    const bool wasOpen = m_searchOpen;
    m_searchOpen = false;
    m_searchQuery.clear();
    m_searchField->setText({});
    m_sideSearchRow->setVisibleInLayout(false);
    m_sideRest->setVisibleInLayout(true);
    rebuildSidebarNav();
    m_win->relayoutIfDirty(true);
    if (wasOpen) Motion::fadeIn(m_sideRest, 140, 0.97);
  }

  QString sidebarHighlightId() const {
    const RouteDef* active = findRoute(activeRouteId());
    return (active && !active->parentId.isEmpty()) ? active->parentId : activeRouteId();
  }

  void syncSidebarSelection() {
    if (!m_sidebar) return;
    m_sidebar->setSelectedId(sidebarHighlightId(), false);
  }

  void rebuildSidebarNav() {
    if (m_sidebarBuilt && m_lastSidebarQuery == m_searchQuery) {
      syncSidebarSelection();
      return;
    }
    m_sidebarBuilt = true;
    m_lastSidebarQuery = m_searchQuery;

    m_sidebar->clear();
    m_searchItemRouteMap.clear();

    if (m_searchQuery.isEmpty()) {
      QString lastGroup;
      for (const auto& r : m_routes) {
        if (r.hidden) continue;
        if (r.group != lastGroup) {
          m_sidebar->addSection({});
          lastGroup = r.group;
        }
        m_sidebar->addItem({r.id, r.title, r.icon, {}});
      }
      syncSidebarSelection();
      return;
    }

    // Setting-level matches first so searching e.g. "DNS", "Overamplification", "Sticky Keys"
    // surfaces direct setting hits at the top, followed by matching pages.
    QSet<QString> seenTitles;
    bool addedSettingHeader = false;
    for (std::size_t i = 0; i < m_searchIndex.size(); ++i) {
      const auto& entry = m_searchIndex[i];
      const QString hay = (entry.label + QLatin1Char(' ') + entry.badge + QLatin1Char(' ') + entry.keywords).toLower();
      if (!hay.contains(m_searchQuery)) continue;
      if (!addedSettingHeader) {
        m_sidebar->addSection(QStringLiteral("Settings"));
        addedSettingHeader = true;
      }
      const QString itemId = QStringLiteral("search:%1").arg(i);
      m_searchItemRouteMap.insert(itemId, entry.routeId);
      seenTitles.insert(entry.label.toLower());
      m_sidebar->addItem({itemId, entry.label, entry.icon, entry.badge});
    }

    bool addedPageHeader = false;
    for (const auto& r : m_routes) {
      const QString hay = (r.title + QLatin1Char(' ') + r.group + QLatin1Char(' ') + r.keywords).toLower();
      if (!hay.contains(m_searchQuery)) continue;
      if (seenTitles.contains(r.title.toLower())) continue;
      if (!addedPageHeader) {
        m_sidebar->addSection(QStringLiteral("Pages"));
        addedPageHeader = true;
      }
      m_sidebar->addItem({r.id, r.title, r.icon, r.group});
    }

    syncSidebarSelection();
  }

  QString activeRouteId() const {
    if (m_histPos >= 0 && m_histPos < static_cast<int>(m_history.size())) {
      return m_history[static_cast<std::size_t>(m_histPos)].routeId;
    }
    return QStringLiteral("appearance");
  }

  void openRoute(const QString& routeId, const QVariantMap& props, bool pushHistory) {
    const RouteDef* r = findRoute(routeId);
    if (!r) r = findRoute(QStringLiteral("appearance"));
    if (!r) return;

    if (m_histPos >= 0 && m_histPos < static_cast<int>(m_history.size()) &&
        m_history[static_cast<std::size_t>(m_histPos)].routeId == r->id &&
        m_history[static_cast<std::size_t>(m_histPos)].props == props) {
      return;
    }

    if (pushHistory) {
      if (m_histPos >= 0 && m_histPos + 1 < static_cast<int>(m_history.size())) {
        m_history.resize(static_cast<std::size_t>(m_histPos + 1));
      }
      if (m_history.empty() || m_history.back().routeId != r->id || m_history.back().props != props) {
        m_history.push_back(HistoryEntry{r->id, props});
        if (m_history.size() > 64) {
          m_history.erase(m_history.begin());
        }
        m_histPos = static_cast<int>(m_history.size()) - 1;
      }
    }
    renderActiveRoute();
  }

  void scheduleRebuildPage() {
    if (m_rebuildPending) return;
    m_rebuildPending = true;
    QTimer::singleShot(0, this, [this]() {
      m_rebuildPending = false;
      renderActiveRoute();
    });
  }

  void goToParent() {
    const RouteDef* r = findRoute(activeRouteId());
    if (!r || r->parentId.isEmpty()) {
      goBackOrParent();
      return;
    }
    if (m_histPos > 0 && m_history[static_cast<std::size_t>(m_histPos - 1)].routeId == r->parentId) {
      --m_histPos;
      renderActiveRoute();
      return;
    }
    openRoute(r->parentId, {}, true);
  }

  void goBackOrParent() {
    if (m_histPos > 0) {
      --m_histPos;
      renderActiveRoute();
      return;
    }
    const RouteDef* r = findRoute(activeRouteId());
    if (r && !r->parentId.isEmpty()) {
      openRoute(r->parentId, {}, true);
    }
  }

  void goForward() {
    if (m_histPos >= 0 && m_histPos + 1 < static_cast<int>(m_history.size())) {
      ++m_histPos;
      renderActiveRoute();
    }
  }

  void renderActiveRoute() {
    if (m_histPos < 0 || m_histPos >= static_cast<int>(m_history.size())) return;
    const auto& entry = m_history[static_cast<std::size_t>(m_histPos)];
    const RouteDef* r = findRoute(entry.routeId);
    if (!r) return;

    m_win->hideOverlay();
    m_backend->cancelPendingThumbs();

    delete m_pageScope;
    m_pageScope = new QObject(this);

    const RouteDef* parent = r->parentId.isEmpty() ? nullptr : findRoute(r->parentId);
    m_backBtn->setVisibleInLayout(parent != nullptr);
    m_windowTitle->setTitle(r->title);
    m_windowTitle->setSubtitle({});
    m_windowTitle->setVisibleInLayout(true);

    m_win->setTitle(r->title + QStringLiteral(" — Settings"));

    auto* pageRoot = m_page->groupsContainer();
    pageRoot->clearChildren();

    PageContext ctx;
    ctx.backend = m_backend;
    ctx.win = m_win;
    ctx.pageScope = m_pageScope;
    ctx.props = entry.props;
    ctx.navigate = [this](const QString& nextId, const QVariantMap& nextProps) {
      openRoute(nextId, nextProps, true);
    };
    ctx.rebuildPage = [this]() { scheduleRebuildPage(); };
    ctx.showToast = [this](const QString& msg) { showToast(msg); };

    if (r->builder) r->builder(pageRoot, ctx);

    m_page->scrollToTop();
    rebuildSidebarNav();
    m_win->relayoutIfDirty(true);
    if (m_uiReady) {
      Motion::fadeIn(pageRoot, 145, 0.992);
    }
  }

  void showToast(const QString& text) {
    if (text.isEmpty() || !m_win) return;
    m_win->showToast(text, ToastTone::Neutral);
  }

  bool m_pluginMode = false;
  bool m_uiReady = false;
  bool m_searchOpen = false;
  bool m_rebuildPending = false;
  bool m_sidebarBuilt = false;
  SettingsBackend* m_backend = nullptr;
  Window* m_win = nullptr;
  QObject* m_pageScope = nullptr;

  std::vector<RouteDef> m_routes;
  std::vector<SearchEntry> m_searchIndex;
  QHash<QString, QString> m_searchItemRouteMap;
  std::vector<HistoryEntry> m_history;
  int m_histPos = -1;
  QString m_searchQuery;
  QString m_lastSidebarQuery;

  OverlaySplitView* m_split = nullptr;
  Sidebar* m_sidebar = nullptr;
  FlexItem* m_sideRest = nullptr;
  FlexItem* m_sideSearchRow = nullptr;
  SearchField* m_searchField = nullptr;

  HeaderBar* m_headerBar = nullptr;
  Button* m_sidebarToggleBtn = nullptr;
  Button* m_backBtn = nullptr;
  WindowTitle* m_windowTitle = nullptr;

  PreferencesPage* m_page = nullptr;
};

} // namespace

LERPKIT_APP_ENTRY("settings", "org.lerp.Settings", "Settings", SettingsApp)
