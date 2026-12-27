#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "BluetoothBridge.h"
#include "FirewallBridge.h"
#include "NetworkBridge.h"
#include "SystemInfo.h"
#include "SystemTypes.hpp"

#include <lerp/kit/UI.hpp>

#include <QFileInfo>
#include <QHostInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QSysInfo>

#include <algorithm>
#include <memory>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

constexpr qreal kPasswordModalWidth = 360.0;
constexpr qreal kHiddenWifiModalWidth = 420.0;
constexpr qreal kWiredModalWidth = 440.0;
constexpr qreal kVpnModalWidth = 440.0;
constexpr qreal kWiredScrollMaxH = 380.0;
constexpr qreal kModalChromeAllowance = 180.0;
constexpr qreal kModalMinScrollH = 220.0;

void setEntryRowEnabled(EntryRow* row, bool enabled) {
  if (!row) return;
  row->setEnabled(enabled);
  row->setOpacity(enabled ? 1.0 : Tokens::Opacity::Disabled);
  if (!enabled) {
    if (auto* tf = row->textField()) tf->clearFocus();
  }
}

QStringList splitCommaList(const QString& raw) {
  static const QRegularExpression kSep(QStringLiteral("[,;\\s]+"));
  const QStringList parts = raw.split(kSep, Qt::SkipEmptyParts);
  QStringList out;
  out.reserve(parts.size());
  for (const QString& p : parts) {
    const QString t = p.trimmed();
    if (!t.isEmpty()) out.append(t);
  }
  return out;
}

bool validateIpv4Input(const QString& raw, QString* errorOut) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Enter an IPv4 address.");
    return false;
  }
  QString ipPart = trimmed;
  if (trimmed.contains(QLatin1Char('/'))) {
    const QStringList parts = trimmed.split(QLatin1Char('/'));
    if (parts.size() != 2) {
      if (errorOut) *errorOut = QStringLiteral("Enter a valid IPv4 CIDR prefix (1–32).");
      return false;
    }
    ipPart = parts.at(0).trimmed();
    bool pOk = false;
    const int prefix = parts.at(1).trimmed().toInt(&pOk, 10);
    if (!pOk || prefix < 1 || prefix > 32) {
      if (errorOut) *errorOut = QStringLiteral("Enter a valid IPv4 CIDR prefix (1–32).");
      return false;
    }
  }
  bool ipOk = false;
  NetworkBridge::ipv4ToNetworkOrder(ipPart, &ipOk);
  if (!ipOk) {
    if (errorOut) *errorOut = QStringLiteral("Enter a valid IPv4 address.");
    return false;
  }
  return true;
}

bool validateDnsListInput(const QString& raw, QString* errorOut) {
  const QStringList servers = splitCommaList(raw);
  for (const QString& srv : servers) {
    bool ok = false;
    NetworkBridge::ipv4ToNetworkOrder(srv, &ok);
    if (!ok) {
      if (errorOut) *errorOut = QStringLiteral("Invalid IPv4 DNS server: %1").arg(srv);
      return false;
    }
  }
  return true;
}

FlexItem* makeModalCard(Window* win, const QString& title, qreal width, FlexItem*& outBody) {
  QPointer<Window> safeWin(win);
  FlexItem* body = nullptr;
  auto* card = lerp::kit::ui::VStack()
                   .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
                   .padding(Tokens::Space::None)
                   .spacing(Tokens::Space::None)
                   .fixedWidth(width)
                   .children(
                       lerp::kit::ui::HStack()
                           .align(FlexAlign::Center)
                           .fixedHeight(Tokens::ControlSize::HeaderSlim)
                           .padding(Tokens::Space::None, Tokens::Space::Md)
                           .spacing(Tokens::Space::Sm)
                           .children(
                               lerp::kit::ui::Box().fixedWidth(Tokens::Space::Xs),
                               lerp::kit::ui::Text(title)
                                   .font(Tokens::Type::TitleSm, QFont::DemiBold)
                                   .color(ColorRole::Text)
                                   .elide(TextElide::Right)
                                   .grow(1.0),
                               lerp::kit::ui::Child(
                                   makeWindowControlButton(IconId::X, [safeWin]() {
                                     if (safeWin) safeWin->hideOverlay();
                                   }),
                                   0.0)),
                       lerp::kit::ui::VStack()
                           .padding(Tokens::Space::None, Tokens::Space::Lg)
                           .spacing(Tokens::Space::Md)
                           .ref(body),
                       lerp::kit::ui::Box().fixedHeight(Tokens::Space::Lg))
                   .get();
  outBody = body;
  return card;
}

QString formatVpnType(const QString& type, const QString& serviceType) {
  const QString st = serviceType.trimmed().toLower();
  if (st.contains(QStringLiteral("openvpn"))) return QStringLiteral("OpenVPN");
  if (st.contains(QStringLiteral("wireguard"))) return QStringLiteral("WireGuard");
  if (st.contains(QStringLiteral("l2tp"))) return QStringLiteral("L2TP");
  if (st.contains(QStringLiteral("pptp"))) return QStringLiteral("PPTP");
  if (st.contains(QStringLiteral("openconnect"))) return QStringLiteral("OpenConnect");
  if (st.contains(QStringLiteral("strongswan")) || st.contains(QStringLiteral("libreswan"))) {
    return QStringLiteral("IPsec / IKEv2");
  }
  const QString t = type.trimmed().toLower();
  if (t == QLatin1String("wireguard")) return QStringLiteral("WireGuard");
  if (t == QLatin1String("openvpn")) return QStringLiteral("OpenVPN");
  if (!serviceType.trimmed().isEmpty()) return serviceType.trimmed();
  if (!type.trimmed().isEmpty()) return type.trimmed();
  return QStringLiteral("VPN");
}

QString resolveHostName(const QString& overrideName = {}) {
  if (!overrideName.trimmed().isEmpty()) return overrideName.trimmed();
  const QString machine = QSysInfo::machineHostName().trimmed();
  if (!machine.isEmpty()) return machine;
  const QString local = QHostInfo::localHostName().trimmed();
  if (!local.isEmpty()) return local;
  return QStringLiteral("this computer");
}

void showWifiPasswordDialog(PageContext& ctx, const QString& ssid) {
  InputDialogSpec spec;
  spec.title = QStringLiteral("Join %1").arg(ssid);
  spec.subtitle = QStringLiteral("Enter the network password.");
  spec.placeholder = QStringLiteral("Password");
  spec.confirmLabel = QStringLiteral("Connect");
  spec.passwordMode = true;
  spec.width = kPasswordModalWidth;
  spec.onAccept = [safeBe = QPointer<SettingsBackend>(ctx.backend),
                   safeWin = QPointer<Window>(ctx.win),
                   showToast = ctx.showToast, ssid](const QString& pw) {
    if (!pw.isEmpty() && safeBe) {
      safeBe->network()->connectWifi(ssid, pw);
      if (safeWin && showToast) showToast(QStringLiteral("Connecting to %1…").arg(ssid));
    }
  };
  showInputDialog(ctx.win, spec);
}

void showHiddenWifiDialog(PageContext& ctx) {
  if (!ctx.win || !ctx.backend) return;
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(ctx.backend);

  FlexItem* body = nullptr;
  auto* card = makeModalCard(ctx.win, QStringLiteral("Join Hidden Network"), kHiddenWifiModalWidth, body);

  body->addChild(lerp::kit::ui::Text(
                     QStringLiteral("Enter the SSID and optional password of a wireless network that does not broadcast its name."))
                     .fontSize(Tokens::Type::Label)
                     .color(ColorRole::TextMuted)
                     .wrap(true)
                     .get(),
                 0.0);

  auto* formGroup = makeGroup(body);
  EntryRow* ssidRow = nullptr;
  EntryRow* pwRow = nullptr;
  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Network Name (SSID)"))
                        .placeholder(QStringLiteral("Hidden network name"))
                        .ref(ssidRow)
                        .get());
  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Password"))
                        .placeholder(QStringLiteral("Leave empty for open networks"))
                        .passwordMode(true)
                        .ref(pwRow)
                        .get());

  constexpr qreal kBtnR = Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md);
  Spinner* spinner = nullptr;
  Button* cancelBtn = nullptr;
  Button* joinBtn = nullptr;

  auto* footer = lerp::kit::ui::HStack()
                     .align(FlexAlign::Center)
                     .justify(FlexJustify::End)
                     .spacing(Tokens::Space::Sm)
                     .children(
                         lerp::kit::ui::Spinner(Tokens::Type::Body)
                             .spinning(false)
                             .visible(false)
                             .ref(spinner),
                         lerp::kit::ui::Button(QStringLiteral("Cancel"))
                             .variant(ButtonVariant::Subtle)
                             .font(Tokens::Type::BodySm, QFont::Medium)
                             .controlHeight(Tokens::ControlSize::Md)
                             .radius(kBtnR)
                             .onClick([safeWin]() {
                               if (safeWin) safeWin->hideOverlay();
                             })
                             .ref(cancelBtn),
                         lerp::kit::ui::Button(QStringLiteral("Join"))
                             .variant(ButtonVariant::Primary)
                             .font(Tokens::Type::BodySm, QFont::Medium)
                             .controlHeight(Tokens::ControlSize::Md)
                             .radius(kBtnR)
                             .ref(joinBtn))
                     .get();
  body->addChild(footer, 0.0);

  QPointer<FlexItem> safeCard(card);
  QPointer<EntryRow> safeSsid(ssidRow);
  QPointer<EntryRow> safePw(pwRow);
  QPointer<Spinner> safeSpin(spinner);
  QPointer<Button> safeCancel(cancelBtn);
  QPointer<Button> safeJoin(joinBtn);
  auto busy = std::make_shared<bool>(false);

  ssidRow->setOnTextChanged([safeCard, safeSsid](const QString&) {
    if (safeSsid) {
      safeSsid->setErrorText({});
      syncModalCardHeight(safeCard, kHiddenWifiModalWidth);
    }
  });

  auto submit = [safeWin, safeBe, safeCard, safeSsid, safePw, safeSpin, safeCancel, safeJoin,
                 busy, showToast = ctx.showToast]() {
    if (*busy || !safeBe || !safeSsid || !safePw) return;
    const QString ssid = safeSsid->text().trimmed();
    const QString pw = safePw->text();
    if (ssid.isEmpty() || !NetworkBridge::isValidWifiSsid(ssid)) {
      safeSsid->setErrorText(QStringLiteral("Enter a valid Wi-Fi network name (1–32 bytes)."));
      syncModalCardHeight(safeCard, kHiddenWifiModalWidth);
      return;
    }

    *busy = true;
    safeSsid->setErrorText({});
    setEntryRowEnabled(safeSsid, false);
    setEntryRowEnabled(safePw, false);
    if (safeCancel) safeCancel->setEnabled(false);
    if (safeJoin) {
      safeJoin->setEnabled(false);
      safeJoin->setText(QStringLiteral("Joining…"));
    }
    if (safeSpin) {
      safeSpin->setVisible(true);
      safeSpin->setSpinning(true);
    }
    syncModalCardHeight(safeCard, kHiddenWifiModalWidth);

    safeBe->connectHiddenWifiAsync(
        ssid, pw,
        [safeWin, safeCard, safeSsid, safePw, safeSpin, safeCancel, safeJoin,
         busy, showToast, ssid](bool ok, const QString& err) {
          *busy = false;
          if (ok) {
            if (safeWin && safeCard) safeWin->hideOverlay();
            if (safeWin && showToast) showToast(QStringLiteral("Connected to %1").arg(ssid));
            return;
          }
          const QString msg = err.isEmpty()
              ? QStringLiteral("Could not connect to %1").arg(ssid)
              : err;
          if (safeCard) {
            setEntryRowEnabled(safeSsid, true);
            setEntryRowEnabled(safePw, true);
            if (safeCancel) safeCancel->setEnabled(true);
            if (safeJoin) {
              safeJoin->setEnabled(true);
              safeJoin->setText(QStringLiteral("Join"));
            }
            if (safeSpin) {
              safeSpin->setSpinning(false);
              safeSpin->setVisible(false);
            }
            if (safeSsid) safeSsid->setErrorText(msg);
            syncModalCardHeight(safeCard, kHiddenWifiModalWidth);
          }
          if (safeWin && showToast) showToast(msg);
        });
  };

  joinBtn->setOnClick(submit);
  ssidRow->setOnApply([submit](const QString&) { submit(); });
  pwRow->setOnApply([submit](const QString&) { submit(); });

  presentModalCard(ctx.win, card, kHiddenWifiModalWidth);
  if (auto* tf = ssidRow->textField()) tf->focusInput();
}

void showAddWiredProfileDialog(PageContext& ctx, const QString& suggestedIface) {
  if (!ctx.win || !ctx.backend) return;
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(ctx.backend);

  FlexItem* body = nullptr;
  auto* card = makeModalCard(ctx.win, QStringLiteral("New Wired Profile"), kWiredModalWidth, body);

  auto* scroll = new ScrollView();
  scroll->setContentPadding(Tokens::Space::None, Tokens::Space::None);
  scroll->setContentSpacing(Tokens::Space::Md);

  auto* formHost = scroll->content();
  auto* formGroup = makeGroup(formHost);

  EntryRow* nameRow = nullptr;
  EntryRow* ifaceRow = nullptr;
  EntryRow* ipRow = nullptr;
  EntryRow* maskRow = nullptr;
  EntryRow* gwRow = nullptr;
  EntryRow* dnsRow = nullptr;

  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Profile Name"))
                        .placeholder(QStringLiteral("Office Ethernet"))
                        .ref(nameRow)
                        .get());
  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Interface"))
                        .placeholder(suggestedIface.isEmpty()
                                         ? QStringLiteral("Optional (e.g. enp0s3)")
                                         : QStringLiteral("Optional (e.g. %1)").arg(suggestedIface))
                        .ref(ifaceRow)
                        .get());

  auto* methodRow = addComboRow(
      formGroup, QStringLiteral("IPv4 Method"), {},
      {QStringLiteral("Automatic (DHCP)"), QStringLiteral("Manual")}, 0, {});

  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("IPv4 Address"))
                        .placeholder(QStringLiteral("192.168.1.50"))
                        .ref(ipRow)
                        .get());
  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Subnet Mask"))
                        .placeholder(QStringLiteral("255.255.255.0"))
                        .ref(maskRow)
                        .get());
  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Gateway"))
                        .placeholder(QStringLiteral("192.168.1.1"))
                        .ref(gwRow)
                        .get());
  formGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("DNS Servers"))
                        .placeholder(QStringLiteral("Optional, comma-separated (e.g. 1.1.1.1, 8.8.8.8)"))
                        .ref(dnsRow)
                        .get());

  const qreal scrollH = std::min<qreal>(
      kWiredScrollMaxH,
      std::max<qreal>(kModalMinScrollH, ctx.win->height() - kModalChromeAllowance));
  scroll->setImplicitHeight(scrollH);
  scroll->setHeight(scrollH);
  body->addChild(scroll, 0.0);

  constexpr qreal kBtnR = Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md);
  Spinner* spinner = nullptr;
  Button* cancelBtn = nullptr;
  Button* createBtn = nullptr;

  auto* footer = lerp::kit::ui::HStack()
                     .align(FlexAlign::Center)
                     .justify(FlexJustify::End)
                     .spacing(Tokens::Space::Sm)
                     .children(
                         lerp::kit::ui::Spinner(Tokens::Type::Body)
                             .spinning(false)
                             .visible(false)
                             .ref(spinner),
                         lerp::kit::ui::Button(QStringLiteral("Cancel"))
                             .variant(ButtonVariant::Subtle)
                             .font(Tokens::Type::BodySm, QFont::Medium)
                             .controlHeight(Tokens::ControlSize::Md)
                             .radius(kBtnR)
                             .onClick([safeWin]() {
                               if (safeWin) safeWin->hideOverlay();
                             })
                             .ref(cancelBtn),
                         lerp::kit::ui::Button(QStringLiteral("Create Profile"))
                             .variant(ButtonVariant::Primary)
                             .font(Tokens::Type::BodySm, QFont::Medium)
                             .controlHeight(Tokens::ControlSize::Md)
                             .radius(kBtnR)
                             .ref(createBtn))
                     .get();
  body->addChild(footer, 0.0);

  QPointer<FlexItem> safeCard(card);
  QPointer<PreferencesGroup> safeFormGroup(formGroup);
  QPointer<EntryRow> safeName(nameRow);
  QPointer<EntryRow> safeIface(ifaceRow);
  QPointer<ComboRow> safeMethod(methodRow);
  QPointer<EntryRow> safeIp(ipRow);
  QPointer<EntryRow> safeMask(maskRow);
  QPointer<EntryRow> safeGw(gwRow);
  QPointer<EntryRow> safeDns(dnsRow);
  QPointer<Spinner> safeSpin(spinner);
  QPointer<Button> safeCancel(cancelBtn);
  QPointer<Button> safeCreate(createBtn);
  auto busy = std::make_shared<bool>(false);

  auto relayoutForm = [safeCard, safeFormGroup]() {
    if (safeFormGroup) relayoutAncestors(safeFormGroup);
    if (safeCard) syncModalCardHeight(safeCard, kWiredModalWidth);
  };

  auto syncManualFields = [safeMethod, safeIp, safeMask, safeGw, relayoutForm]() {
    const bool manual = safeMethod && safeMethod->selectedIndex() == 1;
    setEntryRowEnabled(safeIp, manual);
    setEntryRowEnabled(safeMask, manual);
    setEntryRowEnabled(safeGw, manual);
    if (!manual) {
      if (safeIp) safeIp->setErrorText({});
      if (safeMask) safeMask->setErrorText({});
      if (safeGw) safeGw->setErrorText({});
      relayoutForm();
    }
  };
  methodRow->setOnChanged([syncManualFields](int) { syncManualFields(); });
  syncManualFields();

  auto clearErrors = [safeName, safeIface, safeIp, safeMask, safeGw, safeDns, relayoutForm]() {
    for (EntryRow* r : {safeName.data(), safeIface.data(), safeIp.data(),
                        safeMask.data(), safeGw.data(), safeDns.data()}) {
      if (r) r->setErrorText({});
    }
    relayoutForm();
  };

  auto submit = [safeWin, safeBe, safeCard, safeName, safeIface, safeMethod, safeIp, safeMask,
                 safeGw, safeDns, safeSpin, safeCancel, safeCreate, busy,
                 clearErrors, relayoutForm, syncManualFields, showToast = ctx.showToast]() {
    if (*busy || !safeBe || !safeName || !safeIface || !safeMethod ||
        !safeIp || !safeMask || !safeGw || !safeDns) {
      return;
    }
    clearErrors();

    auto failField = [relayoutForm](EntryRow* row, const QString& err) {
      if (row) {
        row->setErrorText(err);
        relayoutAncestors(row);
      }
      relayoutForm();
    };

    const QString name = safeName->text().trimmed();
    if (name.isEmpty()) {
      failField(safeName, QStringLiteral("Profile name is required."));
      return;
    }
    const QString iface = safeIface->text().trimmed();
    if (!iface.isEmpty() && !NetworkBridge::isValidIfname(iface)) {
      failField(safeIface, QStringLiteral("Enter a valid Linux interface name."));
      return;
    }

    const bool manual = safeMethod->selectedIndex() == 1;
    const QString ip = safeIp->text().trimmed();
    const QString mask = safeMask->text().trimmed();
    const QString gw = safeGw->text().trimmed();
    const QString dns = safeDns->text().trimmed();

    if (manual) {
      QString ipErr;
      if (!validateIpv4Input(ip, &ipErr)) {
        failField(safeIp, ipErr);
        return;
      }
      if (!mask.isEmpty() && !ip.contains(QLatin1Char('/'))) {
        bool maskOk = false;
        const int prefix = NetworkBridge::maskToPrefix(mask, &maskOk);
        if (!maskOk || prefix < 1 || prefix > 32) {
          failField(safeMask, QStringLiteral("Enter a valid IPv4 subnet mask."));
          return;
        }
      }
      if (!gw.isEmpty()) {
        bool gwOk = false;
        NetworkBridge::ipv4ToNetworkOrder(gw, &gwOk);
        if (!gwOk) {
          failField(safeGw, QStringLiteral("Enter a valid IPv4 gateway address."));
          return;
        }
      }
    }

    if (!dns.isEmpty()) {
      QString dnsErr;
      if (!validateDnsListInput(dns, &dnsErr)) {
        failField(safeDns, dnsErr);
        return;
      }
    }

    QVariantMap details;
    details.insert(QStringLiteral("ipv4Method"), manual ? QStringLiteral("manual") : QStringLiteral("auto"));
    if (manual) {
      details.insert(QStringLiteral("ipv4Address"), ip);
      if (!mask.isEmpty()) details.insert(QStringLiteral("ipv4Mask"), mask);
      if (!gw.isEmpty()) details.insert(QStringLiteral("ipv4Gateway"), gw);
    }
    if (!dns.isEmpty()) {
      details.insert(QStringLiteral("dns"), splitCommaList(dns));
      details.insert(QStringLiteral("ignoreAutoDns"), true);
    }

    *busy = true;
    setEntryRowEnabled(safeName, false);
    setEntryRowEnabled(safeIface, false);
    if (safeMethod) safeMethod->setEnabled(false);
    setEntryRowEnabled(safeIp, false);
    setEntryRowEnabled(safeMask, false);
    setEntryRowEnabled(safeGw, false);
    setEntryRowEnabled(safeDns, false);
    if (safeCancel) safeCancel->setEnabled(false);
    if (safeCreate) {
      safeCreate->setEnabled(false);
      safeCreate->setText(QStringLiteral("Creating…"));
    }
    if (safeSpin) {
      safeSpin->setVisible(true);
      safeSpin->setSpinning(true);
    }

    safeBe->addWiredProfileAsync(
        name, iface, details,
        [safeWin, safeCard, safeName, safeIface, safeMethod, safeDns, safeSpin, safeCancel,
         safeCreate, busy, relayoutForm, syncManualFields, showToast, name](bool ok, const QString& err) {
          *busy = false;
          if (ok) {
            if (safeWin && safeCard) safeWin->hideOverlay();
            if (safeWin && showToast) showToast(QStringLiteral("Created wired profile %1").arg(name));
            return;
          }
          const QString msg = err.isEmpty()
              ? QStringLiteral("Could not create wired profile")
              : err;
          if (safeCard) {
            setEntryRowEnabled(safeName, true);
            setEntryRowEnabled(safeIface, true);
            if (safeMethod) safeMethod->setEnabled(true);
            syncManualFields();
            setEntryRowEnabled(safeDns, true);
            if (safeCancel) safeCancel->setEnabled(true);
            if (safeCreate) {
              safeCreate->setEnabled(true);
              safeCreate->setText(QStringLiteral("Create Profile"));
            }
            if (safeSpin) {
              safeSpin->setSpinning(false);
              safeSpin->setVisible(false);
            }
            if (safeName) {
              safeName->setErrorText(msg);
              relayoutAncestors(safeName);
            }
            relayoutForm();
          }
          if (safeWin && showToast) showToast(msg);
        });
  };

  createBtn->setOnClick(submit);
  nameRow->setOnApply([submit](const QString&) { submit(); });

  presentModalCard(ctx.win, card, kWiredModalWidth);
  if (auto* tf = nameRow->textField()) tf->focusInput();
}

void showVpnDetailsModal(PageContext& ctx, const QString& id, const QString& name,
                         const QString& fallbackType, bool initialActive) {
  if (!ctx.win || !ctx.backend) return;
  auto* nm = ctx.backend->network();
  QPointer<Window> safeWin(ctx.win);

  FlexItem* body = nullptr;
  auto* card = makeModalCard(ctx.win,
                             name.isEmpty() ? QStringLiteral("VPN Details") : name,
                             kVpnModalWidth, body);

  auto* group = makeGroup(body);
  auto* statusVal = addValueRow(group, QStringLiteral("Status"),
                                initialActive ? QStringLiteral("Connected") : QStringLiteral("Disconnected"));
  auto* typeVal = addValueRow(group, QStringLiteral("Type"), formatVpnType(fallbackType, {}));
  auto* gwVal = addValueRow(group, QStringLiteral("Gateway"), QStringLiteral("Loading…"));
  auto* ifaceVal = addValueRow(group, QStringLiteral("Interface"), QStringLiteral("—"));
  auto* ipv4Val = addValueRow(group, QStringLiteral("IPv4 / Addresses"), QStringLiteral("—"));
  auto* dnsVal = addValueRow(group, QStringLiteral("DNS Servers"), QStringLiteral("—"));

  constexpr qreal kBtnR = Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md);
  auto* footer = lerp::kit::ui::HStack()
                     .justify(FlexJustify::End)
                     .children(
                         lerp::kit::ui::Button(QStringLiteral("Close"))
                             .variant(ButtonVariant::Subtle)
                             .font(Tokens::Type::BodySm, QFont::Medium)
                             .controlHeight(Tokens::ControlSize::Md)
                             .radius(kBtnR)
                             .onClick([safeWin]() {
                               if (safeWin) safeWin->hideOverlay();
                             }))
                     .get();
  body->addChild(footer, 0.0);

  QPointer<FlexItem> safeCard(card);
  QPointer<Label> safeStatus(statusVal);
  QPointer<Label> safeType(typeVal);
  QPointer<Label> safeGw(gwVal);
  QPointer<Label> safeIface(ifaceVal);
  QPointer<Label> safeIpv4(ipv4Val);
  QPointer<Label> safeDns(dnsVal);

  QObject::connect(
      nm, &NetworkBridge::vpnDetailsReady, card,
      [id, fallbackType, safeCard, safeStatus, safeType, safeGw, safeIface, safeIpv4, safeDns](
          const QString& gotId, const QVariantMap& info) {
        if (gotId != id) return;
        const bool found = info.value(QStringLiteral("found"), true).toBool();
        if (!found) {
          if (safeGw) safeGw->setText(QStringLiteral("Unavailable"));
          return;
        }
        if (safeStatus) {
          safeStatus->setText(info.value(QStringLiteral("active")).toBool()
                                  ? QStringLiteral("Connected")
                                  : QStringLiteral("Disconnected"));
        }
        if (safeType) {
          const QString t = info.value(QStringLiteral("type"), fallbackType).toString();
          const QString st = info.value(QStringLiteral("serviceType")).toString();
          safeType->setText(formatVpnType(t, st));
        }
        if (safeGw) {
          QString gw = info.value(QStringLiteral("remote")).toString().trimmed();
          if (gw.isEmpty()) {
            gw = info.value(QStringLiteral("endpoints")).toStringList().join(QStringLiteral(", "));
          }
          safeGw->setText(gw.isEmpty() ? QStringLiteral("—") : gw);
        }
        if (safeIface) {
          const QString dev = info.value(QStringLiteral("device")).toString().trimmed();
          safeIface->setText(dev.isEmpty() ? QStringLiteral("—") : dev);
        }
        if (safeIpv4) {
          const QStringList addrs = info.value(QStringLiteral("addresses")).toStringList();
          const QString ip = addrs.isEmpty()
              ? info.value(QStringLiteral("ip")).toString().trimmed()
              : addrs.join(QStringLiteral(", "));
          safeIpv4->setText(ip.isEmpty() ? QStringLiteral("—") : ip);
        }
        if (safeDns) {
          const QString dns = info.value(QStringLiteral("dns")).toStringList().join(QStringLiteral(", "));
          safeDns->setText(dns.isEmpty() ? QStringLiteral("Automatic") : dns);
        }
        syncModalCardHeight(safeCard, kVpnModalWidth);
      });

  presentModalCard(ctx.win, card, kVpnModalWidth);
  nm->refreshVpnDetails(id);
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
  QPointer<NetworkBridge> safeNm(nm);
  QPointer<Window> safeWin(ctx.win);

  auto* topGroup = makeGroup(root);
  auto hasDevicePtr = std::make_shared<bool>(false);
  auto* wifiRow = addSwitchRow(
      topGroup, QStringLiteral("Wi-Fi"), QStringLiteral("Turned off"), false, {}, IconId::Wifi);
  QPointer<SwitchRow> safeWifiRow(wifiRow);
  wifiRow->setOnToggled([safeNm, safeWifiRow, hasDevicePtr, safeWin, toast = ctx.showToast](bool on) {
    if (!*hasDevicePtr && on) {
      if (safeWifiRow) safeWifiRow->setChecked(false);
      if (safeWin && toast) toast(QStringLiteral("No wireless adapter detected"));
      return;
    }
    if (safeNm) safeNm->setWifiEnabled(on);
  });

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

  auto* offCard = makeStatusCard(
      root, IconId::WifiOff, QStringLiteral("Wi-Fi is turned off"),
      QStringLiteral("Enable wireless networking to discover and join nearby access points."),
      QStringLiteral("Turn on Wi-Fi"),
      [safeNm, hasDevicePtr, safeWin, toast = ctx.showToast]() {
        if (!*hasDevicePtr) {
          if (safeWin && toast) toast(QStringLiteral("No wireless adapter detected"));
          return;
        }
        if (safeNm) safeNm->setWifiEnabled(true);
      });

  auto scanAction = makeSpinnerAction(QStringLiteral("Scan"));
  auto* joinHiddenBtn = makeActionButton(
      QStringLiteral("Join Hidden Network…"), ButtonVariant::Utility,
      [ctx]() mutable { showHiddenWifiDialog(ctx); },
      Tokens::ControlSize::Sm);
  auto* availHeaderSuffix = lerp::kit::ui::HStack()
                                .align(FlexAlign::Center)
                                .spacing(Tokens::Space::Sm)
                                .children(
                                    lerp::kit::ui::Child(joinHiddenBtn, 0.0),
                                    lerp::kit::ui::Child(scanAction.container, 0.0))
                                .get();

  auto* availGroup = makeGroup(root, QStringLiteral("Available Networks"), availHeaderSuffix);
  availGroup->setVisibleInLayout(false);

  QPointer<PreferencesGroup> safeAvailGroup(availGroup);
  QPointer<PreferencesGroup> safeConnGroup(connGroup);
  QPointer<Card> safeOffCard(offCard);
  QPointer<Label> safeActiveIpVal(activeIpVal);
  QPointer<Button> safeDetailsBtn(detailsBtn);
  QPointer<Button> safeDiscBtn(discBtn);

  auto showApEmpty = [safeAvailGroup](const QString& text, bool loading = false) {
    if (!safeAvailGroup) return;
    safeAvailGroup->clearRows();
    if (loading) {
      addLoadingRow(safeAvailGroup, text);
    } else {
      addEmptyStatusRow(safeAvailGroup, IconId::Wifi, text);
    }
  };
  showApEmpty(QStringLiteral("No wireless networks found"));

  scanAction.button->setOnClick([safeNm, scanAction, showApEmpty]() {
    scanAction.setBusy(true, QStringLiteral("Scanning…"), QStringLiteral("Scan"), false);
    showApEmpty(QStringLiteral("Scanning for networks…"), true);
    if (safeNm) {
      safeNm->requestWifiScan();
      safeNm->refreshWifiAccessPoints();
    }
  });

  auto activeSsidPtr = std::make_shared<QString>();
  QObject::connect(nm, &NetworkBridge::wifiStateInfoReady, ctx.pageScope,
                   [safeWifiRow, hasDevicePtr, activeSsidPtr, safeOffCard, safeAvailGroup,
                    safeConnGroup, safeDetailsBtn, safeDiscBtn, safeNm, nav = ctx.navigate](
                       const lerp::core::WifiStateInfo& st) {
                     const bool hasDev = !st.device.isEmpty();
                     *hasDevicePtr = hasDev;
                     const bool enabled = hasDev && st.enabled;
                     const QString& ssid = st.ssid;
                     const bool connected = enabled && !ssid.isEmpty();
                     *activeSsidPtr = connected ? ssid : QString();

                     if (safeWifiRow) {
                       safeWifiRow->setChecked(enabled);
                       safeWifiRow->setSubtitle(connected
                                                    ? QStringLiteral("Connected to %1").arg(ssid)
                                                    : (enabled ? QStringLiteral("Ready to connect")
                                                               : QStringLiteral("Turned off")));
                     }

                     if (safeConnGroup) safeConnGroup->setVisibleInLayout(connected);
                     if (connected) {
                       if (safeNm) safeNm->refreshWifiDetails(ssid);
                       const QString uuid = st.activeUuid;
                       if (safeDetailsBtn) {
                         safeDetailsBtn->setOnClick([nav, ssid, uuid]() {
                           QVariantMap p;
                           p.insert(QStringLiteral("ssid"), ssid);
                           if (!uuid.isEmpty()) p.insert(QStringLiteral("uuid"), uuid);
                           nav(QStringLiteral("wifi-details"), p);
                         });
                       }
                       if (safeDiscBtn) {
                         safeDiscBtn->setOnClick([safeNm, id = uuid.isEmpty() ? ssid : uuid]() {
                           if (safeNm) safeNm->activateConnection(id, false);
                         });
                       }
                     }

                     if (safeOffCard) safeOffCard->setVisibleInLayout(!enabled);
                     if (safeAvailGroup) safeAvailGroup->setVisibleInLayout(enabled);
                   });

  QObject::connect(nm, &NetworkBridge::wifiDetailsReady, ctx.pageScope,
                   [activeSsidPtr, safeActiveIpVal](const QString& gotSsid, const QVariantMap& info) {
                     if (!safeActiveIpVal || gotSsid.isEmpty() || gotSsid != *activeSsidPtr) return;
                     const QString ip = info.value(QStringLiteral("liveIpv4"),
                                                   info.value(QStringLiteral("ip4"))).toString();
                     if (!ip.isEmpty()) safeActiveIpVal->setText(ip);
                   });

  QObject::connect(nm, &NetworkBridge::wifiAccessPointsInfoReady, ctx.pageScope,
                   [safeAvailGroup, scanAction, showApEmpty, safeNm, safeWin, ctx](
                       const QVector<lerp::core::WifiAccessPointInfo>& aps) mutable {
                     scanAction.setBusy(false, QStringLiteral("Scanning…"), QStringLiteral("Scan"), false);
                     if (!safeAvailGroup) return;
                     if (aps.isEmpty()) {
                       showApEmpty(QStringLiteral("No wireless networks found"));
                       return;
                     }
                     safeAvailGroup->clearRows();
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
                                                   .iconSize(Tokens::Type::Body)
                                                   .color(ColorRole::TextSubtle);
                                             }),
                                             lerp::kit::ui::Child(
                                                 active
                                                     ? static_cast<QQuickItem*>(makeStatusPill(QStringLiteral("Active"), ColorRole::AccentSubtle, ColorRole::Accent))
                                                     : static_cast<QQuickItem*>(makeActionButton(QStringLiteral("Connect"), ButtonVariant::Utility,
                                                                                                 [safeNm, safeWin, ctx, ssid, known, needsPassword]() mutable {
                                                                                                   if (known || !needsPassword) {
                                                                                                     if (safeNm) safeNm->connectWifi(ssid);
                                                                                                     if (safeWin && ctx.showToast) ctx.showToast(QStringLiteral("Connecting to %1…").arg(ssid));
                                                                                                   } else {
                                                                                                     showWifiPasswordDialog(ctx, ssid);
                                                                                                   }
                                                                                                 },
                                                                                                 Tokens::ControlSize::Sm)),
                                                 0.0))
                                         .get();

                       const QString sub = QStringLiteral("%1 · %2%").arg(secLabel).arg(strength);
                       addActionRow(safeAvailGroup, ssid, sub, right, wifiIconForStrength(strength));
                       ++count;
                     }
                     if (count == 0) showApEmpty(QStringLiteral("No wireless networks found"));
                   });

  QObject::connect(nm, &NetworkBridge::networkChanged, ctx.pageScope, [safeNm]() {
    if (!safeNm) return;
    safeNm->refreshWifiState();
    safeNm->refreshWifiAccessPoints();
  });

  nm->refreshWifiState();
  nm->refreshWifiAccessPoints();
}

// Wi-Fi Details Sub-Page
void buildWifiDetailsPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();
  QPointer<NetworkBridge> safeNm(nm);
  QPointer<Window> safeWin(ctx.win);
  const QString ssid = ctx.props.value(QStringLiteral("ssid")).toString();
  const QString initialUuid = ctx.props.value(QStringLiteral("uuid")).toString();
  auto connKeyPtr = std::make_shared<QString>(initialUuid.isEmpty() ? ssid : initialUuid);
  auto pendingApply = std::make_shared<bool>(false);

  auto* genGroup = makeGroup(root);
  auto* autoSw = addSwitchRow(genGroup, QStringLiteral("Auto-join this network"),
                              QStringLiteral("Reconnect automatically when in range"), true,
                              [safeNm, connKeyPtr](bool on) {
                                if (safeNm && !connKeyPtr->isEmpty()) {
                                  safeNm->setConnectionAutoconnect(*connKeyPtr, on);
                                }
                              },
                              IconId::Wifi);
  auto* secLbl = addValueRow(genGroup, QStringLiteral("Security"), QStringLiteral("—"));

  auto* ipGroup = makeGroup(root, QStringLiteral("TCP/IP"));
  auto* ipv4MethodRow = addComboRow(
      ipGroup, QStringLiteral("IPv4 Method"),
      QStringLiteral("Choose automatic DHCP, manual addressing, or disable IPv4"),
      {QStringLiteral("Automatic (DHCP)"), QStringLiteral("Manual"), QStringLiteral("Disabled")},
      0, {});

  EntryRow* ipRow = nullptr;
  EntryRow* maskRow = nullptr;
  EntryRow* gwRow = nullptr;
  ipGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("IPv4 Address"))
                      .placeholder(QStringLiteral("192.168.1.50"))
                      .ref(ipRow)
                      .get());
  ipGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Subnet Mask"))
                      .placeholder(QStringLiteral("255.255.255.0"))
                      .ref(maskRow)
                      .get());
  ipGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Gateway"))
                      .placeholder(QStringLiteral("192.168.1.1"))
                      .ref(gwRow)
                      .get());

  auto* dnsGroup = makeGroup(root, QStringLiteral("DNS"));
  auto* autoDnsRow = addSwitchRow(
      dnsGroup, QStringLiteral("Automatic DNS"),
      QStringLiteral("Use DNS servers provided by DHCP"), true, {});
  EntryRow* dnsServersRow = nullptr;
  EntryRow* searchDomainsRow = nullptr;
  dnsGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("DNS Servers"))
                       .placeholder(QStringLiteral("1.1.1.1, 8.8.8.8"))
                       .ref(dnsServersRow)
                       .get());
  dnsGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Search Domains"))
                       .placeholder(QStringLiteral("example.com, corp.local"))
                       .ref(searchDomainsRow)
                       .get());

  auto* proxyGroup = makeGroup(root, QStringLiteral("Proxy (Per-Network)"));
  auto* pacSw = addSwitchRow(
      proxyGroup, QStringLiteral("Automatic Proxy (PAC)"),
      QStringLiteral("Configure proxy auto-configuration for this network only"), false, {});
  EntryRow* pacUrlRow = nullptr;
  proxyGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("PAC URL"))
                         .placeholder(QStringLiteral("https://proxy.example.com/proxy.pac"))
                         .ref(pacUrlRow)
                         .get());

  auto applyAction = makeSpinnerAction(QStringLiteral("Apply Changes"), {}, ButtonVariant::Primary);
  applyAction.button->setControlHeight(Tokens::ControlSize::Md);
  root->addChild(lerp::kit::ui::HStack()
                     .justify(FlexJustify::End)
                     .children(lerp::kit::ui::Child(applyAction.container, 0.0))
                     .get(),
                 0.0);

  auto* actGroup = makeGroup(root, QStringLiteral("Actions"));
  addActionRow(actGroup, QStringLiteral("Renew DHCP Lease"),
               QStringLiteral("Request a fresh IP address from the router"),
               makeActionButton(QStringLiteral("Renew"), ButtonVariant::Utility,
                                [safeNm, safeWin, ssid, toast = ctx.showToast]() {
                                  if (safeNm) safeNm->renewWifiLease(ssid);
                                  if (safeWin && toast) toast(QStringLiteral("Renewing DHCP lease…"));
                                },
                                Tokens::ControlSize::Sm),
               IconId::Refresh);
  addButtonRow(actGroup, QStringLiteral("Forget This Network"), RowTone::Destructive,
               [safeWin, safeNm, connKeyPtr, ssid, nav = ctx.navigate]() {
                 showDestructiveConfirmDialog(
                     safeWin, IconId::Trash,
                     QStringLiteral("Forget %1?").arg(ssid),
                     QStringLiteral("Saved credentials and auto-connect preferences for this network will be removed."),
                     QStringLiteral("Forget"),
                     [safeNm, connKeyPtr, nav]() {
                       if (safeNm && !connKeyPtr->isEmpty()) safeNm->deleteConnection(*connKeyPtr);
                       nav(QStringLiteral("wifi"), {});
                     });
               },
               IconId::Trash);

  QPointer<SwitchRow> safeAutoSw(autoSw);
  QPointer<Label> safeSecLbl(secLbl);
  QPointer<ComboRow> safeIpv4Method(ipv4MethodRow);
  QPointer<EntryRow> safeIp(ipRow);
  QPointer<EntryRow> safeMask(maskRow);
  QPointer<EntryRow> safeGw(gwRow);
  QPointer<SwitchRow> safeAutoDns(autoDnsRow);
  QPointer<EntryRow> safeDnsServers(dnsServersRow);
  QPointer<EntryRow> safeSearchDomains(searchDomainsRow);
  QPointer<SwitchRow> safePacSw(pacSw);
  QPointer<EntryRow> safePacUrl(pacUrlRow);

  auto syncFieldStates = [safeIpv4Method, safeIp, safeMask, safeGw, safeAutoDns,
                          safeDnsServers, safeSearchDomains, safePacSw, safePacUrl]() {
    const int idx = safeIpv4Method ? safeIpv4Method->selectedIndex() : 0;
    const bool isManual = (idx == 1);
    const bool isDisabled = (idx == 2);
    const bool autoDns = safeAutoDns ? safeAutoDns->isChecked() : true;
    const bool pacOn = safePacSw ? safePacSw->isChecked() : false;

    setEntryRowEnabled(safeIp, isManual);
    setEntryRowEnabled(safeMask, isManual);
    setEntryRowEnabled(safeGw, isManual);
    if (safeAutoDns) safeAutoDns->setEnabled(!isDisabled);
    setEntryRowEnabled(safeDnsServers, !isDisabled && !autoDns);
    setEntryRowEnabled(safeSearchDomains, !isDisabled);
    setEntryRowEnabled(safePacUrl, pacOn);

    if (!isManual) {
      if (safeIp) safeIp->setErrorText({});
      if (safeMask) safeMask->setErrorText({});
      if (safeGw) safeGw->setErrorText({});
    }
    if (isDisabled || autoDns) {
      if (safeDnsServers) safeDnsServers->setErrorText({});
    }
    if (!pacOn && safePacUrl) {
      safePacUrl->setErrorText({});
    }
  };

  ipv4MethodRow->setOnChanged([syncFieldStates](int) { syncFieldStates(); });
  autoDnsRow->setOnToggled([syncFieldStates](bool) { syncFieldStates(); });
  pacSw->setOnToggled([syncFieldStates](bool) { syncFieldStates(); });
  syncFieldStates();

  applyAction.button->setOnClick(
      [safeNm, safeWin, connKeyPtr, pendingApply, applyAction,
       safeIpv4Method, safeIp, safeMask, safeGw, safeAutoDns,
       safeDnsServers, safeSearchDomains, safePacSw, safePacUrl,
       showToast = ctx.showToast]() {
        if (*pendingApply || !safeNm || connKeyPtr->isEmpty() || !safeIpv4Method ||
            !safeIp || !safeMask || !safeGw || !safeAutoDns ||
            !safeDnsServers || !safeSearchDomains || !safePacSw || !safePacUrl) {
          return;
        }

        for (EntryRow* r : {safeIp.data(), safeMask.data(), safeGw.data(),
                            safeDnsServers.data(), safeSearchDomains.data(), safePacUrl.data()}) {
          if (r) r->setErrorText({});
        }

        const int methodIdx = safeIpv4Method->selectedIndex();
        const QString method = (methodIdx == 1)
            ? QStringLiteral("manual")
            : (methodIdx == 2 ? QStringLiteral("disabled") : QStringLiteral("auto"));

        QVariantMap changes;
        changes.insert(QStringLiteral("ipv4Method"), method);

        if (methodIdx == 1) {
          const QString ip = safeIp->text().trimmed();
          const QString mask = safeMask->text().trimmed();
          const QString gw = safeGw->text().trimmed();
          QString ipErr;
          if (!validateIpv4Input(ip, &ipErr)) {
            safeIp->setErrorText(ipErr);
            relayoutAncestors(safeIp);
            return;
          }
          if (!mask.isEmpty() && !ip.contains(QLatin1Char('/'))) {
            bool maskOk = false;
            const int prefix = NetworkBridge::maskToPrefix(mask, &maskOk);
            if (!maskOk || prefix < 1 || prefix > 32) {
              safeMask->setErrorText(QStringLiteral("Enter a valid IPv4 subnet mask."));
              relayoutAncestors(safeMask);
              return;
            }
          }
          if (!gw.isEmpty()) {
            bool gwOk = false;
            NetworkBridge::ipv4ToNetworkOrder(gw, &gwOk);
            if (!gwOk) {
              safeGw->setErrorText(QStringLiteral("Enter a valid IPv4 gateway address."));
              relayoutAncestors(safeGw);
              return;
            }
          }
          changes.insert(QStringLiteral("ipv4Address"), ip);
          changes.insert(QStringLiteral("ipv4Mask"), mask);
          changes.insert(QStringLiteral("ipv4Gateway"), gw);
        }

        if (methodIdx != 2) {
          const bool customDns = !safeAutoDns->isChecked();
          const QString dnsText = safeDnsServers->text().trimmed();
          if (customDns) {
            if (splitCommaList(dnsText).isEmpty()) {
              safeDnsServers->setErrorText(QStringLiteral("Enter at least one IPv4 DNS server."));
              relayoutAncestors(safeDnsServers);
              return;
            }
            QString dnsErr;
            if (!validateDnsListInput(dnsText, &dnsErr)) {
              safeDnsServers->setErrorText(dnsErr);
              relayoutAncestors(safeDnsServers);
              return;
            }
          }
          changes.insert(QStringLiteral("dnsCustom"), customDns);
          changes.insert(QStringLiteral("dnsList"), customDns ? dnsText : QString());
          changes.insert(QStringLiteral("dnsSearch"), safeSearchDomains->text().trimmed());
        }

        const bool pacOn = safePacSw->isChecked();
        const QString pacUrl = safePacUrl->text().trimmed();
        if (pacOn && !NetworkBridge::isValidPacUrl(pacUrl)) {
          safePacUrl->setErrorText(QStringLiteral("Enter a valid http:// or https:// PAC URL."));
          relayoutAncestors(safePacUrl);
          return;
        }
        changes.insert(QStringLiteral("proxyPac"), pacOn);
        changes.insert(QStringLiteral("proxyAuto"), false);
        changes.insert(QStringLiteral("proxyPacUrl"), pacOn ? pacUrl : QString());
        changes.insert(QStringLiteral("reapply"), true);

        *pendingApply = true;
        applyAction.setBusy(true, QStringLiteral("Applying…"), QStringLiteral("Apply Changes"));
        safeNm->applyWifiDetails(*connKeyPtr, changes);
        if (safeWin && showToast) showToast(QStringLiteral("Applying network changes…"));
      });

  QObject::connect(
      nm, &NetworkBridge::operationFinished, ctx.pageScope,
      [pendingApply, applyAction, safeNm, safeWin, ssid, showToast = ctx.showToast](
          const QString& op, bool ok, const QString& err) {
        if (op != QLatin1String("applyWifiDetails") || !*pendingApply) return;
        *pendingApply = false;
        applyAction.setBusy(false, QStringLiteral("Applying…"), QStringLiteral("Apply Changes"));
        if (ok) {
          if (safeWin && showToast) showToast(QStringLiteral("Network settings saved"));
          if (safeNm && !ssid.isEmpty()) safeNm->refreshWifiDetails(ssid);
        } else if (safeWin && showToast) {
          showToast(err.isEmpty() ? QStringLiteral("Could not save network settings") : err);
        }
      });

  QObject::connect(
      nm, &NetworkBridge::wifiDetailsReady, ctx.pageScope,
      [ssid, connKeyPtr, safeAutoSw, safeSecLbl, safeIpv4Method, safeIp, safeMask, safeGw,
       safeAutoDns, safeDnsServers, safeSearchDomains, safePacSw, safePacUrl, syncFieldStates](
          const QString& gotSsid, const QVariantMap& info) {
        if (gotSsid != ssid) return;
        const QString uuid = info.value(QStringLiteral("uuid")).toString().trimmed();
        if (!uuid.isEmpty()) *connKeyPtr = uuid;

        if (safeAutoSw) safeAutoSw->setChecked(info.value(QStringLiteral("autoconnect"), true).toBool());
        if (safeSecLbl) {
          const QString sec = info.value(QStringLiteral("securityLabel"),
                                         info.value(QStringLiteral("security"))).toString();
          safeSecLbl->setText(sec.isEmpty() ? QStringLiteral("—") : sec);
        }

        const QString method = info.value(QStringLiteral("ipv4Method"), QStringLiteral("auto"))
                                   .toString().trimmed().toLower();
        const int methodIdx = (method == QLatin1String("manual"))
            ? 1
            : (method == QLatin1String("disabled") ? 2 : 0);
        if (safeIpv4Method) safeIpv4Method->setSelectedIndex(methodIdx);

        QString cfgIp;
        const QStringList cfgAddrs = info.value(QStringLiteral("ipv4Addresses")).toStringList();
        if (!cfgAddrs.isEmpty()) {
          const QString first = cfgAddrs.first();
          const int slash = first.indexOf(QLatin1Char('/'));
          cfgIp = slash > 0 ? first.left(slash) : first;
        }
        const QString liveIp = info.value(QStringLiteral("liveIpv4"),
                                          info.value(QStringLiteral("ip4"))).toString();
        const QString cfgMask = info.value(QStringLiteral("ipv4MaskCfg")).toString();
        const QString liveMask = info.value(QStringLiteral("liveMask"),
                                            info.value(QStringLiteral("subnet"))).toString();
        const QString cfgGw = info.value(QStringLiteral("ipv4GatewayCfg")).toString();
        const QString liveGw = info.value(QStringLiteral("ip4Gateway"),
                                          info.value(QStringLiteral("gateway"))).toString();

        if (safeIp) safeIp->setText(methodIdx == 1 && !cfgIp.isEmpty() ? cfgIp : (!liveIp.isEmpty() ? liveIp : cfgIp));
        if (safeMask) safeMask->setText(methodIdx == 1 && !cfgMask.isEmpty() ? cfgMask : (!liveMask.isEmpty() ? liveMask : cfgMask));
        if (safeGw) safeGw->setText(methodIdx == 1 && !cfgGw.isEmpty() ? cfgGw : (!liveGw.isEmpty() ? liveGw : cfgGw));

        const QStringList cfgDns = info.value(QStringLiteral("ipv4DnsCfg")).toStringList();
        const QStringList liveDns = info.value(QStringLiteral("ip4Dns")).toStringList();
        const bool customDns = info.value(QStringLiteral("ipv4IgnoreAutoDns")).toBool() || !cfgDns.isEmpty();
        if (safeAutoDns) safeAutoDns->setChecked(!customDns);
        if (safeDnsServers) {
          const QStringList& shownDns = customDns && !cfgDns.isEmpty() ? cfgDns : liveDns;
          safeDnsServers->setText(shownDns.join(QStringLiteral(", ")));
        }
        if (safeSearchDomains) {
          const QStringList cfgSearch = info.value(QStringLiteral("ipv4DnsSearchCfg")).toStringList();
          safeSearchDomains->setText(cfgSearch.join(QStringLiteral(", ")));
        }

        const QString proxyMethod = info.value(QStringLiteral("proxyMethod")).toString().trimmed().toLower();
        const QString pacUrl = info.value(QStringLiteral("proxyPacUrl")).toString().trimmed();
        const bool pacOn = (proxyMethod == QLatin1String("auto") && !pacUrl.isEmpty());
        if (safePacSw) safePacSw->setChecked(pacOn);
        if (safePacUrl) safePacUrl->setText(pacUrl);

        syncFieldStates();
      });

  if (!ssid.isEmpty()) nm->refreshWifiDetails(ssid);
}

// Bluetooth Page
void buildBluetoothPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  QPointer<SettingsBackend> safeBe(be);
  QPointer<Window> safeWin(ctx.win);

  auto* noAdapterCard = makeStatusCard(
      root, IconId::Bluetooth, QStringLiteral("No Bluetooth adapter found"),
      QStringLiteral("Connect a Bluetooth adapter or enable the Bluetooth service to pair devices."));
  noAdapterCard->setVisibleInLayout(false);

  auto* topGroup = makeGroup(root);
  auto* powerRow = addSwitchRow(topGroup, QStringLiteral("Bluetooth"), QStringLiteral("Turned off"),
                                false, [safeBe](bool on) {
                                  if (safeBe) safeBe->setBluetoothPowered(on);
                                },
                                IconId::Bluetooth);

  auto hostNamePtr = std::make_shared<QString>(resolveHostName());
  auto* discoverGroup = makeGroup(root);
  auto* discoverRow = addActionRow(
      discoverGroup, QStringLiteral("Discoverability"),
      QStringLiteral("Visible as \"%1\" while Bluetooth settings are open").arg(*hostNamePtr),
      nullptr, IconId::Info);
  discoverGroup->setVisibleInLayout(false);

  auto* offCard = makeStatusCard(
      root, IconId::Bluetooth, QStringLiteral("Bluetooth is turned off"),
      QStringLiteral("Turn on Bluetooth to connect headphones, keyboards, mice, and controllers."),
      QStringLiteral("Turn on Bluetooth"), [safeBe]() {
        if (safeBe) safeBe->setBluetoothPowered(true);
      });
  offCard->setVisibleInLayout(false);

  auto* myGroup = makeGroup(root, QStringLiteral("My Devices"));
  myGroup->setVisibleInLayout(false);

  auto btScanAction = makeSpinnerAction(QStringLiteral("Scan"), [safeBe]() {
    if (SettingsBackend* b = safeBe.data()) {
      b->setBluetoothDiscovering(!b->bluetoothState().discovering);
    }
  });

  auto* nearbyGroup = makeGroup(root, QStringLiteral("Nearby Devices"), btScanAction.container);
  nearbyGroup->setVisibleInLayout(false);

  QPointer<Card> safeNoAdapter(noAdapterCard);
  QPointer<PreferencesGroup> safeTopGroup(topGroup);
  QPointer<PreferencesGroup> safeDiscoverGroup(discoverGroup);
  QPointer<ActionRow> safeDiscoverRow(discoverRow);
  QPointer<Card> safeOffCard(offCard);
  QPointer<SwitchRow> safePowerRow(powerRow);
  QPointer<PreferencesGroup> safeMyGroup(myGroup);
  QPointer<PreferencesGroup> safeNearbyGroup(nearbyGroup);

  auto syncDiscoverText = [hostNamePtr, safeDiscoverRow]() {
    if (safeDiscoverRow) {
      safeDiscoverRow->setSubtitle(
          QStringLiteral("Visible as \"%1\" while Bluetooth settings are open").arg(*hostNamePtr));
    }
  };

  auto populate = [safeBe, safeWin, safeNoAdapter, safeTopGroup, safeDiscoverGroup,
                   safeOffCard, safePowerRow, btScanAction, safeMyGroup, safeNearbyGroup,
                   hostNamePtr, syncDiscoverText, ctx]() {
    if (!safeBe || !safeNoAdapter || !safeTopGroup || !safeDiscoverGroup ||
        !safeOffCard || !safePowerRow || !safeMyGroup || !safeNearbyGroup) {
      return;
    }
    const auto& st = safeBe->bluetoothState();
    safeNoAdapter->setVisibleInLayout(!st.available);
    safeTopGroup->setVisibleInLayout(st.available);
    safeDiscoverGroup->setVisibleInLayout(st.available && st.powered);
    safeOffCard->setVisibleInLayout(st.available && !st.powered);
    safeMyGroup->setVisibleInLayout(st.available && st.powered);
    safeNearbyGroup->setVisibleInLayout(st.available && st.powered);

    safePowerRow->setChecked(st.powered);
    if (!st.powered) {
      safePowerRow->setSubtitle(QStringLiteral("Turned off"));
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
        safePowerRow->setSubtitle(connCount == 1 && !connName.isEmpty()
                                      ? QStringLiteral("Connected to %1").arg(connName)
                                      : QStringLiteral("%1 connected").arg(connCount));
      } else {
        safePowerRow->setSubtitle(QStringLiteral("Visible as \"%1\"").arg(*hostNamePtr));
      }
      syncDiscoverText();
    }
    btScanAction.setBusy(st.discovering, QStringLiteral("Stop scan"), QStringLiteral("Scan"), false);

    if (!st.available || !st.powered) return;

    safeMyGroup->clearRows();
    safeNearbyGroup->clearRows();
    int myCount = 0;
    int nearCount = 0;

    for (const auto& d : st.devices) {
      const IconId ic = d.icon.contains(QStringLiteral("audio")) || d.icon.contains(QStringLiteral("head"))
          ? IconId::Headphones
          : (d.icon.contains(QStringLiteral("keyboard")) ? IconId::Keyboard
             : (d.icon.contains(QStringLiteral("mouse")) ? IconId::Mouse
                : (d.icon.contains(QStringLiteral("game")) ? IconId::Gamepad : IconId::Bluetooth)));

      if (d.paired || d.connected) {
        const QString displayName = d.name.isEmpty() ? d.mac : d.name;
        auto* infoBtn = makeIconButton(IconId::Info, [nav = ctx.navigate, d]() {
          QVariantMap props;
          props.insert(QStringLiteral("path"), d.path);
          props.insert(QStringLiteral("address"), d.mac);
          props.insert(QStringLiteral("name"), d.name);
          props.insert(QStringLiteral("trusted"), d.trusted);
          props.insert(QStringLiteral("connected"), d.connected);
          props.insert(QStringLiteral("battery"), d.battery);
          nav(QStringLiteral("bt-device"), props);
        }, Tokens::ControlSize::Sm, Tokens::Type::Body, ButtonVariant::Ghost);

        auto* delBtn = makeIconButton(
            IconId::Trash,
            [safeWin, safeBe, p = d.path, displayName, showToast = ctx.showToast]() {
              showDestructiveConfirmDialog(
                  safeWin, IconId::Trash,
                  QStringLiteral("Remove %1?").arg(displayName),
                  QStringLiteral("This device will be unpaired and removed from My Devices."),
                  QStringLiteral("Remove"),
                  [safeWin, safeBe, p, displayName, showToast]() {
                    if (safeBe) {
                      safeBe->removeBluetoothDevice(p);
                      if (safeWin && showToast) showToast(QStringLiteral("Removed %1").arg(displayName));
                    }
                  });
            },
            Tokens::ControlSize::Sm, Tokens::Type::Body, ButtonVariant::Ghost);

        auto* right = lerp::kit::ui::HStack()
                          .align(FlexAlign::Center)
                          .spacing(Tokens::Space::Sm)
                          .children(
                              lerp::kit::ui::When(d.connected, []() {
                                return lerp::kit::ui::Child(makeStatusPill(QStringLiteral("Connected"), ColorRole::AccentSubtle, ColorRole::Accent), 0.0);
                              }),
                              lerp::kit::ui::Child(makeActionButton(d.connected ? QStringLiteral("Disconnect") : QStringLiteral("Connect"),
                                                                    ButtonVariant::Utility,
                                                                    [safeBe, p = d.path, c = d.connected]() {
                                                                      if (safeBe) safeBe->connectBluetoothDevice(p, !c);
                                                                    },
                                                                    Tokens::ControlSize::Sm),
                                                   0.0),
                              lerp::kit::ui::Child(infoBtn, 0.0),
                              lerp::kit::ui::Child(delBtn, 0.0))
                          .get();

        const QString sub = d.connected
            ? (d.battery >= 0 ? QStringLiteral("Connected · %1% battery").arg(d.battery)
                              : QStringLiteral("Connected"))
            : QStringLiteral("Paired");
        addActionRow(safeMyGroup, displayName, sub, right, ic);
        ++myCount;
      } else if (nearCount < 24) {
        auto* pairBtn = makeActionButton(QStringLiteral("Pair"), ButtonVariant::Utility,
                                         [safeBe, p = d.path]() {
                                           if (safeBe) safeBe->pairBluetoothDevice(p);
                                         },
                                         Tokens::ControlSize::Sm);
        addActionRow(safeNearbyGroup, d.name.isEmpty() ? d.mac : d.name, d.mac, pairBtn, ic);
        ++nearCount;
      }
    }

    if (myCount == 0) {
      addEmptyStatusRow(safeMyGroup, IconId::Bluetooth, QStringLiteral("No paired devices"));
    }
    if (nearCount == 0) {
      if (st.discovering) {
        addLoadingRow(safeNearbyGroup, QStringLiteral("Scanning for nearby devices…"));
      } else {
        addEmptyStatusRow(safeNearbyGroup, IconId::Bluetooth, QStringLiteral("No nearby devices"),
                          QStringLiteral("Click Scan to discover nearby devices."));
      }
    }
  };

  if (auto* sys = be->sysInfo()) {
    QObject::connect(sys, &SystemInfo::aboutInfoReady, ctx.pageScope,
                     [hostNamePtr, syncDiscoverText, safePowerRow, safeBe](const QVariantMap& info) {
                       const QString got = info.value(QStringLiteral("hostname")).toString().trimmed();
                       if (got.isEmpty() || got == *hostNamePtr) return;
                       *hostNamePtr = got;
                       syncDiscoverText();
                       if (safePowerRow && safeBe && safeBe->bluetoothState().powered) {
                         const auto& devs = safeBe->bluetoothState().devices;
                         const bool anyConn = std::any_of(devs.begin(), devs.end(),
                                                          [](const auto& d) { return d.connected; });
                         if (!anyConn) {
                           safePowerRow->setSubtitle(QStringLiteral("Visible as \"%1\"").arg(*hostNamePtr));
                         }
                       }
                     });
    sys->refreshAboutInfo();
  }

  QObject::connect(be, &SettingsBackend::bluetoothReady, ctx.pageScope, populate);
  be->refreshBluetooth();
}

// Bluetooth Device Details Sub-Page
void buildBluetoothDevicePage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* btb = be->bluetoothBridge();
  QPointer<SettingsBackend> safeBe(be);
  QPointer<BluetoothBridge> safeBtb(btb);
  QPointer<Window> safeWin(ctx.win);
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
                               [safeBtb, mac](bool on) {
                                 if (safeBtb) safeBtb->btSetTrusted(mac, on);
                               },
                               IconId::Shield);

  auto* dangerGroup = makeGroup(root);
  addButtonRow(dangerGroup, QStringLiteral("Forget This Device"), RowTone::Destructive,
               [safeWin, safeBe, path, name, nav = ctx.navigate]() {
                 showDestructiveConfirmDialog(
                     safeWin, IconId::Trash,
                     QStringLiteral("Forget %1?").arg(name.isEmpty() ? QStringLiteral("device") : name),
                     QStringLiteral("This device will be unpaired and removed from My Devices."),
                     QStringLiteral("Forget"),
                     [safeBe, path, nav]() {
                       if (safeBe) safeBe->removeBluetoothDevice(path);
                       nav(QStringLiteral("bluetooth"), {});
                     });
               },
               IconId::Trash);

  QPointer<Label> safeBatLbl(batLbl);
  QPointer<SwitchRow> safeTrustSw(trustSw);
  QObject::connect(btb, &BluetoothBridge::btDeviceInfoReady, ctx.pageScope,
                   [mac, safeBatLbl, safeTrustSw](const QString& gotMac, const lerp::core::BluetoothDeviceInfo& info) {
                     if (gotMac != mac) return;
                     if (safeTrustSw) safeTrustSw->setChecked(info.trusted);
                     if (safeBatLbl && info.battery >= 0) safeBatLbl->setText(QStringLiteral("%1%").arg(info.battery));
                   });
  if (!mac.isEmpty()) btb->refreshBtInfo(mac);
}

// Network & Firewall Page
void buildNetworkPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();
  auto* fw = ctx.backend->firewall();
  QPointer<NetworkBridge> safeNm(nm);
  QPointer<FirewallBridge> safeFw(fw);
  QPointer<SettingsBackend> safeBe(ctx.backend);

  auto suggestedWiredIface = std::make_shared<QString>();
  auto* addProfileBtn = makeActionButton(
      QStringLiteral("Add Profile…"), ButtonVariant::Utility,
      [ctx, suggestedWiredIface]() mutable {
        showAddWiredProfileDialog(ctx, *suggestedWiredIface);
      },
      Tokens::ControlSize::Sm);
  auto* refBtn = makeActionButton(QStringLiteral("Refresh"), ButtonVariant::Utility,
                                  [safeNm]() {
                                    if (safeNm) safeNm->refreshServices();
                                  },
                                  Tokens::ControlSize::Sm);
  auto* svcHeaderSuffix = lerp::kit::ui::HStack()
                              .align(FlexAlign::Center)
                              .spacing(Tokens::Space::Sm)
                              .children(
                                  lerp::kit::ui::Child(addProfileBtn, 0.0),
                                  lerp::kit::ui::Child(refBtn, 0.0))
                              .get();

  auto* svcGroup = makeGroup(root, QStringLiteral("Network Services"), svcHeaderSuffix);
  addLoadingRow(svcGroup, QStringLiteral("Loading network interfaces…"));

  auto* proxyGroup = makeGroup(root, QStringLiteral("Proxy"));
  const QVariantMap proxyInfo = ctx.backend->globalProxyStatus();
  const QString proxyMode = proxyInfo.value(QStringLiteral("mode"), QStringLiteral("none"))
                                .toString().trimmed().toLower();
  const QString proxySummary = (proxyMode == QLatin1String("auto"))
      ? QStringLiteral("Automatic")
      : (proxyMode == QLatin1String("manual") ? QStringLiteral("Manual") : QStringLiteral("Off"));
  addNavRow(proxyGroup, QStringLiteral("Network Proxy"),
            QStringLiteral("Configure automatic PAC or manual HTTP, HTTPS, and SOCKS proxies"),
            proxySummary, IconId::Globe,
            [nav = ctx.navigate]() { nav(QStringLiteral("network-proxy"), {}); });

  auto* fwGroup = makeGroup(root, QStringLiteral("Firewall"));
  auto fwBackend = std::make_shared<QString>(QStringLiteral("none"));
  auto* fwEnableRow = addSwitchRow(
      fwGroup, QStringLiteral("System Firewall"),
      QStringLiteral("Checking firewall status…"), false,
      [safeFw, fwBackend](bool on) {
        if (safeFw && *fwBackend != QLatin1String("none")) {
          safeFw->setFirewallEnabled(*fwBackend, on);
        }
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

  QPointer<SwitchRow> safeFwEnable(fwEnableRow);
  QPointer<InlineMessage> safeFwMissing(fwMissingMsg);
  QPointer<PreferencesGroup> safeFwOpts(fwOptsGroup);
  QPointer<SwitchRow> safeFwBlock(fwBlockRow);
  QPointer<SwitchRow> safeFwStealth(fwStealthRow);
  QPointer<SwitchRow> safeFwLog(fwLogRow);

  auto applyFwOpts = [safeFw, fwBackend, safeFwBlock, safeFwStealth, safeFwLog]() {
    if (safeFw && *fwBackend != QLatin1String("none") &&
        safeFwBlock && safeFwStealth && safeFwLog) {
      safeFw->setFirewallOptions(*fwBackend, safeFwBlock->isChecked(),
                                 safeFwStealth->isChecked(), safeFwLog->isChecked());
    }
  };
  fwBlockRow->setOnToggled([applyFwOpts](bool) { applyFwOpts(); });
  fwStealthRow->setOnToggled([applyFwOpts](bool) { applyFwOpts(); });
  fwLogRow->setOnToggled([applyFwOpts](bool) { applyFwOpts(); });

  auto* radioGroup = makeGroup(root, QStringLiteral("Airplane Mode"));
  auto* airRow = addSwitchRow(radioGroup, QStringLiteral("Airplane mode"),
                              QStringLiteral("Disable all wireless radios (Wi-Fi and Bluetooth)"), false,
                              [safeBe, safeNm](bool on) {
                                if (safeNm) safeNm->setWifiEnabled(!on);
                                if (safeBe) safeBe->setBluetoothPowered(!on);
                              },
                              IconId::Globe);
  QPointer<SwitchRow> safeAirRow(airRow);
  auto wifiOn = std::make_shared<bool>(false);
  auto syncAirplane = [safeAirRow, safeBe, wifiOn]() {
    SwitchRow* row = safeAirRow.data();
    SettingsBackend* b = safeBe.data();
    if (!row || !b) return;
    row->setChecked(!*wifiOn && !b->bluetoothState().powered);
  };
  QObject::connect(nm, &NetworkBridge::wifiStateInfoReady, ctx.pageScope,
                   [wifiOn, syncAirplane](const lerp::core::WifiStateInfo& st) {
                     *wifiOn = st.enabled;
                     syncAirplane();
                   });
  QObject::connect(ctx.backend, &SettingsBackend::bluetoothReady, ctx.pageScope,
                   [syncAirplane]() { syncAirplane(); });

  QPointer<PreferencesGroup> safeSvcGroup(svcGroup);
  QObject::connect(nm, &NetworkBridge::servicesInfoReady, ctx.pageScope,
                   [safeSvcGroup, safeNm, suggestedWiredIface](
                       const QVector<lerp::core::NetworkServiceInfo>& svcs) {
                     if (!safeSvcGroup) return;
                     safeSvcGroup->clearRows();
                     suggestedWiredIface->clear();
                     if (svcs.isEmpty()) {
                       addEmptyStatusRow(safeSvcGroup, IconId::Globe, QStringLiteral("No wired network services detected"));
                       return;
                     }
                     for (const lerp::core::NetworkServiceInfo& s : svcs) {
                       const QString& name = s.name;
                       const QString& dev = s.device;
                       const QString& uuid = s.uuid;
                       const QString type = s.type.isEmpty() ? QStringLiteral("network") : s.type;
                       const QString& ip = s.ip;
                       const bool active = s.active || s.state == QLatin1String("activated");

                       if (suggestedWiredIface->isEmpty() && !dev.isEmpty() &&
                           !type.contains(QStringLiteral("wifi"), Qt::CaseInsensitive) &&
                           NetworkBridge::isValidIfname(dev)) {
                         *suggestedWiredIface = dev;
                       }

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
                                                                  [safeNm, id = uuid.isEmpty() ? name : uuid, active]() {
                                                                    if (safeNm) safeNm->activateConnection(id, !active);
                                                                  },
                                                                  Tokens::ControlSize::Sm),
                                                 0.0))
                                         .get();
                       const QString sub = ip.isEmpty()
                           ? QStringLiteral("%1 · %2").arg(type, active ? QStringLiteral("Connected") : QStringLiteral("Disconnected"))
                           : QStringLiteral("%1 · %2").arg(type, ip);
                       const IconId ic = type.contains(QStringLiteral("wifi"), Qt::CaseInsensitive) ? IconId::Wifi : IconId::Globe;
                       addActionRow(safeSvcGroup, !name.isEmpty() ? name : (!dev.isEmpty() ? dev : QStringLiteral("Interface")),
                                    sub, right, ic);
                     }
                   });

  QObject::connect(fw, &FirewallBridge::firewallReady, ctx.pageScope,
                   [fwBackend, safeFwEnable, safeFwMissing, safeFwOpts,
                    safeFwBlock, safeFwStealth, safeFwLog](const QVariantMap& info) {
                     if (!safeFwEnable || !safeFwMissing || !safeFwOpts ||
                         !safeFwBlock || !safeFwStealth || !safeFwLog) {
                       return;
                     }
                     const QString be = info.value(QStringLiteral("backend"), QStringLiteral("none")).toString();
                     *fwBackend = be;
                     const bool hasBe = !be.isEmpty() && be != QLatin1String("none");
                     const bool active = hasBe && info.value(QStringLiteral("active")).toBool();
                     safeFwEnable->setEnabled(hasBe);
                     safeFwEnable->setChecked(active);
                     safeFwEnable->setSubtitle(hasBe
                                                   ? QStringLiteral("Managed via %1 · %2")
                                                         .arg(be.toUpper(), active ? QStringLiteral("Active") : QStringLiteral("Inactive"))
                                                   : QStringLiteral("No supported firewall backend installed"));
                     safeFwMissing->setRevealed(!hasBe);
                     safeFwOpts->setVisibleInLayout(hasBe);

                     safeFwBlock->setChecked(info.value(QStringLiteral("blockAll")).toBool());
                     safeFwStealth->setChecked(info.value(QStringLiteral("stealth")).toBool());
                     safeFwLog->setChecked(info.value(QStringLiteral("logging")).toBool());
                     for (SwitchRow* r : {safeFwBlock.data(), safeFwStealth.data(), safeFwLog.data()}) {
                       if (r) r->setEnabled(active);
                     }
                   });

  nm->refreshServices();
  nm->refreshWifiState();
  ctx.backend->refreshBluetooth();
  fw->refreshFirewall();
}

// Network Proxy Sub-Page
void buildNetworkProxyPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  QPointer<SettingsBackend> safeBe(be);
  QPointer<Window> safeWin(ctx.win);
  QPointer<QObject> scope(ctx.pageScope);

  const QVariantMap st = be->globalProxyStatus();
  const bool gioAvailable = st.value(QStringLiteral("available"), true).toBool();
  const bool initialEnabled = st.value(QStringLiteral("enabled")).toBool();
  const QString initialMode = st.value(QStringLiteral("mode"), QStringLiteral("none"))
                                  .toString().trimmed().toLower();
  const int initialModeIdx = (initialMode == QLatin1String("manual")) ? 1 : 0;

  if (!gioAvailable) {
    root->addChild(lerp::kit::ui::InlineMessage(
                       QStringLiteral("GSettings (GIO) is unavailable on this system; global proxy changes cannot be persisted."))
                       .tone(MessageTone::Warning)
                       .title(QStringLiteral("Proxy Backend Unavailable"))
                       .get(),
                   0.0);
  }

  auto* topGroup = makeGroup(root);
  auto* enableRow = addSwitchRow(
      topGroup, QStringLiteral("Network Proxy"), QStringLiteral("Off"),
      initialEnabled, {}, IconId::Globe);
  auto* modeRow = addComboRow(
      topGroup, QStringLiteral("Configuration"),
      QStringLiteral("Select automatic PAC or manual proxy servers"),
      {QStringLiteral("Automatic"), QStringLiteral("Manual")},
      initialModeIdx, {});

  auto* autoSection = lerp::kit::ui::VStack().spacing(Tokens::Space::Sm).get();
  auto* autoGroup = makeGroup(autoSection, QStringLiteral("Automatic"));
  EntryRow* pacUrlRow = nullptr;
  autoGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("Configuration URL"))
                        .placeholder(QStringLiteral("https://proxy.example.com/proxy.pac"))
                        .text(st.value(QStringLiteral("pacUrl")).toString())
                        .ref(pacUrlRow)
                        .get());
  autoSection->addChild(
      lerp::kit::ui::Text(
          QStringLiteral("Applications that support Proxy Auto-Configuration will fetch routing rules from this PAC URL."))
          .fontSize(Tokens::Type::Caption)
          .color(ColorRole::TextMuted)
          .wrap(true)
          .get(),
      0.0);
  root->addChild(autoSection, 0.0);

  auto* manualGroup = makeGroup(root, QStringLiteral("Manual"));
  EntryRow* httpHostRow = nullptr;
  EntryRow* httpPortRow = nullptr;
  EntryRow* httpsHostRow = nullptr;
  EntryRow* httpsPortRow = nullptr;
  EntryRow* socksHostRow = nullptr;
  EntryRow* socksPortRow = nullptr;

  auto initialPortText = [&st](const QString& key, int fallback) {
    const int port = std::clamp(st.value(key, fallback).toInt(), 0, 65535);
    return port > 0 ? QString::number(port) : QString();
  };

  manualGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("HTTP Proxy"))
                          .placeholder(QStringLiteral("proxy.example.com"))
                          .text(st.value(QStringLiteral("httpHost")).toString())
                          .ref(httpHostRow)
                          .get());
  manualGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("HTTP Port"))
                          .placeholder(QStringLiteral("8080"))
                          .text(initialPortText(QStringLiteral("httpPort"), 8080))
                          .ref(httpPortRow)
                          .get());
  manualGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("HTTPS Proxy"))
                          .placeholder(QStringLiteral("proxy.example.com"))
                          .text(st.value(QStringLiteral("httpsHost")).toString())
                          .ref(httpsHostRow)
                          .get());
  manualGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("HTTPS Port"))
                          .placeholder(QStringLiteral("8080"))
                          .text(initialPortText(QStringLiteral("httpsPort"), 0))
                          .ref(httpsPortRow)
                          .get());
  manualGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("SOCKS Host"))
                          .placeholder(QStringLiteral("socks.example.com"))
                          .text(st.value(QStringLiteral("socksHost")).toString())
                          .ref(socksHostRow)
                          .get());
  manualGroup->addRow(lerp::kit::ui::EntryRow(QStringLiteral("SOCKS Port"))
                          .placeholder(QStringLiteral("1080"))
                          .text(initialPortText(QStringLiteral("socksPort"), 0))
                          .ref(socksPortRow)
                          .get());

  auto applyAction = makeSpinnerAction(QStringLiteral("Apply Proxy Settings"), {}, ButtonVariant::Primary);
  applyAction.button->setControlHeight(Tokens::ControlSize::Md);
  applyAction.button->setEnabled(gioAvailable);
  root->addChild(lerp::kit::ui::HStack()
                     .justify(FlexJustify::End)
                     .children(lerp::kit::ui::Child(applyAction.container, 0.0))
                     .get(),
                 0.0);

  QPointer<FlexItem> safeRoot(root);
  QPointer<SwitchRow> safeEnable(enableRow);
  QPointer<ComboRow> safeMode(modeRow);
  QPointer<FlexItem> safeAutoSection(autoSection);
  QPointer<PreferencesGroup> safeManualGroup(manualGroup);
  QPointer<EntryRow> safePac(pacUrlRow);
  QPointer<EntryRow> safeHttpHost(httpHostRow);
  QPointer<EntryRow> safeHttpPort(httpPortRow);
  QPointer<EntryRow> safeHttpsHost(httpsHostRow);
  QPointer<EntryRow> safeHttpsPort(httpsPortRow);
  QPointer<EntryRow> safeSocksHost(socksHostRow);
  QPointer<EntryRow> safeSocksPort(socksPortRow);

  auto syncProxyUi = [gioAvailable, safeRoot, safeEnable, safeMode, safeAutoSection,
                      safeManualGroup, safePac, safeHttpHost, safeHttpPort,
                      safeHttpsHost, safeHttpsPort, safeSocksHost, safeSocksPort]() {
    const bool on = safeEnable && safeEnable->isChecked();
    const bool isManual = safeMode && safeMode->selectedIndex() == 1;

    if (safeEnable) safeEnable->setEnabled(gioAvailable);
    if (safeMode) safeMode->setEnabled(gioAvailable && on);

    if (safeEnable) {
      safeEnable->setSubtitle(
          !on ? QStringLiteral("Off")
              : (isManual ? QStringLiteral("Manual proxy configuration")
                          : QStringLiteral("Automatic proxy configuration")));
    }

    if (safeAutoSection) safeAutoSection->setVisibleInLayout(on && !isManual);
    setEntryRowEnabled(safePac, gioAvailable && on && !isManual);
    if (!on || isManual) {
      if (safePac) safePac->setErrorText({});
    }

    if (safeManualGroup) safeManualGroup->setVisibleInLayout(on && isManual);
    const bool manualEditable = gioAvailable && on && isManual;
    setEntryRowEnabled(safeHttpHost, manualEditable);
    setEntryRowEnabled(safeHttpPort, manualEditable);
    setEntryRowEnabled(safeHttpsHost, manualEditable);
    setEntryRowEnabled(safeHttpsPort, manualEditable);
    setEntryRowEnabled(safeSocksHost, manualEditable);
    setEntryRowEnabled(safeSocksPort, manualEditable);
    if (!manualEditable) {
      if (safeHttpPort) safeHttpPort->setErrorText({});
      if (safeHttpsPort) safeHttpsPort->setErrorText({});
      if (safeSocksPort) safeSocksPort->setErrorText({});
    }

    relayoutAncestors(safeRoot);
  };

  enableRow->setOnToggled([syncProxyUi](bool) { syncProxyUi(); });
  modeRow->setOnChanged([syncProxyUi](int) { syncProxyUi(); });
  auto attachClearError = [](EntryRow* row) {
    if (!row) return;
    QPointer<EntryRow> safeRow(row);
    row->setOnTextChanged([safeRow](const QString&) {
      if (!safeRow) return;
      safeRow->setErrorText({});
      relayoutAncestors(safeRow);
    });
  };
  attachClearError(pacUrlRow);
  attachClearError(httpPortRow);
  attachClearError(httpsPortRow);
  attachClearError(socksPortRow);
  syncProxyUi();

  auto busy = std::make_shared<bool>(false);
  applyAction.button->setOnClick(
      [safeBe, safeWin, scope, busy, applyAction, safeEnable, safeMode, safePac,
       safeHttpHost, safeHttpPort, safeHttpsHost, safeHttpsPort, safeSocksHost, safeSocksPort,
       showToast = ctx.showToast]() {
        if (*busy || !safeBe || !safeEnable || !safeMode || !safePac ||
            !safeHttpHost || !safeHttpPort || !safeHttpsHost || !safeHttpsPort ||
            !safeSocksHost || !safeSocksPort) {
          return;
        }
        safePac->setErrorText({});
        safeHttpPort->setErrorText({});
        safeHttpsPort->setErrorText({});
        safeSocksPort->setErrorText({});

        const bool on = safeEnable->isChecked();
        const QString mode = (safeMode->selectedIndex() == 1)
            ? QStringLiteral("manual")
            : QStringLiteral("auto");
        const QString pacUrl = safePac->text().trimmed();
        if (on && mode == QLatin1String("auto") && !pacUrl.isEmpty() &&
            !NetworkBridge::isValidPacUrl(pacUrl)) {
          safePac->setErrorText(QStringLiteral("Enter a valid http:// or https:// PAC URL."));
          relayoutAncestors(safePac);
          return;
        }

        const bool enforceManual = on && mode == QLatin1String("manual");
        auto parsePort = [enforceManual](EntryRow* row, int& outPort) -> bool {
          outPort = 0;
          if (!row) return true;
          const QString raw = row->text().trimmed();
          if (raw.isEmpty()) return true;
          bool ok = false;
          const int parsed = raw.toInt(&ok, 10);
          if (!ok || parsed < 0 || parsed > 65535) {
            if (enforceManual) {
              row->setErrorText(QStringLiteral("Enter a valid port number (0–65535)."));
              relayoutAncestors(row);
              return false;
            }
            return true;
          }
          outPort = parsed;
          return true;
        };

        int httpPort = 0;
        int httpsPort = 0;
        int socksPort = 0;
        if (!parsePort(safeHttpPort, httpPort) ||
            !parsePort(safeHttpsPort, httpsPort) ||
            !parsePort(safeSocksPort, socksPort)) {
          return;
        }

        const QString httpHost = safeHttpHost->text().trimmed();
        const QString httpsHost = safeHttpsHost->text().trimmed();
        const QString socksHost = safeSocksHost->text().trimmed();

        *busy = true;
        applyAction.setBusy(true, QStringLiteral("Applying…"), QStringLiteral("Apply Proxy Settings"));
        safeBe->applyGlobalProxyAsync(
            on, mode, pacUrl, httpHost, httpPort, httpsHost, httpsPort, socksHost, socksPort,
            [scope, safeWin, busy, applyAction, showToast](bool ok, const QString& err) {
              *busy = false;
              if (scope) {
                applyAction.setBusy(false, QStringLiteral("Applying…"), QStringLiteral("Apply Proxy Settings"));
              }
              if (safeWin && showToast) {
                showToast(ok ? QStringLiteral("Proxy settings applied")
                             : (err.isEmpty() ? QStringLiteral("Failed to apply proxy settings") : err));
              }
            });
      });
}

// VPN Page
void buildVpnPage(FlexItem* root, PageContext& ctx) {
  auto* nm = ctx.backend->network();
  QPointer<NetworkBridge> safeNm(nm);
  QPointer<SettingsBackend> safeBe(ctx.backend);
  QPointer<Window> safeWin(ctx.win);
  QPointer<QObject> scope(ctx.pageScope);

  auto importBusy = std::make_shared<bool>(false);
  auto importAction = makeSpinnerAction(QStringLiteral("Import from File…"));

  auto startImport = [safeWin, safeBe, safeNm, scope, importBusy, importAction,
                      showToast = ctx.showToast]() {
    if (*importBusy || !safeWin || !safeBe) return;
    FileChooserSpec spec;
    spec.mode = FileChooserMode::OpenFile;
    spec.title = QStringLiteral("Import VPN Profile");
    spec.acceptLabel = QStringLiteral("Import");
    spec.filters = {
        {QStringLiteral("VPN Profiles (*.ovpn, *.conf)"),
         {QStringLiteral("*.ovpn"), QStringLiteral("*.conf")}},
        {QStringLiteral("OpenVPN (*.ovpn)"), {QStringLiteral("*.ovpn")}},
        {QStringLiteral("WireGuard (*.conf)"), {QStringLiteral("*.conf")}},
    };
    spec.onAccept = [safeWin, safeBe, safeNm, scope, importBusy, importAction, showToast](
                        const QStringList& paths) {
      if (paths.isEmpty() || !safeBe) return;
      const QString filePath = paths.first().trimmed();
      if (filePath.isEmpty()) return;

      const QString ext = QFileInfo(filePath).suffix().toLower();
      const QString vpnType = (ext == QLatin1String("conf"))
          ? QStringLiteral("wireguard")
          : QStringLiteral("openvpn");

      *importBusy = true;
      if (scope) {
        importAction.setBusy(true, QStringLiteral("Importing…"), QStringLiteral("Import from File…"));
      }
      if (safeWin && showToast) showToast(QStringLiteral("Importing VPN profile…"));

      safeBe->importVpnFileAsync(
          vpnType, filePath,
          [safeWin, safeNm, scope, importBusy, importAction, showToast](bool ok, const QString& err) {
            *importBusy = false;
            if (scope) {
              importAction.setBusy(false, QStringLiteral("Importing…"), QStringLiteral("Import from File…"));
            }
            if (ok) {
              if (safeNm) safeNm->refreshVpnList();
              if (safeWin && showToast) showToast(QStringLiteral("VPN profile imported"));
            } else if (safeWin && showToast) {
              showToast(err.isEmpty() ? QStringLiteral("Could not import VPN profile") : err);
            }
          });
    };
    showFileChooser(safeWin, spec);
  };

  importAction.button->setOnClick(startImport);

  auto* emptyCard = makeStatusCard(
      root, IconId::ShieldLock, QStringLiteral("No VPN configurations"),
      QStringLiteral("Import a WireGuard (.conf) or OpenVPN (.ovpn) profile to manage it here."),
      QStringLiteral("Import from File…"), startImport);
  emptyCard->setVisibleInLayout(false);

  auto* vpnGroup = makeGroup(root, QStringLiteral("VPN Configurations"), importAction.container);
  addLoadingRow(vpnGroup, QStringLiteral("Loading VPN profiles…"));

  QPointer<PreferencesGroup> safeVpnGroup(vpnGroup);
  QPointer<Card> safeEmptyCard(emptyCard);

  QObject::connect(
      nm, &NetworkBridge::vpnListReady, ctx.pageScope,
      [safeVpnGroup, safeEmptyCard, safeNm, safeWin, ctx](const QVariantList& vpns) mutable {
        if (!safeVpnGroup || !safeEmptyCard) return;
        safeVpnGroup->clearRows();
        if (vpns.isEmpty()) {
          safeVpnGroup->setVisibleInLayout(false);
          safeEmptyCard->setVisibleInLayout(true);
          return;
        }
        safeVpnGroup->setVisibleInLayout(true);
        safeEmptyCard->setVisibleInLayout(false);
        for (const QVariant& v : vpns) {
          const QVariantMap m = v.toMap();
          const QString name = m.value(QStringLiteral("name")).toString();
          const QString uuid = m.value(QStringLiteral("uuid")).toString();
          const QString type = m.value(QStringLiteral("type")).toString();
          const bool active = m.value(QStringLiteral("active")).toBool();
          const QString id = uuid.isEmpty() ? name : uuid;
          const QString displayName = name.isEmpty() ? id : name;

          auto* right = lerp::kit::ui::HStack()
                            .align(FlexAlign::Center)
                            .spacing(Tokens::Space::Sm)
                            .children(
                                lerp::kit::ui::Switch()
                                    .checked(active)
                                    .onToggled([safeNm, id](bool on) {
                                      if (safeNm) safeNm->activateConnection(id, on);
                                    }),
                                lerp::kit::ui::Child(
                                    makeActionButton(QStringLiteral("Details…"), ButtonVariant::Utility,
                                                     [ctx, id, displayName, type, active]() mutable {
                                                       showVpnDetailsModal(ctx, id, displayName, type, active);
                                                     },
                                                     Tokens::ControlSize::Sm),
                                    0.0),
                                lerp::kit::ui::Child(
                                    makeActionButton(QStringLiteral("Remove"), ButtonVariant::Utility,
                                                     [safeWin, safeNm, id, displayName, showToast = ctx.showToast]() {
                                                       showDestructiveConfirmDialog(
                                                           safeWin, IconId::Trash,
                                                           QStringLiteral("Remove %1?").arg(displayName),
                                                           QStringLiteral("This VPN configuration and its saved credentials will be permanently deleted."),
                                                           QStringLiteral("Remove"),
                                                           [safeWin, safeNm, id, displayName, showToast]() {
                                                             if (safeNm) {
                                                               safeNm->deleteConnection(id);
                                                               if (safeWin && showToast) {
                                                                 showToast(QStringLiteral("Removed %1").arg(displayName));
                                                               }
                                                             }
                                                           });
                                                     },
                                                     Tokens::ControlSize::Sm),
                                    0.0))
                            .get();
          addActionRow(safeVpnGroup, displayName, formatVpnType(type, {}), right, IconId::ShieldLock);
        }
      });

  QObject::connect(nm, &NetworkBridge::networkChanged, ctx.pageScope, [safeNm]() {
    if (safeNm) safeNm->refreshVpnList();
  });
  nm->refreshVpnList();
}

} // namespace lerp::settings
