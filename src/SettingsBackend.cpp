#include "SettingsBackend.hpp"
#include "lerp/kit/LerpKit.hpp"

#include "A11yBridge.h"
#include "AccountsBridge.h"
#include "AudioBridge.h"
#include "BluetoothBridge.h"
#include "Brightness.h"
#include "Defaults.h"
#include "FirewallBridge.h"
#include "HyprlandRequest.h"
#include "NetworkBridge.h"
#include "PluginScanner.h"
#include "PowerBridge.h"
#include "PrintersBridge.h"
#include "SecurityBridge.h"
#include "SettingsClient.h"
#include "SystemInfo.h"
#include "SystemdBridge.h"
#include "UpdatesBridge.h"

#include <QColor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDir>
#include <QFile>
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
  m_client = new SettingsCore::SettingsAdminClient(this);
  connect(m_client, &SettingsCore::SettingsReader::keyChanged, this,
          [this](const QString& sec, const QString& key, const QVariant& val) {
            if (auto it = m_optimistic.find(sec.toStdString()); it != m_optimistic.end())
              it->second.remove(key);
            emit keyChanged(sec, key, val);
            emit storeChanged();
          });
  connect(m_client, &SettingsCore::SettingsReader::appearanceChanged, this,
          [this](const QVariantMap&) {
            syncLocalThemeFromStore();
            emit storeChanged();
          });
  m_client->start();
  connect(m_client, &SettingsCore::SettingsReader::daemonAvailabilityChanged, this,
          [this](bool avail) {
            if (avail) {
              syncLocalThemeFromStore();
              emit storeChanged();
            }
          });
  syncLocalThemeFromStore();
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
  if (m_plugins) m_plugins->unwatch();
}

bool SettingsBackend::daemonBacked() const {
  return m_client && m_client->daemonAvailable();
}

QString SettingsBackend::configDirectory() const {
  const QString env = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed();
  const QString base = env.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : env;
  return base + QStringLiteral("/lerp");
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

void SettingsBackend::syncLocalThemeFromStore() {
  if (!daemonBacked()) return;
  const QVariantMap app = m_client->appearance();
  if (app.contains(QStringLiteral("dark"))) {
    lerp::kit::Theme::instance().setDark(app.value(QStringLiteral("dark"), true).toBool());
  }
  const QString acc = app.value(QStringLiteral("accent")).toString().trimmed();
  if (!acc.isEmpty() && QColor::isValidColorName(acc)) {
    lerp::kit::Theme::instance().setAccent(QColor(acc));
  } else {
    lerp::kit::Theme::instance().clearAccentOverride();
  }
  const QString fam = app.value(QStringLiteral("fontSans")).toString().trimmed();
  if (!fam.isEmpty()) lerp::kit::Theme::instance().setFontFamily(fam);
  const QString serif = app.value(QStringLiteral("fontSerif")).toString().trimmed();
  if (!serif.isEmpty()) lerp::kit::Theme::instance().setSerifFontFamily(serif);
  const QString mono = app.value(QStringLiteral("fontMono")).toString().trimmed();
  if (!mono.isEmpty()) lerp::kit::Theme::instance().setMonoFontFamily(mono);
  const QString icTheme = app.value(QStringLiteral("iconTheme")).toString().trimmed();
  if (!icTheme.isEmpty()) lerp::kit::Theme::instance().setIconTheme(icTheme);
  if (app.contains(QStringLiteral("reduceMotion"))) {
    lerp::kit::Theme::instance().setReduceMotion(app.value(QStringLiteral("reduceMotion"), false).toBool());
  }
  if (app.contains(QStringLiteral("highContrast"))) {
    lerp::kit::Theme::instance().setHighContrast(app.value(QStringLiteral("highContrast"), false).toBool());
  }
  if (app.contains(QStringLiteral("reduceTransparency"))) {
    lerp::kit::Theme::instance().setReduceTransparency(app.value(QStringLiteral("reduceTransparency"), false).toBool());
  }
}

QVariant SettingsBackend::getValue(const QString& section, const QString& key) {
  if (auto it = m_optimistic.find(section.toStdString()); it != m_optimistic.end()) {
    if (it->second.contains(key)) return it->second.value(key);
  }
  if (daemonBacked()) {
    const QVariant v = m_client->get(section, key);
    if (v.isValid()) return v;
  }
  return SettingsCore::Defaults::instance().section(section).value(key);
}

bool SettingsBackend::getBool(const QString& section, const QString& key, bool fallback) {
  const QVariant v = getValue(section, key);
  return v.isValid() ? v.toBool() : fallback;
}

int SettingsBackend::getInt(const QString& section, const QString& key, int fallback) {
  const QVariant v = getValue(section, key);
  return v.isValid() ? v.toInt() : fallback;
}

double SettingsBackend::getDouble(const QString& section, const QString& key, double fallback) {
  const QVariant v = getValue(section, key);
  return v.isValid() ? v.toDouble() : fallback;
}

QString SettingsBackend::getString(const QString& section, const QString& key, const QString& fallback) {
  const QVariant v = getValue(section, key);
  return v.isValid() ? v.toString() : fallback;
}

QStringList SettingsBackend::getStringList(const QString& section, const QString& key) {
  const QVariant v = getValue(section, key);
  return v.isValid() ? v.toStringList() : QStringList{};
}

void SettingsBackend::applyOptimisticAndLocalTheme(const QString& section,
                                                   const QVariantMap& requested,
                                                   const QJsonObject& applied) {
  QVariantMap canonical = requested;
  const QJsonObject appliedSec = applied.value(section).toObject();
  for (auto it = appliedSec.constBegin(); it != appliedSec.constEnd(); ++it)
    canonical.insert(it.key(), it.value().toVariant());

  for (auto it = applied.constBegin(); it != applied.constEnd(); ++it) {
    if (!it.value().isObject()) continue;
    auto& secMap = m_optimistic[it.key().toStdString()];
    const QJsonObject obj = it.value().toObject();
    for (auto kit = obj.constBegin(); kit != obj.constEnd(); ++kit)
      secMap.insert(kit.key(), kit.value().toVariant());
  }
  {
    auto& secMap = m_optimistic[section.toStdString()];
    for (auto it = canonical.cbegin(); it != canonical.cend(); ++it)
      secMap.insert(it.key(), it.value());
  }

  auto& theme = lerp::kit::Theme::instance();
  if (section == QLatin1String("bar") || section == QLatin1String("appearance")) {
    if (canonical.contains(QStringLiteral("darkMode")))
      theme.setDark(canonical.value(QStringLiteral("darkMode")).toBool());
    if (canonical.contains(QStringLiteral("reduceMotion")))
      theme.setReduceMotion(canonical.value(QStringLiteral("reduceMotion")).toBool());
    if (canonical.contains(QStringLiteral("highContrast")))
      theme.setHighContrast(canonical.value(QStringLiteral("highContrast")).toBool());
    if (canonical.contains(QStringLiteral("accent"))) {
      const QString acc = canonical.value(QStringLiteral("accent")).toString().trimmed();
      if (!acc.isEmpty() && QColor::isValidColorName(acc))
        theme.setAccent(QColor(acc));
      else
        theme.clearAccentOverride();
    }
  } else if (section == QLatin1String("glass")
             && canonical.contains(QStringLiteral("reduceTransparency"))) {
    theme.setReduceTransparency(canonical.value(QStringLiteral("reduceTransparency")).toBool());
  }
}

bool SettingsBackend::set(const QString& section, const QString& key, const QVariant& value) {
  if (!daemonBacked()) {
    emit toastMessage(QStringLiteral("Settings daemon (lerp-settingsd) is unavailable"));
    return false;
  }
  QString err;
  QJsonObject applied;
  if (!m_client->set(section, key, value, &err, &applied)) {
    if (!err.isEmpty()) emit toastMessage(err);
    return false;
  }
  applyOptimisticAndLocalTheme(section, {{key, value}}, applied);
  return true;
}

bool SettingsBackend::patch(const QString& section, const QVariantMap& values) {
  if (!daemonBacked()) {
    emit toastMessage(QStringLiteral("Settings daemon (lerp-settingsd) is unavailable"));
    return false;
  }
  QString err;
  QJsonObject applied;
  if (!m_client->patch(section, values, &err, &applied)) {
    if (!err.isEmpty()) emit toastMessage(err);
    return false;
  }
  applyOptimisticAndLocalTheme(section, values, applied);
  return true;
}

bool SettingsBackend::reset(const QString& section) {
  if (!daemonBacked()) {
    emit toastMessage(QStringLiteral("Settings daemon (lerp-settingsd) is unavailable"));
    return false;
  }
  QString err;
  const bool ok = m_client->reset(section, {}, &err);
  if (ok) {
    m_optimistic.erase(section.toStdString());
    syncLocalThemeFromStore();
  } else if (!err.isEmpty()) {
    emit toastMessage(err);
  }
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
    connect(m_hypr, &HyprlandRequest::finished, this,
            [this](int id, const QString& reply, bool ok) {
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
                if (fmt.contains(QStringLiteral("2101010")) || fmt.contains(QStringLiteral("10")))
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
            });
  }
  return m_hypr;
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

PluginScanner* SettingsBackend::pluginScanner() {
  if (!m_plugins) m_plugins = new PluginScanner(this);
  return m_plugins;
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
  if (m.name.isEmpty()) return;

  const double effScale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
  const int effTransform = std::clamp(transform, 0, 7);
  const QString modeStr = QStringLiteral("%1x%2@%3")
                              .arg(width)
                              .arg(height)
                              .arg(refreshHz, 0, 'f', 2);
  const QString posStr = QStringLiteral("%1x%2").arg(m.x).arg(m.y);

  // Talk directly to hyprlerp OutputPreviewManager (j/previewoutputs -> j/confirmoutputs).
  // hyprlerp owns the 15s rollback timer and persists displays.json directly on confirm.
  // Match OutputPreviewManager's duplicate-description fallback (use connector name if identical).
  QHash<QString, int> descCounts;
  for (const auto& mon : m_monitors) {
    const QString d = mon.description.trimmed();
    if (!d.isEmpty()) descCounts[d] += 1;
  }
  QStringList rules;
  for (const auto& mon : m_monitors) {
    const bool isTarget = (mon.name == m.name);
    const QString d = mon.description.trimmed();
    const QString sel =
        (!d.isEmpty() && descCounts.value(d) == 1) ? (QStringLiteral("desc:") + d) : mon.name;
    if (!isTarget && mon.disabled) {
      rules.append(QStringLiteral("%1, disable").arg(sel));
      continue;
    }
    const QString mStr = isTarget
        ? modeStr
        : QStringLiteral("%1x%2@%3").arg(mon.width).arg(mon.height).arg(mon.refreshRate, 0, 'f', 2);
    const QString pStr = isTarget ? posStr : QStringLiteral("%1x%2").arg(mon.x).arg(mon.y);
    const double sc = isTarget ? effScale : mon.scale;
    const int tr = isTarget ? effTransform : mon.transform;
    QString rule = QStringLiteral("%1, %2, %3, %4")
                       .arg(sel, mStr, pStr, QString::number(sc, 'g', 7));
    if (tr > 0 && tr <= 7)
      rule += QStringLiteral(", transform, %1").arg(tr);
    if (mon.vrr >= 0 && mon.vrr <= 3)
      rule += QStringLiteral(", vrr, %1").arg(mon.vrr);
    if (mon.bitdepth == 8 || mon.bitdepth == 10)
      rule += QStringLiteral(", bitdepth, %1").arg(mon.bitdepth);
    if (!mon.mirror.isEmpty())
      rule += QStringLiteral(", mirror, %1").arg(mon.mirror);
    rules.append(rule);
  }
  if (rules.isEmpty()) {
    const QString sel = !m.description.trimmed().isEmpty()
                            ? (QStringLiteral("desc:") + m.description.trimmed())
                            : m.name;
    QString rule = QStringLiteral("%1, %2, %3, %4")
                       .arg(sel, modeStr, posStr, QString::number(effScale, 'g', 7));
    if (effTransform > 0 && effTransform <= 7)
      rule += QStringLiteral(", transform, %1").arg(effTransform);
    rules.append(rule);
  }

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
