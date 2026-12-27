#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "PowerBridge.h"
#include "PrintersBridge.h"
#include "SystemInfo.h"
#include "SystemTypes.hpp"

#include <lerp/kit/UI.hpp>

#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

struct XkbLayoutEntry {
  QString code;
  QString description;
};

QStringList parseKbLayouts(const QString& raw) {
  QStringList out;
  const QStringList parts = raw.split(QLatin1Char(','), Qt::SkipEmptyParts);
  for (const QString& part : parts) {
    const QString code = part.trimmed();
    if (!code.isEmpty() && !out.contains(code, Qt::CaseInsensitive)) {
      out.append(code);
    }
  }
  if (out.isEmpty()) out.append(QStringLiteral("us"));
  return out;
}

QString extractKbOptionByPrefix(const QString& raw, QLatin1StringView prefix) {
  const QStringList parts = raw.split(QLatin1Char(','), Qt::SkipEmptyParts);
  for (const QString& part : parts) {
    const QString tok = part.trimmed();
    if (tok.startsWith(prefix)) return tok;
  }
  return {};
}

QString replaceKbOptionByPrefix(const QString& raw, QLatin1StringView prefix, const QString& replacement) {
  QStringList kept;
  const QStringList parts = raw.split(QLatin1Char(','), Qt::SkipEmptyParts);
  for (const QString& part : parts) {
    const QString tok = part.trimmed();
    if (!tok.isEmpty() && !tok.startsWith(prefix)) {
      kept.append(tok);
    }
  }
  const QString clean = replacement.trimmed();
  if (!clean.isEmpty()) kept.append(clean);
  return kept.join(QLatin1Char(','));
}

QString sanitizePrinterQueueName(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  for (const QChar ch : raw.trimmed()) {
    if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-') || ch == QLatin1Char('.')) {
      out.append(ch);
    } else if (ch.isSpace() && !out.isEmpty() && out.back() != QLatin1Char('_')) {
      out.append(QLatin1Char('_'));
    }
  }
  while (out.startsWith(QLatin1Char('.')) || out.startsWith(QLatin1Char('_'))) out.remove(0, 1);
  while (out.endsWith(QLatin1Char('_'))) out.chop(1);
  if (out.size() > 64) out.truncate(64);
  return out;
}

} // namespace

// Battery & Power Page
void buildBatteryPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* pwr = be->power();
  auto& sys = be->settings().system();

  // Battery ProgressBar card (visible only when a battery is installed)
  Label* batStateLbl = nullptr;
  Label* batPctLbl = nullptr;
  ProgressBar* batBar = nullptr;
  auto* batBody = lerp::kit::ui::VStack()
                      .spacing(Tokens::Space::Sm)
                      .children(
                          lerp::kit::ui::HStack()
                              .align(FlexAlign::Center)
                              .children(
                                  lerp::kit::ui::Text(QStringLiteral("Battery"))
                                      .font(Tokens::Type::BodySm, QFont::Medium)
                                      .color(ColorRole::Text)
                                      .ref(batStateLbl)
                                      .grow(1.0),
                                  lerp::kit::ui::Text(QStringLiteral("0%"))
                                      .font(Tokens::Type::BodySm, QFont::Medium)
                                      .color(ColorRole::TextSecondary)
                                      .ref(batPctLbl)),
                          lerp::kit::ui::ProgressBar(0.0)
                              .barHeight(Tokens::Radius::Sm)
                              .ref(batBar))
                      .get();

  auto* batCard = makeContentCard(root, batBody);
  batCard->setVisibleInLayout(false);

  // Desktop AC Hero Card (visible when no battery is present)
  auto* acCard = lerp::kit::ui::Card(QStringLiteral("AC Power"))
                     .icon(IconId::Zap, ColorRole::TextMuted)
                     .subtitle(QStringLiteral("Desktop power supply connected · No battery detected"))
                     .get();
  root->addChild(acCard, 0.0);

  auto* profGroup = makeGroup(root, QStringLiteral("Power Mode"));

  const std::vector<QString> profLabels = {
      QStringLiteral("Power Saver"), QStringLiteral("Balanced"), QStringLiteral("Performance"),
  };
  const std::vector<QString> profKeys = {
      QStringLiteral("power-saver"), QStringLiteral("balanced"), QStringLiteral("performance"),
  };
  QPointer<PowerBridge> safePwr(pwr);
  auto* profRow = addComboRow(
      profGroup, QStringLiteral("Power profile"),
      QStringLiteral("Balance performance, acoustics, and power draw"),
      profLabels, 1,
      [safePwr, profKeys](int i) {
        if (safePwr && i >= 0 && i < static_cast<int>(profKeys.size())) {
          safePwr->setPowerProfile(profKeys[static_cast<std::size_t>(i)]);
        }
      },
      IconId::Zap);

  profGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Keep awake"))
          .subtitle(QStringLiteral("Prevent idle dimming and automatic sleep"))
          .bindChecked(SettingsCore::bind(be->settings().power().keepAwake, ctx.pageScope))
          .get());

  auto* generalGroup = makeGroup(root, QStringLiteral("General"));
  const std::vector<QString> pwrBtnLabels = {
      QStringLiteral("Suspend"), QStringLiteral("Power Off"), QStringLiteral("Nothing"),
  };
  const std::vector<QString> pwrBtnKeys = {
      QStringLiteral("suspend"), QStringLiteral("poweroff"), QStringLiteral("nothing"),
  };
  auto pwrBtnIndexFor = [&pwrBtnKeys](const QString& key) {
    for (int i = 0; i < static_cast<int>(pwrBtnKeys.size()); ++i) {
      if (pwrBtnKeys[static_cast<std::size_t>(i)].compare(key.trimmed(), Qt::CaseInsensitive) == 0) {
        return i;
      }
    }
    return 0;
  };
  QPointer<SettingsBackend> safeBe(be);
  auto* pwrBtnRow = addComboRow(
      generalGroup, QStringLiteral("Power Button Behavior"),
      QStringLiteral("Action performed when pressing the hardware power button"),
      pwrBtnLabels, pwrBtnIndexFor(sys.powerButtonAction.get()),
      [safeBe, pwrBtnKeys](int i) {
        if (auto* rawBe = safeBe.data(); rawBe && i >= 0 && i < static_cast<int>(pwrBtnKeys.size())) {
          rawBe->settings().system().powerButtonAction.set(pwrBtnKeys[static_cast<std::size_t>(i)]);
        }
      },
      IconId::Power);
  QPointer<ComboRow> safePwrBtnRow(pwrBtnRow);
  sys.powerButtonAction.observe(ctx.pageScope, [safePwrBtnRow, pwrBtnKeys](const QString& val) {
    if (!safePwrBtnRow) return;
    for (int i = 0; i < static_cast<int>(pwrBtnKeys.size()); ++i) {
      if (pwrBtnKeys[static_cast<std::size_t>(i)].compare(val.trimmed(), Qt::CaseInsensitive) == 0) {
        safePwrBtnRow->setSelectedIndex(i);
        break;
      }
    }
  });

  addNavRow(generalGroup, QStringLiteral("Idle & Sleep Timers"),
            QStringLiteral("Configure screen blanking, automatic lock, and sleep delays"), {},
            IconId::Clock, [nav = ctx.navigate]() {
              if (nav) nav(QStringLiteral("lockscreen"), {});
            });

  // Battery-only display group (hidden on desktops without a battery)
  auto* batDisplayGroup = makeGroup(root, QStringLiteral("Battery Indicator"));
  batDisplayGroup->setVisibleInLayout(false);
  batDisplayGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show battery percentage"))
          .subtitle(QStringLiteral("Display exact percentage beside the battery icon in the menu bar"))
          .icon(IconId::Battery, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(be->settings().bar().showBatteryPercent, ctx.pageScope))
          .get());

  // Charge threshold group (hidden unless hardware reports support)
  auto* threshGroup = makeGroup(root, QStringLiteral("Battery Health"));
  threshGroup->setVisibleInLayout(false);
  auto* threshSlider = addNativeSliderRow(
      threshGroup, QStringLiteral("Charge limit"),
      QStringLiteral("Cap maximum battery charge to extend long-term battery health"),
      50, 100, 5, 80, QStringLiteral("%"), 0,
      [safePwr](double v) {
        if (safePwr) safePwr->setChargeThreshold(static_cast<int>(std::lround(v)));
      });

  auto* gameGroup = makeGroup(root, QStringLiteral("Game Mode"));
  gameGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Game mode"))
          .subtitle(QStringLiteral("Reduce compositor overhead and silence background animations"))
          .icon(IconId::Gamepad, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.gamingMode, ctx.pageScope))
          .get());
  gameGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Automatic game mode"))
          .subtitle(QStringLiteral("Enable Game Mode automatically when a fullscreen game launches"))
          .bindChecked(SettingsCore::bind(sys.gamingAuto, ctx.pageScope))
          .get());

  QPointer<Card> safeBatCard(batCard);
  QPointer<Card> safeAcCard(acCard);
  QPointer<Label> safeBatStateLbl(batStateLbl);
  QPointer<Label> safeBatPctLbl(batPctLbl);
  QPointer<ProgressBar> safeBatBar(batBar);
  QPointer<PreferencesGroup> safeBatDisplayGroup(batDisplayGroup);
  QPointer<PreferencesGroup> safeThreshGroup(threshGroup);
  QPointer<SliderRow> safeThreshSlider(threshSlider);
  QPointer<ComboRow> safeProfRow(profRow);

  QObject::connect(pwr, &PowerBridge::batteryStateReady, ctx.pageScope,
                   [safeBatCard, safeAcCard, safeBatStateLbl, safeBatPctLbl, safeBatBar,
                    safeBatDisplayGroup, safeThreshGroup, safeThreshSlider](const lerp::core::BatteryInfo& info) {
                     if (!safeBatCard || !safeAcCard || !safeBatDisplayGroup || !safeThreshGroup) return;
                     const bool present = info.present;
                     safeBatCard->setVisibleInLayout(present);
                     safeAcCard->setVisibleInLayout(!present);
                     safeBatDisplayGroup->setVisibleInLayout(present);

                     const int limVal = info.limit >= 0 ? info.limit : info.chargeEndThreshold;
                     const bool threshSup = present && (info.chargeThresholdSupported ||
                                                        (limVal >= 0 && !info.limitPath.isEmpty()));
                     safeThreshGroup->setVisibleInLayout(threshSup);
                     if (!present) return;

                     const int pct = info.percent;
                     if (safeBatStateLbl) {
                       safeBatStateLbl->setText(info.status.isEmpty() ? QStringLiteral("Battery") : info.status);
                     }
                     if (safeBatPctLbl) safeBatPctLbl->setText(QStringLiteral("%1%").arg(pct));
                     if (safeBatBar) {
                       safeBatBar->setFraction(std::clamp(pct / 100.0, 0.0, 1.0));
                       safeBatBar->setColorRole(pct <= 20 ? ColorRole::Danger : ColorRole::Accent);
                     }
                     if (threshSup && safeThreshSlider) {
                       safeThreshSlider->setValue(std::clamp(limVal > 0 ? limVal : 80, 50, 100));
                     }
                   });

  QObject::connect(pwr, &PowerBridge::powerProfileInfoReady, ctx.pageScope,
                   [safeProfRow, profKeys](const lerp::core::PowerProfileInfo& info) {
                     auto* row = safeProfRow.data();
                     if (!row) return;
                     const bool avail = info.available;
                     row->setEnabled(avail);
                     row->setSubtitle(avail
                                          ? QStringLiteral("Balance performance, acoustics, and power draw")
                                          : QStringLiteral("Install power-profiles-daemon to switch system profiles"));
                     const QString active = info.activeProfile.isEmpty()
                                                ? QStringLiteral("balanced")
                                                : info.activeProfile;
                     for (int i = 0; i < static_cast<int>(profKeys.size()); ++i) {
                       if (profKeys[static_cast<std::size_t>(i)] == active) {
                         row->setSelectedIndex(i);
                         break;
                       }
                     }
                   });

  pwr->refreshBattery();
  pwr->refreshPowerProfile();
}

// Keyboard Page
void buildKeyboardPage(FlexItem* root, PageContext& ctx) {
  auto& inp = ctx.backend->settings().input();
  auto* g1 = makeGroup(root, QStringLiteral("Typing & Repeat"));
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Key repeat rate"))
          .subtitle(QStringLiteral("Characters per second when holding a key"))
          .icon(IconId::Keyboard, ColorRole::TextMuted)
          .range(15, 80)
          .step(5)
          .decimals(0)
          .unitSuffix(QStringLiteral("/s"))
          .sliderWidth(182.0)
          .bindValue(SettingsCore::bindDoubleDebounced(inp.kbRepeatRate, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Delay until repeat"))
          .subtitle(QStringLiteral("Milliseconds before held keys start repeating"))
          .range(150, 700)
          .step(25)
          .decimals(0)
          .unitSuffix(QStringLiteral("ms"))
          .sliderWidth(182.0)
          .bindValue(SettingsCore::bindDoubleDebounced(inp.kbRepeatDelay, ctx.pageScope))
          .get());

  auto* g2 = makeGroup(root, QStringLiteral("Input Sources"));
  std::vector<QString> layoutLabels = {
      QStringLiteral("US English (us)"), QStringLiteral("US + Arabic (us,ara)"),
      QStringLiteral("US + French (us,fr)"), QStringLiteral("US + German (us,de)"),
      QStringLiteral("US + Spanish (us,es)"), QStringLiteral("US + Russian (us,ru)"),
  };
  std::vector<QString> layoutVals = {
      QStringLiteral("us"), QStringLiteral("us,ara"), QStringLiteral("us,fr"),
      QStringLiteral("us,de"), QStringLiteral("us,es"), QStringLiteral("us,ru"),
  };
  const QString curLayout = inp.kbLayout.get().trimmed();
  int lIdx = 0;
  if (!curLayout.isEmpty()) {
    bool found = false;
    for (int i = 0; i < static_cast<int>(layoutVals.size()); ++i) {
      if (layoutVals[static_cast<std::size_t>(i)] == curLayout) {
        lIdx = i;
        found = true;
        break;
      }
    }
    if (!found) {
      layoutLabels.insert(layoutLabels.begin(), QStringLiteral("Custom (%1)").arg(curLayout));
      layoutVals.insert(layoutVals.begin(), curLayout);
      lIdx = 0;
    }
  }
  auto* layoutCombo = addComboRow(g2, QStringLiteral("Keyboard layouts"),
                                  QStringLiteral("XKB layouts cycled with Alt+Shift"), layoutLabels, lIdx,
                                  [&inp, layoutVals](int i) {
                                    if (i < 0 || i >= static_cast<int>(layoutVals.size())) return;
                                    inp.kbLayout.set(layoutVals[static_cast<std::size_t>(i)]);
                                  },
                                  IconId::Globe);
  inp.kbLayout.observe(ctx.pageScope, [layoutCombo, layoutVals](const QString& cur) {
    const QString trimmed = cur.trimmed();
    for (int i = 0; i < static_cast<int>(layoutVals.size()); ++i) {
      if (layoutVals[static_cast<std::size_t>(i)] == trimmed) {
        layoutCombo->setSelectedIndex(i);
        break;
      }
    }
  });

  const QString kbOpt = inp.kbOptions.get().isEmpty()
                            ? QStringLiteral("grp:alt_shift_toggle")
                            : inp.kbOptions.get();
  if (kbOpt == QLatin1String("grp:alt_shift_toggle")) {
    auto* sc = lerp::kit::ui::ShortcutLabel(QStringLiteral("Alt+Shift")).get();
    addActionRow(g2, QStringLiteral("Layout switch shortcut"), kbOpt, sc);
  } else {
    addValueRow(g2, QStringLiteral("Layout switch shortcut"), kbOpt);
  }
}

// Mouse Page
void buildMousePage(FlexItem* root, PageContext& ctx) {
  auto& inp = ctx.backend->settings().input();
  auto* g1 = makeGroup(root, QStringLiteral("Pointer"));
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Tracking speed"))
          .subtitle(QStringLiteral("Pointer sensitivity across displays"))
          .icon(IconId::Mouse, ColorRole::TextMuted)
          .range(-1.0, 1.0)
          .step(0.1)
          .decimals(1)
          .sliderWidth(182.0)
          .bindValue(SettingsCore::bindDebounced(inp.mouseSens, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Natural scrolling"))
          .subtitle(QStringLiteral("Content tracks finger and wheel direction"))
          .bindChecked(SettingsCore::bind(inp.mouseNatural, ctx.pageScope))
          .get());
}

// Trackpad Page
void buildTrackpadPage(FlexItem* root, PageContext& ctx) {
  auto& inp = ctx.backend->settings().input();
  auto* g1 = makeGroup(root, QStringLiteral("Point & Click"));
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Tap to click"))
          .subtitle(QStringLiteral("Tap with one finger to click"))
          .icon(IconId::Trackpad, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(inp.tpTap, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Tap and drag"))
          .subtitle(QStringLiteral("Double-tap and hold to drag items"))
          .bindChecked(SettingsCore::bind(inp.tpTapAndDrag, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Two-finger secondary click"))
          .subtitle(QStringLiteral("Press with two fingers for right-click"))
          .bindChecked(SettingsCore::bind(inp.tpClickfinger, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Three-finger drag"))
          .subtitle(QStringLiteral("Move windows and selections with three fingers"))
          .bindChecked(SettingsCore::bind(inp.tpThreeFingerDrag, ctx.pageScope))
          .get());

  auto* g2 = makeGroup(root, QStringLiteral("Scroll & Palm Rejection"));
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Natural scrolling"))
          .subtitle(QStringLiteral("Content tracks finger movement"))
          .bindChecked(SettingsCore::bind(inp.tpNatural, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Scroll speed"))
          .range(0.2, 2.0)
          .step(0.1)
          .decimals(1)
          .unitSuffix(QStringLiteral("×"))
          .sliderWidth(182.0)
          .bindValue(SettingsCore::bindDebounced(inp.tpScroll, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Disable while typing"))
          .subtitle(QStringLiteral("Ignore accidental palm brushes while typing"))
          .bindChecked(SettingsCore::bind(inp.tpDwt, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Disable when external mouse connected"))
          .bindChecked(SettingsCore::bind(inp.tpDisableOnMouse, ctx.pageScope))
          .get());

  auto* g3 = makeGroup(root, QStringLiteral("Multi-Touch Gestures"));
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Swipe between workspaces"))
          .bindChecked(SettingsCore::bind(inp.tpGestureSpaces, ctx.pageScope))
          .get());
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Mission Control overview"))
          .bindChecked(SettingsCore::bind(inp.tpGestureMissionControl, ctx.pageScope))
          .get());
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("App switcher gesture"))
          .bindChecked(SettingsCore::bind(inp.tpGestureSwitcher, ctx.pageScope))
          .get());
  g3->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show desktop pinch"))
          .bindChecked(SettingsCore::bind(inp.tpGestureShowDesktop, ctx.pageScope))
          .get());
}

// Printers & Scanners Page
void buildPrintersPage(FlexItem* root, PageContext& ctx) {
  auto* pr = ctx.backend->printers();
  auto& sys = ctx.backend->settings().system();

  auto* g1 = makeGroup(root, QStringLiteral("Printers"));
  addLoadingRow(g1, QStringLiteral("Checking CUPS print queues…"));

  auto* g2 = makeGroup(root, QStringLiteral("Paper & Defaults"));
  const std::vector<QString> papers = {QStringLiteral("A4"), QStringLiteral("Letter"), QStringLiteral("Legal")};
  const QString curPaper = sys.paperSize.get();
  int initPaperIdx = 0;
  for (int i = 0; i < static_cast<int>(papers.size()); ++i) {
    if (papers[static_cast<std::size_t>(i)].compare(curPaper, Qt::CaseInsensitive) == 0) {
      initPaperIdx = i;
      break;
    }
  }
  auto* paperCombo = addComboRow(g2, QStringLiteral("Default paper size"),
                                 QStringLiteral("Saved to ~/.cups/lpoptions and system settings"), papers, initPaperIdx,
                                 [&sys, pr, papers](int idx) {
                                   if (idx >= 0 && idx < static_cast<int>(papers.size())) {
                                     const QString sz = papers[static_cast<std::size_t>(idx)];
                                     sys.paperSize.set(sz);
                                     pr->setPaperSize(sz);
                                   }
                                 },
                                 IconId::Printer);
  sys.paperSize.observe(ctx.pageScope, [paperCombo, papers](const QString& ps) {
    for (int i = 0; i < static_cast<int>(papers.size()); ++i) {
      if (papers[static_cast<std::size_t>(i)].compare(ps, Qt::CaseInsensitive) == 0) {
        paperCombo->setSelectedIndex(i);
        break;
      }
    }
  });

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
      auto* right = lerp::kit::ui::HStack()
                        .align(FlexAlign::Center)
                        .spacing(Tokens::Space::Sm)
                        .children(
                            lerp::kit::ui::Child(
                                isDef ? static_cast<QQuickItem*>(makeStatusPill(QStringLiteral("Default"), ColorRole::AccentSubtle, ColorRole::Accent))
                                      : static_cast<QQuickItem*>(makeActionButton(QStringLiteral("Set Default"), ButtonVariant::Utility,
                                                                                  [pr, name]() { pr->setDefaultPrinter(name); },
                                                                                  Tokens::ControlSize::Sm)),
                                0.0))
                        .get();
      addActionRow(g1, name, state, right, IconId::Printer);
    }
  });
  pr->refreshStatus();
}

} // namespace lerp::settings
