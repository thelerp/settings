#pragma once

#include "lerp/kit/Components.hpp"

#include <QImage>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class QTimer;

namespace SettingsCore {
class SettingsStore;
}

class A11yBridge;
class AccountsBridge;
class AudioBridge;
class BluetoothBridge;
class Brightness;
class FirewallBridge;
class HyprlandRequest;
class NetworkBridge;
class PluginScanner;
class PowerBridge;
class PrintersBridge;
class SecurityBridge;
class SystemdBridge;
class SystemInfo;
class UpdatesBridge;

namespace lerp::settings {

struct BluetoothDeviceInfo {
  QString objectPath;
  QString address;
  QString name;
  QString icon;
  bool paired = false;
  bool connected = false;
  bool trusted = false;
  int batteryPercent = -1;
};

struct BluetoothState {
  bool available = false;
  QString adapterPath;
  QString adapterName;
  bool powered = false;
  bool discovering = false;
  std::vector<BluetoothDeviceInfo> devices;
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
  QStringList availableModes;
  std::vector<double> availableScales;
};

struct WallpaperItem {
  QString path;
  QString name;
};

struct AudioDeviceInfo {
  QString name;
  QString description;
  int volumePercent = 50;
  bool muted = false;
  bool isDefault = false;
};

struct AudioSnapshot {
  std::vector<AudioDeviceInfo> sinks;
  std::vector<AudioDeviceInfo> sources;
};

class SettingsBackend final : public QObject {
  Q_OBJECT
public:
  explicit SettingsBackend(QObject* parent = nullptr);
  ~SettingsBackend() override;

  SettingsCore::SettingsStore* store();

  // Typed SettingsStore helpers
  bool getBool(const QString& section, const QString& key, bool fallback = false);
  int getInt(const QString& section, const QString& key, int fallback = 0);
  double getDouble(const QString& section, const QString& key, double fallback = 0.0);
  QString getString(const QString& section, const QString& key, const QString& fallback = {});
  QStringList getStringList(const QString& section, const QString& key);

  bool set(const QString& section, const QString& key, const QVariant& value);
  bool patch(const QString& section, const QVariantMap& values);
  bool reset(const QString& section);

  // Lazy native settings-core bridges (zero startup D-Bus/IO overhead!)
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

  // Hyprland IPC helpers (throttled variant for slider drag writes)
  QString hyprSocketPath() const;
  void hyprCommand(const QString& cmd);
  void hyprCommandThrottled(const QString& key, const QString& cmd);
  void applyMonitorConfig(const MonitorInfo& m, int width, int height, double refreshHz, double scale, int transform);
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

  // Audio devices & volume helpers (PipeWire/PulseAudio async, throttled & non-blocking)
  void refreshAudioDevices();
  const AudioSnapshot& audioSnapshot() const noexcept { return m_audioSnap; }
  void setOutputVolumePercent(int pct);
  void setInputVolumePercent(int pct);
  void setOutputMuted(bool muted);
  void setDefaultAudioNodeAsync(const QString& nodeName, bool isSource);
  void setSinkBalanceAsync(double balance);
  void setMonoAudioAsync(bool enabled);

  // Accessibility off-thread throttled helpers (avoid GUI-thread GSettings/Hypr IPC stalls)
  void setA11yCursorSizeAsync(int px);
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
  void storeChanged();
  void monitorsReady();
  void bluetoothReady();
  void audioDevicesReady();
  void wallpapersReady();
  void wallpaperThumbReady(const QString& path);
  void activeDesktopWallpaperReady(const QString& path);
  void ddcBrightnessReady(int percent);
  void toastMessage(const QString& msg);

private:
  QVariant getValue(const QString& section, const QString& key);
  void syncLocalThemeFromStore();
  void pumpWallpaperApply();
  void pumpDdcWrite();

  std::shared_ptr<lerp::kit::UiDispatcher<SettingsBackend>> m_disp;
  SettingsCore::SettingsStore* m_store = nullptr;
  std::unordered_map<std::string, QVariantMap> m_optimistic;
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

  mutable QString m_cachedHyprSocket;
  int m_monReqId = -1;
  int m_monApplyReqId = -1;
  std::vector<MonitorInfo> m_monitors;
  BluetoothState m_btState;
  AudioSnapshot m_audioSnap;
  bool m_audioRefreshing = false;

  // Coalescing timers for slider drags (prevent subprocess/IPC storms)
  QTimer* m_outVolTimer = nullptr;
  int m_pendingOutVol = -1;
  QTimer* m_inVolTimer = nullptr;
  int m_pendingInVol = -1;
  QTimer* m_balanceTimer = nullptr;
  double m_pendingBalance = 0.0;
  QTimer* m_hyprThrottleTimer = nullptr;
  std::unordered_map<std::string, QString> m_pendingHyprCmds;
  QTimer* m_cursorTimer = nullptr;
  int m_pendingCursorSize = 24;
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
