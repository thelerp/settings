#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include <lerp/core/ReactiveSettings.hpp>
#include <lerp/kit/UI.hpp>

#include <QHash>
#include <QPointer>
#include <QStringList>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

bool matchesAppId(const QString& a, const QString& b) {
  return QString::compare(a.trimmed(), b.trimmed(), Qt::CaseInsensitive) == 0 ||
         QString::compare(stripDesktopSuffix(a), stripDesktopSuffix(b), Qt::CaseInsensitive) == 0;
}

bool isAppPinnedToDock(const SettingsBackend* be, const InstalledAppInfo& app) {
  if (!be) return false;
  const QStringList pinned = be->pinnedDockApps();
  for (const QString& id : pinned) {
    if (matchesAppId(id, app.desktopId)) return true;
  }
  return false;
}

bool isAppInAutostart(const SettingsBackend* be, const InstalledAppInfo& app) {
  if (!be) return false;
  const auto entries = be->autostartEntries();
  for (const auto& entry : entries) {
    if (matchesAppId(entry.desktopId, app.desktopId)) return true;
  }
  return false;
}

QString appSubtitle(const InstalledAppInfo& app) {
  if (!app.comment.isEmpty()) return app.comment;
  if (!app.categories.isEmpty()) return app.categories.join(QStringLiteral(" · "));
  return app.desktopId;
}

QImage loadAppIconImage(const InstalledAppInfo& app, int physPx) {
  QStringList candidates;
  if (!app.icon.isEmpty()) candidates.append(app.icon);
  const QString stem = stripDesktopSuffix(app.desktopId);
  if (!stem.isEmpty()) candidates.append(stem);
  if (candidates.isEmpty()) return {};
  return renderThemeColorIcon(candidates, physPx);
}

void openAppInfoDialog(Window* win, SettingsBackend* be, const InstalledAppInfo& app,
                       std::function<void(const QString&)> showToast) {
  if (!win || !be) return;
  QPointer<Window> safeWin(win);
  QPointer<SettingsBackend> safeBe(be);

  const qreal dialogWidth = 460.0;
  const qreal btnRadius = Tokens::Radius::concentric(Tokens::Radius::Window, Tokens::Space::Md);
  const bool initiallyPinned = isAppPinnedToDock(be, app);
  const bool initiallyAutostart = isAppInAutostart(be, app);
  auto pinnedState = std::make_shared<bool>(initiallyPinned);

  const QImage iconImg = loadAppIconImage(app, 64);
  QQuickItem* iconVisual = nullptr;
  if (!iconImg.isNull()) {
    auto* iv = new ImageView();
    iv->setImage(iconImg);
    iv->setFit(ImageFit::Contain);
    iv->setRadius(Tokens::Radius::Md);
    iv->setFixedSize(Tokens::ControlSize::HeroBtn, Tokens::ControlSize::HeroBtn);
    iconVisual = iv;
  } else {
    iconVisual = makeHeroIconBox(IconId::Grid, Tokens::ControlSize::HeroBtn, 20.0);
  }

  auto* detailsGroup = lerp::kit::ui::PreferencesGroup().get();
  addValueRow(detailsGroup, QStringLiteral("Desktop ID"), app.desktopId);
  addValueRow(detailsGroup, QStringLiteral("Command"), app.exec);
  addValueRow(detailsGroup, QStringLiteral("Categories"),
              app.categories.isEmpty() ? QStringLiteral("—") : app.categories.join(QStringLiteral(", ")));

  Button* pinBtn = nullptr;
  Button* loginBtn = nullptr;

  auto* card =
      lerp::kit::ui::VStack()
          .bg(ColorRole::SidebarBg, Tokens::Radius::Window)
          .padding(Tokens::Space::Xl, Tokens::Space::Xl)
          .spacing(Tokens::Space::Md)
          .fixedWidth(dialogWidth)
          .children(
              lerp::kit::ui::HStack()
                  .align(FlexAlign::Center)
                  .spacing(Tokens::Space::Md)
                  .children(
                      lerp::kit::ui::Child(iconVisual, 0.0),
                      lerp::kit::ui::VStack()
                          .spacing(Tokens::Space::Xxs)
                          .grow(1.0)
                          .children(
                              lerp::kit::ui::Text(app.name)
                                  .font(Tokens::Type::Title, QFont::DemiBold)
                                  .color(ColorRole::Text)
                                  .elide(TextElide::Right),
                              lerp::kit::ui::When(!app.comment.isEmpty(), [&]() {
                                return lerp::kit::ui::Text(app.comment)
                                    .fontSize(Tokens::Type::BodySm)
                                    .color(ColorRole::TextMuted)
                                    .wrap(true)
                                    .maxLines(3);
                              }))),
              lerp::kit::ui::Child(detailsGroup, 0.0),
              lerp::kit::ui::HStack()
                  .spacing(Tokens::Space::Sm)
                  .children(
                      lerp::kit::ui::Button(initiallyPinned ? QStringLiteral("Unpin from Dock")
                                                            : QStringLiteral("Pin to Dock"))
                          .icon(IconId::Dock)
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Utility)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .grow(1.0)
                          .ref(pinBtn),
                      lerp::kit::ui::Button(initiallyAutostart ? QStringLiteral("In Login Items")
                                                               : QStringLiteral("Add to Login Items"))
                          .icon(IconId::Power)
                          .font(Tokens::Type::BodySm, QFont::Medium)
                          .variant(ButtonVariant::Utility)
                          .radius(btnRadius)
                          .controlHeight(Tokens::ControlSize::Lg)
                          .enabled(!initiallyAutostart)
                          .grow(1.0)
                          .ref(loginBtn)),
              lerp::kit::ui::Button(QStringLiteral("Done"))
                  .font(Tokens::Type::BodySm, QFont::Medium)
                  .variant(ButtonVariant::Primary)
                  .radius(btnRadius)
                  .controlHeight(Tokens::ControlSize::Lg)
                  .onClick([safeWin]() {
                    if (safeWin) safeWin->hideOverlay();
                  }))
          .get();

  QPointer<Button> safePinBtn(pinBtn);
  QPointer<Button> safeLoginBtn(loginBtn);

  if (pinBtn) {
    pinBtn->setOnClick([safeBe, safePinBtn, pinnedState, app, showToast]() {
      if (!safeBe) return;
      QStringList pinned = safeBe->pinnedDockApps();
      const bool nextPinned = !*pinnedState;
      if (nextPinned) {
        pinned.append(app.desktopId);
      } else {
        QStringList kept;
        kept.reserve(pinned.size());
        for (const QString& id : pinned) {
          if (!matchesAppId(id, app.desktopId)) kept.append(id);
        }
        pinned = std::move(kept);
      }
      if (safeBe->setPinnedDockApps(pinned)) {
        *pinnedState = nextPinned;
        if (safePinBtn) {
          safePinBtn->setText(nextPinned ? QStringLiteral("Unpin from Dock")
                                         : QStringLiteral("Pin to Dock"));
        }
        if (showToast) {
          showToast(nextPinned ? QStringLiteral("Pinned %1 to Dock").arg(app.name)
                               : QStringLiteral("Unpinned %1 from Dock").arg(app.name));
        }
      } else if (showToast) {
        showToast(QStringLiteral("Could not update pinned Dock apps"));
      }
    });
  }

  if (loginBtn) {
    loginBtn->setOnClick([safeBe, safeLoginBtn, app, showToast]() {
      if (!safeBe) return;
      if (safeBe->addAutostartApp(app)) {
        if (safeLoginBtn) {
          safeLoginBtn->setText(QStringLiteral("In Login Items"));
          safeLoginBtn->setEnabled(false);
        }
        if (showToast) {
          showToast(QStringLiteral("Added %1 to Login Items").arg(app.name));
        }
      } else if (showToast) {
        showToast(QStringLiteral("Could not add %1 to Login Items").arg(app.name));
      }
    });
  }

  presentModalCard(win, card, dialogWidth);
}

} // namespace

void buildAppsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  QPointer<Window> safeWin(ctx.win);
  QPointer<SettingsBackend> safeBe(be);
  const auto showToast = ctx.showToast;

  auto* defaultGroup = makeGroup(root);
  addNavRow(
      defaultGroup, QStringLiteral("Default Apps"),
      QStringLiteral("Choose which apps open links, files, and media"), {}, IconId::Star,
      [nav = ctx.navigate]() {
        if (nav) nav(QStringLiteral("default-apps"), {});
      });

  const auto allApps = be->installedApps();

  SearchField* searchField = nullptr;
  root->addChild(
      lerp::kit::ui::SearchField(QStringLiteral("Search installed apps…"))
          .showNavigation(false)
          .ref(searchField)
          .get(),
      0.0);

  Label* countLbl = nullptr;
  auto* headerRow =
      lerp::kit::ui::HStack()
          .align(FlexAlign::Center)
          .padding(Tokens::Space::None, Tokens::Space::Xs)
          .children(
              lerp::kit::ui::Text(QStringLiteral("Installed Applications"))
                  .font(Tokens::Type::Body, QFont::DemiBold)
                  .color(ColorRole::Text)
                  .grow(1.0),
              lerp::kit::ui::Text()
                  .fontSize(Tokens::Type::Caption)
                  .color(ColorRole::TextMuted)
                  .ref(countLbl))
          .get();

  auto* appsCard =
      lerp::kit::ui::VStack()
          .bg(ColorRole::Surface, Tokens::Radius::Card)
          .clip(true)
          .get();

  struct AppRowEntry {
    QString haystack;
    QPointer<ActionRow> row;
    QPointer<Divider> sep;
  };
  auto entries = std::make_shared<std::vector<AppRowEntry>>();
  entries->reserve(allApps.size());

  auto openDetails = [safeWin, safeBe, showToast](const InstalledAppInfo& app) {
    openAppInfoDialog(safeWin, safeBe, app, showToast);
  };

  for (std::size_t i = 0; i < allApps.size(); ++i) {
    const InstalledAppInfo app = allApps[i];

    Divider* sep = nullptr;
    if (i > 0) {
      sep = new Divider(false);
      sep->setOpacity(Tokens::Opacity::MutedSep);
      appsCard->addChild(sep, 0.0);
    }

    auto* row = lerp::kit::ui::ActionRow(app.name)
                    .subtitle(appSubtitle(app))
                    .chevron(true)
                    .onActivated([openDetails, app]() { openDetails(app); })
                    .get();

    const QImage img = loadAppIconImage(app, 48);
    if (!img.isNull()) {
      auto* imgIcon = new ImageView();
      imgIcon->setFit(ImageFit::Contain);
      imgIcon->setRadius(Tokens::Radius::Sm);
      imgIcon->setFixedSize(28.0, 28.0);
      imgIcon->setImage(img);
      row->addPrefix(imgIcon);
    } else {
      auto* fallbackSlot =
          lerp::kit::ui::HStack()
              .fixedSize(28.0, 28.0)
              .align(FlexAlign::Center)
              .justify(FlexJustify::Center)
              .bg(ColorRole::SurfaceHigh, Tokens::Radius::Sm)
              .children(
                  lerp::kit::ui::Icon(IconId::Grid)
                      .iconSize(16.0)
                      .color(ColorRole::TextMuted))
              .get();
      row->addPrefix(fallbackSlot);
    }

    appsCard->addChild(row, 0.0);

    const QString hay = (app.name + QLatin1Char(' ') + app.comment + QLatin1Char(' ') +
                         app.desktopId + QLatin1Char(' ') + app.exec + QLatin1Char(' ') +
                         app.categories.join(QLatin1Char(' ')))
                            .toLower();
    entries->push_back(AppRowEntry{hay, row, sep});
  }

  auto* emptyCard =
      makeStatusCard(root, IconId::Search, QStringLiteral("No Matching Applications"),
                     QStringLiteral("Try a different name, category, or desktop ID."));
  emptyCard->setVisibleInLayout(false);

  auto* listSection =
      lerp::kit::ui::VStack()
          .spacing(Tokens::Space::Sm)
          .children(
              lerp::kit::ui::Child(headerRow, 0.0),
              lerp::kit::ui::Child(appsCard, 0.0))
          .get();
  // Keep emptyCard cleanly inside listSection right after appsCard.
  root->removeChild(emptyCard);
  listSection->addChild(emptyCard, 0.0);
  root->addChild(listSection, 0.0);

  QPointer<FlexItem> safeCard(appsCard);
  QPointer<Card> safeEmpty(emptyCard);
  QPointer<Label> safeCount(countLbl);
  const int total = static_cast<int>(allApps.size());

  auto applyFilter = [entries, total, safeCard, safeEmpty, safeCount](const QString& q) {
    const QString needle = q.trimmed().toLower();
    std::vector<ActionRow*> visibleRows;
    visibleRows.reserve(entries->size());

    for (const auto& e : *entries) {
      const bool hit = needle.isEmpty() || e.haystack.contains(needle);
      if (e.row) e.row->setVisibleInLayout(hit);
      if (e.sep) e.sep->setVisible(hit && !visibleRows.empty());
      if (hit && e.row) visibleRows.push_back(e.row.data());
    }

    constexpr qreal kR = Tokens::Radius::Card;
    const std::size_t visN = visibleRows.size();
    for (std::size_t idx = 0; idx < visN; ++idx) {
      const qreal top = (idx == 0) ? kR : 0.0;
      const qreal bot = (idx + 1 == visN) ? kR : 0.0;
      visibleRows[idx]->setCornerRadii(top, top, bot, bot);
    }

    if (safeCount) {
      safeCount->setText(needle.isEmpty()
                             ? QStringLiteral("%1 apps").arg(total)
                             : QStringLiteral("%1 of %2").arg(visN).arg(total));
    }
    if (safeCard) safeCard->setVisibleInLayout(visN > 0);
    if (safeEmpty) safeEmpty->setVisibleInLayout(visN == 0);
    relayoutAncestors(safeCard ? static_cast<QQuickItem*>(safeCard.data())
                               : static_cast<QQuickItem*>(safeEmpty.data()));
  };

  if (searchField) {
    searchField->setOnTextChanged(applyFilter);
  }
  applyFilter({});
}

void buildDefaultAppsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  QPointer<SettingsBackend> safeBe(be);
  QPointer<QObject> safeScope(ctx.pageScope);
  const auto showToast = ctx.showToast;

  auto* group = makeGroup(
      root, {}, nullptr,
      QStringLiteral("Choose which installed applications handle common links, files, and media."));

  struct CategoryDef {
    const char* label;
    const char* key;
    IconId icon;
  };
  constexpr CategoryDef kCategories[] = {
      {"Web Browser", "web", IconId::Globe},
      {"Email", "mail", IconId::FileText},
      {"Calendar", "calendar", IconId::Calendar},
      {"Music", "music", IconId::Music},
      {"Video", "video", IconId::Video},
      {"Photos", "photos", IconId::Gallery},
      {"File Manager", "files", IconId::Folder},
      {"Terminal", "terminal", IconId::Terminal},
  };

  struct CategoryRowState {
    QString catKey;
    std::shared_ptr<std::vector<InstalledAppInfo>> apps;
    QPointer<ComboRow> row;
    std::shared_ptr<bool> hasPlaceholder = std::make_shared<bool>(false);
    std::shared_ptr<int> lastValidIdx = std::make_shared<int>(-1);
    std::shared_ptr<uint64_t> reqGen = std::make_shared<uint64_t>(0);
  };

  QStringList categoriesToQuery;
  auto pendingRows = std::make_shared<std::vector<CategoryRowState>>();

  for (const auto& cat : kCategories) {
    const QString catLabel = QString::fromLatin1(cat.label);
    const QString catKey = QString::fromLatin1(cat.key);
    auto apps = std::make_shared<std::vector<InstalledAppInfo>>(be->appsForCategory(catKey));

    if (apps->empty()) {
      auto* row = addComboRow(group, catLabel, {}, {QStringLiteral("None installed")}, 0, {}, cat.icon, 200.0);
      row->setEnabled(false);
      continue;
    }

    categoriesToQuery.append(catKey);
    auto* row = addComboRow(group, catLabel, {}, {QStringLiteral("Loading…")}, 0, {}, cat.icon, 200.0);
    row->setEnabled(false);

    CategoryRowState st;
    st.catKey = catKey;
    st.apps = apps;
    st.row = row;

    row->setOnChanged([safeBe, safeScope, safeRow = st.row, apps = st.apps,
                       hasPlaceholder = st.hasPlaceholder, catKey, catLabel,
                       lastValidIdx = st.lastValidIdx, reqGen = st.reqGen, showToast](int idx) {
      const int appIdx = *hasPlaceholder ? (idx - 1) : idx;
      if (appIdx < 0) {
        if (*lastValidIdx >= 0 && safeRow) safeRow->setSelectedIndex(*lastValidIdx);
        return;
      }
      if (!safeBe || appIdx >= static_cast<int>(apps->size())) return;
      const uint64_t gen = ++(*reqGen);
      const auto chosen = (*apps)[static_cast<std::size_t>(appIdx)];
      safeBe->setDefaultAppAsync(
          catKey, chosen.desktopId,
          [safeScope, safeRow, lastValidIdx, reqGen, gen, idx, catLabel,
           appName = chosen.name, showToast](bool ok) {
            if (!safeScope || *reqGen != gen) return;
            if (ok) {
              *lastValidIdx = idx;
              if (showToast) {
                showToast(QStringLiteral("Default %1 set to %2").arg(catLabel, appName));
              }
            } else {
              if (safeRow && *lastValidIdx >= 0) safeRow->setSelectedIndex(*lastValidIdx);
              if (showToast) {
                showToast(QStringLiteral("Could not update default %1").arg(catLabel));
              }
            }
          });
    });

    pendingRows->push_back(std::move(st));
  }

  if (!categoriesToQuery.isEmpty()) {
    be->defaultAppsForCategoriesAsync(
        categoriesToQuery,
        [safeScope, pendingRows](const QHash<QString, QString>& defaults) {
          if (!safeScope) return;
          for (const auto& st : *pendingRows) {
            auto* row = st.row.data();
            if (!row || !st.apps) continue;

            const QString currentId = defaults.value(st.catKey);
            int matchedIdx = -1;
            std::vector<QString> options;
            options.reserve(st.apps->size() + 1);
            for (std::size_t i = 0; i < st.apps->size(); ++i) {
              const auto& app = (*st.apps)[i];
              if (matchedIdx < 0 && !currentId.isEmpty() && matchesAppId(app.desktopId, currentId)) {
                matchedIdx = static_cast<int>(i);
              }
              options.push_back(app.name);
            }

            const bool placeholder = (matchedIdx < 0);
            if (placeholder) {
              options.insert(options.begin(), QStringLiteral("Not set"));
              matchedIdx = 0;
            }

            *st.hasPlaceholder = placeholder;
            *st.lastValidIdx = matchedIdx;
            row->setOptions(options);
            row->setSelectedIndex(matchedIdx);
            row->setEnabled(true);
          }
        });
  }
}

void buildMultitaskingPage(FlexItem* root, PageContext& ctx) {
  auto& sys = ctx.backend->settings().system();

  auto* edgesGroup = makeGroup(root, QStringLiteral("Screen Edges"));
  edgesGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Hot Corner"))
          .subtitle(QStringLiteral("Show Overview when pointer touches the top-left screen corner"))
          .icon(IconId::Maximize2, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.hotCorner, ctx.pageScope))
          .get());
  edgesGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Edge Window Tiling"))
          .subtitle(QStringLiteral("Snap windows to half-screen when dragged to screen edges"))
          .icon(IconId::Columns2, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.edgeTiling, ctx.pageScope))
          .get());
  edgesGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Center New Windows"))
          .subtitle(QStringLiteral("Open new floating windows centered on the active display"))
          .icon(IconId::Window, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.centerNewWindows, ctx.pageScope))
          .get());

  auto* wsGroup = makeGroup(root, QStringLiteral("Workspaces"));
  const auto fixedBinding = SettingsCore::bind(sys.fixedWorkspaces, ctx.pageScope);
  wsGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Fixed Number of Workspaces"))
          .subtitle(QStringLiteral("Keep a constant number of workspaces instead of adding them dynamically"))
          .icon(IconId::Layers, ColorRole::TextMuted)
          .bindChecked(fixedBinding)
          .get());
  wsGroup->addRow(
      lerp::kit::ui::SpinRow(QStringLiteral("Number of Workspaces"))
          .subtitle(QStringLiteral("Total workspaces available when fixed workspaces is enabled"))
          .icon(IconId::Hash, ColorRole::TextMuted)
          .range(1.0, 10.0)
          .step(1.0)
          .decimals(0)
          .bindValue(SettingsCore::bindDouble(sys.workspaceCount, ctx.pageScope))
          .enabled(fixedBinding)
          .get());
  wsGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Workspaces on Primary Display Only"))
          .subtitle(QStringLiteral("Switch workspaces on the primary monitor while secondary displays stay static"))
          .icon(IconId::Monitor, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.workspacesPrimaryOnly, ctx.pageScope))
          .get());
}

void buildWellbeingPage(FlexItem* root, PageContext& ctx) {
  auto& s = ctx.backend->settings();
  auto& sys = s.system();

  auto* focusGroup = makeGroup(root, QStringLiteral("Focus"));
  focusGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Do Not Disturb"))
          .subtitle(QStringLiteral("Pause notification popups and sounds across the desktop"))
          .icon(IconId::Moon, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.notifications().notifDnd, ctx.pageScope))
          .get());
  focusGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Keep Awake"))
          .subtitle(QStringLiteral("Prevent automatic screen dimming, locking, and system sleep"))
          .icon(IconId::Zap, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(s.power().keepAwake, ctx.pageScope))
          .get());

  auto* limitsGroup = makeGroup(root, QStringLiteral("Screen Limits"));
  const auto limitBinding = SettingsCore::bind(sys.screenTimeLimitEnabled, ctx.pageScope);
  limitsGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Daily Screen Time Limit"))
          .subtitle(QStringLiteral("Track daily screen time and alert when you reach your limit"))
          .icon(IconId::Clock, ColorRole::TextMuted)
          .bindChecked(limitBinding)
          .get());
  limitsGroup->addRow(
      lerp::kit::ui::SpinRow(QStringLiteral("Daily Limit (hours)"))
          .subtitle(QStringLiteral("Maximum active screen time per day"))
          .icon(IconId::Clock, ColorRole::TextMuted)
          .range(1.0, 16.0)
          .step(1.0)
          .decimals(0)
          .unitSuffix(QStringLiteral(" h"))
          .bindValue(SettingsCore::bindDouble(sys.screenTimeLimitHours, ctx.pageScope))
          .enabled(limitBinding)
          .get());

  limitsGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Grayscale at Limit"))
          .subtitle(QStringLiteral("Desaturate display colors once the daily limit is reached"))
          .icon(IconId::Contrast, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.screenTimeGrayscale, ctx.pageScope))
          .enabled(limitBinding)
          .get());

  auto* breaksGroup = makeGroup(root, QStringLiteral("Break Reminders"));
  breaksGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Eyesight Reminders"))
          .subtitle(QStringLiteral("Prompt a 20-second eye rest every 20 minutes"))
          .icon(IconId::Eye, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.breakEyesight, ctx.pageScope))
          .get());

  const auto movementBinding = SettingsCore::bind(sys.breakMovement, ctx.pageScope);
  breaksGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Movement Reminders"))
          .subtitle(QStringLiteral("Remind you to stand up and move at regular intervals"))
          .icon(IconId::Activity, ColorRole::TextMuted)
          .bindChecked(movementBinding)
          .get());

  const std::vector<QString> intervalLabels = {
      QStringLiteral("15 minutes"),
      QStringLiteral("30 minutes"),
      QStringLiteral("45 minutes"),
      QStringLiteral("60 minutes"),
      QStringLiteral("90 minutes"),
  };
  const std::vector<int> intervalMins = {15, 30, 45, 60, 90};
  auto indexForMins = [](const std::vector<int>& vals, int mins) {
    int best = 0;
    for (int i = 0; i < static_cast<int>(vals.size()); ++i) {
      if (vals[static_cast<std::size_t>(i)] == mins) return i;
      if (vals[static_cast<std::size_t>(i)] <= mins) best = i;
    }
    return best;
  };

  QPointer<SettingsBackend> safeBe(ctx.backend);
  ComboRow* intervalCombo = nullptr;
  breaksGroup->addRow(
      lerp::kit::ui::ComboRow(QStringLiteral("Movement Interval"))
          .subtitle(QStringLiteral("How often movement break reminders appear"))
          .icon(IconId::Clock, ColorRole::TextMuted)
          .comboWidth(kComboDefaultWidth)
          .options(intervalLabels)
          .selectedIndex(indexForMins(intervalMins, sys.breakMovementMins.get()))
          .onChanged([safeBe, intervalMins](int idx) {
            auto* b = safeBe.data();
            if (b && idx >= 0 && idx < static_cast<int>(intervalMins.size())) {
              b->settings().system().breakMovementMins.set(intervalMins[static_cast<std::size_t>(idx)]);
            }
          })
          .enabled(movementBinding)
          .ref(intervalCombo)
          .get());
  QPointer<ComboRow> safeInterval(intervalCombo);
  sys.breakMovementMins.observe(ctx.pageScope, [safeInterval, intervalMins, indexForMins](int mins) {
    if (safeInterval) safeInterval->setSelectedIndex(indexForMins(intervalMins, mins));
  });

  breaksGroup->addRow(
      lerp::kit::ui::SwitchRow(QStringLiteral("Reminder Sounds"))
          .subtitle(QStringLiteral("Play a gentle alert sound when a break reminder appears"))
          .icon(IconId::Volume, ColorRole::TextMuted)
          .bindChecked(SettingsCore::bind(sys.breakSounds, ctx.pageScope))
          .get());
}

} // namespace lerp::settings
