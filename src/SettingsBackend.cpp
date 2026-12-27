#include "SettingsBackend.hpp"
#include "LerpReleaseManager.hpp"
#include "lerp/kit/LerpKit.hpp"

#include <lerp/core/A11yBridge.h>
#include <lerp/core/AccountsBridge.h>
#include <lerp/core/AudioBridge.h>
#include <lerp/core/BluetoothBridge.h>
#include <lerp/core/Brightness.h>
#include <lerp/core/Defaults.h>
#include <lerp/core/FirewallBridge.h>
#include <lerp/core/GSettingsBridge.h>
#include <lerp/core/HyprlandRequest.h>
#include <lerp/core/NetworkBridge.h>
#include <lerp/core/PluginScanner.h>
#include <lerp/core/PowerBridge.h>
#include <lerp/core/PrintersBridge.h>
#include <lerp/core/SecurityBridge.h>
#include <lerp/core/SettingsClient.h>
#include <lerp/core/ShortcutsBridge.h>
#include <lerp/core/SystemInfo.h>
#include <lerp/core/SystemdBridge.h>
#include <lerp/core/UpdatesBridge.h>

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unistd.h>
#include <utility>

namespace lerp::settings {

SettingsBackend::SettingsBackend(QObject* parent)
    : QObject(parent)
    , m_disp(std::make_shared<lerp::kit::UiDispatcher<SettingsBackend>>(this)) {
  m_typed = new SettingsCore::TypedSettings(this);
  m_client = m_typed->client();

  // Keep local LerpKit Theme live-synced from TypedSettings in one place.
  auto& app = m_typed->appearance();
  app.darkMode.observe(this, [](bool v) { lerp::kit::Theme::instance().setDark(v); }, true);
  app.accent.observe(this, [](const QString& acc) {
    const QString t = acc.trimmed();
    if (!t.isEmpty() && QColor::isValidColorName(t))
      lerp::kit::Theme::instance().setAccent(QColor(t));
    else
      lerp::kit::Theme::instance().clearAccentOverride();
  }, true);
  app.reduceMotion.observe(this, [](bool v) { lerp::kit::Theme::instance().setReduceMotion(v); }, true);
  app.highContrast.observe(this, [](bool v) { lerp::kit::Theme::instance().setHighContrast(v); }, true);
  app.fontFamily.observe(this, [](const QString& fam) {
    const QString t = fam.trimmed();
    if (!t.isEmpty()) lerp::kit::Theme::instance().setFontFamily(t);
  }, true);
  app.serifFontFamily.observe(this, [](const QString& serif) {
    const QString t = serif.trimmed();
    if (!t.isEmpty()) lerp::kit::Theme::instance().setSerifFontFamily(t);
  }, true);
  app.monoFontFamily.observe(this, [](const QString& mono) {
    const QString t = mono.trimmed();
    if (!t.isEmpty()) lerp::kit::Theme::instance().setMonoFontFamily(t);
  }, true);
  app.iconTheme.observe(this, [](const QString& icTheme) {
    const QString t = icTheme.trimmed();
    if (!t.isEmpty()) lerp::kit::Theme::instance().setIconTheme(t);
  }, true);
  m_typed->glass().reduceTransparency.observe(this, [](bool v) {
    lerp::kit::Theme::instance().setReduceTransparency(v);
  }, true);
}

SettingsBackend::~SettingsBackend() {
  m_disp->shutdown();
  if (m_network) m_network->cancelPending();
  if (m_btBridge) m_btBridge->cancelPending();
  if (m_audio) m_audio->cancelPending();
  if (m_power) m_power->cancelPending();
  if (m_sysInfo) m_sysInfo->cancelPending();
  if (m_firewall) m_firewall->cancelPending();
  if (m_security) m_security->cancelPending();
  if (m_accounts) m_accounts->cancelPending();
  if (m_printers) m_printers->cancelPending();
  if (m_a11y) m_a11y->cancelPending();
  if (m_systemd) m_systemd->cancelPending();
  if (m_shortcuts) m_shortcuts->cancelPending();
  if (m_plugins) m_plugins->unwatch();
  cancelFingerprintEnroll();
}

bool SettingsBackend::daemonBacked() const {
  return m_client && m_client->daemonAvailable();
}

QString SettingsBackend::xdgConfigHome() {
  const QString env = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
  return env.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : env;
}

QString SettingsBackend::configDirectory() const {
  return xdgConfigHome() + QStringLiteral("/lerp");
}

int SettingsBackend::schemaVersion() const {
  return SettingsCore::Defaults::instance().schemaVersion();
}

QVariantList SettingsBackend::storeDiagnostics() const {
  QVariantList out;
  if (!daemonBacked()) {
    out.append(QVariantMap{
        {QStringLiteral("code"), QStringLiteral("daemon.offline")},
        {QStringLiteral("severity"), QStringLiteral("error")},
        {QStringLiteral("message"),
         QStringLiteral("lerp-settingsd is offline; settings are read-only defaults until the daemon starts.")},
    });
    return out;
  }

  QJsonObject res;
  QString err;
  if (!m_client->ping(&res, &err)) {
    out.append(QVariantMap{
        {QStringLiteral("code"), QStringLiteral("admin.unavailable")},
        {QStringLiteral("severity"), QStringLiteral("error")},
        {QStringLiteral("message"),
         err.isEmpty() ? QStringLiteral("Admin bus unreachable; settings changes cannot be saved.") : err},
    });
    return out;
  }

  if (res.value(QStringLiteral("writeBlocked")).toBool(false)) {
    out.append(QVariantMap{
        {QStringLiteral("code"), QStringLiteral("config.write_blocked")},
        {QStringLiteral("severity"), QStringLiteral("error")},
        {QStringLiteral("message"),
         QStringLiteral("config.json failed validation or uses a newer schema version; writes are blocked to prevent data loss.")},
    });
  }
  return out;
}

bool SettingsBackend::patch(const QString& section, const QVariantMap& values) {
  if (!daemonBacked()) {
    emit toastMessage(QStringLiteral("Settings daemon (lerp-settingsd) is unavailable"));
    return false;
  }
  QString err;
  if (!m_typed->patch(section, values, &err)) {
    if (!err.isEmpty()) emit toastMessage(err);
    return false;
  }
  return true;
}

bool SettingsBackend::reset(const QString& section) {
  if (!daemonBacked()) {
    emit toastMessage(QStringLiteral("Settings daemon (lerp-settingsd) is unavailable"));
    return false;
  }
  QString err;
  const bool ok = m_typed->reset(section, {}, &err);
  if (!ok && !err.isEmpty()) emit toastMessage(err);
  return ok;
}

bool SettingsBackend::patchState(const QJsonObject& values) {
  if (!daemonBacked()) return false;
  QString err;
  const bool ok = m_client->patchState(values, &err);
  if (!ok && !err.isEmpty()) emit toastMessage(err);
  return ok;
}

void SettingsBackend::confirmDisplayPreview() {
  if (m_activeDisplayPreviewId == 0 || m_displayConfirmReqId >= 0) return;
  const QString sock = hyprSocketPath();
  if (sock.isEmpty()) {
    emit toastMessage(QStringLiteral("Compositor socket unavailable"));
    return;
  }
  if (m_displayCancelReqId >= 0) {
    hypr()->cancel(m_displayCancelReqId);
    m_displayCancelReqId = -1;
  }
  m_displayConfirmReqId = hypr()->requestAsync(
      sock, QStringLiteral("j/confirmoutputs %1").arg(m_activeDisplayPreviewId));
}

void SettingsBackend::cancelDisplayPreview() {
  m_queuedDisplayPreviewCmd.clear();
  if (m_displayCancelReqId >= 0) return;
  const QString sock = hyprSocketPath();
  if (sock.isEmpty()) return;
  if (m_displayConfirmReqId >= 0) {
    hypr()->cancel(m_displayConfirmReqId);
    m_displayConfirmReqId = -1;
  }
  const QString cmd = m_activeDisplayPreviewId > 0
      ? QStringLiteral("j/canceloutputs %1").arg(m_activeDisplayPreviewId)
      : QStringLiteral("j/canceloutputs");
  m_displayCancelReqId = hypr()->requestAsync(sock, cmd);
}

QVariantMap SettingsBackend::displayPreviewStatus() const {
  return {
      {QStringLiteral("active"), m_activeDisplayPreviewId > 0},
      {QStringLiteral("secondsLeft"), m_displayPreviewSecsLeft},
      {QStringLiteral("token"),
       m_activeDisplayPreviewId > 0 ? QString::number(m_activeDisplayPreviewId) : QString()},
  };
}

void SettingsBackend::syncGreeterAsync(std::function<void(bool ok, const QString& error)> callback) {
  if (!daemonBacked()) {
    const QString err = QStringLiteral("Settings daemon (lerp-settingsd) is unavailable");
    emit toastMessage(err);
    if (callback) callback(false, err);
    return;
  }
  m_client->syncGreeterAsync([this, callback = std::move(callback)](bool ok, const QString& err) {
    if (!ok && !err.isEmpty()) emit toastMessage(err);
    if (callback) callback(ok, err);
  });
}

// Lazy Native Bridge Accessors
NetworkBridge* SettingsBackend::network() {
  if (!m_network) m_network = new NetworkBridge(this);
  return m_network;
}

BluetoothBridge* SettingsBackend::bluetoothBridge() {
  if (!m_btBridge) m_btBridge = new BluetoothBridge(this);
  return m_btBridge;
}

AudioBridge* SettingsBackend::audio() {
  if (!m_audio) m_audio = new AudioBridge(this);
  return m_audio;
}

PowerBridge* SettingsBackend::power() {
  if (!m_power) {
    m_power = new PowerBridge(this);
    m_power->subscribe();
  }
  return m_power;
}

Brightness* SettingsBackend::brightness() {
  if (!m_brightness) m_brightness = new Brightness(this);
  return m_brightness;
}

HyprlandRequest* SettingsBackend::hypr() {
  if (!m_hypr) {
    m_hypr = new HyprlandRequest(this);
    connect(m_hypr, &HyprlandRequest::finished, this, &SettingsBackend::handleHyprReply);
  }
  return m_hypr;
}

void SettingsBackend::handleHyprReply(int id, const QString& reply, bool ok) {
  if (id == m_monApplyReqId) {
    m_monApplyReqId = -1;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
    const QJsonObject obj = doc.object();
    if (!ok || !doc.isObject() || !obj.value(QStringLiteral("ok")).toBool(false)) {
      if (!m_queuedDisplayPreviewCmd.isEmpty()) {
        const QString nextCmd = std::exchange(m_queuedDisplayPreviewCmd, QString());
        const QString sock = hyprSocketPath();
        if (!sock.isEmpty())
          m_monApplyReqId = hypr()->requestAsync(sock, nextCmd);
        return;
      }
      const QString msg = obj.value(QStringLiteral("error")).toString(
          QStringLiteral("Display preview failed"));
      emit toastMessage(msg);
      return;
    }
    m_activeDisplayPreviewId =
        static_cast<quint64>(obj.value(QStringLiteral("id")).toInteger(0));
    if (!m_queuedDisplayPreviewCmd.isEmpty()) {
      // A newer preview was queued while this one was in flight: cancel this
      // accepted compositor transaction before submitting the newer preview.
      const QString sock = hyprSocketPath();
      if (!sock.isEmpty() && m_activeDisplayPreviewId > 0) {
        m_displayPreCancelReqId = hypr()->requestAsync(
            sock, QStringLiteral("j/canceloutputs %1").arg(m_activeDisplayPreviewId));
        return;
      }
    }
    m_displayPreviewSecsLeft = 15;
    if (!m_displayPreviewTimer) {
      m_displayPreviewTimer = new QTimer(this);
      m_displayPreviewTimer->setInterval(1000);
      connect(m_displayPreviewTimer, &QTimer::timeout, this, [this]() {
        // Reconcile against live compositor preview status so hotplug/topology
        // rollbacks immediately clear the UI banner instead of counting down stale state.
        const QString sock = hyprSocketPath();
        if (!sock.isEmpty() && m_displayStatusReqId < 0) {
          m_displayStatusReqId =
              hypr()->requestAsync(sock, QStringLiteral("j/outputpreviewstatus"));
        }
        if (m_displayPreviewSecsLeft > 1) {
          --m_displayPreviewSecsLeft;
          emit displayPreviewChanged(true, m_displayPreviewSecsLeft,
                                     QString::number(m_activeDisplayPreviewId));
        } else {
          m_displayPreviewTimer->stop();
          m_activeDisplayPreviewId = 0;
          m_displayPreviewSecsLeft = 0;
          emit displayPreviewChanged(false, 0, QString());
          QTimer::singleShot(150, this, &SettingsBackend::refreshMonitors);
        }
      });
    }
    m_displayPreviewTimer->start();
    emit displayPreviewChanged(true, m_displayPreviewSecsLeft,
                               QString::number(m_activeDisplayPreviewId));
    QTimer::singleShot(120, this, &SettingsBackend::refreshMonitors);
    return;
  }
  if (id == m_displayStatusReqId) {
    m_displayStatusReqId = -1;
    if (!ok) return;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
    if (!doc.isObject()) return;
    const QJsonObject obj = doc.object();
    const bool active = obj.value(QStringLiteral("active")).toBool(false);
    const quint64 liveId = static_cast<quint64>(obj.value(QStringLiteral("id")).toInteger(0));
    if (!active || (m_activeDisplayPreviewId != 0 && liveId != m_activeDisplayPreviewId)) {
      if (m_displayPreviewTimer) m_displayPreviewTimer->stop();
      if (m_activeDisplayPreviewId != 0) {
        m_activeDisplayPreviewId = 0;
        m_displayPreviewSecsLeft = 0;
        emit displayPreviewChanged(false, 0, QString());
        QTimer::singleShot(120, this, &SettingsBackend::refreshMonitors);
      }
    } else if (obj.contains(QStringLiteral("remainingMs"))) {
      const int secs = std::max(1, static_cast<int>((obj.value(QStringLiteral("remainingMs")).toInteger(0) + 999) / 1000));
      if (secs != m_displayPreviewSecsLeft) {
        m_displayPreviewSecsLeft = secs;
        emit displayPreviewChanged(true, m_displayPreviewSecsLeft,
                                   QString::number(m_activeDisplayPreviewId));
      }
    }
    return;
  }
  if (id == m_displayConfirmReqId) {
    m_displayConfirmReqId = -1;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
    const QJsonObject obj = doc.object();
    const bool confirmed =
        ok && doc.isObject() && obj.value(QStringLiteral("ok")).toBool(false);
    if (confirmed) {
      if (m_displayPreviewTimer) m_displayPreviewTimer->stop();
      m_activeDisplayPreviewId = 0;
      m_displayPreviewSecsLeft = 0;
      emit displayPreviewChanged(false, 0, QString());
      emit toastMessage(QStringLiteral("Display configuration saved"));
    } else {
      const QString errMsg = obj.value(QStringLiteral("error")).toString(
          QStringLiteral("Failed to save display configuration"));
      emit toastMessage(errMsg);
    }
    QTimer::singleShot(120, this, &SettingsBackend::refreshMonitors);
    return;
  }
  if (id == m_displayPreCancelReqId) {
    m_displayPreCancelReqId = -1;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
    const QJsonObject obj = doc.object();
    const bool cancelled =
        ok && doc.isObject() && obj.value(QStringLiteral("ok")).toBool(false);
    const QString nextCmd = std::exchange(m_queuedDisplayPreviewCmd, QString());
    if (!cancelled) {
      const QString errMsg = obj.value(QStringLiteral("error")).toString(
          QStringLiteral("Failed to cancel active display preview"));
      emit toastMessage(errMsg);
      const QString sock = hyprSocketPath();
      if (!sock.isEmpty() && m_displayStatusReqId < 0) {
        m_displayStatusReqId =
            hypr()->requestAsync(sock, QStringLiteral("j/outputpreviewstatus"));
      }
      return;
    }
    if (m_displayPreviewTimer) m_displayPreviewTimer->stop();
    m_activeDisplayPreviewId = 0;
    m_displayPreviewSecsLeft = 0;
    emit displayPreviewChanged(false, 0, QString());
    const QString sock = hyprSocketPath();
    if (!nextCmd.isEmpty() && !sock.isEmpty()) {
      m_monApplyReqId = hypr()->requestAsync(sock, nextCmd);
    } else {
      QTimer::singleShot(120, this, &SettingsBackend::refreshMonitors);
    }
    return;
  }
  if (id == m_displayCancelReqId) {
    m_displayCancelReqId = -1;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
    const bool cancelled =
        ok && doc.isObject() && doc.object().value(QStringLiteral("ok")).toBool(false);
    if (cancelled) {
      if (m_displayPreviewTimer) m_displayPreviewTimer->stop();
      m_activeDisplayPreviewId = 0;
      m_displayPreviewSecsLeft = 0;
      emit displayPreviewChanged(false, 0, QString());
    } else {
      const QString errMsg = doc.isObject()
          ? doc.object().value(QStringLiteral("error")).toString()
          : QString();
      if (!errMsg.isEmpty()) emit toastMessage(errMsg);
      // Reconcile banner against actual compositor preview state.
      const QString sock = hyprSocketPath();
      if (!sock.isEmpty() && m_displayStatusReqId < 0) {
        m_displayStatusReqId =
            hypr()->requestAsync(sock, QStringLiteral("j/outputpreviewstatus"));
      }
    }
    QTimer::singleShot(120, this, &SettingsBackend::refreshMonitors);
    return;
  }
  if (id != m_monReqId) return;
  m_monReqId = -1;
  if (!ok || reply.isEmpty()) return;
  const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8());
  if (!doc.isArray()) return;
  m_monitors.clear();
  for (const QJsonValue& v : doc.array()) {
    const QJsonObject o = v.toObject();
    MonitorInfo m;
    m.name = o.value(QStringLiteral("name")).toString();
    m.description = o.value(QStringLiteral("description")).toString();
    m.model = o.value(QStringLiteral("model")).toString();
    m.width = o.value(QStringLiteral("width")).toInt(1920);
    m.height = o.value(QStringLiteral("height")).toInt(1080);
    m.refreshRate = o.value(QStringLiteral("refreshRate")).toDouble(60.0);
    m.scale = o.value(QStringLiteral("scale")).toDouble(1.0);
    m.x = o.value(QStringLiteral("x")).toInt(0);
    m.y = o.value(QStringLiteral("y")).toInt(0);
    m.transform = o.value(QStringLiteral("transform")).toInt(0);
    m.focused = o.value(QStringLiteral("focused")).toBool(false);
    m.disabled = o.value(QStringLiteral("disabled")).toBool(false);
    if (o.contains(QStringLiteral("vrr"))) {
      const QJsonValue vv = o.value(QStringLiteral("vrr"));
      m.vrr = vv.isBool() ? (vv.toBool() ? 1 : 0) : vv.toInt(-1);
    }
    const QString fmt = o.value(QStringLiteral("currentFormat")).toString();
    if (fmt.contains(QStringLiteral("2101010")) || fmt.contains(QStringLiteral("101010")))
      m.bitdepth = 10;
    else if (!fmt.isEmpty())
      m.bitdepth = 8;
    const QString mir = o.value(QStringLiteral("mirrorOf")).toString().trimmed();
    if (!mir.isEmpty() && mir != QLatin1String("none"))
      m.mirror = mir;
    for (const QJsonValue& mv : o.value(QStringLiteral("availableModes")).toArray()) {
      const QString ms = mv.toString();
      if (!ms.isEmpty()) m.availableModes.push_back(ms);
    }
    for (const QJsonValue& sv : o.value(QStringLiteral("availableScales")).toArray()) {
      const double sc = sv.toDouble(0.0);
      if (std::isfinite(sc) && sc > 0.0) m.availableScales.push_back(sc);
    }
    m_monitors.push_back(std::move(m));
  }
  emit monitorsReady();
}

SystemInfo* SettingsBackend::sysInfo() {
  if (!m_sysInfo) m_sysInfo = new SystemInfo(this);
  return m_sysInfo;
}

FirewallBridge* SettingsBackend::firewall() {
  if (!m_firewall) {
    m_firewall = new FirewallBridge(this);
    m_firewall->subscribe();
  }
  return m_firewall;
}

SecurityBridge* SettingsBackend::security() {
  if (!m_security) {
    m_security = new SecurityBridge(this);
    m_security->subscribe();
  }
  return m_security;
}

AccountsBridge* SettingsBackend::accounts() {
  if (!m_accounts) {
    m_accounts = new AccountsBridge(this);
    m_accounts->subscribe();
  }
  return m_accounts;
}

PrintersBridge* SettingsBackend::printers() {
  if (!m_printers) m_printers = new PrintersBridge(this);
  return m_printers;
}

A11yBridge* SettingsBackend::a11y() {
  if (!m_a11y) m_a11y = new A11yBridge(this);
  return m_a11y;
}

SystemdBridge* SettingsBackend::systemd() {
  if (!m_systemd) {
    m_systemd = new SystemdBridge(this);
    m_systemd->subscribe();
  }
  return m_systemd;
}

UpdatesBridge* SettingsBackend::updates() {
  if (!m_updates) m_updates = new UpdatesBridge(this);
  return m_updates;
}

LerpReleaseManager* SettingsBackend::lerpRelease() {
  if (!m_lerpRelease) m_lerpRelease = new LerpReleaseManager(this);
  return m_lerpRelease;
}

PluginScanner* SettingsBackend::pluginScanner() {
  if (!m_plugins) m_plugins = new PluginScanner(this);
  return m_plugins;
}

ShortcutsBridge* SettingsBackend::shortcuts() {
  if (!m_shortcuts) m_shortcuts = new ShortcutsBridge(this);
  return m_shortcuts;
}

GSettingsBridge* SettingsBackend::gsettings() {
  if (!m_gsettings) m_gsettings = new GSettingsBridge(this);
  return m_gsettings;
}

// Hyprland IPC
QString SettingsBackend::hyprSocketPath() const {
  if (!m_cachedHyprSocket.isEmpty()) return m_cachedHyprSocket;
  const QString rt = qEnvironmentVariableIsSet("XDG_RUNTIME_DIR")
      ? qEnvironmentVariable("XDG_RUNTIME_DIR")
      : QStringLiteral("/run/user/%1").arg(::getuid());
  QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
  if (sig.isEmpty()) {
    const QDir d(rt + QStringLiteral("/hypr"));
    const QStringList entries = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
    for (const QString& e : entries) {
      if (QFileInfo::exists(d.filePath(e) + QStringLiteral("/.socket.sock"))) {
        sig = e;
        break;
      }
    }
  }
  if (!sig.isEmpty()) {
    m_cachedHyprSocket = rt + QStringLiteral("/hypr/") + sig + QStringLiteral("/.socket.sock");
  }
  return m_cachedHyprSocket;
}

void SettingsBackend::applyMonitorConfig(const MonitorInfo& m, int width, int height, double refreshHz, double scale, int transform) {
  applyMonitorConfig(m, width, height, refreshHz, scale, transform,
                     m.x, m.y, m.vrr, m.bitdepth, m.disabled, m.mirror);
}

void SettingsBackend::applyMonitorConfig(const MonitorInfo& m, int width, int height, double refreshHz, double scale, int transform,
                                         int x, int y, int vrr, int bitdepth, bool disabled, const QString& mirror) {
  if (m.name.isEmpty()) return;

  std::vector<MonitorInfo> updated = m_monitors;
  bool found = false;
  for (auto& mon : updated) {
    if (mon.name == m.name) {
      mon.width = width;
      mon.height = height;
      mon.refreshRate = refreshHz;
      mon.scale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
      mon.transform = std::clamp(transform, 0, 7);
      mon.x = x;
      mon.y = y;
      mon.vrr = vrr;
      mon.bitdepth = bitdepth;
      mon.disabled = disabled;
      mon.mirror = mirror.trimmed();
      found = true;
      break;
    }
  }
  if (!found) {
    MonitorInfo copy = m;
    copy.width = width;
    copy.height = height;
    copy.refreshRate = refreshHz;
    copy.scale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
    copy.transform = std::clamp(transform, 0, 7);
    copy.x = x;
    copy.y = y;
    copy.vrr = vrr;
    copy.bitdepth = bitdepth;
    copy.disabled = disabled;
    copy.mirror = mirror.trimmed();
    updated.push_back(std::move(copy));
  }
  applyMonitorArrangement(updated);
}

void SettingsBackend::applyMonitorArrangement(const std::vector<MonitorInfo>& monitors) {
  if (monitors.empty()) return;

  // Talk directly to hyprlerp OutputPreviewManager (j/previewoutputs -> j/confirmoutputs).
  // hyprlerp owns the 15s rollback timer and persists displays.json directly on confirm.
  // Match OutputPreviewManager's duplicate-description fallback (use connector name if identical).
  QHash<QString, int> descCounts;
  for (const auto& mon : monitors) {
    const QString d = mon.description.trimmed();
    if (!d.isEmpty()) descCounts[d] += 1;
  }

  QStringList rules;
  rules.reserve(static_cast<qsizetype>(monitors.size()));
  for (const auto& mon : monitors) {
    if (mon.name.isEmpty()) continue;
    const QString d = mon.description.trimmed();
    const QString sel =
        (!d.isEmpty() && descCounts.value(d) == 1) ? (QStringLiteral("desc:") + d) : mon.name;
    if (mon.disabled) {
      rules.append(QStringLiteral("%1, disable").arg(sel));
      continue;
    }
    const double effScale = (std::isfinite(mon.scale) && mon.scale > 0.0) ? mon.scale : 1.0;
    const int effTransform = std::clamp(mon.transform, 0, 7);
    const QString mStr = QStringLiteral("%1x%2@%3")
                             .arg(mon.width)
                             .arg(mon.height)
                             .arg(mon.refreshRate, 0, 'f', 2);
    const QString pStr = QStringLiteral("%1x%2").arg(mon.x).arg(mon.y);
    QString rule = QStringLiteral("%1, %2, %3, %4")
                       .arg(sel, mStr, pStr, QString::number(effScale, 'g', 7));
    if (effTransform > 0 && effTransform <= 7)
      rule += QStringLiteral(", transform, %1").arg(effTransform);
    if (mon.vrr >= 0 && mon.vrr <= 3)
      rule += QStringLiteral(", vrr, %1").arg(mon.vrr);
    if (mon.bitdepth == 8 || mon.bitdepth == 10)
      rule += QStringLiteral(", bitdepth, %1").arg(mon.bitdepth);
    const QString mir = mon.mirror.trimmed();
    if (!mir.isEmpty() && mir != QLatin1String("none"))
      rule += QStringLiteral(", mirror, %1").arg(mir);
    rules.append(rule);
  }
  if (rules.isEmpty()) return;

  const QString sock = hyprSocketPath();
  if (sock.isEmpty()) {
    emit toastMessage(QStringLiteral("Compositor socket unavailable"));
    return;
  }
  const QString previewCmd =
      QStringLiteral("j/previewoutputs 15000 %1").arg(rules.join(QStringLiteral("; ")));
  // Serialize overlapping preview transactions at the compositor boundary so an
  // accepted transaction is always cancelled on hyprlerp before submitting the next.
  if (m_monApplyReqId >= 0 || m_displayPreCancelReqId >= 0) {
    m_queuedDisplayPreviewCmd = previewCmd;
    return;
  }
  if (m_activeDisplayPreviewId > 0) {
    m_queuedDisplayPreviewCmd = previewCmd;
    if (m_displayConfirmReqId >= 0) {
      hypr()->cancel(m_displayConfirmReqId);
      m_displayConfirmReqId = -1;
    }
    m_displayPreCancelReqId = hypr()->requestAsync(
        sock, QStringLiteral("j/canceloutputs %1").arg(m_activeDisplayPreviewId));
    return;
  }
  m_monApplyReqId = hypr()->requestAsync(sock, previewCmd);
}

void SettingsBackend::refreshMonitors() {
  const QString sock = hyprSocketPath();
  if (sock.isEmpty()) return;
  m_monReqId = hypr()->requestAsync(sock, QStringLiteral("j/monitors all"));
}

// Utilities
QString SettingsBackend::currentUserName() {
  const QString u = qEnvironmentVariable("USER");
  return u.isEmpty() ? QStringLiteral("User") : u;
}

void SettingsBackend::openTerminalCommand(const QString& cmd) {
  if (cmd.trimmed().isEmpty()) return;
  static const QString kWrapper = QStringLiteral(
      "sh -lc \"$1\"; printf '\\nPress Enter to close... '; read -r _");
  struct TermSpec {
    const char* bin;
    const char* flag;
  };
  static constexpr TermSpec kTerms[] = {
      {"kitty", "-e"},
      {"ghostty", "-e"},
      {"foot", "-e"},
      {"alacritty", "-e"},
      {"wezterm", "start"},
      {"konsole", "-e"},
      {"gnome-terminal", "--"},
      {"xterm", "-e"},
  };
  for (const auto& t : kTerms) {
    const QString bin = QStandardPaths::findExecutable(QString::fromLatin1(t.bin));
    if (bin.isEmpty()) continue;
    QStringList args;
    args << QString::fromLatin1(t.flag);
    if (std::strcmp(t.bin, "wezterm") == 0) args << QStringLiteral("--");
    args << QStringLiteral("sh") << QStringLiteral("-c") << kWrapper << QStringLiteral("--") << cmd;
    QProcess::startDetached(bin, args);
    return;
  }
}

} // namespace lerp::settings
