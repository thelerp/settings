#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "PowerBridge.h"
#include "PrintersBridge.h"

#include <algorithm>
#include <cmath>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

// Battery & Power Page
void buildBatteryPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* pwr = be->power();

  // Battery ProgressBar card (visible only when a battery is installed)
  auto* batBody = new FlexItem(FlexDirection::Column);
  batBody->setSpacing(Tokens::Space::Sm);

  auto* batTop = new FlexItem(FlexDirection::Row);
  batTop->setAlign(FlexAlign::Center);
  auto* batStateLbl = new Label();
  batStateLbl->setText(QStringLiteral("Battery"));
  batStateLbl->setFontSize(Tokens::Type::BodySm);
  batStateLbl->setFontWeight(QFont::Medium);
  batStateLbl->setColorRole(ColorRole::Text);
  batTop->addChild(batStateLbl, 1.0);
  auto* batPctLbl = new Label();
  batPctLbl->setText(QStringLiteral("0%"));
  batPctLbl->setFontSize(Tokens::Type::BodySm);
  batPctLbl->setFontWeight(QFont::Medium);
  batPctLbl->setColorRole(ColorRole::TextSecondary);
  batTop->addChild(batPctLbl, 0.0);
  batBody->addChild(batTop, 0.0);

  auto* batBar = new ProgressBar();
  batBar->setBarHeight(6.0);
  batBar->setFraction(0.0);
  batBody->addChild(batBar, 0.0);

  auto* batCard = makeContentCard(root, batBody);
  batCard->setVisibleInLayout(false);

  // Desktop AC Hero Card (visible when no battery is present)
  auto* acCard = new Card();
  acCard->setIcon(IconId::Zap, ColorRole::TextMuted);
  acCard->setTitle(QStringLiteral("AC Power"));
  acCard->setSubtitle(QStringLiteral("Desktop power supply connected · No battery detected"));
  root->addChild(acCard, 0.0);

  // Power Mode Group
  auto* profGroup = makeGroup(root, QStringLiteral("Power Mode"));

  const std::vector<QString> profLabels = {
      QStringLiteral("Power Saver"), QStringLiteral("Balanced"), QStringLiteral("Performance"),
  };
  const std::vector<QString> profKeys = {
      QStringLiteral("power-saver"), QStringLiteral("balanced"), QStringLiteral("performance"),
  };
  auto* profRow = addComboRow(
      profGroup, QStringLiteral("Power profile"),
      QStringLiteral("Balance performance, acoustics, and power draw"),
      profLabels, 1,
      [pwr, profKeys](int i) {
        if (i >= 0 && i < static_cast<int>(profKeys.size())) {
          pwr->setPowerProfile(profKeys[static_cast<std::size_t>(i)]);
        }
      },
      IconId::Zap);

  addSwitchRow(profGroup, QStringLiteral("Keep awake"),
               QStringLiteral("Prevent idle dimming and automatic sleep"),
               be->getBool(QStringLiteral("power"), QStringLiteral("keepAwake"), false),
               [be](bool on) { be->set(QStringLiteral("power"), QStringLiteral("keepAwake"), on); });

  // Battery-only display group (hidden on desktops without a battery)
  auto* batDisplayGroup = makeGroup(root, QStringLiteral("Battery Indicator"));
  batDisplayGroup->setVisibleInLayout(false);
  addSwitchRow(batDisplayGroup, QStringLiteral("Show battery percentage"),
               QStringLiteral("Display exact percentage beside the battery icon in the menu bar"),
               be->getBool(QStringLiteral("bar"), QStringLiteral("showBatteryPercent"), true),
               [be](bool on) { be->set(QStringLiteral("bar"), QStringLiteral("showBatteryPercent"), on); },
               IconId::Battery);

  // Charge threshold group (hidden unless hardware reports support)
  auto* threshGroup = makeGroup(root, QStringLiteral("Battery Health"));
  threshGroup->setVisibleInLayout(false);
  auto* threshSlider = addNativeSliderRow(
      threshGroup, QStringLiteral("Charge limit"),
      QStringLiteral("Cap maximum battery charge to extend long-term battery health"),
      50, 100, 5, 80, QStringLiteral("%"), 0,
      [pwr](double v) { pwr->setChargeThreshold(static_cast<int>(std::lround(v))); });

  // Game Mode Group
  auto* gameGroup = makeGroup(root, QStringLiteral("Game Mode"));
  addSwitchRow(gameGroup, QStringLiteral("Game mode"),
               QStringLiteral("Reduce compositor overhead and silence background animations"),
               be->getBool(QStringLiteral("system"), QStringLiteral("gamingMode"), false),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("gamingMode"), on); },
               IconId::Gamepad);
  addSwitchRow(gameGroup, QStringLiteral("Automatic game mode"),
               QStringLiteral("Enable Game Mode automatically when a fullscreen game launches"),
               be->getBool(QStringLiteral("system"), QStringLiteral("gamingAuto"), true),
               [be](bool on) { be->set(QStringLiteral("system"), QStringLiteral("gamingAuto"), on); });

  QObject::connect(pwr, &PowerBridge::batteryReady, ctx.pageScope,
                   [batCard, acCard, batStateLbl, batPctLbl, batBar,
                    batDisplayGroup, threshGroup, threshSlider](const QVariantMap& info) {
                     const bool present = info.value(QStringLiteral("present")).toBool();
                     batCard->setVisibleInLayout(present);
                     acCard->setVisibleInLayout(!present);
                     batDisplayGroup->setVisibleInLayout(present);

                     const int limVal = info.value(QStringLiteral("limit"),
                                                   info.value(QStringLiteral("chargeEndThreshold"), -1)).toInt();
                     const QString limPath = info.value(QStringLiteral("limitPath")).toString();
                     const bool threshSup = present && (info.value(QStringLiteral("chargeThresholdSupported")).toBool() ||
                                                        (limVal >= 0 && !limPath.isEmpty()));
                     threshGroup->setVisibleInLayout(threshSup);
                     if (!present) return;

                     const int pct = info.value(QStringLiteral("percent")).toInt();
                     const QString status = info.value(QStringLiteral("status")).toString();
                     batStateLbl->setText(status.isEmpty() ? QStringLiteral("Battery") : status);
                     batPctLbl->setText(QStringLiteral("%1%").arg(pct));
                     batBar->setFraction(std::clamp(pct / 100.0, 0.0, 1.0));
                     batBar->setColorRole(pct <= 20 ? ColorRole::Danger : ColorRole::Accent);

                     if (threshSup) {
                       threshSlider->setValue(std::clamp(limVal > 0 ? limVal : 80, 50, 100));
                     }
                   });

  QObject::connect(pwr, &PowerBridge::powerProfileReady, ctx.pageScope,
                   [profRow, profKeys](const QVariantMap& info) {
                     const bool avail = info.value(QStringLiteral("available")).toBool();
                     profRow->comboBox()->setEnabled(avail);
                     profRow->setEnabled(avail);
                     profRow->setSubtitle(avail
                                              ? QStringLiteral("Balance performance, acoustics, and power draw")
                                              : QStringLiteral("Install power-profiles-daemon to switch system profiles"));
                     const QString active = info.value(QStringLiteral("activeProfile"),
                                                       info.value(QStringLiteral("active"), QStringLiteral("balanced")))
                                                .toString();
                     for (int i = 0; i < static_cast<int>(profKeys.size()); ++i) {
                       if (profKeys[static_cast<std::size_t>(i)] == active) {
                         profRow->setSelectedIndex(i);
                         break;
                       }
                     }
                   });

  pwr->refreshBattery();
  pwr->refreshPowerProfile();
}

// Keyboard Page
void buildKeyboardPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Typing & Repeat"));
  addNativeSliderRow(
      g1, QStringLiteral("Key repeat rate"),
      QStringLiteral("Characters per second when holding a key"),
      15, 80, 5, be->getInt(QStringLiteral("input"), QStringLiteral("kbRepeatRate"), 35),
      QStringLiteral("/s"), 0,
      [be](double v) {
        const int iv = static_cast<int>(std::lround(v));
        be->set(QStringLiteral("input"), QStringLiteral("kbRepeatRate"), iv);
        be->hyprCommandThrottled(QStringLiteral("repeat_rate"), QStringLiteral("keyword input:repeat_rate %1").arg(iv));
      },
      IconId::Keyboard);
  addNativeSliderRow(
      g1, QStringLiteral("Delay until repeat"),
      QStringLiteral("Milliseconds before held keys start repeating"),
      150, 700, 25, be->getInt(QStringLiteral("input"), QStringLiteral("kbRepeatDelay"), 250),
      QStringLiteral("ms"), 0,
      [be](double v) {
        const int iv = static_cast<int>(std::lround(v));
        be->set(QStringLiteral("input"), QStringLiteral("kbRepeatDelay"), iv);
        be->hyprCommandThrottled(QStringLiteral("repeat_delay"), QStringLiteral("keyword input:repeat_delay %1").arg(iv));
      });

  auto* g2 = makeGroup(root, QStringLiteral("Input Sources"));
  const std::vector<QString> layoutLabels = {
      QStringLiteral("US English (us)"), QStringLiteral("US + Arabic (us,ara)"),
      QStringLiteral("US + French (us,fr)"), QStringLiteral("US + German (us,de)"),
      QStringLiteral("US + Spanish (us,es)"), QStringLiteral("US + Russian (us,ru)"),
  };
  const std::vector<QString> layoutVals = {
      QStringLiteral("us"), QStringLiteral("us,ara"), QStringLiteral("us,fr"),
      QStringLiteral("us,de"), QStringLiteral("us,es"), QStringLiteral("us,ru"),
  };
  const QString curLayout = be->getString(QStringLiteral("input"), QStringLiteral("kbLayout"), QStringLiteral("us"));
  int lIdx = 0;
  for (int i = 0; i < static_cast<int>(layoutVals.size()); ++i) {
    if (layoutVals[static_cast<std::size_t>(i)] == curLayout) lIdx = i;
  }
  addComboRow(g2, QStringLiteral("Keyboard layouts"),
              QStringLiteral("XKB layouts cycled with Alt+Shift"), layoutLabels, lIdx,
              [be, layoutVals](int i) {
                if (i < 0 || i >= static_cast<int>(layoutVals.size())) return;
                const QString v = layoutVals[static_cast<std::size_t>(i)];
                be->set(QStringLiteral("input"), QStringLiteral("kbLayout"), v);
                be->hyprCommand(QStringLiteral("keyword input:kb_layout %1").arg(v));
              },
              IconId::Globe);

  const QString kbOpt = be->getString(QStringLiteral("input"), QStringLiteral("kbOptions"),
                                      QStringLiteral("grp:alt_shift_toggle"));
  if (kbOpt == QLatin1String("grp:alt_shift_toggle")) {
    auto* sc = new ShortcutLabel();
    sc->setShortcut(QStringLiteral("Alt+Shift"));
    addActionRow(g2, QStringLiteral("Layout switch shortcut"), kbOpt, sc);
  } else {
    addValueRow(g2, QStringLiteral("Layout switch shortcut"), kbOpt);
  }
}

// Mouse Page
void buildMousePage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Pointer"));
  addNativeSliderRow(
      g1, QStringLiteral("Tracking speed"),
      QStringLiteral("Pointer sensitivity across displays"),
      -1.0, 1.0, 0.1, be->getDouble(QStringLiteral("input"), QStringLiteral("mouseSens"), 0.0),
      {}, 1,
      [be](double v) {
        be->set(QStringLiteral("input"), QStringLiteral("mouseSens"), v);
        be->hyprCommandThrottled(QStringLiteral("sensitivity"), QStringLiteral("keyword input:sensitivity %1").arg(v, 0, 'f', 2));
      },
      IconId::Mouse);
  addSwitchRow(g1, QStringLiteral("Natural scrolling"),
               QStringLiteral("Content tracks finger and wheel direction"),
               be->getBool(QStringLiteral("input"), QStringLiteral("mouseNatural"), false),
               [be](bool on) {
                 be->set(QStringLiteral("input"), QStringLiteral("mouseNatural"), on);
                 be->hyprCommand(QStringLiteral("keyword input:natural_scroll %1").arg(on ? 1 : 0));
               });
}

// Trackpad Page
void buildTrackpadPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Point & Click"));
  addSwitchRow(g1, QStringLiteral("Tap to click"),
               QStringLiteral("Tap with one finger to click"),
               be->getBool(QStringLiteral("input"), QStringLiteral("tpTap"), true),
               [be](bool on) {
                 be->set(QStringLiteral("input"), QStringLiteral("tpTap"), on);
                 be->hyprCommand(QStringLiteral("keyword input:touchpad:tap-to-click %1").arg(on ? 1 : 0));
               },
               IconId::Trackpad);
  addSwitchRow(g1, QStringLiteral("Tap and drag"),
               QStringLiteral("Double-tap and hold to drag items"),
               be->getBool(QStringLiteral("input"), QStringLiteral("tpTapAndDrag"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpTapAndDrag"), on); });
  addSwitchRow(g1, QStringLiteral("Two-finger secondary click"),
               QStringLiteral("Press with two fingers for right-click"),
               be->getBool(QStringLiteral("input"), QStringLiteral("tpClickfinger"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpClickfinger"), on); });
  addSwitchRow(g1, QStringLiteral("Three-finger drag"),
               QStringLiteral("Move windows and selections with three fingers"),
               be->getBool(QStringLiteral("input"), QStringLiteral("tpThreeFingerDrag"), false),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpThreeFingerDrag"), on); });

  auto* g2 = makeGroup(root, QStringLiteral("Scroll & Palm Rejection"));
  addSwitchRow(g2, QStringLiteral("Natural scrolling"),
               QStringLiteral("Content tracks finger movement"),
               be->getBool(QStringLiteral("input"), QStringLiteral("tpNatural"), true),
               [be](bool on) {
                 be->set(QStringLiteral("input"), QStringLiteral("tpNatural"), on);
                 be->hyprCommand(QStringLiteral("keyword input:touchpad:natural_scroll %1").arg(on ? 1 : 0));
               });
  addNativeSliderRow(
      g2, QStringLiteral("Scroll speed"), {}, 0.2, 2.0, 0.1,
      be->getDouble(QStringLiteral("input"), QStringLiteral("tpScroll"), 0.7), QStringLiteral("×"), 1,
      [be](double v) {
        be->set(QStringLiteral("input"), QStringLiteral("tpScroll"), v);
        be->hyprCommandThrottled(QStringLiteral("scroll_factor"), QStringLiteral("keyword input:touchpad:scroll_factor %1").arg(v, 0, 'f', 2));
      });
  addSwitchRow(g2, QStringLiteral("Disable while typing"),
               QStringLiteral("Ignore accidental palm brushes while typing"),
               be->getBool(QStringLiteral("input"), QStringLiteral("tpDwt"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpDwt"), on); });
  addSwitchRow(g2, QStringLiteral("Disable when external mouse connected"), {},
               be->getBool(QStringLiteral("input"), QStringLiteral("tpDisableOnMouse"), false),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpDisableOnMouse"), on); });

  auto* g3 = makeGroup(root, QStringLiteral("Multi-Touch Gestures"));
  addSwitchRow(g3, QStringLiteral("Swipe between workspaces"), {},
               be->getBool(QStringLiteral("input"), QStringLiteral("tpGestureSpaces"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpGestureSpaces"), on); });
  addSwitchRow(g3, QStringLiteral("Mission Control overview"), {},
               be->getBool(QStringLiteral("input"), QStringLiteral("tpGestureMissionControl"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpGestureMissionControl"), on); });
  addSwitchRow(g3, QStringLiteral("App switcher gesture"), {},
               be->getBool(QStringLiteral("input"), QStringLiteral("tpGestureSwitcher"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpGestureSwitcher"), on); });
  addSwitchRow(g3, QStringLiteral("Show desktop pinch"), {},
               be->getBool(QStringLiteral("input"), QStringLiteral("tpGestureShowDesktop"), true),
               [be](bool on) { be->set(QStringLiteral("input"), QStringLiteral("tpGestureShowDesktop"), on); });
}

// Printers & Scanners Page
void buildPrintersPage(FlexItem* root, PageContext& ctx) {
  auto* pr = ctx.backend->printers();

  auto* g1 = makeGroup(root, QStringLiteral("Printers"));
  addLoadingRow(g1, QStringLiteral("Checking CUPS print queues…"));

  auto* g2 = makeGroup(root, QStringLiteral("Paper & Defaults"));
  const std::vector<QString> papers = {QStringLiteral("A4"), QStringLiteral("Letter"), QStringLiteral("Legal"), QStringLiteral("A5")};
  auto* paperCombo = addComboRow(g2, QStringLiteral("Default paper size"),
                                 QStringLiteral("Saved to ~/.cups/lpoptions for local print jobs"), papers, 0,
                                 [pr, papers](int idx) {
                                   if (idx >= 0 && idx < static_cast<int>(papers.size())) {
                                     pr->setPaperSize(papers[static_cast<std::size_t>(idx)]);
                                   }
                                 },
                                 IconId::Printer);

  auto* g3 = makeGroup(root, QStringLiteral("Scanners"));
  auto scanAction = makeSpinnerAction(QStringLiteral("Scan"));
  addActionRow(g3, QStringLiteral("Discover Scanners"),
               QStringLiteral("Probe local USB and network SANE scanners"), scanAction.container, IconId::Search);

  auto* scannersFoundGroup = makeGroup(root, QStringLiteral("Detected Scanners"));
  scannersFoundGroup->setVisibleInLayout(false);

  auto userScannedPtr = std::make_shared<bool>(false);
  scanAction.button->setOnClick([pr, scanAction, userScannedPtr]() {
    *userScannedPtr = true;
    scanAction.setBusy(true, QStringLiteral("Scanning…"), QStringLiteral("Scan"));
    pr->refreshScanners();
  });

  QObject::connect(pr, &PrintersBridge::scanningChanged, ctx.pageScope, [pr, scanAction]() {
    scanAction.setBusy(pr->scanning(), QStringLiteral("Scanning…"), QStringLiteral("Scan"));
  });

  QObject::connect(pr, &PrintersBridge::scannersChanged, ctx.pageScope,
                   [pr, scannersFoundGroup, userScannedPtr, toast = ctx.showToast]() {
                     scannersFoundGroup->clearRows();
                     const QVariantList list = pr->scanners();
                     const bool explicitScan = std::exchange(*userScannedPtr, false);
                     if (list.isEmpty()) {
                       scannersFoundGroup->setVisibleInLayout(false);
                       if (explicitScan && toast) toast(QStringLiteral("No SANE scanners detected"));
                       return;
                     }
                     scannersFoundGroup->setVisibleInLayout(true);
                     for (const QVariant& v : list) {
                       const QVariantMap sc = v.toMap();
                       const QString model = sc.value(QStringLiteral("name"),
                                                      sc.value(QStringLiteral("model"), QStringLiteral("Scanner"))).toString();
                       const QString uri = sc.value(QStringLiteral("device"), sc.value(QStringLiteral("vendor"))).toString();
                       addValueRow(scannersFoundGroup, model, uri);
                     }
                   });

  QObject::connect(pr, &PrintersBridge::statusReady, ctx.pageScope, [g1, pr, paperCombo, papers](const QVariantMap& st) {
    const QString ps = st.value(QStringLiteral("paperSize")).toString();
    if (!ps.isEmpty()) {
      for (int i = 0; i < static_cast<int>(papers.size()); ++i) {
        if (papers[static_cast<std::size_t>(i)].compare(ps, Qt::CaseInsensitive) == 0) {
          paperCombo->setSelectedIndex(i);
          break;
        }
      }
    }

    g1->clearRows();
    const QVariantList queues = st.contains(QStringLiteral("queues"))
        ? st.value(QStringLiteral("queues")).toList()
        : st.value(QStringLiteral("printers")).toList();
    const QString defPrinter = st.value(QStringLiteral("defaultPrinter")).toString();
    const bool cupsOk = st.value(QStringLiteral("cupsAvailable"),
                                 st.value(QStringLiteral("cupsRunning"), false)).toBool();
    if (queues.isEmpty()) {
      addEmptyStatusRow(g1, IconId::Printer, QStringLiteral("No Printers Installed"),
                        cupsOk ? QStringLiteral("CUPS print service is running and ready.")
                               : QStringLiteral("CUPS print service is not running."));
      return;
    }
    for (const QVariant& v : queues) {
      const QVariantMap q = v.toMap();
      const QString name = q.value(QStringLiteral("name")).toString();
      const bool isDef = q.value(QStringLiteral("isDefault")).toBool() || (!defPrinter.isEmpty() && name == defPrinter);
      const QString state = q.value(QStringLiteral("status"),
                                    q.value(QStringLiteral("stateText"), QStringLiteral("Idle"))).toString();
      auto* right = new FlexItem(FlexDirection::Row);
      right->setAlign(FlexAlign::Center);
      right->setSpacing(Tokens::Space::Sm);
      if (isDef) {
        right->addChild(makeStatusPill(QStringLiteral("Default"), ColorRole::AccentSubtle, ColorRole::Accent), 0.0);
      } else {
        right->addChild(makeActionButton(QStringLiteral("Set Default"), ButtonVariant::Utility,
                                         [pr, name]() { pr->setDefaultPrinter(name); },
                                         Tokens::ControlSize::Sm),
                        0.0);
      }
      addActionRow(g1, name, state, right, IconId::Printer);
    }
  });
  pr->refreshStatus();
}

} // namespace lerp::settings
