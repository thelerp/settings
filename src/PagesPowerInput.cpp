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
  auto upowerEndThresh = std::make_shared<int>(80);
  auto syncingThresh = std::make_shared<bool>(false);
  auto* threshSwitch = addSwitchRow(
      threshGroup, QStringLiteral("Preserve battery health"),
      QStringLiteral("Limit maximum charge to extend battery lifespan"), false,
      [safePwr, upowerEndThresh, syncingThresh](bool on) {
        if (*syncingThresh || !safePwr) return;
        safePwr->setChargeThreshold(on ? *upowerEndThresh : 100);
      },
      IconId::Battery);
  threshSwitch->setVisibleInLayout(false);

  auto* threshSlider = addNativeSliderRow(
      threshGroup, QStringLiteral("Charge limit"),
      QStringLiteral("Cap maximum battery charge to extend long-term battery health"),
      50, 100, 5, 80, QStringLiteral("%"), 0,
      [safePwr, syncingThresh](double v) {
        if (*syncingThresh || !safePwr) return;
        safePwr->setChargeThreshold(static_cast<int>(std::lround(v)));
      });
  threshSlider->setVisibleInLayout(false);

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
  QPointer<SwitchRow> safeThreshSwitch(threshSwitch);
  QPointer<SliderRow> safeThreshSlider(threshSlider);
  QPointer<ComboRow> safeProfRow(profRow);

  QObject::connect(pwr, &PowerBridge::batteryStateReady, ctx.pageScope,
                   [safeBatCard, safeAcCard, safeBatStateLbl, safeBatPctLbl, safeBatBar,
                    safeBatDisplayGroup, safeThreshGroup, safeThreshSwitch, safeThreshSlider,
                    upowerEndThresh, syncingThresh](const lerp::core::BatteryInfo& info) {
                     if (!safeBatCard || !safeAcCard || !safeBatDisplayGroup || !safeThreshGroup) return;
                     const bool present = info.present;
                     safeBatCard->setVisibleInLayout(present);
                     safeAcCard->setVisibleInLayout(!present);
                     safeBatDisplayGroup->setVisibleInLayout(present);

                     const int limVal = info.limit >= 0 ? info.limit : info.chargeEndThreshold;
                     const bool upowerThresh = present && info.chargeThresholdSupported;
                     const bool customSysfsThresh = present && !upowerThresh && limVal >= 0 && !info.limitPath.isEmpty();
                     const bool threshSup = upowerThresh || customSysfsThresh;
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
                     *syncingThresh = true;
                     if (safeThreshSwitch) {
                       safeThreshSwitch->setVisibleInLayout(upowerThresh);
                       if (upowerThresh) {
                         const int endPct = (info.chargeEndThreshold >= 50 && info.chargeEndThreshold < 100)
                                                ? info.chargeEndThreshold
                                                : 80;
                         *upowerEndThresh = endPct;
                         safeThreshSwitch->setSubtitle(
                             QStringLiteral("Limit maximum charge to %1% to extend battery lifespan").arg(endPct));
                         safeThreshSwitch->setChecked(info.chargeThresholdEnabled);
                       }
                     }
                     if (safeThreshSlider) {
                       safeThreshSlider->setVisibleInLayout(customSysfsThresh);
                       if (customSysfsThresh) {
                         safeThreshSlider->setValue(std::clamp(limVal > 0 ? limVal : 80, 50, 100));
                       }
                     }
                     *syncingThresh = false;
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
  auto* be = ctx.backend;
  auto* sysInfo = be->sysInfo();
  auto& inp = be->settings().input();

  auto* g1 = makeGroup(root, QStringLiteral("Typing & Repeat"));
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Key repeat rate"))
          .subtitle(QStringLiteral("Characters per second when holding a key"))
          .icon(IconId::Keyboard, ColorRole::TextMuted)
          .range(15, 80)
          .step(5)
          .decimals(0)
          .unitSuffix(QStringLiteral("/s"))
          .sliderWidth(kNativeSliderWidth)
          .bindValue(SettingsCore::bindDoubleDebounced(inp.kbRepeatRate, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Delay until repeat"))
          .subtitle(QStringLiteral("Milliseconds before held keys start repeating"))
          .range(150, 700)
          .step(25)
          .decimals(0)
          .unitSuffix(QStringLiteral("ms"))
          .sliderWidth(kNativeSliderWidth)
          .bindValue(SettingsCore::bindDoubleDebounced(inp.kbRepeatDelay, ctx.pageScope))
          .get());

  auto catalog = std::make_shared<std::vector<XkbLayoutEntry>>();
  auto nameByCode = std::make_shared<QHash<QString, QString>>();

  auto ingestCatalog = [catalog, nameByCode](const QVariantList& list) {
    catalog->clear();
    nameByCode->clear();
    catalog->reserve(static_cast<std::size_t>(list.size()));
    for (const QVariant& item : list) {
      const QVariantMap m = item.toMap();
      const QString code = m.value(QStringLiteral("code")).toString().trimmed();
      QString desc = m.value(QStringLiteral("description")).toString().trimmed();
      if (desc.isEmpty()) desc = m.value(QStringLiteral("name")).toString().trimmed();
      if (code.isEmpty()) continue;
      if (desc.isEmpty()) desc = code;
      catalog->push_back({code, desc});
      nameByCode->insert(code.toLower(), desc);
    }
  };

  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  QPointer<SystemInfo> safeSysInfo(sysInfo);
  QPointer<QObject> safeScope(ctx.pageScope);

  auto openAddSourceDialog = [safeWin, safeBe, safeSysInfo, catalog, ingestCatalog, toast = ctx.showToast]() {
    auto* winPtr = safeWin.data();
    auto* rawBe = safeBe.data();
    if (!winPtr || !rawBe) return;
    if (catalog->empty() && safeSysInfo) {
      ingestCatalog(safeSysInfo->xkbLayouts());
    }

    const QStringList activeCodes = parseKbLayouts(rawBe->settings().input().kbLayout.get());
    QVector<SearchablePickerItem> items;
    items.reserve(static_cast<qsizetype>(catalog->size()));
    for (const auto& entry : *catalog) {
      items.push_back({
          .id = entry.code,
          .title = entry.description.isEmpty() ? entry.code : entry.description,
          .subtitle = entry.code,
          .searchText = {},
          .active = activeCodes.contains(entry.code, Qt::CaseInsensitive),
      });
    }

    showSearchablePickerModal(winPtr, {
        .title = QStringLiteral("Add Input Source"),
        .placeholder = QStringLiteral("Search XKB layouts by name or code…"),
        .emptyText = QStringLiteral("No matching input sources"),
        .activeTag = QStringLiteral("Added"),
        .items = std::move(items),
        .onPick = [safeBe, toast](const SearchablePickerItem& picked) {
          auto* b = safeBe.data();
          if (!b) return;
          QStringList current = parseKbLayouts(b->settings().input().kbLayout.get());
          if (current.contains(picked.id, Qt::CaseInsensitive)) {
            if (toast) toast(QStringLiteral("%1 is already added").arg(picked.title));
            return;
          }
          current.append(picked.id);
          b->settings().input().kbLayout.set(current.join(QLatin1Char(',')));
        },
    });
  };

  auto* addSourceBtn = makeActionButton(QStringLiteral("+ Add Input Source…"), ButtonVariant::Utility,
                                        openAddSourceDialog, Tokens::ControlSize::Sm);
  auto* sourcesGroup = makeGroup(root, QStringLiteral("Input Sources"), addSourceBtn);
  QPointer<PreferencesGroup> safeSourcesGroup(sourcesGroup);

  auto rebuildSources = std::make_shared<std::function<void()>>();
  *rebuildSources = [safeSourcesGroup, safeBe, nameByCode]() {
    auto* grp = safeSourcesGroup.data();
    auto* rawBe = safeBe.data();
    if (!grp || !rawBe) return;
    grp->clearRows();
    const QStringList layouts = parseKbLayouts(rawBe->settings().input().kbLayout.get());
    const int count = static_cast<int>(layouts.size());

    for (int i = 0; i < count; ++i) {
      const QString code = layouts[i];
      const QString human = nameByCode->value(code.toLower(), code.toUpper());
      const QString sub = (i == 0) ? QStringLiteral("%1 · Default").arg(code) : code;

      auto* actions = makeReorderSuffix(
          i, count,
          [safeBe, i](int delta) {
            auto* b = safeBe.data();
            if (!b) return;
            QStringList cur = parseKbLayouts(b->settings().input().kbLayout.get());
            const int target = i + delta;
            if (i < 0 || i >= cur.size() || target < 0 || target >= cur.size()) return;
            cur.swapItemsAt(i, target);
            b->settings().input().kbLayout.set(cur.join(QLatin1Char(',')));
          },
          [safeBe, i]() {
            auto* b = safeBe.data();
            if (!b) return;
            QStringList cur = parseKbLayouts(b->settings().input().kbLayout.get());
            if (cur.size() <= 1 || i < 0 || i >= cur.size()) return;
            cur.removeAt(i);
            b->settings().input().kbLayout.set(cur.join(QLatin1Char(',')));
          },
          count > 1);
      addActionRow(grp, human, sub, actions, IconId::Globe);
    }
    relayoutAncestors(grp);
  };

  QObject::connect(sysInfo, &SystemInfo::xkbLayoutsReady, ctx.pageScope,
                   [ingestCatalog, rebuildSources](const QVariantList& list) {
                     ingestCatalog(list);
                     (*rebuildSources)();
                   });
  inp.kbLayout.observe(ctx.pageScope, [safeScope, rebuildSources](const QString&) {
    if (safeScope) QTimer::singleShot(0, safeScope, [rebuildSources]() { (*rebuildSources)(); });
  }, false);

  (*rebuildSources)();
  sysInfo->refreshXkbLayouts();

  auto* switchGroup = makeGroup(root, QStringLiteral("Input Source Switching"));
  switchGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Switch Input Source per Window"))
          .subtitle(QStringLiteral("Remember the active keyboard layout individually for each window"))
          .bindChecked(SettingsCore::bind(inp.kbSwitchPerWindow, ctx.pageScope))
          .get());

  const std::vector<QString> grpLabels = {
      QStringLiteral("Alt+Shift"), QStringLiteral("Super+Space"), QStringLiteral("Ctrl+Shift"),
      QStringLiteral("Caps Lock"), QStringLiteral("Disabled"),
  };
  const std::vector<QString> grpTokens = {
      QStringLiteral("grp:alt_shift_toggle"), QStringLiteral("grp:win_space_toggle"),
      QStringLiteral("grp:ctrl_shift_toggle"), QStringLiteral("grp:caps_toggle"),
      QString(),
  };
  auto grpIndexFor = [grpTokens](const QString& kbOpts) {
    const QString tok = extractKbOptionByPrefix(kbOpts, QLatin1StringView("grp:"));
    for (int i = 0; i < static_cast<int>(grpTokens.size()); ++i) {
      if (grpTokens[static_cast<std::size_t>(i)] == tok) return i;
    }
    return static_cast<int>(grpTokens.size()) - 1;
  };
  auto* grpCombo = addComboRow(
      switchGroup, QStringLiteral("Layout Switch Shortcut"),
      QStringLiteral("Key combination used to cycle active input sources"),
      grpLabels, grpIndexFor(inp.kbOptions.get()),
      [safeBe, grpTokens](int idx) {
        auto* rawBe = safeBe.data();
        if (!rawBe || idx < 0 || idx >= static_cast<int>(grpTokens.size())) return;
        auto& kbOpts = rawBe->settings().input().kbOptions;
        const QString next = replaceKbOptionByPrefix(kbOpts.get(), QLatin1StringView("grp:"),
                                                     grpTokens[static_cast<std::size_t>(idx)]);
        kbOpts.set(next);
      },
      IconId::Command);

  auto* composeGroup = makeGroup(root, QStringLiteral("Special Character Entry"));
  const std::vector<QString> composeLabels = {
      QStringLiteral("Disabled"), QStringLiteral("Right Alt"), QStringLiteral("Right Ctrl"),
      QStringLiteral("Menu"), QStringLiteral("Caps Lock"),
  };
  const std::vector<QString> composeTokens = {
      QString(), QStringLiteral("compose:ralt"), QStringLiteral("compose:rctrl"),
      QStringLiteral("compose:menu"), QStringLiteral("compose:caps"),
  };
  auto composeIndexFor = [composeTokens](const QString& kbOpts) {
    const QString tok = extractKbOptionByPrefix(kbOpts, QLatin1StringView("compose:"));
    for (int i = 0; i < static_cast<int>(composeTokens.size()); ++i) {
      if (composeTokens[static_cast<std::size_t>(i)] == tok) return i;
    }
    return 0;
  };
  auto* composeCombo = addComboRow(
      composeGroup, QStringLiteral("Compose Key"),
      QStringLiteral("Combine key sequences to type accented and special characters"),
      composeLabels, composeIndexFor(inp.kbOptions.get()),
      [safeBe, composeTokens](int idx) {
        auto* rawBe = safeBe.data();
        if (!rawBe || idx < 0 || idx >= static_cast<int>(composeTokens.size())) return;
        auto& kbOpts = rawBe->settings().input().kbOptions;
        const QString next = replaceKbOptionByPrefix(kbOpts.get(), QLatin1StringView("compose:"),
                                                     composeTokens[static_cast<std::size_t>(idx)]);
        kbOpts.set(next);
      },
      IconId::Type);

  QPointer<ComboRow> safeGrpCombo(grpCombo);
  QPointer<ComboRow> safeComposeCombo(composeCombo);
  inp.kbOptions.observe(ctx.pageScope, [safeGrpCombo, safeComposeCombo, grpIndexFor, composeIndexFor](const QString& opts) {
    if (safeGrpCombo) safeGrpCombo->setSelectedIndex(grpIndexFor(opts));
    if (safeComposeCombo) safeComposeCombo->setSelectedIndex(composeIndexFor(opts));
  }, false);

  auto* shortcutsGroup = makeGroup(root, QStringLiteral("Keyboard Shortcuts"));
  addNavRow(shortcutsGroup, QStringLiteral("View and Customize Shortcuts"),
            QStringLiteral("Browse and rebind desktop and custom shortcuts"), {},
            IconId::Command, [nav = ctx.navigate]() {
              if (nav) nav(QStringLiteral("keyboard-shortcuts"), {});
            });
}

// Mouse Page
void buildMousePage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& inp = be->settings().input();
  QPointer<SettingsBackend> safeBe(be);

  auto* generalGroup = makeGroup(root, QStringLiteral("General"));
  ToggleGroup* primaryBtnToggle = nullptr;
  primaryBtnToggle = lerp::kit::ui::ToggleGroup()
                         .options({QStringLiteral("Left"), QStringLiteral("Right")})
                         .selectedIndex(inp.mouseLeftHanded.get() ? 1 : 0)
                         .onChanged([safeBe](const std::vector<int>& indices) {
                           auto* rawBe = safeBe.data();
                           if (!rawBe) return;
                           const bool rightPrimary = !indices.empty() && indices.front() == 1;
                           rawBe->settings().input().mouseLeftHanded.set(rightPrimary);
                         })
                         .ref(primaryBtnToggle)
                         .get();
  QPointer<ToggleGroup> safePrimaryToggle(primaryBtnToggle);
  inp.mouseLeftHanded.observe(ctx.pageScope, [safePrimaryToggle](bool leftHanded) {
    if (safePrimaryToggle) safePrimaryToggle->setSelectedIndex(leftHanded ? 1 : 0, true);
  }, false);
  addActionRow(generalGroup, QStringLiteral("Primary Button"),
               QStringLiteral("Choose which mouse button performs primary clicks"),
               primaryBtnToggle, IconId::Mouse);

  auto* g1 = makeGroup(root, QStringLiteral("Pointer"));
  g1->addRow(
      lerp::kit::ui::SliderRow(QStringLiteral("Tracking speed"))
          .subtitle(QStringLiteral("Pointer sensitivity across displays"))
          .icon(IconId::Mouse, ColorRole::TextMuted)
          .range(-1.0, 1.0)
          .step(0.1)
          .decimals(1)
          .sliderWidth(kNativeSliderWidth)
          .bindValue(SettingsCore::bindDebounced(inp.mouseSens, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Natural scrolling"))
          .subtitle(QStringLiteral("Content tracks finger and wheel direction"))
          .bindChecked(SettingsCore::bind(inp.mouseNatural, ctx.pageScope))
          .get());

  auto* accelRow = addSwitchRow(
      g1, QStringLiteral("Mouse Acceleration"),
      QStringLiteral("Disable for raw 1:1 pointer motion"),
      inp.mouseAccelProfile.get().compare(QLatin1String("adaptive"), Qt::CaseInsensitive) == 0,
      [safeBe](bool on) {
        auto* rawBe = safeBe.data();
        if (!rawBe) return;
        rawBe->settings().input().mouseAccelProfile.set(on ? QStringLiteral("adaptive") : QStringLiteral("flat"));
      });
  QPointer<SwitchRow> safeAccelRow(accelRow);
  inp.mouseAccelProfile.observe(ctx.pageScope, [safeAccelRow](const QString& profile) {
    if (safeAccelRow) {
      safeAccelRow->setChecked(profile.compare(QLatin1String("adaptive"), Qt::CaseInsensitive) == 0);
    }
  }, false);

  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Activate Windows on Hover"))
          .subtitle(QStringLiteral("Focus windows automatically when the pointer moves over them"))
          .bindChecked(SettingsCore::bind(inp.followMouse, ctx.pageScope))
          .get());

  auto* testGroup = makeGroup(root, QStringLiteral("Test Settings"));

  struct ClickTestState {
    QElapsedTimer timer;
    int singleClicks = 0;
    int doubleClicks = 0;
  };
  auto clickState = std::make_shared<ClickTestState>();
  auto scrollStep = std::make_shared<int>(0);

  Label* clickResultLbl = nullptr;
  auto* clickTestBtn = makeActionButton(QStringLiteral("Click or Double-Click"), ButtonVariant::Utility, {},
                                        Tokens::ControlSize::Md);
  auto* clickTestRow = lerp::kit::ui::HStack()
                           .padding(Tokens::Space::Md, Tokens::Space::Lg)
                           .spacing(Tokens::Space::Md)
                           .align(FlexAlign::Center)
                           .children(
                               lerp::kit::ui::Child(clickTestBtn, 0.0),
                               lerp::kit::ui::Text(QStringLiteral("Single clicks: 0 · Double clicks: 0"))
                                   .fontSize(Tokens::Type::BodySm)
                                   .color(ColorRole::TextSecondary)
                                   .ref(clickResultLbl)
                                   .grow(1.0))
                           .get();

  QPointer<Label> safeClickLbl(clickResultLbl);
  clickTestBtn->setOnClick([clickState, safeClickLbl]() {
    constexpr qint64 kDoubleClickMs = 400;
    if (clickState->timer.isValid() && clickState->timer.elapsed() <= kDoubleClickMs) {
      ++clickState->doubleClicks;
      clickState->timer.invalidate();
      if (safeClickLbl) {
        safeClickLbl->setText(QStringLiteral("Double click · Single: %1 · Double: %2")
                                  .arg(clickState->singleClicks)
                                  .arg(clickState->doubleClicks));
      }
    } else {
      ++clickState->singleClicks;
      clickState->timer.restart();
      if (safeClickLbl) {
        safeClickLbl->setText(QStringLiteral("Single click · Single: %1 · Double: %2")
                                  .arg(clickState->singleClicks)
                                  .arg(clickState->doubleClicks));
      }
    }
  });

  Label* scrollResultLbl = nullptr;
  InteractiveArea* scrollHit = nullptr;
  auto* scrollSurface = lerp::kit::ui::ZStack()
                            .fixedHeight(Tokens::ControlSize::HeroBtn + Tokens::Space::Xxl)
                            .children(
                                lerp::kit::ui::HStack()
                                    .bg(ColorRole::SurfaceHigh, Tokens::Radius::Md)
                                    .align(FlexAlign::Center)
                                    .justify(FlexJustify::Center)
                                    .spacing(Tokens::Space::Sm)
                                    .padding(Tokens::Space::None, Tokens::Space::Md)
                                    .children(
                                        lerp::kit::ui::Icon(IconId::ArrowUpDown)
                                            .iconSize(Tokens::Type::TitleSm)
                                            .color(ColorRole::TextMuted),
                                        lerp::kit::ui::Text(QStringLiteral("Scroll over this area to test direction"))
                                            .fontSize(Tokens::Type::BodySm)
                                            .color(ColorRole::TextSecondary)
                                            .ref(scrollResultLbl)),
                                lerp::kit::ui::HitArea().ref(scrollHit))
                            .get();

  QPointer<Label> safeScrollLbl(scrollResultLbl);
  if (scrollHit) {
    scrollHit->onWheel = [scrollStep, safeScrollLbl](int deltaY) {
      if (!safeScrollLbl || deltaY == 0) return;
      *scrollStep += (deltaY > 0 ? 1 : -1);
      const QString dir = deltaY > 0 ? QStringLiteral("Up") : QStringLiteral("Down");
      safeScrollLbl->setText(QStringLiteral("Scrolled %1 · Position %2").arg(dir).arg(*scrollStep));
    };
  }

  auto* scrollRowWrap = lerp::kit::ui::VStack()
                            .padding(Tokens::Space::Md, Tokens::Space::Lg)
                            .children(lerp::kit::ui::Child(scrollSurface, 0.0))
                            .get();

  auto* testExpander = lerp::kit::ui::ExpanderRow(QStringLiteral("Test Your Settings"))
                           .subtitle(QStringLiteral("Try primary button clicks, double-clicking, and scrolling"))
                           .icon(IconId::Mouse, ColorRole::TextMuted)
                           .expanded(true)
                           .rows(lerp::kit::ui::Child(clickTestRow, 0.0),
                                 lerp::kit::ui::Child(scrollRowWrap, 0.0))
                           .get();
  testGroup->addRow(testExpander);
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
          .sliderWidth(kNativeSliderWidth)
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
  auto* be = ctx.backend;
  auto* pr = be->printers();
  auto& sys = be->settings().system();

  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  QPointer<PrintersBridge> safePr(pr);

  auto openAddPrinterDialog = [safeWin, safeBe, toast = ctx.showToast]() {
    if (!safeWin || !safeBe) return;

    PreferencesGroup* discoveredGroup = nullptr;
    EntryRow* nameRow = nullptr;
    EntryRow* uriRow = nullptr;
    EntryRow* driverRow = nullptr;
    Label* errLbl = nullptr;

    auto addAction = makeSpinnerAction(QStringLiteral("Add Printer"), {}, ButtonVariant::Primary);

    constexpr qreal kModalW = 480.0;

    auto* discoveredScroll = new ScrollView();
    discoveredScroll->setImplicitHeight(156.0);
    discoveredScroll->setHeight(156.0);
    discoveredGroup = makeGroup(discoveredScroll->content(), QStringLiteral("Discovered Devices"));
    addLoadingRow(discoveredGroup, QStringLiteral("Searching for local and network printers…"));

    auto* formGroup = lerp::kit::ui::PreferencesGroup(QStringLiteral("Printer Details"))
                          .rows(
                              lerp::kit::ui::EntryRow(QStringLiteral("Printer Name"))
                                  .placeholder(QStringLiteral("e.g. Office_Laser"))
                                  .ref(nameRow),
                              lerp::kit::ui::EntryRow(QStringLiteral("Device URI"))
                                  .placeholder(QStringLiteral("e.g. ipp://192.168.1.50/ipp/print"))
                                  .ref(uriRow),
                              lerp::kit::ui::EntryRow(QStringLiteral("Driver"))
                                  .text(QStringLiteral("everywhere"))
                                  .placeholder(QStringLiteral("everywhere"))
                                  .ref(driverRow))
                          .get();

    auto* modal = lerp::kit::ui::VStack()
                      .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
                      .padding(Tokens::Space::Xl, Tokens::Space::Xl)
                      .spacing(Tokens::Space::Md)
                      .fixedWidth(kModalW)
                      .children(
                          lerp::kit::ui::HStack()
                              .align(FlexAlign::Center)
                              .spacing(Tokens::Space::Sm)
                              .children(
                                  lerp::kit::ui::Text(QStringLiteral("Add Printer"))
                                      .font(Tokens::Type::Title, QFont::DemiBold)
                                      .color(ColorRole::Text)
                                      .grow(1.0),
                                  lerp::kit::ui::Child(
                                      makeWindowControlButton(IconId::X, [safeWin]() {
                                        if (safeWin) safeWin->hideOverlay();
                                      }),
                                      0.0)),
                          lerp::kit::ui::Child(discoveredScroll, 0.0),
                          lerp::kit::ui::Child(formGroup, 0.0),
                          lerp::kit::ui::Text()
                              .fontSize(Tokens::Type::Caption)
                              .color(ColorRole::Danger)
                              .wrap(true)
                              .visible(false)
                              .ref(errLbl),
                          lerp::kit::ui::HStack()
                              .justify(FlexJustify::End)
                              .align(FlexAlign::Center)
                              .spacing(Tokens::Space::Sm)
                              .children(
                                  lerp::kit::ui::Child(
                                      makeActionButton(QStringLiteral("Cancel"), ButtonVariant::Utility,
                                                       [safeWin]() {
                                                         if (safeWin) safeWin->hideOverlay();
                                                       },
                                                       Tokens::ControlSize::Sm),
                                      0.0),
                                  lerp::kit::ui::Child(addAction.container, 0.0)))
                      .get();

    QPointer<FlexItem> safeModal(modal);
    QPointer<PreferencesGroup> safeDiscGroup(discoveredGroup);
    QPointer<EntryRow> safeNameRow(nameRow);
    QPointer<EntryRow> safeUriRow(uriRow);
    QPointer<EntryRow> safeDriverRow(driverRow);
    QPointer<Label> safeErrLbl(errLbl);

    auto showErr = [safeErrLbl, safeModal](const QString& msg) {
      if (!safeErrLbl) return;
      safeErrLbl->setText(msg);
      safeErrLbl->setVisibleInLayout(!msg.isEmpty());
      if (safeModal) syncModalCardHeight(safeModal, kModalW);
    };

    addAction.button->setOnClick([safeBe, safeWin, safeModal, safeNameRow, safeUriRow, safeDriverRow,
                                  addAction, showErr, toast]() {
      if (!safeBe || !safeNameRow || !safeUriRow || !safeDriverRow) return;
      const QString name = safeNameRow->text().trimmed();
      const QString uri = safeUriRow->text().trimmed();
      const QString driver = safeDriverRow->text().trimmed().isEmpty()
                                 ? QStringLiteral("everywhere")
                                 : safeDriverRow->text().trimmed();

      if (!PrintersBridge::isValidQueueName(name)) {
        showErr(QStringLiteral("Enter a valid queue name (no spaces, '/', or '#')."));
        return;
      }
      if (uri.isEmpty()) {
        showErr(QStringLiteral("Select a discovered printer or enter a device URI."));
        return;
      }

      showErr({});
      addAction.setBusy(true, QStringLiteral("Adding…"), QStringLiteral("Add Printer"));
      safeBe->addPrinterAsync(name, uri, driver,
                              [safeWin, safeModal, addAction, showErr, toast, name](bool ok, const QString& err) {
                                if (ok) {
                                  if (safeModal && safeWin) safeWin->hideOverlay();
                                  if (toast) toast(QStringLiteral("Added printer %1").arg(name));
                                  return;
                                }
                                if (!safeModal) return;
                                addAction.setBusy(false, QStringLiteral("Adding…"), QStringLiteral("Add Printer"));
                                showErr(err.isEmpty() ? QStringLiteral("Failed to add printer.") : err);
                              });
    });

    presentModalCard(safeWin, modal, kModalW);

    safeBe->discoverPrintersAsync([safeModal, safeDiscGroup, safeNameRow, safeUriRow](const QVariantList& devices) {
      if (!safeModal || !safeDiscGroup) return;
      safeDiscGroup->clearRows();
      if (devices.isEmpty()) {
        addEmptyStatusRow(safeDiscGroup, IconId::Printer, QStringLiteral("No Printers Discovered"),
                          QStringLiteral("Enter a device URI manually below (for example ipp://host/ipp/print)."));
      } else {
        for (const QVariant& v : devices) {
          const QVariantMap d = v.toMap();
          const QString uri = d.value(QStringLiteral("uri")).toString().trimmed();
          const QString rawName = d.value(QStringLiteral("name")).toString().trimmed();
          const QString label = rawName.isEmpty() ? uri : rawName;
          const QString queueSuggestion = sanitizePrinterQueueName(label);
          auto fillPrinter = [safeNameRow, safeUriRow, uri, queueSuggestion]() {
            if (safeUriRow) safeUriRow->setText(uri);
            if (safeNameRow && !queueSuggestion.isEmpty()) {
              safeNameRow->setText(queueSuggestion);
            }
          };
          auto* row = addActionRow(
              safeDiscGroup, label, uri,
              makeActionButton(QStringLiteral("Use"), ButtonVariant::Utility, fillPrinter,
                               Tokens::ControlSize::Sm),
              IconId::Printer);
          row->setActivatable(true);
          row->setOnActivated(std::move(fillPrinter));
        }
      }
      relayoutAncestors(safeDiscGroup);
    });
  };

  auto* addPrinterBtn = makeActionButton(QStringLiteral("Add Printer…"), ButtonVariant::Utility,
                                         openAddPrinterDialog, Tokens::ControlSize::Sm);
  auto* g1 = makeGroup(root, QStringLiteral("Printers"), addPrinterBtn);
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
                                 [safeBe, safePr, papers](int idx) {
                                   if (idx >= 0 && idx < static_cast<int>(papers.size())) {
                                     const QString sz = papers[static_cast<std::size_t>(idx)];
                                     if (auto* rawBe = safeBe.data()) rawBe->settings().system().paperSize.set(sz);
                                     if (auto* rawPr = safePr.data()) rawPr->setPaperSize(sz);
                                   }
                                 },
                                 IconId::Printer);
  QPointer<ComboRow> safePaperCombo(paperCombo);
  sys.paperSize.observe(ctx.pageScope, [safePaperCombo, papers](const QString& ps) {
    if (!safePaperCombo) return;
    for (int i = 0; i < static_cast<int>(papers.size()); ++i) {
      if (papers[static_cast<std::size_t>(i)].compare(ps, Qt::CaseInsensitive) == 0) {
        safePaperCombo->setSelectedIndex(i);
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
  QPointer<PreferencesGroup> safeScannersGroup(scannersFoundGroup);

  auto userScannedPtr = std::make_shared<bool>(false);
  scanAction.button->setOnClick([safePr, scanAction, userScannedPtr]() {
    if (!safePr) return;
    *userScannedPtr = true;
    scanAction.setBusy(true, QStringLiteral("Scanning…"), QStringLiteral("Scan"));
    safePr->refreshScanners();
  });

  QObject::connect(pr, &PrintersBridge::scanningChanged, ctx.pageScope, [safePr, scanAction]() {
    if (!safePr) return;
    scanAction.setBusy(safePr->scanning(), QStringLiteral("Scanning…"), QStringLiteral("Scan"));
  });

  QObject::connect(pr, &PrintersBridge::scannersChanged, ctx.pageScope,
                   [safePr, safeScannersGroup, userScannedPtr, toast = ctx.showToast]() {
                     if (!safePr || !safeScannersGroup) return;
                     safeScannersGroup->clearRows();
                     const QVariantList list = safePr->scanners();
                     const bool explicitScan = std::exchange(*userScannedPtr, false);
                     if (list.isEmpty()) {
                       safeScannersGroup->setVisibleInLayout(false);
                       if (explicitScan && toast) toast(QStringLiteral("No SANE scanners detected"));
                       return;
                     }
                     safeScannersGroup->setVisibleInLayout(true);
                     for (const QVariant& v : list) {
                       const QVariantMap sc = v.toMap();
                       const QString model = sc.value(QStringLiteral("name"),
                                                      sc.value(QStringLiteral("model"), QStringLiteral("Scanner"))).toString();
                       const QString uri = sc.value(QStringLiteral("device"), sc.value(QStringLiteral("vendor"))).toString();
                       addValueRow(safeScannersGroup, model, uri);
                     }
                     relayoutAncestors(safeScannersGroup);
                   });

  QObject::connect(pr, &PrintersBridge::printersChanged, ctx.pageScope, [safePr]() {
    if (safePr) safePr->refreshStatus();
  });

  QObject::connect(pr, &PrintersBridge::operationFinished, ctx.pageScope,
                   [toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (!toast) return;
                     if (!ok) {
                       toast(err.isEmpty() ? QStringLiteral("Printer operation failed") : err);
                     } else if (op == QLatin1String("cancelAllJobs")) {
                       toast(QStringLiteral("Cancelled queued print jobs"));
                     }
                   });

  QPointer<PreferencesGroup> safePrintersGroup(g1);
  QObject::connect(pr, &PrintersBridge::statusReady, ctx.pageScope,
                   [safePrintersGroup, safePr, safeBe, safePaperCombo, papers, toast = ctx.showToast](const QVariantMap& st) {
                     if (!safePrintersGroup) return;
                     const QString ps = st.value(QStringLiteral("paperSize")).toString();
                     if (!ps.isEmpty() && safePaperCombo) {
                       for (int i = 0; i < static_cast<int>(papers.size()); ++i) {
                         if (papers[static_cast<std::size_t>(i)].compare(ps, Qt::CaseInsensitive) == 0) {
                           safePaperCombo->setSelectedIndex(i);
                           break;
                         }
                       }
                     }

                     safePrintersGroup->clearRows();
                     const QVariantList queues = st.contains(QStringLiteral("queues"))
                         ? st.value(QStringLiteral("queues")).toList()
                         : st.value(QStringLiteral("printers")).toList();
                     const QString defPrinter = st.value(QStringLiteral("defaultPrinter")).toString();
                     const bool cupsOk = st.value(QStringLiteral("cupsAvailable"),
                                                  st.value(QStringLiteral("cupsRunning"), false)).toBool();
                     if (queues.isEmpty()) {
                       addEmptyStatusRow(safePrintersGroup, IconId::Printer, QStringLiteral("No Printers Installed"),
                                         cupsOk ? QStringLiteral("CUPS print service is running and ready.")
                                                : QStringLiteral("CUPS print service is not running."));
                       relayoutAncestors(safePrintersGroup);
                       return;
                     }
                     for (const QVariant& v : queues) {
                       const QVariantMap q = v.toMap();
                       const QString name = q.value(QStringLiteral("name")).toString();
                       const bool isDef = q.value(QStringLiteral("isDefault")).toBool() ||
                                          (!defPrinter.isEmpty() && name == defPrinter);
                       const bool paused = q.value(QStringLiteral("paused")).toBool();
                       const int jobCount = q.value(QStringLiteral("jobs")).toInt();
                       const QString state = q.value(QStringLiteral("status"),
                                                     q.value(QStringLiteral("stateText"), QStringLiteral("Idle"))).toString();
                       const QString sub = jobCount > 0
                                               ? QStringLiteral("%1 · %2 active job%3")
                                                     .arg(state)
                                                     .arg(jobCount)
                                                     .arg(jobCount == 1 ? QString() : QStringLiteral("s"))
                                               : state;

                       auto* right = lerp::kit::ui::HStack()
                                         .align(FlexAlign::Center)
                                         .spacing(Tokens::Space::Xs)
                                         .children(
                                             lerp::kit::ui::Child(
                                                 isDef ? static_cast<QQuickItem*>(makeStatusPill(
                                                             QStringLiteral("Default"), ColorRole::AccentSubtle, ColorRole::Accent))
                                                       : static_cast<QQuickItem*>(makeActionButton(
                                                             QStringLiteral("Set Default"), ButtonVariant::Utility,
                                                             [safePr, name]() {
                                                               if (safePr) safePr->setDefaultPrinter(name);
                                                             },
                                                             Tokens::ControlSize::Sm)),
                                                 0.0),
                                             lerp::kit::ui::Child(
                                                 makeActionButton(
                                                     QStringLiteral("Test Page"), ButtonVariant::Utility,
                                                     [safeBe, name, toast]() {
                                                       if (!safeBe) return;
                                                       safeBe->printTestPageAsync(name, [toast, name](bool ok, const QString& err) {
                                                         if (!toast) return;
                                                         toast(ok ? QStringLiteral("Test page sent to %1").arg(name)
                                                                  : (err.isEmpty() ? QStringLiteral("Failed to queue test page") : err));
                                                       });
                                                     },
                                                     Tokens::ControlSize::Sm),
                                                 0.0),
                                             lerp::kit::ui::Child(
                                                 makeActionButton(
                                                     paused ? QStringLiteral("Resume") : QStringLiteral("Pause"),
                                                     ButtonVariant::Utility,
                                                     [safePr, name, paused]() {
                                                       if (safePr) safePr->setPrinterPaused(name, !paused);
                                                     },
                                                     Tokens::ControlSize::Sm),
                                                 0.0),
                                             lerp::kit::ui::Child(
                                                 makeActionButton(
                                                     QStringLiteral("Cancel Jobs"), ButtonVariant::Utility,
                                                     [safePr, name]() {
                                                       if (safePr) safePr->cancelAllJobs(name);
                                                     },
                                                     Tokens::ControlSize::Sm),
                                                 0.0))
                                         .get();
                       addActionRow(safePrintersGroup, name, sub, right, IconId::Printer);
                     }
                     relayoutAncestors(safePrintersGroup);
                   });
  pr->refreshStatus();
}

} // namespace lerp::settings
