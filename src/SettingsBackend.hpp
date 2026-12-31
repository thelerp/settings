#pragma once

#include "lerp/kit/Components.hpp"
#include <lerp/core/ReactiveSettings.hpp>
#include <lerp/core/SystemTypes.hpp>
#include <lerp/core/TypedSettings.h>

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

class QTimer;

namespace SettingsCore {
class SettingsAdminClient;
}

class A11yBridge;
class AccountsBridge;
class AudioBridge;
class BluetoothBridge;
class Brightness;
class FirewallBridge;
class GSettingsBridge;
class HyprlandRequest;
class NetworkBridge;
class PluginScanner;
class PowerBridge;
class PrintersBridge;
class SecurityBridge;
class ShortcutsBridge;
class SystemdBridge;
class SystemInfo;
class UpdatesBridge;

class QProcess;

namespace lerp::settings {

class LerpReleaseManager;

enum class ShellIpcStatus {
  Ok,
  Rejected,
  Unavailable,
  Ambiguous,
};

struct BluetoothState {
  bool available = false;
  QString adapterPath;
  QString adapterName;
  bool powered = false;
  bool discovering = false;
  std::vector<lerp::core::BluetoothDeviceInfo> devices;
};

struct MonitorInfo {
  QString name;
  QString description;
  QString model;
  int width = 1920;
  int height = 1080;
  double refreshRate = 60.0;
  double scale = 1.0;
  int x = 0;
  int y = 0;
  int transform = 0;
  bool focused = false;
  bool disabled = false;
  int vrr = -1;
  int bitdepth = 0;
  QString mirror;
  QStringList availableModes;
  std::vector<double> availableScales;
};

struct WallpaperItem {
  QString path;
  QString name;
};

struct InstalledAppInfo {
  QString desktopId;
  QString name;
  QString comment;
  QString icon;
  QString exec;
  QStringList categories;
  QStringList mimeTypes;
  QString desktopPath;
};

struct AutostartEntry {
  QString filePath;
  QString desktopId;
  QString name;
  QString comment;
  QString exec;
  bool enabled = true;
};

struct ColorDeviceInfo {
  QString id;
  QString model;
  QString kind;
  bool enabled = true;
  QString activeProfile;
  QStringList profiles;
};

class SettingsBackend final : public QObject {
  Q_OBJECT
public:
  explicit SettingsBackend(QObject* parent = nullptr);
  ~SettingsBackend() override;

  bool daemonBacked() const;
  static QString xdgConfigHome();
  QString configDirectory() const;
  int schemaVersion() const;
  QVariantList storeDiagnostics() const;

  SettingsCore::TypedSettings& settings() noexcept { return *m_typed; }
  const SettingsCore::TypedSettings& settings() const noexcept { return *m_typed; }

  // Atomic multi-key patch / domain reset / ephemeral state write routed through
  // TypedSettings + lerp-settingsd. Individual schema keys read/write/observe directly
  // via settings().section().key and SettingsCore::bind(...).
  bool patch(const QString& section, const QVariantMap& values);
  bool reset(const QString& section);
  bool patchState(const QJsonObject& values);

  // Compositor-owned atomic display preview confirm / revert
  void confirmDisplayPreview();
  void cancelDisplayPreview();
  QVariantMap displayPreviewStatus() const;
  void syncGreeterAsync(std::function<void(bool ok, const QString& error)> callback);

  // Lazy native settings-core bridges (created on first access).
  NetworkBridge* network();
  BluetoothBridge* bluetoothBridge();
  AudioBridge* audio();
  PowerBridge* power();
  Brightness* brightness();
  HyprlandRequest* hypr();
  SystemInfo* sysInfo();
  FirewallBridge* firewall();
  SecurityBridge* security();
  AccountsBridge* accounts();
  PrintersBridge* printers();
  A11yBridge* a11y();
  SystemdBridge* systemd();
  UpdatesBridge* updates();
  PluginScanner* pluginScanner();
  LerpReleaseManager* lerpRelease();
  ShortcutsBridge* shortcuts();
  GSettingsBridge* gsettings();

  // lerp-shell IPC helpers
  static QString shellSocketPath();
  static void shellIpcAsync(QObject* scope, const QStringList& args,
                            std::function<void(ShellIpcStatus status, const QString& data)> cb);

  // Hyprland IPC helpers
  QString hyprSocketPath() const;
  void applyMonitorConfig(const MonitorInfo& m, int width, int height, double refreshHz, double scale, int transform);
  void applyMonitorConfig(const MonitorInfo& m, int width, int height, double refreshHz, double scale, int transform,
                          int x, int y, int vrr, int bitdepth, bool disabled, const QString& mirror);
  void applyMonitorArrangement(const std::vector<MonitorInfo>& monitors);
  void refreshMonitors();
  const std::vector<MonitorInfo>& monitors() const noexcept { return m_monitors; }

  // Native BlueZ D-Bus adapter/device management
  void refreshBluetooth();
  void setBluetoothPowered(bool on);
  void setBluetoothDiscovering(bool on);
  void connectBluetoothDevice(const QString& objPath, bool connectNow);
  void pairBluetoothDevice(const QString& objPath);
  void removeBluetoothDevice(const QString& objPath);
  const BluetoothState& bluetoothState() const noexcept { return m_btState; }

  // Audio volume / node helpers (PipeWire/PulseAudio async, throttled & non-blocking)
  void setOutputVolumePercent(int pct);
  void setInputVolumePercent(int pct);
  void setOutputMuted(bool muted);
  void setDefaultAudioNodeAsync(const QString& nodeName, bool isSource);
  void setSinkBalanceAsync(double balance);
  void setMonoAudioAsync(bool enabled);
  void setAppStreamVolumeAsync(quint32 index, bool isInput, int pct);
  void setAppStreamMutedAsync(quint32 index, bool isInput, bool muted);
  void playTestSound(const QString& channel = QStringLiteral("both"));

  // Apps & Default Apps
  std::vector<InstalledAppInfo> installedApps() const;
  void invalidateInstalledAppsCache();
  std::vector<InstalledAppInfo> appsForCategory(const QString& category) const;
  QString defaultAppForCategory(const QString& category) const;
  void defaultAppsForCategoriesAsync(const QStringList& categories,
                                     std::function<void(const QHash<QString, QString>&)> onReady);
  void setDefaultAppAsync(const QString& category, const QString& desktopId,
                          std::function<void(bool ok)> cb = {});

  // Dock Pinned Apps
  QStringList pinnedDockApps() const;
  bool setPinnedDockApps(const QStringList& appIds);

  // Autostart / Login Items
  std::vector<AutostartEntry> autostartEntries() const;
  bool setAutostartEnabled(const QString& filePath, bool enabled);
  bool addAutostartApp(const InstalledAppInfo& app);
  bool removeAutostartEntry(const QString& filePath);

  // Network / VPN / Proxy / Hidden Wi-Fi
  void connectHiddenWifiAsync(const QString& ssid, const QString& password,
                              std::function<void(bool ok, const QString& err)> cb);
  void importVpnFileAsync(const QString& type, const QString& filePath,
                          std::function<void(bool ok, const QString& err)> cb);
  void addWiredProfileAsync(const QString& name, const QString& ifname, const QVariantMap& details,
                            std::function<void(bool ok, const QString& err)> cb);
  QVariantMap globalProxyStatus() const;
  void applyGlobalProxyAsync(bool enabled, const QString& mode, const QString& pacUrl,
                             const QString& httpHost, int httpPort,
                             const QString& httpsHost, int httpsPort,
                             const QString& socksHost, int socksPort,
                             std::function<void(bool ok, const QString& err)> cb);

  // Privacy & Cleanup
  QVariantMap privacyStorageSummary() const;
  void privacyStorageSummaryAsync(std::function<void(const QVariantMap&)> onReady);
  void clearFileHistoryAsync(std::function<void(bool ok)> cb);
  void emptyTrashAsync(std::function<void(bool ok)> cb);
  void deleteTempFilesAsync(std::function<void(bool ok, int removedCount)> cb);

  // Users (Password & Fingerprint Enrollment)
  void changePasswordAsync(const QString& currentPw, const QString& newPw,
                           std::function<void(bool ok, const QString& err)> cb);
  void enrollFingerprintAsync(const QString& user, const QString& finger,
                              std::function<void(const QString& line)> onProgress,
                              std::function<void(bool ok, const QString& err)> onDone);
  void cancelFingerprintEnroll();

  // Printers
  void discoverPrintersAsync(std::function<void(const QVariantList& devices)> cb);
  void addPrinterAsync(const QString& name, const QString& uri, const QString& driver,
                       std::function<void(bool ok, const QString& err)> cb);
  void printTestPageAsync(const QString& queueName,
                          std::function<void(bool ok, const QString& err)> cb);

  // Color Management
  void refreshColorDevicesAsync(std::function<void(const std::vector<ColorDeviceInfo>& devices)> cb);
  void setColorDeviceEnabledAsync(const QString& deviceId, bool enabled,
                                  std::function<void(bool ok)> cb);

  // System About & Wallpaper Extras
  QString systemHardwareModel() const;
  QString systemFirmwareVersion() const;
  static void copyTextToClipboard(const QString& text);
  void setCustomWallpaperDir(const QString& dirPath);

  // Accessibility off-thread throttled helpers (avoid GUI-thread GSettings/Hypr IPC stalls)
  void setA11yZoomAsync(double zoom);

  // Global desktop appearance (Fonts: sans/serif/mono, Icon Pack, Cursor Theme & Size)
  QStringList installedFonts(bool monoOnly = false) const;
  QStringList installedIconThemes() const;
  QStringList installedCursorThemes() const;
  QString currentSansFont();
  QString currentSerifFont();
  QString currentMonoFont();
  QString currentIconTheme();
  QString currentCursorTheme();
  int currentCursorSize();
  void applyGlobalFonts(const QString& sans, const QString& serif, const QString& mono);
  void applyGlobalIconTheme(const QString& theme);
  void applyGlobalCursor(const QString& theme, int size);

  // Wallpaper discovery & sandboxed thumbnail decoding via lerp-thumb-worker
  void scanWallpapersAsync();
  const std::vector<WallpaperItem>& wallpapers() const noexcept { return m_wallpapers; }
  bool tryGetWallpaperThumb(const QString& path, QImage& out, int maxDim = 480) const;
  void requestWallpaperThumb(const QString& path, int maxDim = 480, bool priority = false);
  void cancelPendingThumbs();
  void applyWallpaper(const QString& path);
  void setWallpaperAppearance(const QString& mode);
  void queryActiveDesktopWallpaperAsync();

  // External DDC/CI monitor brightness fallback when /sys/class/backlight is absent
  bool ddcAvailable() const;
  int ddcPercent() const noexcept { return m_ddcPercent; }
  void refreshDdcBrightness();
  void setDdcBrightness(int pct);

  // Utility helpers
  static QString currentUserName();
  static void openTerminalCommand(const QString& cmd);

signals:
  void displayPreviewChanged(bool active, int secondsLeft, const QString& token);
  void monitorsReady();
  void bluetoothReady();
  void wallpapersReady();
  void wallpaperThumbReady(const QString& path);
  void activeDesktopWallpaperReady(const QString& path);
  void ddcBrightnessReady(int percent);
  void toastMessage(const QString& msg);

private:
  template <typename WorkFn, typename UiFn>
  void runAsync(WorkFn&& work, UiFn&& onUi) {
    auto disp = m_disp;
    QThreadPool::globalInstance()->start(
        [disp, work = std::forward<WorkFn>(work), onUi = std::forward<UiFn>(onUi)]() mutable {
          if constexpr (std::is_void_v<std::invoke_result_t<WorkFn>>) {
            work();
            lerp::kit::UiDispatcher<SettingsBackend>::post(
                disp, [disp, onUi = std::move(onUi)]() mutable {
                  if (auto* self = disp->owner.data()) onUi(self);
                });
          } else {
            auto result = work();
            lerp::kit::UiDispatcher<SettingsBackend>::post(
                disp, [disp, result = std::move(result), onUi = std::move(onUi)]() mutable {
                  if (auto* self = disp->owner.data()) onUi(self, std::move(result));
                });
          }
        });
  }

  void handleHyprReply(int id, const QString& reply, bool ok);
  void pumpWallpaperApply();
  void pumpDdcWrite();

  std::shared_ptr<lerp::kit::UiDispatcher<SettingsBackend>> m_disp;
  SettingsCore::TypedSettings* m_typed = nullptr;
  SettingsCore::SettingsAdminClient* m_client = nullptr;
  quint64 m_activeDisplayPreviewId = 0;
  int m_displayPreviewSecsLeft = 0;
  QTimer* m_displayPreviewTimer = nullptr;
  int m_displayConfirmReqId = -1;
  int m_displayCancelReqId = -1;
  int m_displayPreCancelReqId = -1;
  QString m_queuedDisplayPreviewCmd;
  NetworkBridge* m_network = nullptr;
  BluetoothBridge* m_btBridge = nullptr;
  AudioBridge* m_audio = nullptr;
  PowerBridge* m_power = nullptr;
  Brightness* m_brightness = nullptr;
  HyprlandRequest* m_hypr = nullptr;
  SystemInfo* m_sysInfo = nullptr;
  FirewallBridge* m_firewall = nullptr;
  SecurityBridge* m_security = nullptr;
  AccountsBridge* m_accounts = nullptr;
  PrintersBridge* m_printers = nullptr;
  A11yBridge* m_a11y = nullptr;
  SystemdBridge* m_systemd = nullptr;
  UpdatesBridge* m_updates = nullptr;
  PluginScanner* m_plugins = nullptr;
  LerpReleaseManager* m_lerpRelease = nullptr;
  ShortcutsBridge* m_shortcuts = nullptr;
  GSettingsBridge* m_gsettings = nullptr;
  QMetaObject::Connection m_fprintProgConn;
  QMetaObject::Connection m_fprintDoneConn;

  mutable std::vector<InstalledAppInfo> m_cachedApps;
  mutable bool m_appsScanned = false;
  mutable QElapsedTimer m_appsCacheTimer;

  mutable QString m_cachedHyprSocket;
  int m_monReqId = -1;
  int m_monApplyReqId = -1;
  int m_displayStatusReqId = -1;
  std::vector<MonitorInfo> m_monitors;
  BluetoothState m_btState;

  // Coalescing timers for slider drags (prevent subprocess/IPC storms)
  QTimer* m_outVolTimer = nullptr;
  int m_pendingOutVol = -1;
  QTimer* m_inVolTimer = nullptr;
  int m_pendingInVol = -1;
  QTimer* m_appStreamVolTimer = nullptr;
  QHash<quint64, double> m_pendingAppStreamVols;
  QTimer* m_balanceTimer = nullptr;
  double m_pendingBalance = 0.0;
  QTimer* m_zoomTimer = nullptr;
  double m_pendingZoom = 1.0;

  std::vector<WallpaperItem> m_wallpapers;
  QString m_pendingWallpaper;
  bool m_applyingWallpaper = false;

  int m_ddcPercent = 50;
  bool m_ddcProbeStarted = false;
  bool m_ddcWriting = false;
  int m_pendingDdcPct = -1;
  QTimer* m_ddcTimer = nullptr;
};

} // namespace lerp::settings
