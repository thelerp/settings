#pragma once

#include "SettingsBackend.hpp"
#include "lerp/kit/LerpKit.hpp"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

namespace lerp::settings {

struct PageContext {
  SettingsBackend* backend = nullptr;
  lerp::kit::Window* win = nullptr;
  // Destroyed on each route switch to automatically disconnect page-scoped signals.
  QObject* pageScope = nullptr;
  QVariantMap props;
  std::function<void(const QString& routeId, const QVariantMap& props)> navigate;
  std::function<void()> rebuildPage;
  std::function<void(const QString& text)> showToast;
};

// Connectivity
void buildWifiPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildWifiDetailsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildBluetoothPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildBluetoothDevicePage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildNetworkPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildNetworkProxyPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildVpnPage(lerp::kit::FlexItem* root, PageContext& ctx);

// Personalization & Apps
void buildAppearancePage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildWallpaperPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildDockPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildDockAppsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildMultitaskingPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildMenuBarPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildControlCenterPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildSpotlightPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildSpotlightLocationsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildAppsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildDefaultAppsPage(lerp::kit::FlexItem* root, PageContext& ctx);

// Display, Color & Sound
void buildDisplaysPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildDisplayDetailPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildColorPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildSoundPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildSoundLevelsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildSoundAlertsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildNotificationsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildWellbeingPage(lerp::kit::FlexItem* root, PageContext& ctx);

// Power & Input
void buildBatteryPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildKeyboardPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildKeyboardShortcutsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildMousePage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildTrackpadPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildPrintersPage(lerp::kit::FlexItem* root, PageContext& ctx);

// Privacy, Security & System
void buildLockScreenPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildPrivacyPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildPrivacyHistoryPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildUsersPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildAccessibilityPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildA11ySeeingPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildA11yHearingPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildA11yTypingPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildA11yPointingPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildA11yZoomPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildSystemAboutPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildDateTimePage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildRegionPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildLoginItemsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildDiagnosticsPage(lerp::kit::FlexItem* root, PageContext& ctx);
void buildPluginsPage(lerp::kit::FlexItem* root, PageContext& ctx);

} // namespace lerp::settings
