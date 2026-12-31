#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"
#include "LerpReleaseManager.hpp"

#include "AccountsBridge.h"
#include "FirewallBridge.h"
#include "SecurityBridge.h"
#include "SystemInfo.h"
#include "SystemdBridge.h"
#include "UpdatesBridge.h"

#include <lerp/kit/UI.hpp>

#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QStorageInfo>
#include <QSysInfo>

#include <algorithm>
#include <memory>
#include <unistd.h>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

constexpr qreal kHealthReportHeight = 240.0;
constexpr qreal kHealthReportDialogWidth = 500.0;
constexpr qreal kModalDialogWidth = 440.0;
constexpr qreal kEnrollLogHeight = 160.0;

QString formatByteSize(qint64 bytes) {
  if (bytes <= 0) return QStringLiteral("0 B");
  static const char* const kUnits[] = {"B", "KB", "MB", "GB", "TB"};
  double val = static_cast<double>(bytes);
  int unitIdx = 0;
  while (val >= 1024.0 && unitIdx < 4) {
    val /= 1024.0;
    ++unitIdx;
  }
  return unitIdx == 0
             ? QStringLiteral("%1 B").arg(bytes)
             : QStringLiteral("%1 %2").arg(QString::number(val, 'f', val < 10.0 ? 1 : 0),
                                           QLatin1String(kUnits[unitIdx]));
}

QString sanitizeStaticHostname(const QString& input) {
  QString out;
  out.reserve(63);
  bool prevHyphen = false;
  for (const QChar ch : input.trimmed().toLower()) {
    const ushort u = ch.unicode();
    if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) {
      out.append(ch);
      prevHyphen = false;
    } else if ((ch == QLatin1Char('-') || ch == QLatin1Char(' ') || ch == QLatin1Char('_')) &&
               !out.isEmpty() && !prevHyphen) {
      out.append(QLatin1Char('-'));
      prevHyphen = true;
    }
    if (out.size() >= 63) break;
  }
  while (out.endsWith(QLatin1Char('-'))) out.chop(1);
  return out;
}

void applyAvatarImage(const QPointer<Avatar>& avatar, const QString& iconPath) {
  if (!avatar || iconPath.isEmpty()) return;
  const QFileInfo fi(iconPath);
  if (!fi.exists() || !fi.isFile() || !fi.isReadable()) return;
  QImage img(iconPath);
  if (!img.isNull()) avatar->setImage(img);
}

QString formatAutoLoginStatus(const QVariantMap& info) {
  const QString user = info.value(QStringLiteral("autoLoginUser")).toString().trimmed();
  const QString src = info.value(QStringLiteral("autoLoginSrc")).toString().trimmed();
  if (user.isEmpty()) return QStringLiteral("Disabled");
  return src.isEmpty() ? QStringLiteral("Enabled (%1)").arg(user)
                       : QStringLiteral("Enabled (%1 · %2)").arg(user, src);
}

void buildLerpDesktopSection(FlexItem* root, PageContext& ctx) {
  auto* rel = ctx.backend->lerpRelease();
  auto* lerpGroup = makeGroup(root, QStringLiteral("Lerp Desktop"));

  Label* releaseValLbl = nullptr;
  auto* releaseRow = lerp::kit::ui::ActionRow(QStringLiteral("Installed release"))
                         .icon(IconId::Layers, ColorRole::TextMuted)
                         .suffix(lerp::kit::ui::Text(QStringLiteral("—"))
                                     .fontSize(Tokens::Type::BodySm)
                                     .color(ColorRole::TextSecondary)
                                     .align(TextAlign::End)
                                     .elide(TextElide::Left)
                                     .ref(releaseValLbl))
                         .get();
  lerpGroup->addRow(releaseRow);

  auto lerpUpdAction = makeSpinnerAction(QStringLiteral("Update Now"));
  auto* lerpUpdRow = addActionRow(lerpGroup, QStringLiteral("Updates"),
                                  QStringLiteral("Check for and install system releases"),
                                  lerpUpdAction.container, IconId::Download);

  auto rollbackAction = makeSpinnerAction(QStringLiteral("Roll Back"));
  auto* rollbackRow = addActionRow(lerpGroup, QStringLiteral("Previous release"),
                                   QStringLiteral("No previous release available"),
                                   rollbackAction.container, IconId::History);

  auto doctorPill = makeSemanticPill(QStringLiteral("Healthy"), ColorRole::SurfaceHigh, ColorRole::Success);
  doctorPill.pill->setVisibleInLayout(false);

  auto* doctorDetailsBtn = makeActionButton(QStringLiteral("Details…"), ButtonVariant::Utility, {});
  doctorDetailsBtn->setVisibleInLayout(false);

  auto doctorAction = makeSpinnerAction(QStringLiteral("Run Check"));
  auto* doctorSuffix = lerp::kit::ui::HStack()
                           .align(FlexAlign::Center)
                           .spacing(Tokens::Space::Sm)
                           .children(lerp::kit::ui::Child(doctorPill.pill, 0.0),
                                     lerp::kit::ui::Child(doctorDetailsBtn, 0.0),
                                     lerp::kit::ui::Child(doctorAction.container, 0.0))
                           .get();
  auto* doctorRow = addActionRow(lerpGroup, QStringLiteral("Health check"),
                                 QStringLiteral("Verify runtime integrity, portals, and session setup"),
                                 doctorSuffix, IconId::Shield);

  auto* lerpNotice = lerp::kit::ui::InlineMessage()
                         .tone(MessageTone::Info)
                         .dismissible(true)
                         .also([](InlineMessage* m) {
                           m->relayout(true);
                           m->setRevealed(false);
                         })
                         .get();
  root->addChild(lerpNotice, 0.0);

  QPointer<Window> safeWin(ctx.win);
  QPointer<LerpReleaseManager> safeRel(rel);
  QPointer<ActionRow> safeReleaseRow(releaseRow);
  QPointer<Label> safeReleaseVal(releaseValLbl);
  QPointer<ActionRow> safeLerpUpdRow(lerpUpdRow);
  QPointer<ActionRow> safeRollbackRow(rollbackRow);
  QPointer<ActionRow> safeDoctorRow(doctorRow);
  QPointer<Button> safeDoctorDetailsBtn(doctorDetailsBtn);
  QPointer<FlexItem> safeDoctorSuffix(doctorSuffix);
  QPointer<InlineMessage> safeLerpNotice(lerpNotice);

  auto showDoctorDetails = [safeWin, safeRel]() {
    if (!safeWin || !safeRel) return;
    const auto& maybeRep = safeRel->lastDoctorReport();
    if (!maybeRep) return;
    const DoctorReport& rep = *maybeRep;

    ScrollView* scroll = nullptr;
    auto* frame = lerp::kit::ui::Box()
                      .bg(ColorRole::Surface, Tokens::Radius::Md)
                      .fixedHeight(kHealthReportHeight)
                      .children(lerp::kit::ui::ScrollView()
                                    .contentPadding(Tokens::Space::Md)
                                    .contentSpacing(Tokens::Space::Sm)
                                    .ref(scroll)
                                    .grow(1.0))
                      .get();
    FlexItem* list = scroll->content();

    if (!rep.checks.empty()) {
      for (const DoctorCheckItem& item : rep.checks) {
        QString badgeText;
        ColorRole badgeFg = ColorRole::Success;
        switch (item.status) {
          case DoctorCheckStatus::Pass:
            badgeText = QStringLiteral("PASS");
            badgeFg = ColorRole::Success;
            break;
          case DoctorCheckStatus::Warn:
            badgeText = QStringLiteral("WARN");
            badgeFg = ColorRole::Warning;
            break;
          case DoctorCheckStatus::Fail:
            badgeText = QStringLiteral("FAIL");
            badgeFg = ColorRole::Danger;
            break;
        }
        auto tagBadge = lerp::kit::makeBadge(badgeText, ColorRole::SurfaceHigh, badgeFg,
                                             Tokens::Radius::Pill);
        tagBadge.root->setPadding(Tokens::Space::Xxs, Tokens::Space::Sm);
        tagBadge.label->setFontSize(Tokens::Type::Caption);

        auto* rowBox =
            lerp::kit::ui::HStack()
                .align(FlexAlign::Start)
                .spacing(Tokens::Space::Sm)
                .children(
                    lerp::kit::ui::Child(tagBadge.root, 0.0),
                    lerp::kit::ui::VStack()
                        .spacing(Tokens::Space::Xxs)
                        .children(
                            lerp::kit::ui::Text(item.name)
                                .font(Tokens::Type::BodySm, QFont::Medium)
                                .color(ColorRole::Text)
                                .wrap(true),
                            lerp::kit::ui::When(!item.detail.isEmpty(), [&]() {
                              return lerp::kit::ui::Text(item.detail)
                                  .fontSize(Tokens::Type::Caption)
                                  .color(ColorRole::TextMuted)
                                  .wrap(true);
                            }))
                        .grow(1.0))
                .get();
        list->addChild(rowBox, 0.0);
      }
    } else {
      auto* rawLbl = lerp::kit::ui::Text(
                         rep.rawOutput.isEmpty() ? rep.summaryLine : rep.rawOutput)
                         .fontSize(Tokens::Type::BodySm)
                         .color(ColorRole::TextSecondary)
                         .wrap(true)
                         .get();
      list->addChild(rawLbl, 0.0);
    }

    const IconId dlgIcon = rep.status == DoctorStatus::Broken
                               ? IconId::XCircle
                               : (rep.status == DoctorStatus::Degraded ? IconId::Info
                                                                       : IconId::CircleCheck);
    showAlertDialog(safeWin, {
        .icon = dlgIcon,
        .heading = QStringLiteral("System Health Report"),
        .body = rep.summaryLine,
        .extraChild = frame,
        .responses = {
            {QStringLiteral("close"), QStringLiteral("Close"), RowTone::Default, true},
        },
        .width = kHealthReportDialogWidth,
        .onResponse = {},
    });
  };

  doctorDetailsBtn->setOnClick(showDoctorDetails);

  auto syncLerpUi = [safeRel, safeReleaseRow, safeReleaseVal, safeLerpUpdRow, safeRollbackRow,
                     safeDoctorRow, doctorPill, safeDoctorDetailsBtn,
                     safeDoctorSuffix, lerpUpdAction, rollbackAction, doctorAction]() {
    if (!safeRel || !safeReleaseRow || !safeReleaseVal || !safeLerpUpdRow || !safeRollbackRow ||
        !safeDoctorRow) {
      return;
    }
    const LerpReleaseInfo& ri = safeRel->info();
    const bool mutating = safeRel->isMutating();

    if (ri.hasLedger) {
      safeReleaseVal->setText(QStringLiteral("%1 · %2").arg(ri.version, ri.channel));
      safeReleaseRow->setSubtitle(
          ri.currentTargetLabel.isEmpty()
              ? QStringLiteral("Prefix: %1").arg(ri.prefix)
              : QStringLiteral("Active: %1").arg(ri.currentTargetLabel));
    } else if (ri.hasCurrentLink) {
      safeReleaseVal->setText(QStringLiteral("Development build"));
      safeReleaseRow->setSubtitle(
          ri.currentTargetLabel.isEmpty()
              ? QStringLiteral("%1/current").arg(ri.prefix)
              : QStringLiteral("%1/current → %2").arg(ri.prefix, ri.currentTargetLabel));
    } else {
      safeReleaseVal->setText(QStringLiteral("Not managed"));
      safeReleaseRow->setSubtitle(QStringLiteral("No managed system release detected"));
    }

    lerpUpdAction.setBusy(safeRel->isUpdateRunning(), QStringLiteral("Updating…"),
                          QStringLiteral("Update Now"));
    if (safeRel->isUpdateRunning()) {
      safeLerpUpdRow->setSubtitle(QStringLiteral("Checking for and downloading updates…"));
    } else {
      if (lerpUpdAction.button) {
        lerpUpdAction.button->setEnabled(ri.hasLedger && ri.hasLerpUp() && !mutating);
      }
      if (!ri.hasLerpUp()) {
        safeLerpUpdRow->setSubtitle(QStringLiteral("Release updater not installed"));
      } else if (!ri.hasLedger) {
        safeLerpUpdRow->setSubtitle(QStringLiteral("Available only on managed installations"));
      } else if (const auto& out = safeRel->lastUpdateOutcome()) {
        safeLerpUpdRow->setSubtitle(out->headline);
      } else {
        safeLerpUpdRow->setSubtitle(QStringLiteral("Check for and install system releases"));
      }
    }

    rollbackAction.setBusy(safeRel->isRollbackRunning(), QStringLiteral("Rolling back…"),
                           QStringLiteral("Roll Back"));
    if (safeRel->isRollbackRunning()) {
      safeRollbackRow->setEnabled(true);
      safeRollbackRow->setSubtitle(
          ri.previousTargetLabel.isEmpty()
              ? QStringLiteral("Rolling back to previous release…")
              : QStringLiteral("Rolling back to %1…").arg(ri.previousTargetLabel));
    } else if (ri.hasLedger && ri.rollbackAvailable) {
      safeRollbackRow->setEnabled(true);
      if (rollbackAction.button) rollbackAction.button->setEnabled(ri.hasLerpUp() && !mutating);
      if (const auto& out = safeRel->lastRollbackOutcome()) {
        safeRollbackRow->setSubtitle(out->headline);
      } else if (ri.hasLerpUp()) {
        safeRollbackRow->setSubtitle(QStringLiteral("Roll back to %1").arg(ri.previousTargetLabel));
      } else {
        safeRollbackRow->setSubtitle(
            QStringLiteral("Roll back to %1 · Release updater not installed")
                .arg(ri.previousTargetLabel));
      }
    } else {
      safeRollbackRow->setEnabled(false);
      if (const auto& out = safeRel->lastRollbackOutcome()) {
        safeRollbackRow->setSubtitle(out->headline);
      } else {
        safeRollbackRow->setSubtitle(QStringLiteral("No previous release available"));
      }
    }

    doctorAction.setBusy(safeRel->isDoctorRunning(), QStringLiteral("Checking…"),
                         QStringLiteral("Run Check"));
    if (safeRel->isDoctorRunning()) {
      safeDoctorRow->setSubtitle(QStringLiteral("Checking system health…"));
      if (doctorPill.pill) doctorPill.pill->setVisibleInLayout(false);
      if (safeDoctorDetailsBtn) safeDoctorDetailsBtn->setVisibleInLayout(false);
    } else {
      if (doctorAction.button) doctorAction.button->setEnabled(ri.hasLerpUp());
      if (!ri.hasLerpUp()) {
        safeDoctorRow->setSubtitle(QStringLiteral("Release updater not installed"));
        if (doctorPill.pill) doctorPill.pill->setVisibleInLayout(false);
        if (safeDoctorDetailsBtn) safeDoctorDetailsBtn->setVisibleInLayout(false);
      } else if (const auto& maybeRep = safeRel->lastDoctorReport()) {
        const DoctorReport& rep = *maybeRep;
        QString pillText;
        ColorRole pillColor = ColorRole::TextMuted;
        switch (rep.status) {
          case DoctorStatus::Healthy:
            pillText = QStringLiteral("Healthy");
            pillColor = ColorRole::Success;
            break;
          case DoctorStatus::Degraded:
            pillText = QStringLiteral("Degraded");
            pillColor = ColorRole::Warning;
            break;
          case DoctorStatus::Broken:
            pillText = QStringLiteral("Broken");
            pillColor = ColorRole::Danger;
            break;
          case DoctorStatus::Unknown:
            pillText = QStringLiteral("Unknown");
            pillColor = ColorRole::TextMuted;
            break;
        }
        updateSemanticPill(doctorPill, pillText, ColorRole::SurfaceHigh, pillColor);
        if (doctorPill.pill) doctorPill.pill->setVisibleInLayout(true);
        if (safeDoctorDetailsBtn) safeDoctorDetailsBtn->setVisibleInLayout(rep.hasIssues());

        if (rep.passCount > 0 || rep.warnCount > 0 || rep.failCount > 0) {
          QStringList parts;
          parts << QStringLiteral("%1 passed").arg(rep.passCount);
          if (rep.warnCount > 0) {
            parts << QStringLiteral("%1 warning%2")
                         .arg(rep.warnCount)
                         .arg(rep.warnCount == 1 ? QString() : QStringLiteral("s"));
          }
          if (rep.failCount > 0) {
            parts << QStringLiteral("%1 failed").arg(rep.failCount);
          }
          safeDoctorRow->setSubtitle(parts.join(QStringLiteral(", ")));
        } else {
          safeDoctorRow->setSubtitle(rep.summaryLine);
        }
      } else {
        safeDoctorRow->setSubtitle(
            QStringLiteral("Verify runtime integrity, portals, and session setup"));
        if (doctorPill.pill) doctorPill.pill->setVisibleInLayout(false);
        if (safeDoctorDetailsBtn) safeDoctorDetailsBtn->setVisibleInLayout(false);
      }
    }
    relayoutAncestors(safeDoctorSuffix);
  };

  lerpUpdAction.button->setOnClick([safeRel]() {
    if (safeRel) safeRel->startUpdate();
  });

  rollbackAction.button->setOnClick([safeWin, safeRel]() {
    if (!safeWin || !safeRel || safeRel->isMutating()) return;
    const QString target = safeRel->info().previousTargetLabel;
    showDestructiveConfirmDialog(
        safeWin, IconId::History, QStringLiteral("Roll Back System?"),
        target.isEmpty()
            ? QStringLiteral("Switch back to the previous release. Log out or reboot after rollback to apply.")
            : QStringLiteral("Switch the active release back to %1. Log out or reboot after rollback to apply.")
                  .arg(target),
        QStringLiteral("Roll Back"), [safeRel]() {
          if (safeRel) safeRel->startRollback();
        });
  });

  doctorAction.button->setOnClick([safeRel]() {
    if (safeRel) safeRel->startDoctor();
  });

  auto showNotice = [safeLerpNotice, toast = ctx.showToast](bool ok, const QString& title,
                                                            const QString& msg) {
    if (safeLerpNotice) {
      safeLerpNotice->setTone(ok ? MessageTone::Positive : MessageTone::Danger);
      safeLerpNotice->setTitle(title);
      safeLerpNotice->setText(msg);
      safeLerpNotice->setRevealed(true);
      relayoutAncestors(safeLerpNotice);
    }
    if (toast) toast(msg);
  };

  QObject::connect(rel, &LerpReleaseManager::stateChanged, ctx.pageScope, syncLerpUi);
  QObject::connect(rel, &LerpReleaseManager::updateFinished, ctx.pageScope,
                   [showNotice](bool ok, const QString& msg) {
                     showNotice(ok, ok ? QStringLiteral("System Updated")
                                       : QStringLiteral("Update Failed"),
                                msg);
                   });
  QObject::connect(rel, &LerpReleaseManager::rollbackFinished, ctx.pageScope,
                   [showNotice](bool ok, const QString& msg) {
                     showNotice(ok, ok ? QStringLiteral("Rollback Complete")
                                       : QStringLiteral("Rollback Failed"),
                                msg);
                   });

  rel->refreshInfo();
}

} // namespace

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
  QPointer<ComboRow> safeLockCombo(lockCombo);
  pwr.idleLockMinutes.observe(ctx.pageScope, [safeLockCombo, lockMins, findIdx](int v) {
    if (safeLockCombo) safeLockCombo->setSelectedIndex(findIdx(lockMins, v));
  });
  auto* blankCombo = addComboRow(g1, QStringLiteral("Turn display off after"),
                                 QStringLiteral("Blank monitors when idle"), lockLabels,
                                 findIdx(lockMins, pwr.idleBlankMinutes.get()),
                                 [&pwr, lockMins](int i) {
                                   if (i >= 0 && i < static_cast<int>(lockMins.size())) {
                                     pwr.idleBlankMinutes.set(lockMins[static_cast<std::size_t>(i)]);
                                   }
                                 });
  QPointer<ComboRow> safeBlankCombo(blankCombo);
  pwr.idleBlankMinutes.observe(ctx.pageScope, [safeBlankCombo, lockMins, findIdx](int v) {
    if (safeBlankCombo) safeBlankCombo->setSelectedIndex(findIdx(lockMins, v));
  });
  auto* suspendCombo = addComboRow(g1, QStringLiteral("Suspend system after"),
                                   QStringLiteral("Enter low-power sleep when idle"), lockLabels,
                                   findIdx(lockMins, pwr.idleSuspendMinutes.get()),
                                   [&pwr, lockMins](int i) {
                                     if (i >= 0 && i < static_cast<int>(lockMins.size())) {
                                       pwr.idleSuspendMinutes.set(lockMins[static_cast<std::size_t>(i)]);
                                     }
                                   });
  QPointer<ComboRow> safeSuspendCombo(suspendCombo);
  pwr.idleSuspendMinutes.observe(ctx.pageScope, [safeSuspendCombo, lockMins, findIdx](int v) {
    if (safeSuspendCombo) safeSuspendCombo->setSelectedIndex(findIdx(lockMins, v));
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
  QPointer<ComboRow> safeMatCombo(matCombo);
  pwr.lockClockMaterial.observe(ctx.pageScope, [safeMatCombo, styleKeys](const QString& cur) {
    if (!safeMatCombo) return;
    for (int i = 0; i < static_cast<int>(styleKeys.size()); ++i) {
      if (styleKeys[static_cast<std::size_t>(i)] == cur) {
        safeMatCombo->setSelectedIndex(i);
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
  QPointer<SettingsBackend> safeBe(be);
  QPointer<Window> safeWin(ctx.win);
  auto syncAction = makeSpinnerAction(QStringLiteral("Sync…"));
  syncAction.button->setOnClick([safeBe, safeWin, syncAction, toast = ctx.showToast]() {
    if (!safeBe) return;
    syncAction.setBusy(true, QStringLiteral("Syncing…"), QStringLiteral("Sync…"));
    safeBe->syncGreeterAsync([safeWin, syncAction, toast](bool ok, const QString& err) {
      syncAction.setBusy(false, QStringLiteral("Syncing…"), QStringLiteral("Sync…"));
      if (safeWin && toast) {
        toast(ok ? QStringLiteral("Login screen updated")
                 : (err.isEmpty() ? QStringLiteral("Could not sync login screen settings") : err));
      }
    });
  });
  addActionRow(g3, QStringLiteral("Sync settings to Login Screen"),
               QStringLiteral("Copy active monitor layout and keyboard/touchpad preferences to the greeter"),
               syncAction.container, IconId::Monitor);
}

// Privacy & Security Page
void buildPrivacyPage(FlexItem* root, PageContext& ctx) {
  auto* sec = ctx.backend->security();
  auto* fw = ctx.backend->firewall();

  auto* secGroup = makeGroup(root, QStringLiteral("Platform Security"));
  auto luksPill = makeSemanticPill(QStringLiteral("Checking…"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
  auto sbPill = makeSemanticPill(QStringLiteral("Checking…"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
  auto fwPill = makeSemanticPill(QStringLiteral("Checking…"), ColorRole::SurfaceHigh, ColorRole::TextMuted);

  auto* luksRow = addActionRow(secGroup, QStringLiteral("Disk Encryption (LUKS)"),
                               QStringLiteral("Full-disk encryption for system storage"),
                               luksPill.pill, IconId::Lock);
  auto* sbRow = addActionRow(secGroup, QStringLiteral("UEFI Secure Boot"),
                             QStringLiteral("Verify signed bootloaders and kernel images"),
                             sbPill.pill, IconId::Shield);
  auto* fwRow = addActionRow(secGroup, QStringLiteral("System Firewall"),
                             QStringLiteral("Filter incoming network connections"),
                             fwPill.pill, IconId::ShieldLock);

  auto* histGroup = makeGroup(root, QStringLiteral("Data & Cleanup"));
  addNavRow(histGroup, QStringLiteral("File History & Trash"),
            QStringLiteral("Manage recent files, trash, and temporary files"), {},
            IconId::Trash, [nav = ctx.navigate]() {
              if (nav) nav(QStringLiteral("privacy-history"), {});
            });

  auto* permGroup = makeGroup(root, QStringLiteral("Portal App Permissions"));
  addLoadingRow(permGroup, QStringLiteral("Reading xdg-desktop-portal permissions…"));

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

  QPointer<ActionRow> safeLuksRow(luksRow);
  QPointer<ActionRow> safeSbRow(sbRow);
  QPointer<ActionRow> safeFwRow(fwRow);
  QPointer<PreferencesGroup> safePermGroup(permGroup);
  QPointer<InlineMessage> safeEmptyPerm(emptyPermMsg);
  QPointer<SecurityBridge> safeSec(sec);
  QPointer<FirewallBridge> safeFw(fw);

  QObject::connect(sec, &SecurityBridge::privacyReady, ctx.pageScope,
                   [luksPill, safeLuksRow, sbPill, safeSbRow,
                    safePermGroup, safeEmptyPerm, safeSec](const QVariantMap& info) {
                     const bool luks = info.value(QStringLiteral("luks"),
                                                  info.value(QStringLiteral("luksEncrypted"), false)).toBool();
                     updateSemanticPill(luksPill,
                                        luks ? QStringLiteral("Encrypted") : QStringLiteral("Not encrypted"),
                                        ColorRole::SurfaceHigh,
                                        luks ? ColorRole::Success : ColorRole::Warning);
                     if (safeLuksRow) {
                       safeLuksRow->setSubtitle(
                           luks ? QStringLiteral("Encrypted LUKS volume detected")
                                : QStringLiteral("No encrypted LUKS storage detected"));
                     }

                     const QString sbRaw = info.value(QStringLiteral("sbState"),
                                                      info.value(QStringLiteral("secureBoot"),
                                                                 QStringLiteral("unknown"))).toString().trimmed();
                     const QString sbLower = sbRaw.toLower();
                     if (sbLower == QLatin1String("enabled")) {
                       updateSemanticPill(sbPill, QStringLiteral("Enabled"), ColorRole::SurfaceHigh, ColorRole::Success);
                       if (safeSbRow) safeSbRow->setSubtitle(QStringLiteral("Firmware verifies signed boot images"));
                     } else if (sbLower == QLatin1String("disabled")) {
                       updateSemanticPill(sbPill, QStringLiteral("Disabled"), ColorRole::SurfaceHigh, ColorRole::Warning);
                       if (safeSbRow) safeSbRow->setSubtitle(QStringLiteral("Secure Boot is currently disabled in firmware"));
                     } else {
                       updateSemanticPill(sbPill, QStringLiteral("Unknown"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
                       if (safeSbRow) safeSbRow->setSubtitle(QStringLiteral("Unable to determine UEFI Secure Boot state"));
                     }

                     if (!safePermGroup || !safeEmptyPerm) return;
                     safePermGroup->clearRows();
                     const QVariantList perms = info.value(QStringLiteral("permissions")).toList();
                     if (perms.isEmpty()) {
                       safePermGroup->setVisibleInLayout(false);
                       safeEmptyPerm->setRevealed(true);
                       relayoutAncestors(safeEmptyPerm);
                       return;
                     }
                     safePermGroup->setVisibleInLayout(true);
                     safeEmptyPerm->setRevealed(false);
                     for (const QVariant& v : perms) {
                       const QVariantMap p = v.toMap();
                       const QString appId = p.value(QStringLiteral("appId")).toString();
                       const QString cat = p.value(QStringLiteral("category")).toString();
                       const QString table = p.value(QStringLiteral("table")).toString();
                       const QString permId = p.value(QStringLiteral("permId")).toString();
                       addActionRow(safePermGroup, appId, cat,
                                    makeActionButton(QStringLiteral("Revoke"), ButtonVariant::Utility,
                                                     [safeSec, table, permId, appId]() {
                                                       if (safeSec) safeSec->revokePortalPermission(table, permId, appId);
                                                     },
                                                     Tokens::ControlSize::Sm),
                                    IconId::Shield);
                     }
                   });

  QObject::connect(sec, &SecurityBridge::privacyChanged, ctx.pageScope, [safeSec]() {
    if (safeSec) safeSec->refreshPrivacy();
  });

  QObject::connect(fw, &FirewallBridge::firewallReady, ctx.pageScope,
                   [fwPill, safeFwRow](const QVariantMap& info) {
                     const bool active = info.value(QStringLiteral("active")).toBool();
                     const QString backend = info.value(QStringLiteral("backend")).toString().trimmed();
                     const QString pillText = active
                                                  ? (backend.isEmpty() ? QStringLiteral("Active")
                                                                       : QStringLiteral("Active (%1)").arg(backend))
                                                  : QStringLiteral("Inactive");
                     updateSemanticPill(fwPill, pillText, ColorRole::SurfaceHigh,
                                        active ? ColorRole::Success : ColorRole::Warning);
                     if (safeFwRow) {
                       safeFwRow->setSubtitle(
                           active ? QStringLiteral("Incoming traffic is protected by %1")
                                        .arg(backend.isEmpty() ? QStringLiteral("system firewall") : backend)
                                  : QStringLiteral("Firewall is inactive or not configured"));
                     }
                   });

  QObject::connect(fw, &FirewallBridge::firewallChanged, ctx.pageScope, [safeFw]() {
    if (safeFw) safeFw->refreshFirewall();
  });

  sec->refreshPrivacy();
  fw->refreshFirewall();
}

// File History & Trash Sub-Page
void buildPrivacyHistoryPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto& sys = be->settings().system();

  QPointer<SettingsBackend> safeBe(be);
  QPointer<Window> safeWin(ctx.win);
  QPointer<QObject> safeScope(ctx.pageScope);

  auto* histGroup = makeGroup(root, QStringLiteral("File History"));
  histGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Record File History"))
          .subtitle(QStringLiteral("Remember recently opened files for quick access"))
          .icon(IconId::History, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.fileHistoryEnabled, ctx.pageScope))
          .get());

  const std::vector<QString> histLabels = {
      QStringLiteral("Forever"), QStringLiteral("30 days"),
      QStringLiteral("7 days"), QStringLiteral("1 day"),
  };
  const std::vector<int> histDays = {0, 30, 7, 1};
  auto findDayIdx = [](const std::vector<int>& vals, int cur) {
    for (int i = 0; i < static_cast<int>(vals.size()); ++i) {
      if (vals[static_cast<std::size_t>(i)] == cur) return i;
    }
    return 0;
  };
  auto* keepCombo = addComboRow(histGroup, QStringLiteral("Keep History For"),
                                QStringLiteral("Automatically expire older entries from recent files"),
                                histLabels, findDayIdx(histDays, sys.fileHistoryDays.get()),
                                [&sys, histDays](int i) {
                                  if (i >= 0 && i < static_cast<int>(histDays.size())) {
                                    sys.fileHistoryDays.set(histDays[static_cast<std::size_t>(i)]);
                                  }
                                },
                                IconId::Clock);
  keepCombo->setEnabled(sys.fileHistoryEnabled.get());

  QPointer<ComboRow> safeKeepCombo(keepCombo);
  sys.fileHistoryEnabled.observe(ctx.pageScope, [safeKeepCombo](bool on) {
    if (safeKeepCombo) safeKeepCombo->setEnabled(on);
  });
  sys.fileHistoryDays.observe(ctx.pageScope, [safeKeepCombo, histDays, findDayIdx](int days) {
    if (safeKeepCombo) safeKeepCombo->setSelectedIndex(findDayIdx(histDays, days));
  });

  ButtonRow* clearHistBtn = nullptr;
  ButtonRow* emptyTrashBtn = nullptr;
  ButtonRow* deleteTempBtn = nullptr;
  auto summaryState = std::make_shared<QVariantMap>();

  auto refreshSummary = std::make_shared<std::function<void()>>();

  clearHistBtn = addButtonRow(
      histGroup, QStringLiteral("Clear File History…"), RowTone::Destructive,
      [safeWin, safeBe, safeScope, summaryState, refreshSummary, toast = ctx.showToast]() {
        if (!safeWin || !safeBe) return;
        const int recent = summaryState->value(QStringLiteral("recentCount")).toInt();
        showDestructiveConfirmDialog(
            safeWin, IconId::History, QStringLiteral("Clear File History?"),
            recent > 0
                ? QStringLiteral("Remove %1 recorded recent file %2. Your actual files will not be deleted.")
                      .arg(recent)
                      .arg(recent == 1 ? QStringLiteral("entry") : QStringLiteral("entries"))
                : QStringLiteral("Clear the list of recently opened files. Your actual files will not be deleted."),
            QStringLiteral("Clear History"),
            [safeBe, safeScope, safeWin, refreshSummary, toast]() {
              if (!safeBe) return;
              safeBe->clearFileHistoryAsync([safeScope, safeWin, refreshSummary, toast](bool ok) {
                if (safeScope && *refreshSummary) (*refreshSummary)();
                if (safeWin && toast) {
                  toast(ok ? QStringLiteral("File history cleared")
                           : QStringLiteral("Could not clear file history"));
                }
              });
            });
      },
      IconId::Trash);

  auto* trashGroup = makeGroup(root, QStringLiteral("Trash & Temporary Files"));
  trashGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Automatically Empty Trash"))
          .subtitle(QStringLiteral("Remove trashed items older than the deletion period"))
          .icon(IconId::Trash, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.autoEmptyTrash, ctx.pageScope))
          .get());
  trashGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Automatically Delete Temporary Files"))
          .subtitle(QStringLiteral("Clean up cached thumbnails and temporary data automatically"))
          .bindChecked(SettingsCore::bind(sys.autoDeleteTemp, ctx.pageScope))
          .get());

  const std::vector<QString> periodLabels = {
      QStringLiteral("7 days"), QStringLiteral("14 days"), QStringLiteral("30 days"),
      QStringLiteral("60 days"), QStringLiteral("90 days"),
  };
  const std::vector<int> periodDays = {7, 14, 30, 60, 90};
  auto* periodCombo = addComboRow(trashGroup, QStringLiteral("Automatic Deletion Period"),
                                  QStringLiteral("Age after which trash and temporary files are removed"),
                                  periodLabels, findDayIdx(periodDays, sys.autoDeleteDays.get()),
                                  [&sys, periodDays](int i) {
                                    if (i >= 0 && i < static_cast<int>(periodDays.size())) {
                                      sys.autoDeleteDays.set(periodDays[static_cast<std::size_t>(i)]);
                                    }
                                  },
                                  IconId::Clock);
  QPointer<ComboRow> safePeriodCombo(periodCombo);
  sys.autoDeleteDays.observe(ctx.pageScope, [safePeriodCombo, periodDays, findDayIdx](int days) {
    if (safePeriodCombo) safePeriodCombo->setSelectedIndex(findDayIdx(periodDays, days));
  });

  emptyTrashBtn = addButtonRow(
      trashGroup, QStringLiteral("Empty Trash…"), RowTone::Destructive,
      [safeWin, safeBe, safeScope, summaryState, refreshSummary, toast = ctx.showToast]() {
        if (!safeWin || !safeBe) return;
        const int count = summaryState->value(QStringLiteral("trashCount")).toInt();
        const qint64 bytes = summaryState->value(QStringLiteral("trashBytes")).toLongLong();
        showDestructiveConfirmDialog(
            safeWin, IconId::Trash, QStringLiteral("Empty Trash?"),
            count > 0
                ? QStringLiteral("Permanently delete %1 %2 (%3) in Trash. This cannot be undone.")
                      .arg(count)
                      .arg(count == 1 ? QStringLiteral("item") : QStringLiteral("items"),
                           formatByteSize(bytes))
                : QStringLiteral("Permanently delete all items in Trash. This cannot be undone."),
            QStringLiteral("Empty Trash"),
            [safeBe, safeScope, safeWin, refreshSummary, toast]() {
              if (!safeBe) return;
              safeBe->emptyTrashAsync([safeScope, safeWin, refreshSummary, toast](bool ok) {
                if (safeScope && *refreshSummary) (*refreshSummary)();
                if (safeWin && toast) {
                  toast(ok ? QStringLiteral("Trash emptied")
                           : QStringLiteral("Could not empty trash"));
                }
              });
            });
      },
      IconId::Trash);

  deleteTempBtn = addButtonRow(
      trashGroup, QStringLiteral("Delete Temporary Files…"), RowTone::Destructive,
      [safeWin, safeBe, safeScope, summaryState, refreshSummary, toast = ctx.showToast]() {
        if (!safeWin || !safeBe) return;
        const int tempCount = summaryState->value(QStringLiteral("tempCount")).toInt();
        showDestructiveConfirmDialog(
            safeWin, IconId::Trash, QStringLiteral("Delete Temporary Files?"),
            tempCount > 0
                ? QStringLiteral("Remove %1 cached temporary %2. Thumbnails will be regenerated as needed.")
                      .arg(tempCount)
                      .arg(tempCount == 1 ? QStringLiteral("file") : QStringLiteral("files"))
                : QStringLiteral("Remove cached temporary files and thumbnails."),
            QStringLiteral("Delete Files"),
            [safeBe, safeScope, safeWin, refreshSummary, toast]() {
              if (!safeBe) return;
              safeBe->deleteTempFilesAsync([safeScope, safeWin, refreshSummary, toast](bool ok, int removed) {
                if (safeScope && *refreshSummary) (*refreshSummary)();
                if (safeWin && toast) {
                  toast(ok ? QStringLiteral("Deleted %1 temporary %2")
                                 .arg(removed)
                                 .arg(removed == 1 ? QStringLiteral("file") : QStringLiteral("files"))
                           : QStringLiteral("Could not delete temporary files"));
                }
              });
            });
      },
      IconId::Trash);

  QPointer<ButtonRow> safeClearBtn(clearHistBtn);
  QPointer<ButtonRow> safeTrashBtn(emptyTrashBtn);
  QPointer<ButtonRow> safeTempBtn(deleteTempBtn);

  *refreshSummary = [safeBe, safeScope, summaryState, safeClearBtn, safeTrashBtn, safeTempBtn]() {
    if (!safeBe || !safeScope) return;
    safeBe->privacyStorageSummaryAsync(
        [safeScope, summaryState, safeClearBtn, safeTrashBtn, safeTempBtn](const QVariantMap& summary) {
          if (!safeScope) return;
          *summaryState = summary;
          const int recent = summaryState->value(QStringLiteral("recentCount")).toInt();
          const int trash = summaryState->value(QStringLiteral("trashCount")).toInt();
          const qint64 trashBytes = summaryState->value(QStringLiteral("trashBytes")).toLongLong();
          const int temp = summaryState->value(QStringLiteral("tempCount")).toInt();

          if (safeClearBtn) {
            safeClearBtn->setTitle(recent > 0
                                       ? QStringLiteral("Clear File History (%1)…").arg(recent)
                                       : QStringLiteral("Clear File History…"));
          }
          if (safeTrashBtn) {
            if (trash > 0) {
              safeTrashBtn->setTitle(QStringLiteral("Empty Trash (%1 %2 · %3)…")
                                         .arg(trash)
                                         .arg(trash == 1 ? QStringLiteral("item") : QStringLiteral("items"),
                                              formatByteSize(trashBytes)));
            } else {
              safeTrashBtn->setTitle(QStringLiteral("Empty Trash (0 items)…"));
            }
          }
          if (safeTempBtn) {
            safeTempBtn->setTitle(temp > 0
                                      ? QStringLiteral("Delete Temporary Files (%1)…").arg(temp)
                                      : QStringLiteral("Delete Temporary Files…"));
          }
        });
  };

  (*refreshSummary)();
}

// Users & Password Page
void buildUsersPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* acc = be->accounts();
  auto* sec = be->security();
  const QString curUser = SettingsBackend::currentUserName();
  auto selfUidState = std::make_shared<qint64>(static_cast<qint64>(::getuid()));
  auto selfUserState = std::make_shared<QString>(curUser);

  QPointer<SettingsBackend> safeBe(be);
  QPointer<AccountsBridge> safeAcc(acc);
  QPointer<SecurityBridge> safeSec(sec);
  QPointer<Window> safeWin(ctx.win);
  QPointer<QObject> safeScope(ctx.pageScope);

  auto* polkitNotice =
      lerp::kit::ui::InlineMessage(
          QStringLiteral("Account changes, role updates, and user management will prompt for administrator authorization (Polkit)."))
          .tone(MessageTone::Info)
          .title(QStringLiteral("Administrator Authorization"))
          .icon(IconId::ShieldLock)
          .get();
  root->addChild(polkitNotice, 0.0);

  auto* curGroup = makeGroup(root, QStringLiteral("Current Account"));
  Avatar* curAvatar = nullptr;
  Chip* rolePill = nullptr;
  auto* changePhotoBtn = makeActionButton(
      QStringLiteral("Change Photo…"), ButtonVariant::Utility,
      [safeWin, safeAcc, selfUidState]() {
        if (!safeWin || !safeAcc) return;
        showFileChooser(safeWin, {
            .mode = FileChooserMode::OpenFile,
            .title = QStringLiteral("Choose Profile Photo"),
            .acceptLabel = QStringLiteral("Select"),
            .currentFolder = {},
            .currentName = {},
            .filters = {
                {QStringLiteral("Images"),
                 {QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"),
                  QStringLiteral("*.webp"), QStringLiteral("*.gif"), QStringLiteral("*.bmp")}},
            },
            .onAccept = [safeAcc, selfUidState](const QStringList& paths) {
              if (!safeAcc || paths.isEmpty()) return;
              safeAcc->setIconFile(*selfUidState, paths.first());
            },
            .onCancel = {},
        });
      },
      Tokens::ControlSize::Sm);

  auto* profileSuffix = lerp::kit::ui::HStack()
                            .align(FlexAlign::Center)
                            .spacing(Tokens::Space::Sm)
                            .children(lerp::kit::ui::Chip(QStringLiteral("Checking…")).ref(rolePill),
                                      lerp::kit::ui::Child(changePhotoBtn, 0.0))
                            .get();

  auto* accountRow = lerp::kit::ui::ActionRow(curUser)
                         .subtitle(QStringLiteral("@") + curUser)
                         .prefix(lerp::kit::ui::Avatar(curUser, Tokens::ControlSize::HeroBtn).ref(curAvatar))
                         .suffix(lerp::kit::ui::Child(profileSuffix, 0.0))
                         .get();
  curGroup->addRow(accountRow);

  EntryRow* displayNameEntry = nullptr;
  auto* nameRow = lerp::kit::ui::EntryRow(QStringLiteral("Display Name"))
                      .text(curUser)
                      .placeholder(QStringLiteral("Enter full name"))
                      .showApply(true)
                      .ref(displayNameEntry)
                      .get();
  QPointer<EntryRow> safeNameEntry(displayNameEntry);
  nameRow->setOnTextChanged([safeNameEntry](const QString&) {
    if (safeNameEntry) safeNameEntry->setErrorText({});
  });
  nameRow->setOnApply([safeAcc, safeNameEntry, selfUidState](const QString& rawName) {
    if (!safeAcc || !safeNameEntry) return;
    const QString trimmed = rawName.trimmed();
    if (!AccountsBridge::isValidFullName(trimmed)) {
      safeNameEntry->setErrorText(QStringLiteral("Full name contains invalid characters or is too long."));
      return;
    }
    safeNameEntry->setErrorText({});
    safeAcc->setRealName(*selfUidState, trimmed);
  });
  curGroup->addRow(nameRow);

  auto openPasswordModal = [safeWin, safeBe, toast = ctx.showToast]() {
    if (!safeWin || !safeBe) return;
    EntryRow* curPwRow = nullptr;
    EntryRow* newPwRow = nullptr;
    EntryRow* confirmPwRow = nullptr;
    Label* errLbl = nullptr;
    Spinner* sp = nullptr;
    Button* submitBtn = nullptr;
    Button* cancelBtn = nullptr;

    auto* card =
        lerp::kit::ui::VStack()
            .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
            .padding(Tokens::Space::Xl, Tokens::Space::Xl)
            .spacing(Tokens::Space::Md)
            .children(
                lerp::kit::ui::Text(QStringLiteral("Change Password"))
                    .font(Tokens::Type::Title, QFont::DemiBold)
                    .color(ColorRole::Text),
                lerp::kit::ui::Text(QStringLiteral("Enter your current password and choose a new login password."))
                    .fontSize(Tokens::Type::BodySm)
                    .color(ColorRole::TextMuted)
                    .wrap(true),
                lerp::kit::ui::PreferencesGroup()
                    .rows(
                        lerp::kit::ui::EntryRow(QStringLiteral("Current Password"))
                            .placeholder(QStringLiteral("Current password"))
                            .passwordMode(true)
                            .ref(curPwRow),
                        lerp::kit::ui::EntryRow(QStringLiteral("New Password"))
                            .placeholder(QStringLiteral("New password"))
                            .passwordMode(true)
                            .ref(newPwRow),
                        lerp::kit::ui::EntryRow(QStringLiteral("Confirm Password"))
                            .placeholder(QStringLiteral("Re-enter new password"))
                            .passwordMode(true)
                            .ref(confirmPwRow)),
                lerp::kit::ui::Text()
                    .fontSize(Tokens::Type::Caption)
                    .color(ColorRole::Danger)
                    .wrap(true)
                    .visible(false)
                    .ref(errLbl),
                lerp::kit::ui::HStack()
                    .align(FlexAlign::Center)
                    .justify(FlexJustify::End)
                    .spacing(Tokens::Space::Sm)
                    .children(
                        lerp::kit::ui::Spinner(Tokens::Type::Body).spinning(false).visible(false).ref(sp),
                        lerp::kit::ui::Button(QStringLiteral("Cancel"))
                            .variant(ButtonVariant::Subtle)
                            .controlHeight(Tokens::ControlSize::Lg)
                            .radius(Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md))
                            .ref(cancelBtn),
                        lerp::kit::ui::Button(QStringLiteral("Change Password"))
                            .variant(ButtonVariant::Primary)
                            .controlHeight(Tokens::ControlSize::Lg)
                            .radius(Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md))
                            .ref(submitBtn)))
            .get();

    QPointer<FlexItem> safeCard(card);
    QPointer<EntryRow> safeCur(curPwRow);
    QPointer<EntryRow> safeNew(newPwRow);
    QPointer<EntryRow> safeConfirm(confirmPwRow);
    QPointer<Label> safeErr(errLbl);
    QPointer<Spinner> safeSp(sp);
    QPointer<Button> safeSubmit(submitBtn);
    QPointer<Button> safeCancel(cancelBtn);

    auto showError = [safeErr, safeCard](const QString& msg) {
      if (!safeErr) return;
      safeErr->setText(msg);
      safeErr->setVisibleInLayout(!msg.isEmpty());
      if (safeCard) {
        syncModalCardHeight(safeCard, kModalDialogWidth);
      } else {
        relayoutAncestors(safeErr);
      }
    };

    cancelBtn->setOnClick([safeWin]() {
      if (safeWin) safeWin->hideOverlay();
    });

    auto doSubmit = [safeWin, safeCard, safeBe, safeCur, safeNew, safeConfirm, safeSp, safeSubmit,
                     safeCancel, showError, toast]() {
      if (!safeBe || !safeCur || !safeNew || !safeConfirm) return;
      const QString curPw = safeCur->text();
      const QString nextPw = safeNew->text();
      const QString confPw = safeConfirm->text();
      if (nextPw.isEmpty()) {
        showError(QStringLiteral("New password cannot be empty."));
        return;
      }
      if (nextPw != confPw) {
        showError(QStringLiteral("New password and confirmation do not match."));
        return;
      }
      showError({});
      if (safeSubmit) safeSubmit->setEnabled(false);
      if (safeCancel) safeCancel->setEnabled(false);
      if (safeSp) {
        safeSp->setVisible(true);
        safeSp->setSpinning(true);
      }
      safeBe->changePasswordAsync(curPw, nextPw,
                                  [safeWin, safeCard, safeSp, safeSubmit, safeCancel, showError, toast](
                                      bool ok, const QString& err) {
                                    if (safeSp) {
                                      safeSp->setSpinning(false);
                                      safeSp->setVisible(false);
                                    }
                                    if (safeSubmit) safeSubmit->setEnabled(true);
                                    if (safeCancel) safeCancel->setEnabled(true);
                                    if (ok) {
                                      if (safeWin && safeCard) safeWin->hideOverlay();
                                      if (safeWin && toast) toast(QStringLiteral("Password updated"));
                                    } else {
                                      showError(err.isEmpty() ? QStringLiteral("Password change failed") : err);
                                    }
                                  });
    };

    submitBtn->setOnClick(doSubmit);
    confirmPwRow->setOnApply([doSubmit](const QString&) { doSubmit(); });

    presentModalCard(safeWin, card, kModalDialogWidth);
  };

  addActionRow(curGroup, QStringLiteral("Password"),
               QStringLiteral("Change your account login password"),
               makeActionButton(QStringLiteral("Change…"), ButtonVariant::Utility,
                                openPasswordModal, Tokens::ControlSize::Sm),
               IconId::Key);

  auto openEnrollModal = [safeWin, safeBe, safeSec, safeScope, selfUserState, toast = ctx.showToast]() {
    if (!safeWin || !safeBe) return;
    Label* titleLbl = nullptr;
    Label* statusLbl = nullptr;
    Spinner* sp = nullptr;
    ScrollView* logScroll = nullptr;
    Button* closeBtn = nullptr;

    auto* logFrame = lerp::kit::ui::Box()
                         .bg(ColorRole::Surface, Tokens::Radius::Md)
                         .fixedHeight(kEnrollLogHeight)
                         .children(lerp::kit::ui::ScrollView()
                                       .contentPadding(Tokens::Space::Md)
                                       .contentSpacing(Tokens::Space::Xs)
                                       .ref(logScroll)
                                       .grow(1.0))
                         .get();

    auto* card =
        lerp::kit::ui::VStack()
            .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
            .padding(Tokens::Space::Xl, Tokens::Space::Xl)
            .spacing(Tokens::Space::Md)
            .children(
                lerp::kit::ui::HStack()
                    .align(FlexAlign::Center)
                    .spacing(Tokens::Space::Sm)
                    .children(
                        lerp::kit::ui::Icon(IconId::Fingerprint)
                            .iconSize(Tokens::ControlSize::ToolbarIcon)
                            .color(ColorRole::Accent),
                        lerp::kit::ui::Text(QStringLiteral("Enroll Fingerprint"))
                            .font(Tokens::Type::Title, QFont::DemiBold)
                            .color(ColorRole::Text)
                            .ref(titleLbl)
                            .grow(1.0),
                        lerp::kit::ui::Spinner(Tokens::Type::Title).spinning(true).color(ColorRole::Accent).ref(sp)),
                lerp::kit::ui::Text(QStringLiteral("Place your right index finger on the sensor repeatedly until enrollment completes."))
                    .fontSize(Tokens::Type::BodySm)
                    .color(ColorRole::TextMuted)
                    .wrap(true)
                    .ref(statusLbl),
                lerp::kit::ui::Child(logFrame, 0.0),
                lerp::kit::ui::HStack()
                    .justify(FlexJustify::End)
                    .children(
                        lerp::kit::ui::Button(QStringLiteral("Cancel"))
                            .variant(ButtonVariant::Subtle)
                            .controlHeight(Tokens::ControlSize::Lg)
                            .radius(Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md))
                            .ref(closeBtn)))
            .get();

    QPointer<FlexItem> safeCard(card);
    QPointer<Label> safeTitle(titleLbl);
    QPointer<Label> safeStatus(statusLbl);
    QPointer<Spinner> safeSp(sp);
    QPointer<FlexItem> safeLogContent(logScroll->content());
    QPointer<Button> safeClose(closeBtn);

    closeBtn->setOnClick([safeWin]() {
      if (safeWin) safeWin->hideOverlay();
    });

    presentModalCard(safeWin, card, kModalDialogWidth, kModalMinHeight, [safeBe]() {
      if (safeBe) safeBe->cancelFingerprintEnroll();
    });

    safeBe->enrollFingerprintAsync(
        *selfUserState, QStringLiteral("right-index-finger"),
        [safeLogContent, safeStatus](const QString& line) {
          if (safeStatus) safeStatus->setText(line);
          if (safeLogContent) {
            auto* entry = lerp::kit::ui::Text(line)
                              .fontSize(Tokens::Type::Caption)
                              .color(ColorRole::TextSecondary)
                              .wrap(true)
                              .get();
            safeLogContent->addChild(entry, 0.0);
            relayoutAncestors(safeLogContent);
          }
        },
        [safeWin, safeCard, safeScope, safeTitle, safeStatus, safeSp, safeClose, safeSec, toast](
            bool ok, const QString& err) {
          if (!safeWin || !safeCard) return;
          if (safeSp) {
            safeSp->setSpinning(false);
            safeSp->setVisible(false);
          }
          if (safeClose) safeClose->setText(QStringLiteral("Close"));
          if (ok) {
            if (safeTitle) safeTitle->setText(QStringLiteral("Fingerprint Enrolled"));
            if (safeStatus) {
              safeStatus->setText(QStringLiteral("Enrollment completed successfully."));
              safeStatus->setColorRole(ColorRole::Success);
            }
            if (safeScope && safeSec) safeSec->refreshFingerprint();
            if (toast) toast(QStringLiteral("Fingerprint enrolled"));
          } else {
            if (safeTitle) safeTitle->setText(QStringLiteral("Enrollment Failed"));
            if (safeStatus) {
              safeStatus->setText(err.isEmpty() ? QStringLiteral("Fingerprint enrollment did not complete.") : err);
              safeStatus->setColorRole(ColorRole::Danger);
            }
          }
        });
  };

  auto* enrollBtn = makeActionButton(QStringLiteral("Enroll…"), ButtonVariant::Utility,
                                     openEnrollModal, Tokens::ControlSize::Sm);
  enrollBtn->setVisibleInLayout(false);

  auto* removeFpBtn = makeActionButton(
      QStringLiteral("Remove…"), ButtonVariant::Utility,
      [safeWin, safeSec, selfUserState]() {
        if (!safeWin || !safeSec) return;
        showDestructiveConfirmDialog(
            safeWin, IconId::Fingerprint, QStringLiteral("Remove Enrolled Fingerprints?"),
            QStringLiteral("All enrolled fingerprints for this account will be deleted. You can still sign in with your password."),
            QStringLiteral("Remove"), [safeSec, selfUserState]() {
              if (safeSec) safeSec->deleteFingerprints(*selfUserState);
            });
      },
      Tokens::ControlSize::Sm);
  removeFpBtn->setVisibleInLayout(false);

  auto fpPill = makeSemanticPill(QStringLiteral("Checking…"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
  auto* fpSuffix = lerp::kit::ui::HStack()
                       .align(FlexAlign::Center)
                       .spacing(Tokens::Space::Sm)
                       .children(lerp::kit::ui::Child(fpPill.pill, 0.0),
                                 lerp::kit::ui::Child(enrollBtn, 0.0),
                                 lerp::kit::ui::Child(removeFpBtn, 0.0))
                       .get();
  auto* fpRow = addActionRow(curGroup, QStringLiteral("Fingerprint (fprintd)"),
                             QStringLiteral("Biometric unlock for login and Polkit prompts"),
                             fpSuffix, IconId::Fingerprint);

  auto* autoLoginVal = addValueRow(curGroup, QStringLiteral("Automatic Login"),
                                   formatAutoLoginStatus(AccountsBridge::detectAutoLogin()),
                                   QStringLiteral("Configured in display manager settings"),
                                   IconId::Power);

  auto openAddUserModal = [safeWin, safeAcc]() {
    if (!safeWin || !safeAcc) return;
    EntryRow* userEntry = nullptr;
    EntryRow* fullEntry = nullptr;
    SwitchRow* adminRow = nullptr;
    Button* cancelBtn = nullptr;
    Button* createBtn = nullptr;

    auto* card =
        lerp::kit::ui::VStack()
            .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
            .padding(Tokens::Space::Xl, Tokens::Space::Xl)
            .spacing(Tokens::Space::Md)
            .children(
                lerp::kit::ui::Text(QStringLiteral("Add User Account"))
                    .font(Tokens::Type::Title, QFont::DemiBold)
                    .color(ColorRole::Text),
                lerp::kit::ui::Text(QStringLiteral("Create a new local user account on this device."))
                    .fontSize(Tokens::Type::BodySm)
                    .color(ColorRole::TextMuted)
                    .wrap(true),
                lerp::kit::ui::PreferencesGroup()
                    .rows(
                        lerp::kit::ui::EntryRow(QStringLiteral("Username"))
                            .placeholder(QStringLiteral("e.g. alex"))
                            .ref(userEntry),
                        lerp::kit::ui::EntryRow(QStringLiteral("Full Name"))
                            .placeholder(QStringLiteral("e.g. Alex Rivera"))
                            .ref(fullEntry),
                        lerp::kit::ui::SwitchRow(QStringLiteral("Administrator"))
                            .subtitle(QStringLiteral("Allow modifying system settings and installing software"))
                            .ref(adminRow)),
                lerp::kit::ui::HStack()
                    .justify(FlexJustify::End)
                    .spacing(Tokens::Space::Sm)
                    .children(
                        lerp::kit::ui::Button(QStringLiteral("Cancel"))
                            .variant(ButtonVariant::Subtle)
                            .controlHeight(Tokens::ControlSize::Lg)
                            .radius(Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md))
                            .ref(cancelBtn),
                        lerp::kit::ui::Button(QStringLiteral("Add User"))
                            .variant(ButtonVariant::Primary)
                            .controlHeight(Tokens::ControlSize::Lg)
                            .radius(Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md))
                            .ref(createBtn)))
            .get();

    QPointer<EntryRow> safeUser(userEntry);
    QPointer<EntryRow> safeFull(fullEntry);
    QPointer<SwitchRow> safeAdmin(adminRow);

    userEntry->setOnTextChanged([safeUser](const QString& text) {
      if (!safeUser) return;
      const QString trimmed = text.trimmed();
      if (trimmed.isEmpty() || AccountsBridge::isValidUsername(trimmed)) {
        safeUser->setErrorText({});
      } else {
        safeUser->setErrorText(QStringLiteral("Use lowercase letters, digits, '-' or '_' starting with a letter."));
      }
    });
    fullEntry->setOnTextChanged([safeFull](const QString& text) {
      if (!safeFull) return;
      if (AccountsBridge::isValidFullName(text.trimmed())) {
        safeFull->setErrorText({});
      } else {
        safeFull->setErrorText(QStringLiteral("Full name contains invalid characters."));
      }
    });

    cancelBtn->setOnClick([safeWin]() {
      if (safeWin) safeWin->hideOverlay();
    });

    createBtn->setOnClick([safeWin, safeAcc, safeUser, safeFull, safeAdmin]() {
      if (!safeAcc || !safeUser || !safeFull || !safeAdmin) return;
      const QString uname = safeUser->text().trimmed();
      const QString fname = safeFull->text().trimmed();
      if (!AccountsBridge::isValidUsername(uname)) {
        safeUser->setErrorText(QStringLiteral("Enter a valid, non-reserved lowercase username."));
        return;
      }
      if (!AccountsBridge::isValidFullName(fname)) {
        safeFull->setErrorText(QStringLiteral("Full name contains invalid characters."));
        return;
      }
      safeAcc->createUser(uname, fname, safeAdmin->isChecked());
      if (safeWin) safeWin->hideOverlay();
    });

    presentModalCard(safeWin, card, kModalDialogWidth);
  };

  auto* addUserBtn = makeActionButton(QStringLiteral("Add User…"), ButtonVariant::Utility,
                                      openAddUserModal, Tokens::ControlSize::Sm);
  auto* allGroup = makeGroup(root, QStringLiteral("All Accounts"), addUserBtn);
  addLoadingRow(allGroup, QStringLiteral("Loading user accounts…"));

  QPointer<Avatar> safeCurAvatar(curAvatar);
  QPointer<ActionRow> safeAccountRow(accountRow);
  QPointer<Chip> safeRolePill(rolePill);
  QPointer<Label> safeAutoLoginVal(autoLoginVal);
  QPointer<PreferencesGroup> safeAllGroup(allGroup);
  QPointer<ActionRow> safeFpRow(fpRow);
  QPointer<Button> safeEnrollBtn(enrollBtn);
  QPointer<Button> safeRemoveFpBtn(removeFpBtn);
  QPointer<FlexItem> safeFpSuffix(fpSuffix);

  QObject::connect(
      acc, &AccountsBridge::usersReady, ctx.pageScope,
      [safeWin, safeAcc, safeCurAvatar, safeAccountRow, safeRolePill, safeNameEntry,
       safeAutoLoginVal, safeAllGroup, selfUidState, selfUserState, curUser](const QVariantMap& info) {
        if (info.contains(QStringLiteral("selfUid"))) {
          *selfUidState = info.value(QStringLiteral("selfUid")).toLongLong();
        }
        const QString selfFromInfo = info.value(QStringLiteral("self")).toString().trimmed();
        if (!selfFromInfo.isEmpty()) *selfUserState = selfFromInfo;

        if (safeAutoLoginVal) {
          safeAutoLoginVal->setText(formatAutoLoginStatus(info));
        }

        const QVariantList users = info.value(QStringLiteral("users")).toList();
        if (!safeAllGroup) return;
        safeAllGroup->clearRows();

        int count = 0;
        for (const QVariant& v : users) {
          const QVariantMap u = v.toMap();
          const QString uname = u.value(QStringLiteral("user"),
                                        u.value(QStringLiteral("username"))).toString();
          const QString rname = u.value(QStringLiteral("fullName"),
                                        u.value(QStringLiteral("realName"), uname)).toString();
          const qint64 uid = u.value(QStringLiteral("uid")).toLongLong();
          const bool admin = u.value(QStringLiteral("isAdmin")).toBool();
          const bool self = u.value(QStringLiteral("isSelf")).toBool();
          const QString iconPath = u.value(QStringLiteral("icon")).toString();
          const QString display = rname.isEmpty() ? uname : rname;

          if (self) {
            if (uid > 0) *selfUidState = uid;
            if (!uname.isEmpty()) *selfUserState = uname;
            if (safeCurAvatar) {
              safeCurAvatar->setText(display);
              applyAvatarImage(safeCurAvatar, iconPath);
            }
            if (safeAccountRow) {
              safeAccountRow->setTitle(display);
              safeAccountRow->setSubtitle(QStringLiteral("@") + uname);
            }
            if (safeRolePill) {
              safeRolePill->setText(admin ? QStringLiteral("Administrator") : QStringLiteral("Standard"));
            }
            if (safeNameEntry) {
              safeNameEntry->setText(rname);
              safeNameEntry->setErrorText({});
            }
          }

          Avatar* rowAvatar = nullptr;
          Switch* adminSw = nullptr;
          auto* suffix =
              lerp::kit::ui::HStack()
                  .align(FlexAlign::Center)
                  .spacing(Tokens::Space::Md)
                  .children(
                      lerp::kit::ui::HStack()
                          .align(FlexAlign::Center)
                          .spacing(Tokens::Space::Sm)
                          .children(
                              lerp::kit::ui::Text(QStringLiteral("Administrator"))
                                  .fontSize(Tokens::Type::Label)
                                  .color(ColorRole::TextMuted),
                              lerp::kit::ui::Switch()
                                  .checked(admin)
                                  .enabled(!self)
                                  .ref(adminSw)),
                      lerp::kit::ui::When(!self, [&]() {
                        return lerp::kit::ui::Child(
                            makeActionButton(
                                QStringLiteral("Remove…"), ButtonVariant::Utility,
                                [safeWin, safeAcc, uid, display, uname]() {
                                  if (!safeWin || !safeAcc) return;
                                  showDestructiveConfirmDialog(
                                      safeWin, IconId::Trash, QStringLiteral("Remove %1?").arg(display),
                                      QStringLiteral("Delete account @%1 and its home directory. This action cannot be undone.")
                                          .arg(uname),
                                      QStringLiteral("Remove User"), [safeAcc, uid]() {
                                        if (safeAcc) safeAcc->deleteUser(uid, true);
                                      });
                                },
                                Tokens::ControlSize::Sm),
                            0.0);
                      }))
                  .get();

          adminSw->setOnToggled([safeAcc, uid](bool on) {
            if (safeAcc) safeAcc->setAccountType(uid, on);
          });

          auto* row = lerp::kit::ui::ActionRow(display)
                          .subtitle(self ? QStringLiteral("@%1 · Current account").arg(uname)
                                         : QStringLiteral("@") + uname)
                          .prefix(lerp::kit::ui::Avatar(display, Tokens::ControlSize::Md).ref(rowAvatar))
                          .suffix(lerp::kit::ui::Child(suffix, 0.0))
                          .get();
          applyAvatarImage(rowAvatar, iconPath);
          safeAllGroup->addRow(row);
          ++count;
        }
        if (count == 0) addValueRow(safeAllGroup, QStringLiteral("Account"), curUser, {}, IconId::User);
      });

  QObject::connect(acc, &AccountsBridge::usersChanged, ctx.pageScope, [safeAcc]() {
    if (safeAcc) safeAcc->refreshUsers();
  });

  QObject::connect(acc, &AccountsBridge::operationFinished, ctx.pageScope,
                   [safeAcc, toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (safeAcc) safeAcc->refreshUsers();
                     if (!toast) return;
                     if (!ok) {
                       toast(err.isEmpty() ? QStringLiteral("Account operation failed") : err);
                       return;
                     }
                     if (op == QLatin1String("createUser")) toast(QStringLiteral("User account created"));
                     else if (op == QLatin1String("deleteUser")) toast(QStringLiteral("User account removed"));
                     else if (op == QLatin1String("setRealName")) toast(QStringLiteral("Display name updated"));
                     else if (op == QLatin1String("setAccountType")) toast(QStringLiteral("Account role updated"));
                     else if (op == QLatin1String("setIconFile")) toast(QStringLiteral("Profile photo updated"));
                   });

  QObject::connect(sec, &SecurityBridge::fingerprintReady, ctx.pageScope,
                   [safeFpRow, fpPill, safeEnrollBtn, safeRemoveFpBtn,
                    safeFpSuffix](const QVariantMap& info) {
                     const bool hasReader = info.value(QStringLiteral("hasReader"),
                                                       info.value(QStringLiteral("available"), false)).toBool();
                     const QString readerName = info.value(QStringLiteral("reader")).toString().trimmed();
                     const int enrolled = info.contains(QStringLiteral("fingers"))
                                              ? static_cast<int>(info.value(QStringLiteral("fingers")).toStringList().size())
                                              : info.value(QStringLiteral("enrolledCount")).toInt();

                     if (!hasReader) {
                       updateSemanticPill(fpPill, QStringLiteral("No reader"),
                                          ColorRole::SurfaceHigh, ColorRole::TextMuted);
                       if (safeFpRow) {
                         safeFpRow->setSubtitle(QStringLiteral("No fingerprint reader detected"));
                       }
                     } else if (enrolled > 0) {
                       updateSemanticPill(fpPill,
                                          QStringLiteral("%1 enrolled").arg(enrolled),
                                          ColorRole::SurfaceHigh, ColorRole::Success);
                       if (safeFpRow) {
                         safeFpRow->setSubtitle(readerName.isEmpty()
                                                    ? QStringLiteral("Biometric unlock enabled")
                                                    : QStringLiteral("%1 · Biometric unlock enabled").arg(readerName));
                       }
                     } else {
                       updateSemanticPill(fpPill, QStringLiteral("Ready"),
                                          ColorRole::SurfaceHigh, ColorRole::Warning);
                       if (safeFpRow) {
                         safeFpRow->setSubtitle(readerName.isEmpty()
                                                    ? QStringLiteral("Reader detected · Ready to enroll")
                                                    : QStringLiteral("%1 · Ready to enroll").arg(readerName));
                       }
                     }

                     if (safeEnrollBtn) safeEnrollBtn->setVisibleInLayout(hasReader);
                     if (safeRemoveFpBtn) safeRemoveFpBtn->setVisibleInLayout(hasReader && enrolled > 0);
                     if (safeFpSuffix) relayoutAncestors(safeFpSuffix);
                   });

  QObject::connect(sec, &SecurityBridge::fingerprintChanged, ctx.pageScope, [safeSec]() {
    if (safeSec) safeSec->refreshFingerprint();
  });

  QObject::connect(sec, &SecurityBridge::operationFinished, ctx.pageScope,
                   [safeSec, toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (op != QLatin1String("deleteFingerprints")) return;
                     if (safeSec) safeSec->refreshFingerprint();
                     if (toast) {
                       toast(ok ? QStringLiteral("Enrolled fingerprints removed")
                                : (err.isEmpty() ? QStringLiteral("Could not remove fingerprints") : err));
                     }
                   });

  acc->refreshUsers();
  sec->refreshFingerprint();
}

// System / About Page
void buildSystemAboutPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* info = be->sysInfo();
  auto* sd = be->systemd();
  auto* upd = be->updates();

  QPointer<SettingsBackend> safeBe(be);
  QPointer<SystemdBridge> safeSd(sd);
  QPointer<Window> safeWin(ctx.win);

  const QString initialHost = QSysInfo::machineHostName().trimmed();
  const QString hwModel = be->systemHardwareModel();
  const QString fwVersion = be->systemFirmwareVersion();
  const QString osType = QSysInfo::WordSize == 64 ? QStringLiteral("64-bit") : QStringLiteral("32-bit");

  struct AboutSnapshot {
    QString hostname;
    QString hardwareModel;
    QString firmwareVersion;
    QString osName = QStringLiteral("Linux");
    QString osType;
    QString kernel;
    QString cpu;
    QString gpu;
    QString memory;
    QString compositor = QStringLiteral("Hyprlerp · Lerp Shell");
  };
  auto snapshot = std::make_shared<AboutSnapshot>();
  snapshot->hostname = initialHost;
  snapshot->hardwareModel = hwModel;
  snapshot->firmwareVersion = fwVersion;
  snapshot->osType = osType;

  Label* hostLbl = nullptr;
  Label* osSubLbl = nullptr;
  Chip* memChip = nullptr;
  auto* idRow = lerp::kit::ui::HStack()
                    .align(FlexAlign::Center)
                    .spacing(Tokens::Space::Md)
                    .children(
                        lerp::kit::ui::Child(makeHeroIconBox(IconId::Monitor, Tokens::ControlSize::Header, Tokens::ControlSize::ToolbarIcon), 0.0),
                        lerp::kit::ui::VStack()
                            .spacing(Tokens::Space::Xxs)
                            .children(
                                lerp::kit::ui::Text(initialHost.isEmpty() ? QStringLiteral("Workstation") : initialHost)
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

  auto* devGroup = makeGroup(root, QStringLiteral("Device Identity"));
  EntryRow* deviceNameEntry = nullptr;
  auto* devRow = lerp::kit::ui::EntryRow(QStringLiteral("Device Name"))
                     .text(initialHost)
                     .placeholder(QStringLiteral("Enter device name"))
                     .showApply(true)
                     .ref(deviceNameEntry)
                     .get();
  QPointer<EntryRow> safeDevEntry(deviceNameEntry);
  devRow->setOnTextChanged([safeDevEntry](const QString&) {
    if (safeDevEntry) safeDevEntry->setErrorText({});
  });
  devRow->setOnApply([safeSd, safeDevEntry](const QString& rawName) {
    if (!safeSd || !safeDevEntry) return;
    const QString pretty = rawName.trimmed();
    const QString staticName = sanitizeStaticHostname(pretty);
    if (pretty.isEmpty() || !SystemdBridge::isValidStaticHostname(staticName) ||
        !SystemdBridge::isValidPrettyHostname(pretty)) {
      safeDevEntry->setErrorText(QStringLiteral("Enter a valid device name (letters, digits, spaces, or hyphens)."));
      return;
    }
    safeDevEntry->setErrorText({});
    safeSd->setHostname(staticName, pretty);
  });
  devGroup->addRow(devRow);

  auto* copyDetailsBtn = makeActionButton(
      QStringLiteral("Copy System Details"), ButtonVariant::Utility,
      [snapshot, toast = ctx.showToast]() {
        QStringList lines;
        lines << QStringLiteral("Device Name: %1").arg(snapshot->hostname.isEmpty() ? QStringLiteral("—") : snapshot->hostname);
        if (!snapshot->hardwareModel.isEmpty())
          lines << QStringLiteral("Hardware Model: %1").arg(snapshot->hardwareModel);
        if (!snapshot->firmwareVersion.isEmpty())
          lines << QStringLiteral("Firmware Version: %1").arg(snapshot->firmwareVersion);
        lines << QStringLiteral("Operating System: %1").arg(snapshot->osName);
        lines << QStringLiteral("OS Type: %1").arg(snapshot->osType);
        if (!snapshot->kernel.isEmpty())
          lines << QStringLiteral("Kernel: %1").arg(snapshot->kernel);
        if (!snapshot->cpu.isEmpty())
          lines << QStringLiteral("Processor: %1").arg(snapshot->cpu);
        if (!snapshot->gpu.isEmpty())
          lines << QStringLiteral("Graphics: %1").arg(snapshot->gpu);
        if (!snapshot->memory.isEmpty())
          lines << QStringLiteral("Memory: %1").arg(snapshot->memory);
        lines << QStringLiteral("Compositor & Shell: %1").arg(snapshot->compositor);
        SettingsBackend::copyTextToClipboard(lines.join(QLatin1Char('\n')));
        if (toast) toast(QStringLiteral("System details copied to clipboard"));
      },
      Tokens::ControlSize::Sm);

  auto* hwGroup = makeGroup(root, QStringLiteral("Hardware & Software"), copyDetailsBtn);
  addValueRow(hwGroup, QStringLiteral("Hardware Model"), hwModel.isEmpty() ? QStringLiteral("—") : hwModel);
  addValueRow(hwGroup, QStringLiteral("Firmware Version"), fwVersion.isEmpty() ? QStringLiteral("—") : fwVersion);
  addValueRow(hwGroup, QStringLiteral("OS Type"), osType);
  auto* cpuVal = addValueRow(hwGroup, QStringLiteral("Processor"), QStringLiteral("Detecting…"));
  auto* gpuVal = addValueRow(hwGroup, QStringLiteral("Graphics"), QStringLiteral("Detecting…"));
  auto* memVal = addValueRow(hwGroup, QStringLiteral("Memory"), QStringLiteral("—"));

  Label* diskTitle = nullptr;
  Label* diskAvail = nullptr;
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
                               .barHeight(Tokens::Space::Sm - Tokens::Space::Xxs)
                               .also([hasRootVol, diskRatio](ProgressBar* b) {
                                 if (hasRootVol) b->setColorRole(diskRatio > 0.85 ? ColorRole::Danger : ColorRole::Accent);
                               }))
                       .get();
  makeContentCard(root, diskBody);

  auto* swGroup = makeGroup(root, QStringLiteral("Software & Updates"));
  auto updAction = makeSpinnerAction(QStringLiteral("Check now"));
  auto* updRow = addActionRow(swGroup, QStringLiteral("Software updates"),
                              QStringLiteral("Check for system and desktop package updates"),
                              updAction.container, IconId::Download);
  QPointer<UpdatesBridge> safeUpd(upd);
  QPointer<ActionRow> safeUpdRow(updRow);
  updAction.button->setOnClick([safeUpd, updAction, safeUpdRow]() {
    if (!safeUpd) return;
    updAction.setBusy(true, QStringLiteral("Checking…"), QStringLiteral("Check now"));
    if (safeUpdRow) safeUpdRow->setSubtitle(QStringLiteral("Checking repositories…"));
    safeUpd->checkAll(false);
  });
  auto* osRowVal = addValueRow(swGroup, QStringLiteral("Operating System"), QStringLiteral("Linux"));
  auto* compVal = addValueRow(swGroup, QStringLiteral("Compositor & Shell"), QStringLiteral("Hyprlerp · Lerp Shell"));

  buildLerpDesktopSection(root, ctx);

  auto* sysGroup = makeGroup(root, QStringLiteral("Date, Time & Language"));
  Label* dtTrailLbl = nullptr;
  auto* dtRow = lerp::kit::ui::ActionRow(QStringLiteral("Date & Time"))
                    .subtitle(QStringLiteral("Automatic time sync, time zone, and clock display"))
                    .icon(IconId::Clock, ColorRole::TextMuted)
                    .chevron(true)
                    .suffix(lerp::kit::ui::Text(SystemdBridge::readLocalTimezone())
                                .fontSize(Tokens::Type::BodySm)
                                .color(ColorRole::TextSecondary)
                                .ref(dtTrailLbl))
                    .onActivated([nav = ctx.navigate]() {
                      if (nav) nav(QStringLiteral("date-time"), {});
                    })
                    .get();
  sysGroup->addRow(dtRow);

  Label* regTrailLbl = nullptr;
  auto* regRow = lerp::kit::ui::ActionRow(QStringLiteral("Region & Language"))
                     .subtitle(QStringLiteral("Interface language and system locale formats"))
                     .icon(IconId::Globe, ColorRole::TextMuted)
                     .chevron(true)
                     .suffix(lerp::kit::ui::Text(QStringLiteral("System Default"))
                                 .fontSize(Tokens::Type::BodySm)
                                 .color(ColorRole::TextSecondary)
                                 .ref(regTrailLbl))
                     .onActivated([nav = ctx.navigate]() {
                       if (nav) nav(QStringLiteral("region"), {});
                     })
                     .get();
  sysGroup->addRow(regRow);

  auto* shareGroup = makeGroup(root, QStringLiteral("Sharing"));
  shareGroup->setVisibleInLayout(false);

  auto* mGroup = makeGroup(root, QStringLiteral("Startup & Diagnostics"));
  addNavRow(mGroup, QStringLiteral("Login Items & Extensions"),
            QStringLiteral("Manage autostart applications and background user services"), {},
            IconId::Power, [nav = ctx.navigate]() {
              if (nav) nav(QStringLiteral("login-items"), {});
            });
  addNavRow(mGroup, QStringLiteral("Configuration Health"),
            QStringLiteral("Inspect schema diagnostics for config.json"), {},
            IconId::Info, [nav = ctx.navigate]() {
              if (nav) nav(QStringLiteral("diagnostics"), {});
            });
  addNavRow(mGroup, QStringLiteral("About Lerp Settings"),
            QStringLiteral("Version, license, and credits"), {},
            IconId::Sparkles, [safeWin]() {
              if (!safeWin) return;
              showAboutDialog(safeWin, {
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

  auto* rGroup = makeGroup(root, QStringLiteral("Reset"));
  addButtonRow(rGroup, QStringLiteral("Reset Appearance Settings"), RowTone::Destructive,
               [safeWin, safeBe, toast = ctx.showToast]() {
                 if (!safeWin || !safeBe) return;
                 showDestructiveConfirmDialog(
                     safeWin, IconId::Reset, QStringLiteral("Reset Appearance Settings?"),
                     QStringLiteral("Default dark theme, frosted surfaces, accent color, and typography will be restored."),
                     QStringLiteral("Reset"), [safeBe, safeWin, toast]() {
                       if (!safeBe) return;
                       safeBe->reset(QStringLiteral("appearance"));
                       safeBe->reset(QStringLiteral("glass"));
                       if (safeWin && toast) toast(QStringLiteral("Appearance reset to defaults"));
                     });
               },
               IconId::Reset);

  QPointer<Label> safeHostLbl(hostLbl);
  QPointer<Label> safeOsSubLbl(osSubLbl);
  QPointer<Chip> safeMemChip(memChip);
  QPointer<Label> safeCpuVal(cpuVal);
  QPointer<Label> safeGpuVal(gpuVal);
  QPointer<Label> safeMemVal(memVal);
  QPointer<Label> safeDiskTitle(diskTitle);
  QPointer<Label> safeDiskAvail(diskAvail);
  QPointer<Label> safeOsRowVal(osRowVal);
  QPointer<Label> safeCompVal(compVal);
  QPointer<Label> safeDtTrail(dtTrailLbl);
  QPointer<Label> safeRegTrail(regTrailLbl);
  QPointer<PreferencesGroup> safeShareGroup(shareGroup);

  QObject::connect(info, &SystemInfo::aboutInfoReady, ctx.pageScope,
                   [snapshot, safeHostLbl, safeOsSubLbl, safeMemChip, safeCpuVal, safeGpuVal,
                    safeMemVal, safeDiskTitle, safeDiskAvail, safeOsRowVal, safeCompVal](
                       const QVariantMap& kv) {
                     const QString hn = kv.value(QStringLiteral("hostname")).toString();
                     if (!hn.isEmpty()) {
                       snapshot->hostname = hn;
                       if (safeHostLbl) safeHostLbl->setText(hn);
                     }
                     const QString os = kv.value(QStringLiteral("pretty"),
                                                 kv.value(QStringLiteral("osname"), QStringLiteral("Linux"))).toString();
                     const QString kern = kv.value(QStringLiteral("kernel")).toString();
                     snapshot->osName = os;
                     snapshot->kernel = kern;
                     if (safeOsSubLbl) {
                       safeOsSubLbl->setText(kern.isEmpty() ? os : QStringLiteral("%1 · Kernel %2").arg(os, kern));
                     }
                     if (safeOsRowVal) safeOsRowVal->setText(os);

                     const QString cpu = kv.value(QStringLiteral("cpu"), QStringLiteral("—")).toString();
                     const QString gpu = kv.value(QStringLiteral("gpu"), QStringLiteral("—")).toString();
                     const QString mem = kv.value(QStringLiteral("mem"), QStringLiteral("—")).toString();
                     snapshot->cpu = cpu;
                     snapshot->gpu = gpu;
                     snapshot->memory = mem;
                     if (safeCpuVal) safeCpuVal->setText(cpu);
                     if (safeGpuVal) safeGpuVal->setText(gpu);
                     if (safeMemVal) safeMemVal->setText(mem);
                     if (safeMemChip && !mem.isEmpty() && mem != QLatin1String("—")) safeMemChip->setText(mem);

                     const QString dt = kv.value(QStringLiteral("disk")).toString();
                     if (safeDiskTitle && !dt.isEmpty()) safeDiskTitle->setText(dt);
                     const QString ds = kv.value(QStringLiteral("disksub")).toString();
                     if (safeDiskAvail && !ds.isEmpty()) safeDiskAvail->setText(ds);

                     const QString hyprV = kv.value(QStringLiteral("hyprland")).toString();
                     const QString shellV = kv.value(QStringLiteral("shell")).toString();
                     if (!hyprV.isEmpty() || !shellV.isEmpty()) {
                       QStringList parts;
                       parts.append(hyprV.isEmpty() ? QStringLiteral("Hyprlerp")
                                                    : QStringLiteral("Hyprlerp %1").arg(hyprV));
                       parts.append(shellV.isEmpty() ? QStringLiteral("Lerp Shell")
                                                     : QStringLiteral("Lerp Shell %1").arg(shellV));
                       snapshot->compositor = parts.join(QStringLiteral(" · "));
                       if (safeCompVal) safeCompVal->setText(snapshot->compositor);
                     }
                   });

  QObject::connect(sd, &SystemdBridge::hostnameReady, ctx.pageScope,
                   [snapshot, safeHostLbl, safeDevEntry](const QVariantMap& hn) {
                     const QString pretty = hn.value(QStringLiteral("prettyHostname")).toString().trimmed();
                     const QString host = hn.value(QStringLiteral("hostname")).toString().trimmed();
                     const QString display = !pretty.isEmpty() ? pretty : host;
                     if (!display.isEmpty()) {
                       snapshot->hostname = display;
                       if (safeHostLbl) safeHostLbl->setText(display);
                       if (safeDevEntry) safeDevEntry->setText(display);
                     }
                   });

  QObject::connect(sd, &SystemdBridge::hostnameChanged, ctx.pageScope, [safeSd]() {
    if (safeSd) safeSd->refreshHostname();
  });

  QObject::connect(sd, &SystemdBridge::operationFinished, ctx.pageScope,
                   [safeSd, safeWin, toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (op == QLatin1String("setHostname")) {
                       if (ok && safeSd) safeSd->refreshHostname();
                       if (safeWin && toast) {
                         toast(ok ? QStringLiteral("Device name updated")
                                  : (err.isEmpty() ? QStringLiteral("Could not update device name") : err));
                       }
                     } else if (op == QLatin1String("setUnitEnabled")) {
                       if (safeSd) safeSd->refreshSharing();
                       if (!ok && safeWin && toast) {
                         toast(err.isEmpty() ? QStringLiteral("Could not update sharing service") : err);
                       }
                     }
                   });

  QObject::connect(sd, &SystemdBridge::timedateReady, ctx.pageScope, [safeDtTrail](const QVariantMap& td) {
    const QString tz = td.value(QStringLiteral("timezone")).toString().trimmed();
    if (safeDtTrail && !tz.isEmpty()) safeDtTrail->setText(tz);
  });

  QObject::connect(sd, &SystemdBridge::localeReady, ctx.pageScope, [safeRegTrail](const QVariantMap& loc) {
    const QString lang = loc.value(QStringLiteral("lang")).toString().trimmed();
    if (safeRegTrail && !lang.isEmpty()) safeRegTrail->setText(lang);
  });

  QObject::connect(sd, &SystemdBridge::sharingReady, ctx.pageScope,
                   [safeShareGroup, safeSd, toast = ctx.showToast](const QVariantMap& sh) {
                     if (!safeShareGroup) return;
                     const bool ok = sh.value(QStringLiteral("systemdOk")).toBool();
                     const bool hasSsh = sh.value(QStringLiteral("sshInstalled")).toBool();
                     const bool hasSmb = sh.value(QStringLiteral("smbInstalled")).toBool();
                     safeShareGroup->clearRows();
                     safeShareGroup->setVisibleInLayout(ok && (hasSsh || hasSmb));
                     if (!ok || (!hasSsh && !hasSmb)) return;

                     if (hasSsh) {
                       const QString su = sh.value(QStringLiteral("sshUnit"), QStringLiteral("sshd.service")).toString();
                       const bool sshActive = sh.value(QStringLiteral("sshActive")).toBool();
                       const QString host = sh.value(QStringLiteral("hostname"), QSysInfo::machineHostName()).toString().trimmed();
                       const QString sshCmd = QStringLiteral("ssh %1").arg(host.isEmpty() ? QStringLiteral("localhost") : host);

                       auto* sshRow = addSwitchRow(safeShareGroup, QStringLiteral("Remote login (SSH)"),
                                                   sshActive ? QStringLiteral("Accepting SSH connections")
                                                             : QStringLiteral("Disabled"),
                                                   sshActive, {}, IconId::Terminal);

                       auto* cmdSuffix =
                           lerp::kit::ui::HStack()
                               .align(FlexAlign::Center)
                               .spacing(Tokens::Space::Sm)
                               .children(
                                   lerp::kit::ui::Text(sshCmd)
                                       .fontSize(Tokens::Type::BodySm)
                                       .color(ColorRole::TextSecondary),
                                   lerp::kit::ui::Child(
                                       makeActionButton(
                                           QStringLiteral("Copy"), ButtonVariant::Utility,
                                           [sshCmd, toast]() {
                                             SettingsBackend::copyTextToClipboard(sshCmd);
                                             if (toast) toast(QStringLiteral("SSH command copied to clipboard"));
                                           },
                                           Tokens::ControlSize::Sm),
                                       0.0))
                               .get();
                       auto* cmdRow = addActionRow(safeShareGroup, QStringLiteral("SSH Login Command"),
                                                   QStringLiteral("Connect from another device on your network"),
                                                   cmdSuffix, IconId::Copy);
                       cmdRow->setVisibleInLayout(sshActive);

                       QPointer<SwitchRow> safeSshRow(sshRow);
                       QPointer<ActionRow> safeCmdRow(cmdRow);
                       sshRow->setOnToggled([safeSd, su, safeSshRow, safeCmdRow](bool on) {
                         if (safeSd) safeSd->setUnitEnabled(su, on, true);
                         if (safeSshRow) {
                           safeSshRow->setSubtitle(on ? QStringLiteral("Accepting SSH connections")
                                                      : QStringLiteral("Disabled"));
                         }
                         if (safeCmdRow) {
                           safeCmdRow->setVisibleInLayout(on);
                           relayoutAncestors(safeCmdRow);
                         }
                       });
                     }
                     if (hasSmb) {
                       const QString smu = sh.value(QStringLiteral("smbUnit"), QStringLiteral("smb.service")).toString();
                       const bool smbActive = sh.value(QStringLiteral("smbActive")).toBool();
                       auto* smbRow = addSwitchRow(safeShareGroup, QStringLiteral("File sharing (SMB)"),
                                                   smbActive ? QStringLiteral("Sharing folders over local network")
                                                             : QStringLiteral("Disabled"),
                                                   smbActive, {}, IconId::Share);
                       QPointer<SwitchRow> safeSmbRow(smbRow);
                       smbRow->setOnToggled([safeSd, smu, safeSmbRow](bool on) {
                         if (safeSd) safeSd->setUnitEnabled(smu, on, true);
                         if (safeSmbRow) {
                           safeSmbRow->setSubtitle(on ? QStringLiteral("Sharing folders over local network")
                                                      : QStringLiteral("Disabled"));
                         }
                       });
                     }
                   });

  QObject::connect(upd, &UpdatesBridge::checkFinished, ctx.pageScope,
                   [updAction, safeUpdRow](const QVariantMap& res) {
                     updAction.setBusy(false, QStringLiteral("Checking…"), QStringLiteral("Check now"));
                     if (!safeUpdRow) return;
                     const int total = res.value(QStringLiteral("pkgCount")).toInt() +
                                       res.value(QStringLiteral("flatpakCount")).toInt();
                     safeUpdRow->setSubtitle(
                         total > 0
                             ? QStringLiteral("%1 update%2 available")
                                   .arg(total)
                                   .arg(total == 1 ? QString() : QStringLiteral("s"))
                             : QStringLiteral("System is up to date"));
                   });

  info->refreshAboutInfo();
  sd->refreshHostname();
  sd->refreshTimedate();
  sd->refreshLocale();
  sd->refreshSharing();
}

// Date & Time Sub-Page
void buildDateTimePage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* sd = be->systemd();
  auto& bar = be->settings().bar();

  QPointer<SystemdBridge> safeSd(sd);
  QPointer<Window> safeWin(ctx.win);

  auto cachedZones = std::make_shared<QStringList>();
  auto currentTz = std::make_shared<QString>(SystemdBridge::readLocalTimezone());
  auto pendingTzPicker = std::make_shared<bool>(false);

  auto* syncGroup = makeGroup(root, QStringLiteral("Automatic Time & Time Zone"));
  auto* ntpRow = addSwitchRow(syncGroup, QStringLiteral("Automatic Date & Time"),
                              QStringLiteral("Synchronize system clock via NTP"), true,
                              [safeSd](bool on) {
                                if (safeSd) safeSd->setNtp(on);
                              },
                              IconId::Clock);

  Label* tzValLbl = nullptr;
  auto openTimezonePicker = [safeWin, safeSd, cachedZones, currentTz, pendingTzPicker]() {
    if (!safeWin || !safeSd) return;
    if (cachedZones->isEmpty()) {
      *pendingTzPicker = true;
      safeSd->refreshTimezones();
      return;
    }
    QVector<SearchablePickerItem> items;
    items.reserve(cachedZones->size());
    for (const QString& tz : *cachedZones) {
      items.push_back({
          .id = tz,
          .title = tz,
          .subtitle = {},
          .searchText = {},
          .active = (tz == *currentTz),
      });
    }
    showSearchablePickerModal(safeWin, {
        .title = QStringLiteral("Select Time Zone"),
        .placeholder = QStringLiteral("Search city or region (e.g. Europe/London)…"),
        .emptyText = QStringLiteral("No matching time zones found."),
        .activeTag = QStringLiteral("Current"),
        .items = std::move(items),
        .onPick = [safeSd](const SearchablePickerItem& picked) {
          if (safeSd) safeSd->setTimezone(picked.id);
        },
    });
  };

  auto* tzRow = lerp::kit::ui::ActionRow(QStringLiteral("Time Zone"))
                    .subtitle(QStringLiteral("Choose the regional time zone for this device"))
                    .icon(IconId::Globe, ColorRole::TextMuted)
                    .chevron(true)
                    .suffix(lerp::kit::ui::Text(currentTz->isEmpty() ? QStringLiteral("Detecting…") : *currentTz)
                                .fontSize(Tokens::Type::BodySm)
                                .color(ColorRole::TextSecondary)
                                .ref(tzValLbl))
                    .onActivated(openTimezonePicker)
                    .get();
  syncGroup->addRow(tzRow);

  auto* fmtGroup = makeGroup(root, QStringLiteral("Time Format & Calendar"));
  auto syncingFmt = std::make_shared<bool>(false);
  ToggleGroup* fmtToggle = nullptr;
  auto* fmtRow = lerp::kit::ui::ActionRow(QStringLiteral("Time Format"))
                     .subtitle(QStringLiteral("Choose 24-hour or 12-hour AM / PM display"))
                     .icon(IconId::Clock, ColorRole::TextMuted)
                     .suffix(lerp::kit::ui::ToggleGroup()
                                 .options({QStringLiteral("24-hour"), QStringLiteral("AM / PM")})
                                 .selectedIndex(bar.use24h.get() ? 0 : 1)
                                 .onChanged([&bar, syncingFmt](const std::vector<int>& indices) {
                                   if (*syncingFmt || indices.empty()) return;
                                   bar.use24h.set(indices.front() == 0);
                                 })
                                 .ref(fmtToggle))
                     .get();
  fmtGroup->addRow(fmtRow);

  QPointer<ToggleGroup> safeFmtToggle(fmtToggle);
  bar.use24h.observe(ctx.pageScope, [safeFmtToggle, syncingFmt](bool is24h) {
    if (!safeFmtToggle) return;
    const int desired = is24h ? 0 : 1;
    if (safeFmtToggle->selectedIndex() == desired) return;
    *syncingFmt = true;
    safeFmtToggle->setSelectedIndex(desired, true);
    *syncingFmt = false;
  });

  fmtGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Week Starts on Monday"))
          .subtitle(QStringLiteral("Use Monday as the first day of the week in calendars"))
          .bindChecked(SettingsCore::bind(bar.weekStartsMonday, ctx.pageScope))
          .get());

  auto* clockGroup = makeGroup(root, QStringLiteral("Clock & Calendar"));
  clockGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Weekday"))
          .bindChecked(SettingsCore::bind(bar.showWeekDay, ctx.pageScope))
          .get());
  clockGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Date"))
          .bindChecked(SettingsCore::bind(bar.showDate, ctx.pageScope))
          .get());
  clockGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Seconds"))
          .bindChecked(SettingsCore::bind(bar.showSeconds, ctx.pageScope))
          .get());
  clockGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Show Week Numbers"))
          .bindChecked(SettingsCore::bind(bar.showWeekNumbers, ctx.pageScope))
          .get());

  QPointer<SwitchRow> safeNtpRow(ntpRow);
  QPointer<Label> safeTzLbl(tzValLbl);

  QObject::connect(sd, &SystemdBridge::timedateReady, ctx.pageScope,
                   [safeNtpRow, safeTzLbl, currentTz](const QVariantMap& td) {
                     const bool avail = td.value(QStringLiteral("available"), true).toBool();
                     if (auto* ntp = safeNtpRow.data()) {
                       ntp->setEnabled(avail);
                       ntp->setChecked(td.value(QStringLiteral("ntp"), true).toBool());
                     }
                     const QString tz = td.value(QStringLiteral("timezone")).toString().trimmed();
                     if (!tz.isEmpty()) {
                       *currentTz = tz;
                       if (safeTzLbl) safeTzLbl->setText(tz);
                     }
                   });

  QObject::connect(sd, &SystemdBridge::timedateChanged, ctx.pageScope, [safeSd]() {
    if (safeSd) safeSd->refreshTimedate();
  });

  QObject::connect(sd, &SystemdBridge::timezonesReady, ctx.pageScope,
                   [cachedZones, pendingTzPicker, openTimezonePicker](const QStringList& zones) {
                     *cachedZones = zones;
                     if (*pendingTzPicker) {
                       *pendingTzPicker = false;
                       if (!zones.isEmpty()) openTimezonePicker();
                     }
                   });

  QObject::connect(sd, &SystemdBridge::operationFinished, ctx.pageScope,
                   [safeSd, toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (op != QLatin1String("setTimezone") && op != QLatin1String("setNtp")) return;
                     if (ok && safeSd) safeSd->refreshTimedate();
                     if (!toast) return;
                     if (!ok) {
                       toast(err.isEmpty() ? QStringLiteral("Could not update date & time") : err);
                     } else if (op == QLatin1String("setTimezone")) {
                       toast(QStringLiteral("Time zone updated"));
                     }
                   });

  sd->refreshTimedate();
  sd->refreshTimezones();
}

// Region & Language Sub-Page
void buildRegionPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* sd = be->systemd();
  auto* acc = be->accounts();
  auto& sys = be->settings().system();

  QPointer<SystemdBridge> safeSd(sd);
  QPointer<AccountsBridge> safeAcc(acc);

  auto* langGroup = makeGroup(root, QStringLiteral("Language"));
  const std::vector<QString> langLabels = {
      QStringLiteral("System Default"), QStringLiteral("English"),
      QStringLiteral("Русский"), QStringLiteral("Español"),
  };
  const std::vector<QString> langCodes = {
      QStringLiteral("auto"), QStringLiteral("en"), QStringLiteral("ru"), QStringLiteral("es"),
  };
  const QString curLang = sys.language.get().isEmpty() ? QStringLiteral("auto") : sys.language.get();
  int lIdx = 0;
  for (int i = 0; i < static_cast<int>(langCodes.size()); ++i) {
    if (langCodes[static_cast<std::size_t>(i)] == curLang) lIdx = i;
  }
  auto* langCombo = addComboRow(langGroup, QStringLiteral("Interface Language"),
                                QStringLiteral("Preferred language for desktop interfaces"),
                                langLabels, lIdx,
                                [&sys, langCodes](int i) {
                                  if (i >= 0 && i < static_cast<int>(langCodes.size())) {
                                    sys.language.set(langCodes[static_cast<std::size_t>(i)]);
                                  }
                                },
                                IconId::Globe);
  QPointer<ComboRow> safeLangCombo(langCombo);
  sys.language.observe(ctx.pageScope, [safeLangCombo, langCodes](const QString& cur) {
    if (!safeLangCombo) return;
    for (int i = 0; i < static_cast<int>(langCodes.size()); ++i) {
      if (langCodes[static_cast<std::size_t>(i)] == cur) {
        safeLangCombo->setSelectedIndex(i);
        break;
      }
    }
  });

  auto* localeGroup = makeGroup(root, QStringLiteral("Formats & Locale"));
  auto* curLocaleVal = addValueRow(localeGroup, QStringLiteral("Active Locale"),
                                   QStringLiteral("Reading…"),
                                   QStringLiteral("Controls dates, numbers, sorting, and currency formats"),
                                   IconId::Globe);

  auto localeOptions = std::make_shared<std::vector<QString>>(std::vector<QString>{
      QStringLiteral("en_US.UTF-8"),
      QStringLiteral("en_GB.UTF-8"),
      QStringLiteral("fr_FR.UTF-8"),
      QStringLiteral("de_DE.UTF-8"),
      QStringLiteral("es_ES.UTF-8"),
      QStringLiteral("ar_DZ.UTF-8"),
      QStringLiteral("ru_RU.UTF-8"),
      QStringLiteral("ja_JP.UTF-8"),
      QStringLiteral("zh_CN.UTF-8"),
  });
  auto syncingLocale = std::make_shared<bool>(false);
  auto selfUidState = std::make_shared<qint64>(-1);
  auto accountsAvailState = std::make_shared<bool>(false);
  auto selectedLocale = std::make_shared<QString>(localeOptions->front());

  auto* localeCombo = addComboRow(localeGroup, QStringLiteral("Account Locale"),
                                  QStringLiteral("Applies to your account on next sign-in without admin privileges"),
                                  *localeOptions, 0,
                                  [safeAcc, safeSd, localeOptions, syncingLocale, selfUidState,
                                   accountsAvailState, selectedLocale](int idx) {
                                    if (*syncingLocale) return;
                                    if (idx < 0 || idx >= static_cast<int>(localeOptions->size())) return;
                                    const QString picked = (*localeOptions)[static_cast<std::size_t>(idx)];
                                    *selectedLocale = picked;
                                    if (*accountsAvailState && *selfUidState >= 1000 && safeAcc) {
                                      safeAcc->setLanguage(*selfUidState, picked);
                                    } else if (safeSd) {
                                      safeSd->setLocale(picked);
                                    }
                                  },
                                  IconId::Globe);

  auto* applySysBtn = makeActionButton(
      QStringLiteral("Apply"), ButtonVariant::Utility,
      [safeSd, selectedLocale]() {
        if (safeSd && !selectedLocale->isEmpty()) safeSd->setLocale(*selectedLocale);
      },
      Tokens::ControlSize::Sm);
  addActionRow(localeGroup, QStringLiteral("Apply to Login Screen"),
               QStringLiteral("Update system-wide locale for all users and the sign-in screen"),
               applySysBtn, IconId::ShieldLock);

  QPointer<Label> safeCurLocaleVal(curLocaleVal);
  QPointer<ComboRow> safeLocaleCombo(localeCombo);

  auto syncLocaleCombo = [safeLocaleCombo, localeOptions, syncingLocale, selectedLocale](const QString& lang) {
    if (!safeLocaleCombo || lang.isEmpty()) return;
    *selectedLocale = lang;
    int idx = -1;
    for (int i = 0; i < static_cast<int>(localeOptions->size()); ++i) {
      if ((*localeOptions)[static_cast<std::size_t>(i)] == lang) {
        idx = i;
        break;
      }
    }
    *syncingLocale = true;
    if (idx < 0) {
      localeOptions->insert(localeOptions->begin(), lang);
      safeLocaleCombo->setOptions(*localeOptions);
      idx = 0;
    }
    safeLocaleCombo->setSelectedIndex(idx);
    *syncingLocale = false;
  };

  auto userLocaleState = std::make_shared<QString>();

  QObject::connect(acc, &AccountsBridge::usersReady, ctx.pageScope,
                   [safeCurLocaleVal, selfUidState, accountsAvailState, userLocaleState, syncLocaleCombo](
                       const QVariantMap& info) {
                     *accountsAvailState = info.value(QStringLiteral("accountsServiceAvailable")).toBool();
                     *selfUidState = info.value(QStringLiteral("selfUid"), -1).toLongLong();
                     for (const QVariant& v : info.value(QStringLiteral("users")).toList()) {
                       const QVariantMap u = v.toMap();
                       if (!u.value(QStringLiteral("isSelf")).toBool()) continue;
                       const QString userLang = u.value(QStringLiteral("language")).toString().trimmed();
                       *userLocaleState = userLang;
                       if (!userLang.isEmpty()) {
                         if (safeCurLocaleVal) safeCurLocaleVal->setText(userLang);
                         syncLocaleCombo(userLang);
                       }
                       break;
                     }
                   });

  QObject::connect(sd, &SystemdBridge::localeReady, ctx.pageScope,
                   [safeCurLocaleVal, userLocaleState, syncLocaleCombo](const QVariantMap& info) {
                     if (!userLocaleState->isEmpty()) return;
                     const QString lang = info.value(QStringLiteral("lang")).toString().trimmed();
                     const QString src = info.value(QStringLiteral("source")).toString().trimmed();
                     if (safeCurLocaleVal) {
                       const QString display = lang.isEmpty() ? QStringLiteral("Not set") : lang;
                       safeCurLocaleVal->setText(src.isEmpty() ? display
                                                               : QStringLiteral("%1 (%2)").arg(display, src));
                     }
                     syncLocaleCombo(lang);
                   });

  QObject::connect(sd, &SystemdBridge::localeChanged, ctx.pageScope, [safeSd]() {
    if (safeSd) safeSd->refreshLocale();
  });

  QObject::connect(acc, &AccountsBridge::operationFinished, ctx.pageScope,
                   [safeAcc, toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (op != QLatin1String("setLanguage")) return;
                     if (ok && safeAcc) safeAcc->refreshUsers();
                     if (toast) {
                       toast(ok ? QStringLiteral("Account locale updated")
                                : (err.isEmpty() ? QStringLiteral("Could not update account locale") : err));
                     }
                   });

  QObject::connect(sd, &SystemdBridge::operationFinished, ctx.pageScope,
                   [safeSd, toast = ctx.showToast](const QString& op, bool ok, const QString& err) {
                     if (op != QLatin1String("setLocale")) return;
                     if (ok && safeSd) safeSd->refreshLocale();
                     if (toast) {
                       toast(ok ? QStringLiteral("System locale updated")
                                : (err.isEmpty() ? QStringLiteral("Could not update system locale") : err));
                     }
                   });

  acc->refreshUsers();
  sd->refreshLocale();
}

// Login Items Sub-Page
void buildLoginItemsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  QPointer<SettingsBackend> safeBe(be);
  QPointer<Window> safeWin(ctx.win);

  auto rebuildAutostart = std::make_shared<std::function<void()>>();

  auto openAddAppModal = [safeWin, safeBe, rebuildAutostart, toast = ctx.showToast]() {
    if (!safeWin || !safeBe) return;
    const std::vector<InstalledAppInfo> apps = safeBe->installedApps();
    const std::vector<AutostartEntry> existing = safeBe->autostartEntries();
    QSet<QString> existingIds;
    for (const AutostartEntry& e : existing) existingIds.insert(e.desktopId);

    QHash<QString, InstalledAppInfo> appById;
    appById.reserve(static_cast<qsizetype>(apps.size()));
    QVector<SearchablePickerItem> items;
    items.reserve(static_cast<qsizetype>(apps.size()));
    for (const InstalledAppInfo& app : apps) {
      appById.insert(app.desktopId, app);
      items.push_back({
          .id = app.desktopId,
          .title = app.name,
          .subtitle = app.comment.isEmpty() ? app.desktopId : app.comment,
          .searchText = app.desktopId,
          .active = existingIds.contains(app.desktopId),
      });
    }

    std::weak_ptr<std::function<void()>> weakRebuild = rebuildAutostart;
    showSearchablePickerModal(safeWin, {
        .title = QStringLiteral("Add Autostart Application"),
        .placeholder = QStringLiteral("Search installed applications…"),
        .emptyText = QStringLiteral("No matching applications found."),
        .activeTag = QStringLiteral("Added"),
        .items = std::move(items),
        .onPick = [safeBe, safeWin, appById = std::move(appById), weakRebuild, toast](
                      const SearchablePickerItem& picked) {
          if (!safeBe) return;
          if (picked.active) {
            if (safeWin && toast) {
              toast(QStringLiteral("%1 is already in login items").arg(picked.title));
            }
            return;
          }
          const auto it = appById.constFind(picked.id);
          if (it == appById.constEnd()) return;
          const bool ok = safeBe->addAutostartApp(*it);
          if (auto fn = weakRebuild.lock(); fn && *fn) (*fn)();
          if (safeWin && toast) {
            toast(ok ? QStringLiteral("Added %1 to login items").arg(it->name)
                     : QStringLiteral("Could not add %1 to login items").arg(it->name));
          }
        },
    });
  };

  auto* addAppBtn = makeActionButton(QStringLiteral("Add App…"), ButtonVariant::Utility,
                                     openAddAppModal, Tokens::ControlSize::Sm);
  auto* autoGroup = makeGroup(root, QStringLiteral("Autostart Applications"), addAppBtn);
  QPointer<PreferencesGroup> safeAutoGroup(autoGroup);

  std::weak_ptr<std::function<void()>> weakRebuild = rebuildAutostart;
  *rebuildAutostart = [safeBe, safeWin, safeAutoGroup, weakRebuild, toast = ctx.showToast]() {
    if (!safeBe || !safeAutoGroup) return;
    safeAutoGroup->clearRows();
    const std::vector<AutostartEntry> entries = safeBe->autostartEntries();
    if (entries.empty()) {
      addEmptyStatusRow(safeAutoGroup, IconId::Power, QStringLiteral("No Autostart Applications"),
                        QStringLiteral("Applications added here will launch automatically when you sign in."));
      return;
    }
    for (const AutostartEntry& entry : entries) {
      const QString filePath = entry.filePath;
      const QString appName = entry.name;
      auto* row = addSwitchRow(safeAutoGroup, appName,
                               entry.comment.isEmpty() ? entry.desktopId : entry.comment,
                               entry.enabled, {}, IconId::Power);
      QPointer<SwitchRow> safeRow(row);
      row->setOnToggled([safeBe, safeWin, safeRow, filePath, toast](bool on) {
        if (!safeBe) return;
        if (!safeBe->setAutostartEnabled(filePath, on)) {
          if (safeRow) safeRow->setChecked(!on);
          if (safeWin && toast) toast(QStringLiteral("Could not update autostart entry"));
        }
      });
      auto* removeBtn = makeActionButton(
          QStringLiteral("Remove"), ButtonVariant::Utility,
          [safeBe, safeWin, filePath, appName, weakRebuild, toast]() {
            if (!safeBe) return;
            const bool ok = safeBe->removeAutostartEntry(filePath);
            if (auto fn = weakRebuild.lock(); fn && *fn) (*fn)();
            if (safeWin && toast) {
              toast(ok ? QStringLiteral("Removed %1 from login items").arg(appName)
                       : QStringLiteral("Could not remove %1").arg(appName));
            }
          },
          Tokens::ControlSize::Sm);
      row->addSuffix(removeBtn);
    }
  };
  (*rebuildAutostart)();

  struct UserServiceRow {
    QString unit;
    QString description;
    SemanticPillHandle pill;
  };
  auto services = std::make_shared<std::vector<UserServiceRow>>(std::vector<UserServiceRow>{
      {QStringLiteral("lerp-settingsd.service"), QStringLiteral("Headless single-writer settings daemon"), {}},
      {QStringLiteral("lerpkit-pool.service"), QStringLiteral("Pre-warmed C++23 application pool"), {}},
      {QStringLiteral("lerp-shell.service"), QStringLiteral("Desktop shell, panel, dock, and overlays"), {}},
  });

  auto refreshServices = [safeBe, pageScope = QPointer<QObject>(ctx.pageScope), services]() {
    if (!safeBe || !pageScope) return;
    QStringList args{QStringLiteral("--user"), QStringLiteral("is-active")};
    for (const auto& svc : *services) {
      args.append(svc.unit);
      updateSemanticPill(svc.pill, QStringLiteral("Checking…"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
    }

    auto* proc = new QProcess(safeBe);
    QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), pageScope,
                     [proc, services](int, QProcess::ExitStatus) {
                       const QString out = QString::fromUtf8(proc->readAllStandardOutput());
                       const QStringList states = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                       for (std::size_t i = 0; i < services->size(); ++i) {
                         const QString raw = i < static_cast<std::size_t>(states.size())
                                                 ? states[static_cast<qsizetype>(i)].trimmed().toLower()
                                                 : QStringLiteral("inactive");
                         if (raw == QLatin1String("active") || raw == QLatin1String("reloading")) {
                           updateSemanticPill((*services)[i].pill,
                                              QStringLiteral("Active"), ColorRole::SurfaceHigh, ColorRole::Success);
                         } else if (raw == QLatin1String("activating") || raw == QLatin1String("deactivating")) {
                           updateSemanticPill((*services)[i].pill,
                                              QStringLiteral("Starting"), ColorRole::SurfaceHigh, ColorRole::Warning);
                         } else if (raw == QLatin1String("failed")) {
                           updateSemanticPill((*services)[i].pill,
                                              QStringLiteral("Failed"), ColorRole::SurfaceHigh, ColorRole::Danger);
                         } else {
                           updateSemanticPill((*services)[i].pill,
                                              QStringLiteral("Inactive"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
                         }
                       }
                     });
    QObject::connect(proc, &QProcess::errorOccurred, pageScope, [services](QProcess::ProcessError) {
      for (const auto& svc : *services) {
        updateSemanticPill(svc.pill, QStringLiteral("Inactive"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
      }
    });
    QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), proc, &QObject::deleteLater);
    QObject::connect(proc, &QProcess::errorOccurred, proc, &QObject::deleteLater);
    proc->start(QStringLiteral("systemctl"), args);
  };

  auto* refreshSvcBtn = makeActionButton(QStringLiteral("Refresh"), ButtonVariant::Utility,
                                         refreshServices, Tokens::ControlSize::Sm);
  auto* svcGroup = makeGroup(root, QStringLiteral("Background User Services"), refreshSvcBtn);
  for (auto& svc : *services) {
    svc.pill = makeSemanticPill(QStringLiteral("Checking…"), ColorRole::SurfaceHigh, ColorRole::TextMuted);
    addActionRow(svcGroup, svc.unit, svc.description, svc.pill.pill, IconId::Layers);
  }
  refreshServices();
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
