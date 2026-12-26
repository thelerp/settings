#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "BluetoothBridge.h"
#include "FirewallBridge.h"
#include "NetworkBridge.h"
#include "SystemTypes.hpp"

#include <lerp/kit/UI.hpp>

#include <QHostInfo>

#include <algorithm>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

void showWifiPasswordDialog(PageContext& ctx, const QString& ssid) {
  InputDialogSpec spec;
  spec.title = QStringLiteral("Join %1").arg(ssid);
  spec.subtitle = QStringLiteral("Enter the network password.");
  spec.placeholder = QStringLiteral("Password");
  spec.confirmLabel = QStringLiteral("Connect");
  spec.passwordMode = true;
  spec.width = 360.0;
  spec.onAccept = [backend = ctx.backend, showToast = ctx.showToast, ssid](const QString& pw) {
    if (!pw.isEmpty()) {
      backend->network()->connectWifi(ssid, pw);
      if (showToast) showToast(QStringLiteral("Connecting to %1…").arg(ssid));
    }
  };
  showInputDialog(ctx.win, spec);
}

IconId wifiIconForStrength(int strength) {
  if (strength >= 65) return IconId::Wifi;
  if (strength >= 35) return IconId::Wifi2;
  return IconId::Wifi1;
}

} // namespace

// Wi-Fi Page
void buildWifiPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();

  // Top Group: Wi-Fi power toggle
  auto* topGroup = makeGroup(root);
  auto hasDevicePtr = std::make_shared<bool>(false);
  auto* wifiRow = addSwitchRow(
      topGroup, QStringLiteral("Wi-Fi"), QStringLiteral("Turned off"), false, {}, IconId::Wifi);
  wifiRow->setOnToggled([nm, wifiRow, hasDevicePtr, toast = ctx.showToast](bool on) {
    if (!*hasDevicePtr && on) {
      wifiRow->setChecked(false);
      if (toast) toast(QStringLiteral("No wireless adapter detected"));
      return;
    }
    nm->setWifiEnabled(on);
  });

  // Active connection group (shown only when connected)
  auto* connGroup = makeGroup(root, QStringLiteral("Active Connection"));
  connGroup->setVisibleInLayout(false);
  auto* activeIpVal = addValueRow(connGroup, QStringLiteral("IP address"), QStringLiteral("Assigning…"));

  auto* detailsBtn = makeActionButton(QStringLiteral("Details…"), ButtonVariant::Utility, {}, Tokens::ControlSize::Sm);
  auto* discBtn = makeActionButton(QStringLiteral("Disconnect"), ButtonVariant::Utility, {}, Tokens::ControlSize::Sm);
  auto* connRight = lerp::kit::ui::HStack()
                        .align(FlexAlign::Center)
                        .spacing(Tokens::Space::Sm)
                        .children(
                            lerp::kit::ui::Child(makeStatusPill(QStringLiteral("Connected"), ColorRole::AccentSubtle, ColorRole::Accent), 0.0),
                            lerp::kit::ui::Child(detailsBtn, 0.0),
                            lerp::kit::ui::Child(discBtn, 0.0))
                        .get();
  addActionRow(connGroup, QStringLiteral("Connection"), {}, connRight);

  // Disabled state card
  auto* offCard = makeStatusCard(
      root, IconId::WifiOff, QStringLiteral("Wi-Fi is turned off"),
      QStringLiteral("Enable wireless networking to discover and join nearby access points."),
      QStringLiteral("Turn on Wi-Fi"),
      [nm, hasDevicePtr, toast = ctx.showToast]() {
        if (!*hasDevicePtr) {
          if (toast) toast(QStringLiteral("No wireless adapter detected"));
          return;
        }
        nm->setWifiEnabled(true);
      });

  // Available networks section
  auto scanAction = makeSpinnerAction(QStringLiteral("Scan"));
  auto* availGroup = makeGroup(root, QStringLiteral("Available Networks"), scanAction.container);
  availGroup->setVisibleInLayout(false);

  auto showApEmpty = [availGroup](const QString& text, bool loading = false) {
    availGroup->clearRows();
    if (loading) {
      addLoadingRow(availGroup, text);
    } else {
      addEmptyStatusRow(availGroup, IconId::Wifi, text);
    }
  };
  showApEmpty(QStringLiteral("No wireless networks found"));

  scanAction.button->setOnClick([nm, scanAction, showApEmpty]() {
    scanAction.setBusy(true, QStringLiteral("Scanning…"), QStringLiteral("Scan"), false);
    showApEmpty(QStringLiteral("Scanning for networks…"), true);
    nm->requestWifiScan();
    nm->refreshWifiAccessPoints();
  });

  auto activeSsidPtr = std::make_shared<QString>();
  QObject::connect(nm, &NetworkBridge::wifiStateInfoReady, ctx.pageScope,
                   [wifiRow, hasDevicePtr, activeSsidPtr, offCard, availGroup, connGroup,
                    detailsBtn, discBtn, nm, nav = ctx.navigate](const lerp::core::WifiStateInfo& st) {
                     const bool hasDev = !st.device.isEmpty();
                     *hasDevicePtr = hasDev;
                     const bool enabled = hasDev && st.enabled;
                     const QString& ssid = st.ssid;
                     const bool connected = enabled && !ssid.isEmpty();
                     *activeSsidPtr = connected ? ssid : QString();

                     wifiRow->setChecked(enabled);
                     wifiRow->setSubtitle(connected
                                              ? QStringLiteral("Connected to %1").arg(ssid)
                                              : (enabled ? QStringLiteral("Ready to connect")
                                                         : QStringLiteral("Turned off")));

                     connGroup->setVisibleInLayout(connected);
                     if (connected) {
                       nm->refreshWifiDetails(ssid);
                       detailsBtn->setOnClick([nav, ssid]() {
                         QVariantMap p;
                         p.insert(QStringLiteral("ssid"), ssid);
                         nav(QStringLiteral("wifi-details"), p);
                       });
                       const QString& uuid = st.activeUuid;
                       discBtn->setOnClick([nm, id = uuid.isEmpty() ? ssid : uuid]() {
                         nm->activateConnection(id, false);
                       });
                     }

                     offCard->setVisibleInLayout(!enabled);
                     availGroup->setVisibleInLayout(enabled);
                   });

  QObject::connect(nm, &NetworkBridge::wifiDetailsReady, ctx.pageScope,
                   [activeSsidPtr, activeIpVal](const QString& gotSsid, const QVariantMap& info) {
                     if (gotSsid.isEmpty() || gotSsid != *activeSsidPtr) return;
                     const QString ip = info.value(QStringLiteral("liveIpv4"),
                                                   info.value(QStringLiteral("ip4"))).toString();
                     if (!ip.isEmpty()) activeIpVal->setText(ip);
                   });

  QObject::connect(nm, &NetworkBridge::wifiAccessPointsInfoReady, ctx.pageScope,
                   [availGroup, scanAction, showApEmpty, nm, ctx](const QVector<lerp::core::WifiAccessPointInfo>& aps) mutable {
                     scanAction.setBusy(false, QStringLiteral("Scanning…"), QStringLiteral("Scan"), false);
                     if (aps.isEmpty()) {
                       showApEmpty(QStringLiteral("No wireless networks found"));
                       return;
                     }
                     availGroup->clearRows();
                     const int limit = std::min<int>(static_cast<int>(aps.size()), 24);
                     int count = 0;
                     for (int i = 0; i < limit; ++i) {
                       const lerp::core::WifiAccessPointInfo& ap = aps[i];
                       const QString& ssid = ap.ssid;
                       if (ssid.isEmpty()) continue;
                       const int strength = ap.signal;
                       const bool active = ap.active;
                       const bool known = ap.known;
                       const QString& sec = ap.security;
                       const bool needsPassword = ap.secure;
                       const QString secLabel = ap.owe
                           ? QStringLiteral("Enhanced Open")
                           : (needsPassword && !sec.isEmpty() && sec != QLatin1String("--")
                                  ? sec
                                  : QStringLiteral("Open"));

                       auto* right = lerp::kit::ui::HStack()
                                         .align(FlexAlign::Center)
                                         .spacing(Tokens::Space::Sm)
                                         .children(
                                             lerp::kit::ui::When(needsPassword, []() {
                                               return lerp::kit::ui::Icon(IconId::Lock)
                                                   .iconSize(14.0)
                                                   .color(ColorRole::TextSubtle);
                                             }),
                                             lerp::kit::ui::Child(
                                                 active
                                                     ? static_cast<QQuickItem*>(makeStatusPill(QStringLiteral("Active"), ColorRole::AccentSubtle, ColorRole::Accent))
                                                     : static_cast<QQuickItem*>(makeActionButton(QStringLiteral("Connect"), ButtonVariant::Utility,
                                                                                                 [nm, ctx, ssid, known, needsPassword]() mutable {
                                                                                                   if (known || !needsPassword) {
                                                                                                     nm->connectWifi(ssid);
                                                                                                     if (ctx.showToast) ctx.showToast(QStringLiteral("Connecting to %1…").arg(ssid));
                                                                                                   } else {
                                                                                                     showWifiPasswordDialog(ctx, ssid);
                                                                                                   }
                                                                                                 },
                                                                                                 Tokens::ControlSize::Sm)),
                                                 0.0))
                                         .get();

                       const QString sub = QStringLiteral("%1 · %2%").arg(secLabel).arg(strength);
                       addActionRow(availGroup, ssid, sub, right, wifiIconForStrength(strength));
                       ++count;
                     }
                     if (count == 0) showApEmpty(QStringLiteral("No wireless networks found"));
                   });

  QObject::connect(nm, &NetworkBridge::networkChanged, ctx.pageScope, [nm]() {
    nm->refreshWifiState();
    nm->refreshWifiAccessPoints();
  });

  nm->refreshWifiState();
  nm->refreshWifiAccessPoints();
}

// Wi-Fi Details Sub-Page
void buildWifiDetailsPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();
  const QString ssid = ctx.props.value(QStringLiteral("ssid")).toString();

  auto* genGroup = makeGroup(root);
  auto* autoSw = addSwitchRow(genGroup, QStringLiteral("Auto-join this network"),
                              QStringLiteral("Reconnect automatically when in range"), true,
                              [nm, ssid](bool on) { nm->setConnectionAutoconnect(ssid, on); },
                              IconId::Wifi);

  auto* netGroup = makeGroup(root, QStringLiteral("TCP/IP & DNS"));
  auto* ipv4Lbl = addValueRow(netGroup, QStringLiteral("IPv4 Address"), QStringLiteral("Loading…"));
  auto* maskLbl = addValueRow(netGroup, QStringLiteral("Subnet Mask"), QStringLiteral("—"));
  auto* gwLbl = addValueRow(netGroup, QStringLiteral("Router"), QStringLiteral("—"));
  auto* dnsLbl = addValueRow(netGroup, QStringLiteral("DNS Servers"), QStringLiteral("—"));
  auto* secLbl = addValueRow(netGroup, QStringLiteral("Security"), QStringLiteral("—"));

  auto* actGroup = makeGroup(root, QStringLiteral("Actions"));
  addActionRow(actGroup, QStringLiteral("Renew DHCP Lease"),
               QStringLiteral("Request a fresh IP address from the router"),
               makeActionButton(QStringLiteral("Renew"), ButtonVariant::Utility, [nm, ssid, toast = ctx.showToast]() {
                 nm->renewWifiLease(ssid);
                 if (toast) toast(QStringLiteral("Renewing DHCP lease…"));
               }, Tokens::ControlSize::Sm),
               IconId::Refresh);
  addButtonRow(actGroup, QStringLiteral("Forget This Network"), RowTone::Destructive,
               [win = ctx.win, nm, ssid, nav = ctx.navigate]() {
                 showAlertDialog(win, {
                     .icon = IconId::Trash,
                     .heading = QStringLiteral("Forget %1?").arg(ssid),
                     .body = QStringLiteral("Saved credentials and auto-connect preferences for this network will be removed."),
                     .responses = {
                         {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
                         {QStringLiteral("forget"), QStringLiteral("Forget"), RowTone::Destructive, true},
                     },
                     .onResponse = [nm, ssid, nav](const QString& id) {
                       if (id == QLatin1String("forget")) {
                         nm->deleteConnection(ssid);
                         nav(QStringLiteral("wifi"), {});
                       }
                     },
                 });
               },
               IconId::Trash);

  QObject::connect(nm, &NetworkBridge::wifiDetailsReady, ctx.pageScope,
                   [ssid, autoSw, ipv4Lbl, maskLbl, gwLbl, dnsLbl, secLbl](const QString& gotSsid, const QVariantMap& info) {
                     if (gotSsid != ssid) return;
                     autoSw->setChecked(info.value(QStringLiteral("autoconnect"), true).toBool());
                     const QString ip4 = info.value(QStringLiteral("liveIpv4"),
                                                    info.value(QStringLiteral("ip4"))).toString();
                     const QString mask = info.value(QStringLiteral("liveMask"),
                                                     info.value(QStringLiteral("subnet"))).toString();
                     const QString gw = info.value(QStringLiteral("ip4Gateway"),
                                                   info.value(QStringLiteral("gateway"))).toString();
                     ipv4Lbl->setText(ip4.isEmpty() ? QStringLiteral("—") : ip4);
                     maskLbl->setText(mask.isEmpty() ? QStringLiteral("—") : mask);
                     gwLbl->setText(gw.isEmpty() ? QStringLiteral("—") : gw);
                     const QVariant dnsVar = info.contains(QStringLiteral("ip4Dns"))
                         ? info.value(QStringLiteral("ip4Dns"))
                         : info.value(QStringLiteral("dns"));
                     const QString dnsStr = dnsVar.typeId() == QMetaType::QStringList
                         ? dnsVar.toStringList().join(QStringLiteral(", "))
                         : dnsVar.toString().trimmed();
                     dnsLbl->setText(dnsStr.isEmpty() ? QStringLiteral("Automatic") : dnsStr);
                     const QString sec = info.value(QStringLiteral("securityLabel"),
                                                    info.value(QStringLiteral("security"))).toString();
                     secLbl->setText(sec.isEmpty() ? QStringLiteral("—") : sec);
                   });

  if (!ssid.isEmpty()) nm->refreshWifiDetails(ssid);
}

// Bluetooth Page
void buildBluetoothPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;

  auto* noAdapterCard = makeStatusCard(
      root, IconId::Bluetooth, QStringLiteral("No Bluetooth adapter found"),
      QStringLiteral("Connect a Bluetooth adapter or enable the Bluetooth service to pair devices."));
  noAdapterCard->setVisibleInLayout(false);

  auto* topGroup = makeGroup(root);
  auto* powerRow = addSwitchRow(topGroup, QStringLiteral("Bluetooth"), QStringLiteral("Turned off"),
                                false, [be](bool on) { be->setBluetoothPowered(on); }, IconId::Bluetooth);

  auto* offCard = makeStatusCard(
      root, IconId::Bluetooth, QStringLiteral("Bluetooth is turned off"),
      QStringLiteral("Turn on Bluetooth to connect headphones, keyboards, mice, and controllers."),
      QStringLiteral("Turn on Bluetooth"), [be]() { be->setBluetoothPowered(true); });
  offCard->setVisibleInLayout(false);

  auto* myGroup = makeGroup(root, QStringLiteral("My Devices"));
  myGroup->setVisibleInLayout(false);

  auto btScanAction = makeSpinnerAction(QStringLiteral("Scan"), [be]() {
    be->setBluetoothDiscovering(!be->bluetoothState().discovering);
  });

  auto* nearbyGroup = makeGroup(root, QStringLiteral("Nearby Devices"), btScanAction.container);
  nearbyGroup->setVisibleInLayout(false);

  const QString hostName = QHostInfo::localHostName();

  auto populate = [be, noAdapterCard, topGroup, offCard, powerRow, btScanAction,
                   myGroup, nearbyGroup, hostName, ctx]() {
    const auto& st = be->bluetoothState();
    noAdapterCard->setVisibleInLayout(!st.available);
    topGroup->setVisibleInLayout(st.available);
    offCard->setVisibleInLayout(st.available && !st.powered);
    myGroup->setVisibleInLayout(st.available && st.powered);
    nearbyGroup->setVisibleInLayout(st.available && st.powered);

    powerRow->setChecked(st.powered);
    if (!st.powered) {
      powerRow->setSubtitle(QStringLiteral("Turned off"));
    } else {
      QString connName;
      int connCount = 0;
      for (const auto& d : st.devices) {
        if (d.connected) {
          ++connCount;
          if (connName.isEmpty()) connName = d.name;
        }
      }
      if (connCount > 0) {
        powerRow->setSubtitle(connCount == 1 && !connName.isEmpty()
                                  ? QStringLiteral("Connected to %1").arg(connName)
                                  : QStringLiteral("%1 connected").arg(connCount));
      } else {
        powerRow->setSubtitle(QStringLiteral("Discoverable as %1")
                                  .arg(hostName.isEmpty() ? QStringLiteral("this computer") : hostName));
      }
    }
    btScanAction.setBusy(st.discovering, QStringLiteral("Stop scan"), QStringLiteral("Scan"), false);

    if (!st.available || !st.powered) return;

    myGroup->clearRows();
    nearbyGroup->clearRows();
    int myCount = 0;
    int nearCount = 0;

    for (const auto& d : st.devices) {
      const IconId ic = d.icon.contains(QStringLiteral("audio")) || d.icon.contains(QStringLiteral("head"))
          ? IconId::Headphones
          : (d.icon.contains(QStringLiteral("keyboard")) ? IconId::Keyboard
             : (d.icon.contains(QStringLiteral("mouse")) ? IconId::Mouse
                : (d.icon.contains(QStringLiteral("game")) ? IconId::Gamepad : IconId::Bluetooth)));

      if (d.paired || d.connected) {
        auto* infoBtn = makeIconButton(IconId::Info, [nav = ctx.navigate, d]() {
          QVariantMap props;
          props.insert(QStringLiteral("path"), d.path);
          props.insert(QStringLiteral("address"), d.mac);
          props.insert(QStringLiteral("name"), d.name);
          props.insert(QStringLiteral("trusted"), d.trusted);
          props.insert(QStringLiteral("connected"), d.connected);
          props.insert(QStringLiteral("battery"), d.battery);
          nav(QStringLiteral("bt-device"), props);
        }, Tokens::ControlSize::Sm, 14.0, ButtonVariant::Ghost);
        auto* delBtn = makeIconButton(IconId::Trash, [be, p = d.path]() {
          be->removeBluetoothDevice(p);
        }, Tokens::ControlSize::Sm, 14.0, ButtonVariant::Ghost);

        auto* right = lerp::kit::ui::HStack()
                          .align(FlexAlign::Center)
                          .spacing(Tokens::Space::Sm)
                          .children(
                              lerp::kit::ui::When(d.connected, []() {
                                return lerp::kit::ui::Child(makeStatusPill(QStringLiteral("Connected"), ColorRole::AccentSubtle, ColorRole::Accent), 0.0);
                              }),
                              lerp::kit::ui::Child(makeActionButton(d.connected ? QStringLiteral("Disconnect") : QStringLiteral("Connect"),
                                                                    ButtonVariant::Utility,
                                                                    [be, p = d.path, c = d.connected]() { be->connectBluetoothDevice(p, !c); },
                                                                    Tokens::ControlSize::Sm),
                                                   0.0),
                              lerp::kit::ui::Child(infoBtn, 0.0),
                              lerp::kit::ui::Child(delBtn, 0.0))
                          .get();

        const QString sub = d.connected
            ? (d.battery >= 0 ? QStringLiteral("Connected · %1% battery").arg(d.battery)
                              : QStringLiteral("Connected"))
            : QStringLiteral("Paired");
        addActionRow(myGroup, d.name.isEmpty() ? d.mac : d.name, sub, right, ic);
        ++myCount;
      } else if (nearCount < 24) {
        auto* pairBtn = makeActionButton(QStringLiteral("Pair"), ButtonVariant::Utility,
                                         [be, p = d.path]() { be->pairBluetoothDevice(p); },
                                         Tokens::ControlSize::Sm);
        addActionRow(nearbyGroup, d.name.isEmpty() ? d.mac : d.name, d.mac, pairBtn, ic);
        ++nearCount;
      }
    }

    if (myCount == 0) {
      addEmptyStatusRow(myGroup, IconId::Bluetooth, QStringLiteral("No paired devices"));
    }
    if (nearCount == 0) {
      if (st.discovering) {
        addLoadingRow(nearbyGroup, QStringLiteral("Scanning for nearby devices…"));
      } else {
        addEmptyStatusRow(nearbyGroup, IconId::Bluetooth, QStringLiteral("No nearby devices"),
                          QStringLiteral("Click Scan to discover nearby devices."));
      }
    }
  };

  QObject::connect(be, &SettingsBackend::bluetoothReady, ctx.pageScope, populate);
  be->refreshBluetooth();
}

// Bluetooth Device Details Sub-Page
void buildBluetoothDevicePage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* btb = be->bluetoothBridge();
  const QString path = ctx.props.value(QStringLiteral("path")).toString();
  const QString mac = ctx.props.value(QStringLiteral("address")).toString();
  const QString name = ctx.props.value(QStringLiteral("name")).toString();

  auto* group = makeGroup(root, QStringLiteral("Device Details"));
  addValueRow(group, QStringLiteral("Device Name"), name);
  addValueRow(group, QStringLiteral("MAC Address"), mac);
  const int bat = ctx.props.value(QStringLiteral("battery"), -1).toInt();
  auto* batLbl = addValueRow(group, QStringLiteral("Battery Level"),
                             bat >= 0 ? QStringLiteral("%1%").arg(bat) : QStringLiteral("—"));
  auto* trustSw = addSwitchRow(group, QStringLiteral("Trusted Device"),
                               QStringLiteral("Allow automatic reconnection without re-authorizing"),
                               ctx.props.value(QStringLiteral("trusted")).toBool(),
                               [btb, mac](bool on) { btb->btSetTrusted(mac, on); },
                               IconId::Shield);

  auto* dangerGroup = makeGroup(root);
  addButtonRow(dangerGroup, QStringLiteral("Forget This Device"), RowTone::Destructive,
               [win = ctx.win, be, path, name, nav = ctx.navigate]() {
                 showAlertDialog(win, {
                     .icon = IconId::Trash,
                     .heading = QStringLiteral("Forget %1?").arg(name.isEmpty() ? QStringLiteral("device") : name),
                     .body = QStringLiteral("This device will be unpaired and removed from My Devices."),
                     .responses = {
                         {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
                         {QStringLiteral("forget"), QStringLiteral("Forget"), RowTone::Destructive, true},
                     },
                     .onResponse = [be, path, nav](const QString& id) {
                       if (id == QLatin1String("forget")) {
                         be->removeBluetoothDevice(path);
                         nav(QStringLiteral("bluetooth"), {});
                       }
                     },
                 });
               },
               IconId::Trash);

  QObject::connect(btb, &BluetoothBridge::btDeviceInfoReady, ctx.pageScope,
                   [mac, batLbl, trustSw](const QString& gotMac, const lerp::core::BluetoothDeviceInfo& info) {
                     if (gotMac != mac) return;
                     trustSw->setChecked(info.trusted);
                     if (info.battery >= 0) batLbl->setText(QStringLiteral("%1%").arg(info.battery));
                   });
  if (!mac.isEmpty()) btb->refreshBtInfo(mac);
}

// Network & Firewall Page
void buildNetworkPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();
  auto* fw = ctx.backend->firewall();

  auto* refBtn = makeActionButton(QStringLiteral("Refresh"), ButtonVariant::Utility,
                                  [nm]() { nm->refreshServices(); }, Tokens::ControlSize::Sm);
  auto* svcGroup = makeGroup(root, QStringLiteral("Network Services"), refBtn);
  addLoadingRow(svcGroup, QStringLiteral("Loading network interfaces…"));

  auto* fwGroup = makeGroup(root, QStringLiteral("Firewall"));
  auto fwBackend = std::make_shared<QString>(QStringLiteral("none"));
  auto* fwEnableRow = addSwitchRow(
      fwGroup, QStringLiteral("System Firewall"),
      QStringLiteral("Checking firewall status…"), false,
      [fw, fwBackend](bool on) {
        if (*fwBackend != QLatin1String("none")) fw->setFirewallEnabled(*fwBackend, on);
      },
      IconId::ShieldLock);

  auto* fwMissingMsg = lerp::kit::ui::InlineMessage(
                           QStringLiteral("Install ufw or firewalld to manage system firewall rules from Settings."))
                           .tone(MessageTone::Warning)
                           .title(QStringLiteral("No Firewall Backend Detected"))
                           .also([](InlineMessage* m) {
                             m->relayout(true);
                             m->setRevealed(false);
                           })
                           .get();
  root->addChild(fwMissingMsg, 0.0);

  auto* fwOptsGroup = makeGroup(root, QStringLiteral("Firewall Policies"));
  fwOptsGroup->setVisibleInLayout(false);
  auto* fwBlockRow = addSwitchRow(fwOptsGroup, QStringLiteral("Block all incoming connections"),
                                  QStringLiteral("Deny non-essential incoming network traffic"), false, {});
  auto* fwStealthRow = addSwitchRow(fwOptsGroup, QStringLiteral("Stealth mode"),
                                    QStringLiteral("Do not respond to ICMP ping probes or discovery requests"), false, {});
  auto* fwLogRow = addSwitchRow(fwOptsGroup, QStringLiteral("Firewall logging"),
                                QStringLiteral("Record dropped packets to the system journal"), false, {});

  auto applyFwOpts = [fw, fwBackend, fwBlockRow, fwStealthRow, fwLogRow]() {
    if (*fwBackend != QLatin1String("none")) {
      fw->setFirewallOptions(*fwBackend, fwBlockRow->isChecked(), fwStealthRow->isChecked(), fwLogRow->isChecked());
    }
  };
  fwBlockRow->setOnToggled([applyFwOpts](bool) { applyFwOpts(); });
  fwStealthRow->setOnToggled([applyFwOpts](bool) { applyFwOpts(); });
  fwLogRow->setOnToggled([applyFwOpts](bool) { applyFwOpts(); });

  auto* radioGroup = makeGroup(root, QStringLiteral("Airplane Mode"));
  auto* airRow = addSwitchRow(radioGroup, QStringLiteral("Airplane mode"),
                              QStringLiteral("Disable all wireless radios (Wi-Fi and Bluetooth)"), false,
                              [be = ctx.backend, nm](bool on) {
                                nm->setWifiEnabled(!on);
                                be->setBluetoothPowered(!on);
                              },
                              IconId::Globe);
  QObject::connect(nm, &NetworkBridge::wifiStateInfoReady, ctx.pageScope,
                   [airRow, be = ctx.backend](const lerp::core::WifiStateInfo& st) {
                     const bool btOn = be->bluetoothState().powered;
                     airRow->setChecked(!st.enabled && !btOn);
                   });
  QObject::connect(ctx.backend, &SettingsBackend::bluetoothReady, ctx.pageScope, [airRow, be = ctx.backend]() {
    if (be->bluetoothState().powered) airRow->setChecked(false);
  });

  QObject::connect(nm, &NetworkBridge::servicesInfoReady, ctx.pageScope,
                   [svcGroup, nm](const QVector<lerp::core::NetworkServiceInfo>& svcs) {
                     svcGroup->clearRows();
                     if (svcs.isEmpty()) {
                       addEmptyStatusRow(svcGroup, IconId::Globe, QStringLiteral("No wired network services detected"));
                       return;
                     }
                     for (const lerp::core::NetworkServiceInfo& s : svcs) {
                       const QString& name = s.name;
                       const QString& dev = s.device;
                       const QString& uuid = s.uuid;
                       const QString type = s.type.isEmpty() ? QStringLiteral("network") : s.type;
                       const QString& ip = s.ip;
                       const bool active = s.active || s.state == QLatin1String("activated");

      auto* right = lerp::kit::ui::HStack()
                        .align(FlexAlign::Center)
                        .spacing(Tokens::Space::Sm)
                        .children(
                            lerp::kit::ui::Child(
                                makeStatusPill(active ? QStringLiteral("Connected") : QStringLiteral("Inactive"),
                                               active ? ColorRole::AccentSubtle : ColorRole::SurfaceHigh,
                                               active ? ColorRole::Accent : ColorRole::TextMuted),
                                0.0),
                            lerp::kit::ui::Child(
                                makeActionButton(active ? QStringLiteral("Disconnect") : QStringLiteral("Connect"),
                                                 ButtonVariant::Utility,
                                                 [nm, id = uuid.isEmpty() ? name : uuid, active]() {
                                                   nm->activateConnection(id, !active);
                                                 },
                                                 Tokens::ControlSize::Sm),
                                0.0))
                        .get();
      const QString sub = ip.isEmpty()
          ? QStringLiteral("%1 · %2").arg(type, active ? QStringLiteral("Connected") : QStringLiteral("Disconnected"))
          : QStringLiteral("%1 · %2").arg(type, ip);
      const IconId ic = type.contains(QStringLiteral("wifi"), Qt::CaseInsensitive) ? IconId::Wifi : IconId::Globe;
      addActionRow(svcGroup, !name.isEmpty() ? name : (!dev.isEmpty() ? dev : QStringLiteral("Interface")),
                   sub, right, ic);
    }
  });

  QObject::connect(fw, &FirewallBridge::firewallReady, ctx.pageScope,
                   [fwBackend, fwEnableRow, fwMissingMsg, fwOptsGroup,
                    fwBlockRow, fwStealthRow, fwLogRow](const QVariantMap& info) {
                     const QString be = info.value(QStringLiteral("backend"), QStringLiteral("none")).toString();
                     *fwBackend = be;
                     const bool hasBe = !be.isEmpty() && be != QLatin1String("none");
                     const bool active = hasBe && info.value(QStringLiteral("active")).toBool();
                     fwEnableRow->setEnabled(hasBe);
                     fwEnableRow->toggleSwitch()->setEnabled(hasBe);
                     fwEnableRow->setChecked(active);
                     fwEnableRow->setSubtitle(hasBe
                                                  ? QStringLiteral("Managed via %1 · %2")
                                                        .arg(be.toUpper(), active ? QStringLiteral("Active") : QStringLiteral("Inactive"))
                                                  : QStringLiteral("No supported firewall backend installed"));
                     fwMissingMsg->setRevealed(!hasBe);
                     fwOptsGroup->setVisibleInLayout(hasBe);

                     fwBlockRow->setChecked(info.value(QStringLiteral("blockAll")).toBool());
                     fwStealthRow->setChecked(info.value(QStringLiteral("stealth")).toBool());
                     fwLogRow->setChecked(info.value(QStringLiteral("logging")).toBool());
                     for (auto* r : {fwBlockRow, fwStealthRow, fwLogRow}) {
                       r->setEnabled(active);
                       r->toggleSwitch()->setEnabled(active);
                     }
                   });

  nm->refreshServices();
  nm->refreshWifiState();
  ctx.backend->refreshBluetooth();
  fw->refreshFirewall();
}

// VPN Page
void buildVpnPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();
  auto* emptyCard = makeStatusCard(
      root, IconId::ShieldLock, QStringLiteral("No VPN configurations"),
      QStringLiteral("Import WireGuard or OpenVPN profiles via NetworkManager to manage them here."));
  emptyCard->setVisibleInLayout(false);

  auto* vpnGroup = makeGroup(root, QStringLiteral("VPN Configurations"));
  addLoadingRow(vpnGroup, QStringLiteral("Loading VPN profiles…"));

  QObject::connect(nm, &NetworkBridge::vpnListReady, ctx.pageScope, [vpnGroup, emptyCard, nm](const QVariantList& vpns) {
    vpnGroup->clearRows();
    if (vpns.isEmpty()) {
      vpnGroup->setVisibleInLayout(false);
      emptyCard->setVisibleInLayout(true);
      return;
    }
    vpnGroup->setVisibleInLayout(true);
    emptyCard->setVisibleInLayout(false);
    for (const QVariant& v : vpns) {
      const QVariantMap m = v.toMap();
      const QString name = m.value(QStringLiteral("name")).toString();
      const QString uuid = m.value(QStringLiteral("uuid")).toString();
      const QString type = m.value(QStringLiteral("type")).toString();
      const bool active = m.value(QStringLiteral("active")).toBool();

      auto* right = lerp::kit::ui::HStack()
                        .align(FlexAlign::Center)
                        .spacing(Tokens::Space::Sm)
                        .children(
                            lerp::kit::ui::Switch()
                                .checked(active)
                                .onToggled([nm, id = uuid.isEmpty() ? name : uuid](bool on) {
                                  nm->activateConnection(id, on);
                                }),
                            lerp::kit::ui::Child(
                                makeActionButton(QStringLiteral("Remove"), ButtonVariant::Utility,
                                                 [nm, id = uuid.isEmpty() ? name : uuid]() {
                                                   nm->deleteConnection(id);
                                                 },
                                                 Tokens::ControlSize::Sm),
                                0.0))
                        .get();
      addActionRow(vpnGroup, name, type.isEmpty() ? QStringLiteral("VPN") : type, right, IconId::ShieldLock);
    }
  });
  QObject::connect(nm, &NetworkBridge::networkChanged, ctx.pageScope, [nm]() { nm->refreshVpnList(); });
  nm->refreshVpnList();
}

} // namespace lerp::settings
