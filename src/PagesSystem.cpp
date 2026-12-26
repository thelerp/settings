#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "A11yBridge.h"
#include "AccountsBridge.h"
#include "AudioBridge.h"
#include "FirewallBridge.h"
#include "SecurityBridge.h"
#include "SystemInfo.h"
#include "SystemdBridge.h"
#include "UpdatesBridge.h"

#include <lerp/kit/UI.hpp>

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QStorageInfo>

#include <algorithm>
#include <cmath>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

// Lock Screen Page
void buildLockScreenPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& pwr = be->settings().power();
  auto* g1 = makeGroup(root, QStringLiteral("Idle & Sleep Timers"));

  const std::vector<QString> lockLabels = {
      QStringLiteral("Never"), QStringLiteral("2 minutes"), QStringLiteral("5 minutes"),
      QStringLiteral("10 minutes"), QStringLiteral("15 minutes"), QStringLiteral("30 minutes"),
  };
  const std::vector<int> lockMins = {0, 2, 5, 10, 15, 30};
  auto findIdx = [](const std::vector<int>& vals, int cur) {
    int best = 0;
    for (int i = 0; i < static_cast<int>(vals.size()); ++i) {
      if (vals[static_cast<std::size_t>(i)] == cur) return i;
      if (vals[static_cast<std::size_t>(i)] <= cur) best = i;
    }
    return best;
  };
  auto* lockCombo = addComboRow(g1, QStringLiteral("Lock screen after"),
                                QStringLiteral("Automatically lock when idle"), lockLabels,
                                findIdx(lockMins, pwr.idleLockMinutes.get()),
                                [&pwr, lockMins](int i) {
                                  if (i >= 0 && i < static_cast<int>(lockMins.size())) {
                                    pwr.idleLockMinutes.set(lockMins[static_cast<std::size_t>(i)]);
                                  }
                                },
                                IconId::Lock);
  pwr.idleLockMinutes.observe(ctx.pageScope, [lockCombo, lockMins, findIdx](int v) {
    lockCombo->setSelectedIndex(findIdx(lockMins, v));
  });
  auto* blankCombo = addComboRow(g1, QStringLiteral("Turn display off after"),
                                 QStringLiteral("Blank monitors when idle"), lockLabels,
                                 findIdx(lockMins, pwr.idleBlankMinutes.get()),
                                 [&pwr, lockMins](int i) {
                                   if (i >= 0 && i < static_cast<int>(lockMins.size())) {
                                     pwr.idleBlankMinutes.set(lockMins[static_cast<std::size_t>(i)]);
                                   }
                                 });
  pwr.idleBlankMinutes.observe(ctx.pageScope, [blankCombo, lockMins, findIdx](int v) {
    blankCombo->setSelectedIndex(findIdx(lockMins, v));
  });
  auto* suspendCombo = addComboRow(g1, QStringLiteral("Suspend system after"),
                                   QStringLiteral("Enter low-power sleep when idle"), lockLabels,
                                   findIdx(lockMins, pwr.idleSuspendMinutes.get()),
                                   [&pwr, lockMins](int i) {
                                     if (i >= 0 && i < static_cast<int>(lockMins.size())) {
                                       pwr.idleSuspendMinutes.set(lockMins[static_cast<std::size_t>(i)]);
                                     }
                                   });
  pwr.idleSuspendMinutes.observe(ctx.pageScope, [suspendCombo, lockMins, findIdx](int v) {
    suspendCombo->setSelectedIndex(findIdx(lockMins, v));
  });

  auto* g2 = makeGroup(root, QStringLiteral("Clock & Media"));
  const std::vector<QString> styles = {QStringLiteral("Glass"), QStringLiteral("Solid")};
  const std::vector<QString> styleKeys = {QStringLiteral("glass"), QStringLiteral("solid")};
  const QString curStyle = pwr.lockClockMaterial.get().isEmpty()
                               ? QStringLiteral("glass")
                               : pwr.lockClockMaterial.get();
  int stIdx = 0;
  for (int i = 0; i < static_cast<int>(styleKeys.size()); ++i) {
    if (styleKeys[static_cast<std::size_t>(i)] == curStyle) stIdx = i;
  }
  auto* matCombo = addComboRow(g2, QStringLiteral("Clock material"), {}, styles, stIdx, [&pwr, styleKeys](int i) {
    if (i >= 0 && i < static_cast<int>(styleKeys.size())) {
      pwr.lockClockMaterial.set(styleKeys[static_cast<std::size_t>(i)]);
    }
  }, IconId::Clock);
  pwr.lockClockMaterial.observe(ctx.pageScope, [matCombo, styleKeys](const QString& cur) {
    for (int i = 0; i < static_cast<int>(styleKeys.size()); ++i) {
      if (styleKeys[static_cast<std::size_t>(i)] == cur) {
        matCombo->setSelectedIndex(i);
        break;
      }
    }
  });
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Now Playing media"))
          .bindChecked(SettingsCore::bind(pwr.lockShowMedia, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Album art backdrop"))
          .bindChecked(SettingsCore::bind(pwr.lockArtBackground, ctx.pageScope))
          .get());
  g2->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Allow playback controls while locked"))
          .bindChecked(SettingsCore::bind(pwr.lockAllowControls, ctx.pageScope))
          .get());

  auto* g3 = makeGroup(root, QStringLiteral("Login Screen"));
  auto syncBtnPtr = std::make_shared<QPointer<Button>>();
  auto* syncBtn = makeActionButton(
      QStringLiteral("Sync…"), ButtonVariant::Utility,
      [be, syncBtnPtr, toast = ctx.showToast]() {
        if (*syncBtnPtr) (*syncBtnPtr)->setEnabled(false);
        be->syncGreeterAsync([syncBtnPtr, toast](bool ok, const QString&) {
          if (*syncBtnPtr) (*syncBtnPtr)->setEnabled(true);
          if (ok && toast) toast(QStringLiteral("Login screen updated"));
        });
      },
      Tokens::ControlSize::Sm);
  *syncBtnPtr = syncBtn;
  addActionRow(g3, QStringLiteral("Sync settings to Login Screen"),
               QStringLiteral("Copy active monitor layout and keyboard/touchpad preferences to the greeter"),
               syncBtn, IconId::Monitor);
}

// Privacy & Security Page
void buildPrivacyPage(FlexItem* root, PageContext& ctx) {
  auto* sec = ctx.backend->security();
  auto* fw = ctx.backend->firewall();

  auto* g1 = makeGroup(root, QStringLiteral("Platform Security"));
  auto* luksVal = addValueRow(g1, QStringLiteral("Disk encryption (LUKS)"), QStringLiteral("Checking…"), {}, IconId::Lock);
  auto* sbVal = addValueRow(g1, QStringLiteral("UEFI Secure Boot"), QStringLiteral("Checking…"), {}, IconId::Shield);
  auto* fwVal = addValueRow(g1, QStringLiteral("System Firewall"), QStringLiteral("Checking…"), {}, IconId::ShieldLock);

  auto* g2 = makeGroup(root, QStringLiteral("Portal App Permissions"));
  addLoadingRow(g2, QStringLiteral("Reading xdg-desktop-portal permissions…"));

  auto* emptyPermMsg = lerp::kit::ui::InlineMessage(
                           QStringLiteral("Sandboxed applications prompt before accessing camera, microphone, or location."))
                           .tone(MessageTone::Info)
                           .title(QStringLiteral("No Granted Portal Permissions"))
                           .also([](InlineMessage* m) {
                             m->relayout(true);
                             m->setRevealed(false);
                           })
                           .get();
  root->addChild(emptyPermMsg, 0.0);

  QObject::connect(sec, &SecurityBridge::privacyReady, ctx.pageScope,
                   [luksVal, sbVal, g2, emptyPermMsg, sec](const QVariantMap& info) {
                     const bool luks = info.value(QStringLiteral("luks"),
                                                  info.value(QStringLiteral("luksEncrypted"), false)).toBool();
                     luksVal->setText(luks ? QStringLiteral("Encrypted") : QStringLiteral("Not detected"));
                     const QString sb = info.value(QStringLiteral("sbState"),
                                                   info.value(QStringLiteral("secureBoot"), QStringLiteral("Unknown"))).toString();
                     sbVal->setText(sb.isEmpty() ? QStringLiteral("Unknown") : sb);

                     g2->clearRows();
                     const QVariantList perms = info.value(QStringLiteral("permissions")).toList();
                     if (perms.isEmpty()) {
                       g2->setVisibleInLayout(false);
                       emptyPermMsg->setRevealed(true);
                       return;
                     }
                     g2->setVisibleInLayout(true);
                     emptyPermMsg->setRevealed(false);
                     for (const QVariant& v : perms) {
                       const QVariantMap p = v.toMap();
                       const QString appId = p.value(QStringLiteral("appId")).toString();
                       const QString cat = p.value(QStringLiteral("category")).toString();
                       const QString table = p.value(QStringLiteral("table")).toString();
                       const QString permId = p.value(QStringLiteral("permId")).toString();
                       addActionRow(g2, appId, cat,
                                    makeActionButton(QStringLiteral("Revoke"), ButtonVariant::Utility,
                                                     [sec, table, permId, appId]() {
                                                       sec->revokePortalPermission(table, permId, appId);
                                                     },
                                                     Tokens::ControlSize::Sm),
                                    IconId::Shield);
                     }
                   });

  QObject::connect(fw, &FirewallBridge::firewallReady, ctx.pageScope, [fwVal](const QVariantMap& info) {
    const bool active = info.value(QStringLiteral("active")).toBool();
    const QString be = info.value(QStringLiteral("backend")).toString();
    fwVal->setText(active ? (be.isEmpty() ? QStringLiteral("Active") : QStringLiteral("Active (%1)").arg(be))
                          : QStringLiteral("Inactive"));
  });

  sec->refreshPrivacy();
  fw->refreshFirewall();
}

// Users & Password Page
void buildUsersPage(FlexItem* root, PageContext& ctx) {
  auto* acc = ctx.backend->accounts();
  auto* sec = ctx.backend->security();
  const QString curUser = SettingsBackend::currentUserName();

  auto* g1 = makeGroup(root, QStringLiteral("Current Account"));
  Avatar* curAvatar = nullptr;
  Chip* rolePill = nullptr;
  auto* accountRow = lerp::kit::ui::ActionRow(curUser)
                         .subtitle(QStringLiteral("@") + curUser)
                         .prefix(lerp::kit::ui::Avatar(curUser, Tokens::ControlSize::HeroBtn).ref(curAvatar))
                         .suffix(lerp::kit::ui::Chip(QStringLiteral("Checking…")).ref(rolePill))
                         .get();
  g1->addRow(accountRow);

  addActionRow(g1, QStringLiteral("Login password"),
               QStringLiteral("Change your account password in an interactive terminal"),
               makeActionButton(QStringLiteral("Change…"), ButtonVariant::Utility,
                                []() { SettingsBackend::openTerminalCommand(QStringLiteral("passwd")); },
                                Tokens::ControlSize::Sm),
               IconId::Key);

  auto* fpVal = addValueRow(g1, QStringLiteral("Fingerprint (fprintd)"),
                            QStringLiteral("Checking…"),
                            QStringLiteral("Biometric unlock for login and Polkit prompts"),
                            IconId::Fingerprint);

  auto* g2 = makeGroup(root, QStringLiteral("All Accounts"));
  addLoadingRow(g2, QStringLiteral("Loading user accounts…"));

  QObject::connect(acc, &AccountsBridge::usersReady, ctx.pageScope,
                   [curAvatar, accountRow, rolePill, g2, curUser](const QVariantMap& info) {
                     const QVariantList users = info.value(QStringLiteral("users")).toList();
                     g2->clearRows();
                     int count = 0;
                     for (const QVariant& v : users) {
                       const QVariantMap u = v.toMap();
                       const QString uname = u.value(QStringLiteral("user"),
                                                     u.value(QStringLiteral("username"))).toString();
                       const QString rname = u.value(QStringLiteral("fullName"),
                                                     u.value(QStringLiteral("realName"), uname)).toString();
                       const bool admin = u.value(QStringLiteral("isAdmin")).toBool();
                       const bool self = u.value(QStringLiteral("isSelf")).toBool();
                       const QString display = rname.isEmpty() ? uname : rname;
                       if (self) {
                         curAvatar->setText(display);
                         accountRow->setTitle(display);
                         accountRow->setSubtitle(QStringLiteral("@") + uname);
                         rolePill->setText(admin ? QStringLiteral("Administrator") : QStringLiteral("Standard"));
                       }
                       auto* row = lerp::kit::ui::ActionRow(display)
                                       .subtitle(QStringLiteral("@") + uname)
                                       .prefix(lerp::kit::ui::Avatar(display, Tokens::ControlSize::Md))
                                       .suffix(makeStatusPill(admin ? QStringLiteral("Admin") : QStringLiteral("Standard")))
                                       .get();
                       g2->addRow(row);
                       ++count;
                     }
                     if (count == 0) addValueRow(g2, QStringLiteral("Account"), curUser, {}, IconId::User);
                   });

  QObject::connect(sec, &SecurityBridge::fingerprintReady, ctx.pageScope, [fpVal](const QVariantMap& info) {
    const bool hasReader = info.value(QStringLiteral("hasReader"),
                                      info.value(QStringLiteral("available"), false)).toBool();
    const int enrolled = info.contains(QStringLiteral("fingers"))
        ? static_cast<int>(info.value(QStringLiteral("fingers")).toStringList().size())
        : info.value(QStringLiteral("enrolledCount")).toInt();
    fpVal->setText(!hasReader ? QStringLiteral("No reader")
                              : (enrolled > 0 ? QStringLiteral("%1 enrolled").arg(enrolled) : QStringLiteral("Ready to enroll")));
  });

  acc->refreshUsers();
  sec->refreshFingerprint();
}

// Accessibility Page
void buildAccessibilityPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* a11y = be->a11y();
  auto* audio = be->audio();

  auto& s = be->settings();
  auto* g1 = makeGroup(root, QStringLiteral("Vision"));
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("High contrast"))
          .subtitle(QStringLiteral("Pure black and white surfaces with sharper control boundaries"))
          .icon(IconId::Contrast, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.appearance().highContrast, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Reduce transparency"))
          .subtitle(QStringLiteral("Replace frosted blur with solid opaque surfaces"))
          .bindChecked(SettingsCore::bind(s.glass().reduceTransparency, ctx.pageScope))
          .get());
  g1->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Reduce motion"))
          .subtitle(QStringLiteral("Disable smooth animations and window transitions"))
          .bindChecked(SettingsCore::bind(s.appearance().reduceMotion, ctx.pageScope))
          .get());
  const int curCursorSz = std::clamp(be->currentCursorSize(), 18, 64);
  addNativeSliderRow(
      g1, QStringLiteral("Cursor size"), {}, 18, 64, 2, curCursorSz, QStringLiteral(" px"), 0,
      [be](double v) {
        be->applyGlobalCursor(be->currentCursorTheme(), static_cast<int>(std::lround(v)));
      });
  auto* zoomRow = addNativeSliderRow(
      g1, QStringLiteral("Screen zoom"), {}, 1.0, 4.0, 0.25, 1.0, QStringLiteral("×"), 2,
      [be](double v) { be->setA11yZoomAsync(v); });

  auto* g2 = makeGroup(root, QStringLiteral("Hearing & Speech"));
  auto* monoSw = addSwitchRow(g2, QStringLiteral("Mono audio"),
                              QStringLiteral("Combine left and right audio channels into a single mono stream"),
                              false, [be](bool on) { be->setMonoAudioAsync(on); },
                              IconId::Volume);
  auto* orcaSw = addSwitchRow(g2, QStringLiteral("Screen Reader (Orca)"),
                              QStringLiteral("Read focused windows and UI controls aloud"),
                              false, [a11y](bool on) { a11y->setOrca(on); });
  addActionRow(g2, QStringLiteral("Test speech synthesis"), {},
               makeActionButton(QStringLiteral("Speak Sample"), ButtonVariant::Utility,
                                [a11y]() { a11y->speak(QStringLiteral("sample")); },
                                Tokens::ControlSize::Sm),
               IconId::Speaker);

  QObject::connect(a11y, &A11yBridge::hyprStatusReady, ctx.pageScope,
                   [zoomRow](const QVariantMap& st) {
                     if (st.contains(QStringLiteral("zoom"))) {
                       const double z = std::clamp(st.value(QStringLiteral("zoom"), 1.0).toDouble(), 1.0, 4.0);
                       zoomRow->setValue(z);
                     }
                   });
  QObject::connect(audio, &AudioBridge::audioA11yStatusReady, ctx.pageScope,
                   [monoSw](const QVariantMap& st) {
                     monoSw->setChecked(st.value(QStringLiteral("monoActive"),
                                                 st.value(QStringLiteral("mono"), false)).toBool());
                   });
  QObject::connect(a11y, &A11yBridge::speechStatusReady, ctx.pageScope,
                   [orcaSw](const QVariantMap& st) { orcaSw->setChecked(st.value(QStringLiteral("orcaRunning")).toBool()); });
  a11y->refreshHyprStatus();
  audio->refreshAudioA11yStatus();
  a11y->refreshSpeechStatus();
}

// System / About Page
void buildSystemAboutPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* info = be->sysInfo();
  auto* sd = be->systemd();
  auto* upd = be->updates();

  // Compact device identity banner card (native Card)
  Label* hostLbl = nullptr;
  Label* osSubLbl = nullptr;
  Chip* memChip = nullptr;
  auto* idRow = lerp::kit::ui::HStack()
                    .align(FlexAlign::Center)
                    .spacing(Tokens::Space::Md)
                    .children(
                        lerp::kit::ui::Child(makeHeroIconBox(IconId::Monitor, Tokens::ControlSize::Header, 22.0), 0.0),
                        lerp::kit::ui::VStack()
                            .spacing(Tokens::Space::Xxs)
                            .children(
                                lerp::kit::ui::Text(QStringLiteral("Lerp Workstation"))
                                    .font(Tokens::Type::Title, QFont::DemiBold)
                                    .color(ColorRole::Text)
                                    .elide(TextElide::Right)
                                    .ref(hostLbl),
                                lerp::kit::ui::Text(QStringLiteral("Linux"))
                                    .fontSize(Tokens::Type::BodySm)
                                    .color(ColorRole::TextMuted)
                                    .elide(TextElide::Right)
                                    .ref(osSubLbl))
                            .grow(1.0),
                        lerp::kit::ui::Chip(QStringLiteral("Linux")).ref(memChip))
                    .get();
  makeContentCard(root, idRow);

  // Hardware & Storage
  auto* hwGroup = makeGroup(root, QStringLiteral("Hardware & Storage"));
  auto* cpuVal = addValueRow(hwGroup, QStringLiteral("Processor"), QStringLiteral("Detecting…"));
  auto* gpuVal = addValueRow(hwGroup, QStringLiteral("Graphics"), QStringLiteral("Detecting…"));
  auto* memVal = addValueRow(hwGroup, QStringLiteral("Memory"), QStringLiteral("—"));

  Label* diskTitle = nullptr;
  Label* diskAvail = nullptr;
  ProgressBar* diskBar = nullptr;
  double diskRatio = 0.4;
  bool hasRootVol = false;
  {
    const QStorageInfo rootVol = QStorageInfo::root();
    if (rootVol.isValid() && rootVol.bytesTotal() > 0) {
      hasRootVol = true;
      diskRatio = std::clamp(
          1.0 - static_cast<double>(rootVol.bytesAvailable()) / static_cast<double>(rootVol.bytesTotal()),
          0.0, 1.0);
    }
  }
  auto* diskBody = lerp::kit::ui::VStack()
                       .spacing(Tokens::Space::Sm)
                       .children(
                           lerp::kit::ui::HStack()
                               .align(FlexAlign::Center)
                               .children(
                                   lerp::kit::ui::Text(QStringLiteral("System Volume"))
                                       .font(Tokens::Type::BodySm, QFont::Medium)
                                       .color(ColorRole::Text)
                                       .ref(diskTitle)
                                       .grow(1.0),
                                   lerp::kit::ui::Text(QStringLiteral("Reading…"))
                                       .fontSize(Tokens::Type::Label)
                                       .color(ColorRole::TextMuted)
                                       .align(TextAlign::End)
                                       .ref(diskAvail)),
                           lerp::kit::ui::ProgressBar(diskRatio)
                               .barHeight(6.0)
                               .also([hasRootVol, diskRatio](ProgressBar* b) {
                                 if (hasRootVol) b->setColorRole(diskRatio > 0.85 ? ColorRole::Danger : ColorRole::Accent);
                               })
                               .ref(diskBar))
                       .get();
  makeContentCard(root, diskBody);

  // Software & Updates
  auto* swGroup = makeGroup(root, QStringLiteral("Software & Updates"));
  auto updAction = makeSpinnerAction(QStringLiteral("Check now"));
  auto* updRow = addActionRow(swGroup, QStringLiteral("Software updates"),
                              QStringLiteral("Check for system and desktop package updates"),
                              updAction.container, IconId::Download);
  updAction.button->setOnClick([upd, updAction, updRow]() {
    updAction.setBusy(true, QStringLiteral("Checking…"), QStringLiteral("Check now"));
    updRow->setSubtitle(QStringLiteral("Checking repositories…"));
    upd->checkAll(false);
  });
  auto* osRowVal = addValueRow(swGroup, QStringLiteral("Operating System"), QStringLiteral("Linux"));
  auto* compVal = addValueRow(swGroup, QStringLiteral("Compositor & Shell"), QStringLiteral("Hyprlerp · Lerp Shell"));

  // Date, Time & Language
  auto* sysGroup = makeGroup(root, QStringLiteral("Date, Time & Language"));
  auto* ntpRow = addSwitchRow(sysGroup, QStringLiteral("Automatic date & time"),
                              QStringLiteral("Synchronize system clock via NTP"), true,
                              [sd](bool on) { sd->setNtp(on); }, IconId::Clock);

  auto& s = be->settings();
  auto& sys = s.system();
  const std::vector<QString> langLabels = {
      QStringLiteral("System Default"), QStringLiteral("English"), QStringLiteral("Русский"), QStringLiteral("Español"),
  };
  const std::vector<QString> langCodes = {QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("ru"), QStringLiteral("es")};
  const QString curLang = sys.language.get().isEmpty() ? QStringLiteral("auto") : sys.language.get();
  int lIdx = 0;
  for (int i = 0; i < 4; ++i) {
    if (langCodes[static_cast<std::size_t>(i)] == curLang) lIdx = i;
  }
  auto* langCombo = addComboRow(sysGroup, QStringLiteral("Interface language"), {}, langLabels, lIdx, [&sys, langCodes](int i) {
    if (i >= 0 && i < static_cast<int>(langCodes.size())) {
      sys.language.set(langCodes[static_cast<std::size_t>(i)]);
    }
  }, IconId::Globe);
  sys.language.observe(ctx.pageScope, [langCombo, langCodes](const QString& cur) {
    for (int i = 0; i < static_cast<int>(langCodes.size()); ++i) {
      if (langCodes[static_cast<std::size_t>(i)] == cur) {
        langCombo->setSelectedIndex(i);
        break;
      }
    }
  });
  sysGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Week starts on Monday"))
          .bindChecked(SettingsCore::bind(s.bar().weekStartsMonday, ctx.pageScope))
          .get());

  // Sharing Group (populated dynamically when systemd reports SSH/SMB units)
  auto* shareGroup = makeGroup(root, QStringLiteral("Sharing"));
  shareGroup->setVisibleInLayout(false);

  // Startup & Diagnostics
  auto* mGroup = makeGroup(root, QStringLiteral("Startup & Diagnostics"));
  addNavRow(mGroup, QStringLiteral("Login Items & Extensions"),
            QStringLiteral("Manage autostart applications and background user services"), {},
            IconId::Power, [nav = ctx.navigate]() { nav(QStringLiteral("login-items"), {}); });
  addNavRow(mGroup, QStringLiteral("Configuration Health"),
            QStringLiteral("Inspect schema diagnostics for config.json"), {},
            IconId::Info, [nav = ctx.navigate]() { nav(QStringLiteral("diagnostics"), {}); });
  addNavRow(mGroup, QStringLiteral("About Lerp Settings"),
            QStringLiteral("Version, license, and credits"), {},
            IconId::Sparkles, [win = ctx.win]() {
              showAboutDialog(win, {
                  .icon = IconId::Sliders,
                  .applicationName = QStringLiteral("Lerp Settings"),
                  .version = QStringLiteral("1.0.0"),
                  .developerName = QStringLiteral("Lerp Desktop"),
                  .summary = QStringLiteral("Native C++23 system configuration center for the Lerp desktop environment."),
                  .website = QStringLiteral("https://lerp.org"),
                  .license = QStringLiteral("GPL-3.0"),
                  .credits = {QStringLiteral("Lerp Desktop Team")},
              });
            });

  // Reset Group (ButtonRow + AlertDialog confirmation)
  auto* rGroup = makeGroup(root, QStringLiteral("Reset"));
  addButtonRow(rGroup, QStringLiteral("Reset Appearance Settings"), RowTone::Destructive,
               [win = ctx.win, be, toast = ctx.showToast]() {
                 showAlertDialog(win, {
                     .icon = IconId::Reset,
                     .heading = QStringLiteral("Reset Appearance Settings?"),
                     .body = QStringLiteral("Default dark theme, frosted surfaces, accent color, and typography will be restored."),
                     .responses = {
                         {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
                         {QStringLiteral("reset"), QStringLiteral("Reset"), RowTone::Destructive, true},
                     },
                     .onResponse = [be, toast](const QString& id) {
                       if (id != QLatin1String("reset")) return;
                       be->reset(QStringLiteral("appearance"));
                       be->reset(QStringLiteral("glass"));
                       if (toast) toast(QStringLiteral("Appearance reset to defaults"));
                     },
                 });
               },
               IconId::Reset);

  QObject::connect(info, &SystemInfo::aboutInfoReady, ctx.pageScope,
                   [hostLbl, osSubLbl, memChip, cpuVal, gpuVal, memVal, diskTitle, diskAvail, osRowVal, compVal](const QVariantMap& kv) {
                     const QString hn = kv.value(QStringLiteral("hostname")).toString();
                     if (!hn.isEmpty()) hostLbl->setText(hn);
                     const QString os = kv.value(QStringLiteral("pretty"), kv.value(QStringLiteral("osname"), QStringLiteral("Linux"))).toString();
                     const QString kern = kv.value(QStringLiteral("kernel")).toString();
                     osSubLbl->setText(kern.isEmpty() ? os : QStringLiteral("%1 · Kernel %2").arg(os, kern));
                     osRowVal->setText(os);

                     cpuVal->setText(kv.value(QStringLiteral("cpu"), QStringLiteral("—")).toString());
                     gpuVal->setText(kv.value(QStringLiteral("gpu"), QStringLiteral("—")).toString());
                     const QString mem = kv.value(QStringLiteral("mem"), QStringLiteral("—")).toString();
                     memVal->setText(mem);
                     if (!mem.isEmpty() && mem != QLatin1String("—")) memChip->setText(mem);

                     const QString dt = kv.value(QStringLiteral("disk")).toString();
                     if (!dt.isEmpty()) diskTitle->setText(dt);
                     const QString ds = kv.value(QStringLiteral("disksub")).toString();
                     if (!ds.isEmpty()) diskAvail->setText(ds);

                     const QString hyprV = kv.value(QStringLiteral("hyprland")).toString();
                     const QString shellV = kv.value(QStringLiteral("shell")).toString();
                     if (!hyprV.isEmpty() || !shellV.isEmpty()) {
                       QStringList parts;
                       parts.append(hyprV.isEmpty() ? QStringLiteral("Hyprlerp")
                                                    : QStringLiteral("Hyprlerp %1").arg(hyprV));
                       parts.append(shellV.isEmpty() ? QStringLiteral("Lerp Shell")
                                                     : QStringLiteral("Lerp Shell %1").arg(shellV));
                       compVal->setText(parts.join(QStringLiteral(" · ")));
                     }
                   });

  QObject::connect(sd, &SystemdBridge::timedateReady, ctx.pageScope, [ntpRow](const QVariantMap& td) {
    const bool avail = td.value(QStringLiteral("available"), true).toBool();
    ntpRow->setEnabled(avail);
    ntpRow->toggleSwitch()->setEnabled(avail);
    ntpRow->setChecked(td.value(QStringLiteral("ntp"), true).toBool());
    const QString tz = td.value(QStringLiteral("timezone")).toString();
    ntpRow->setSubtitle(tz.isEmpty() ? QStringLiteral("Synchronize system clock via NTP")
                                     : QStringLiteral("Time zone · %1").arg(tz));
  });

  QObject::connect(sd, &SystemdBridge::sharingReady, ctx.pageScope, [shareGroup, sd](const QVariantMap& sh) {
    const bool ok = sh.value(QStringLiteral("systemdOk")).toBool();
    const bool hasSsh = sh.value(QStringLiteral("sshInstalled")).toBool();
    const bool hasSmb = sh.value(QStringLiteral("smbInstalled")).toBool();
    shareGroup->clearRows();
    shareGroup->setVisibleInLayout(ok && (hasSsh || hasSmb));
    if (!ok || (!hasSsh && !hasSmb)) return;

    if (hasSsh) {
      const QString su = sh.value(QStringLiteral("sshUnit"), QStringLiteral("sshd.service")).toString();
      const bool sshActive = sh.value(QStringLiteral("sshActive")).toBool();
      auto* row = addSwitchRow(shareGroup, QStringLiteral("Remote login (SSH)"),
                               sshActive ? QStringLiteral("Accepting SSH connections") : QStringLiteral("Disabled"),
                               sshActive, {}, IconId::Terminal);
      row->setOnToggled([sd, su, row](bool on) {
        sd->setUnitEnabled(su, on, true);
        row->setSubtitle(on ? QStringLiteral("Accepting SSH connections") : QStringLiteral("Disabled"));
      });
    }
    if (hasSmb) {
      const QString smu = sh.value(QStringLiteral("smbUnit"), QStringLiteral("smb.service")).toString();
      const bool smbActive = sh.value(QStringLiteral("smbActive")).toBool();
      auto* row = addSwitchRow(shareGroup, QStringLiteral("File sharing (SMB)"),
                               smbActive ? QStringLiteral("Sharing folders over local network") : QStringLiteral("Disabled"),
                               smbActive, {}, IconId::Share);
      row->setOnToggled([sd, smu, row](bool on) {
        sd->setUnitEnabled(smu, on, true);
        row->setSubtitle(on ? QStringLiteral("Sharing folders over local network") : QStringLiteral("Disabled"));
      });
    }
  });

  QObject::connect(upd, &UpdatesBridge::checkFinished, ctx.pageScope, [updAction, updRow](const QVariantMap& res) {
    updAction.setBusy(false, QStringLiteral("Checking…"), QStringLiteral("Check now"));
    const int total = res.value(QStringLiteral("pkgCount")).toInt() + res.value(QStringLiteral("flatpakCount")).toInt();
    updRow->setSubtitle(total > 0
                            ? QStringLiteral("%1 update%2 available").arg(total).arg(total == 1 ? QString() : QStringLiteral("s"))
                            : QStringLiteral("System is up to date"));
  });

  info->refreshAboutInfo();
  sd->refreshTimedate();
  sd->refreshSharing();
}

// Login Items Sub-Page
void buildLoginItemsPage(FlexItem* root, PageContext& /*ctx*/) {
  const QDir dir(QDir::homePath() + QStringLiteral("/.config/autostart"));
  const QFileInfoList files = dir.exists()
      ? dir.entryInfoList({QStringLiteral("*.desktop")}, QDir::Files | QDir::Readable, QDir::Name)
      : QFileInfoList{};
  if (files.isEmpty()) {
    makeStatusCard(root, IconId::Power, QStringLiteral("No User Autostart Entries"),
                   QStringLiteral("~/.config/autostart does not contain any desktop launchers."));
  } else {
    auto* g1 = makeGroup(root, QStringLiteral("Autostart Applications (~/.config/autostart)"));
    for (const QFileInfo& fi : files) {
      addValueRow(g1, fi.completeBaseName(), fi.fileName());
    }
  }

  auto* svcGroup = makeGroup(root, QStringLiteral("Lerp User Services"));
  addValueRow(svcGroup, QStringLiteral("lerp-settingsd.service"), QStringLiteral("Headless single-writer settings daemon"));
  addValueRow(svcGroup, QStringLiteral("lerpkit-pool.service"), QStringLiteral("Pre-warmed C++23 app pool"));
  addValueRow(svcGroup, QStringLiteral("xdg-desktop-portal-lerp"), QStringLiteral("XDG Settings v2, FileChooser & screen portal"));
}

// Configuration Health / Diagnostics Sub-Page
void buildDiagnosticsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* g1 = makeGroup(root, QStringLiteral("Settings Engine Status"));
  addValueRow(g1, QStringLiteral("Authority"),
              be->daemonBacked() ? QStringLiteral("lerp-settingsd (RO D-Bus + Private Admin Bus)")
                                 : QStringLiteral("Disconnected (lerp-settingsd offline)"));
  addValueRow(g1, QStringLiteral("Configuration directory"), be->configDirectory());
  addValueRow(g1, QStringLiteral("Schema version"), QStringLiteral("v%1").arg(be->schemaVersion()));

  const QVariantList diags = be->storeDiagnostics();
  if (diags.isEmpty()) {
    auto* okMsg = lerp::kit::ui::InlineMessage(
                      QStringLiteral("lerp-settingsd is online and config.json is writable."))
                      .tone(MessageTone::Positive)
                      .title(QStringLiteral("Settings Store Healthy"))
                      .get();
    root->addChild(okMsg, 0.0);
  } else {
    bool hasError = false;
    for (const QVariant& item : diags) {
      if (item.toMap().value(QStringLiteral("severity")).toString() == QLatin1String("error"))
        hasError = true;
    }
    auto* warnMsg = lerp::kit::ui::InlineMessage(
                        diags.first().toMap().value(QStringLiteral("message")).toString())
                        .tone(hasError ? MessageTone::Danger : MessageTone::Warning)
                        .title(hasError
                                   ? QStringLiteral("Settings Store Unavailable or Write-Blocked")
                                   : QStringLiteral("%1 Validation Notice%2")
                                         .arg(diags.size())
                                         .arg(diags.size() == 1 ? QString() : QStringLiteral("s")))
                        .get();
    root->addChild(warnMsg, 0.0);

    auto* g2 = makeGroup(root, QStringLiteral("Diagnostic Notices"));
    for (const QVariant& item : diags) {
      const QVariantMap d = item.toMap();
      addValueRow(g2, d.value(QStringLiteral("code"), QStringLiteral("Notice")).toString(),
                  d.value(QStringLiteral("message")).toString());
    }
  }
}

} // namespace lerp::settings
