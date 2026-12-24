#include "SettingsBackend.hpp"
#include "lerp/kit/LerpKit.hpp"

#include "A11yBridge.h"
#include "AccountsBridge.h"
#include "AudioBridge.h"
#include "BluetoothBridge.h"
#include "Brightness.h"
#include "FirewallBridge.h"
#include "HyprlandRequest.h"
#include "NetworkBridge.h"
#include "PluginScanner.h"
#include "PowerBridge.h"
#include "PrintersBridge.h"
#include "SecurityBridge.h"
#include "SettingsStore.h"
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
#include <QSaveFile>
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
  store();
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

SettingsCore::SettingsStore* SettingsBackend::store() {
  if (m_store) return m_store;

  // Forward live to the Lerp shell's SettingsStore over D-Bus (org.lerp.Settings)
  // when the shell is running, or write atomically straight to disk standalone.
  bool shellOwnsStore = false;
  if (auto* iface = QDBusConnection::sessionBus().interface()) {
    shellOwnsStore = iface->isServiceRegistered(QStringLiteral("org.lerp.Settings"));
  }
  if (shellOwnsStore) qputenv("LERP_SETTINGS_READ_ONLY", "1");
  else qunsetenv("LERP_SETTINGS_READ_ONLY");

  m_store = new SettingsCore::SettingsStore(this);
  connect(m_store, &SettingsCore::SettingsStore::changed, this, [this]() {
    m_optimistic.clear();
    syncLocalThemeFromStore();
    emit storeChanged();
  });
  syncLocalThemeFromStore();
  return m_store;
}

void SettingsBackend::syncLocalThemeFromStore() {
  if (!m_store) return;
  const QVariantMap bar = m_store->bar();
  if (bar.contains(QStringLiteral("darkMode"))) {
    lerp::kit::Theme::instance().setDark(bar.value(QStringLiteral("darkMode"), true).toBool());
  }
  const QString acc = bar.value(QStringLiteral("accent")).toString().trimmed();
  // Treat empty or legacy shell default (#0a84ff) as Lerp's native Scarlet accent.
  const bool isLegacyMacBlue = (acc.compare(QStringLiteral("#0a84ff"), Qt::CaseInsensitive) == 0);
  if (!acc.isEmpty() && !isLegacyMacBlue && QColor::isValidColorName(acc)) {
    lerp::kit::Theme::instance().setAccent(QColor(acc));
  } else {
    lerp::kit::Theme::instance().clearAccentOverride();
  }
  const QString fam = bar.value(QStringLiteral("fontFamily")).toString().trimmed();
  if (!fam.isEmpty()) lerp::kit::Theme::instance().setFontFamily(fam);
  const QString serif = bar.value(QStringLiteral("serifFontFamily")).toString().trimmed();
  if (!serif.isEmpty()) lerp::kit::Theme::instance().setSerifFontFamily(serif);
  const QString mono = bar.value(QStringLiteral("monoFontFamily")).toString().trimmed();
  if (!mono.isEmpty()) lerp::kit::Theme::instance().setMonoFontFamily(mono);
  const QString icTheme = bar.value(QStringLiteral("iconTheme")).toString().trimmed();
  if (!icTheme.isEmpty()) lerp::kit::Theme::instance().setIconTheme(icTheme);
  if (bar.contains(QStringLiteral("reduceMotion"))) {
    lerp::kit::Theme::instance().setReduceMotion(bar.value(QStringLiteral("reduceMotion"), false).toBool());
  }
}

QVariant SettingsBackend::getValue(const QString& section, const QString& key) {
  if (auto it = m_optimistic.find(section.toStdString()); it != m_optimistic.end()) {
    if (it->second.contains(key)) return it->second.value(key);
  }
  return store()->get(section, key);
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

bool SettingsBackend::set(const QString& section, const QString& key, const QVariant& value) {
  const bool ok = store()->set(section, key, value);
  if (ok) {
    m_optimistic[section.toStdString()].insert(key, value);
  }
  if (ok && section == QLatin1String("bar")) {
    if (key == QLatin1String("darkMode")) lerp::kit::Theme::instance().setDark(value.toBool());
    else if (key == QLatin1String("reduceMotion")) lerp::kit::Theme::instance().setReduceMotion(value.toBool());
    else if (key == QLatin1String("accent")) {
      const QString acc = value.toString().trimmed();
      const bool isLegacyMacBlue = (acc.compare(QStringLiteral("#0a84ff"), Qt::CaseInsensitive) == 0);
      if (!acc.isEmpty() && !isLegacyMacBlue && QColor::isValidColorName(acc)) {
        lerp::kit::Theme::instance().setAccent(QColor(acc));
      } else {
        lerp::kit::Theme::instance().clearAccentOverride();
      }
    }
  }
  return ok;
}

bool SettingsBackend::patch(const QString& section, const QVariantMap& values) {
  const bool ok = store()->patch(section, values);
  if (ok) {
    auto& sec = m_optimistic[section.toStdString()];
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
      sec.insert(it.key(), it.value());
    }
  }
  if (ok && section == QLatin1String("bar")) {
    if (values.contains(QStringLiteral("darkMode"))) {
      lerp::kit::Theme::instance().setDark(values.value(QStringLiteral("darkMode")).toBool());
    }
    if (values.contains(QStringLiteral("reduceMotion"))) {
      lerp::kit::Theme::instance().setReduceMotion(values.value(QStringLiteral("reduceMotion")).toBool());
    }
    if (values.contains(QStringLiteral("accent"))) {
      const QString acc = values.value(QStringLiteral("accent")).toString().trimmed();
      const bool isLegacyMacBlue = (acc.compare(QStringLiteral("#0a84ff"), Qt::CaseInsensitive) == 0);
      if (!acc.isEmpty() && !isLegacyMacBlue && QColor::isValidColorName(acc)) {
        lerp::kit::Theme::instance().setAccent(QColor(acc));
      } else {
        lerp::kit::Theme::instance().clearAccentOverride();
      }
    }
  }
  return ok;
}

bool SettingsBackend::reset(const QString& section) {
  const bool ok = store()->reset(section);
  if (ok) {
    m_optimistic.erase(section.toStdString());
    syncLocalThemeFromStore();
  }
  return ok;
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

void SettingsBackend::hyprCommand(const QString& cmd) {
  const QString sock = hyprSocketPath();
  if (sock.isEmpty() || cmd.isEmpty()) return;
  hypr()->requestAsync(sock, cmd);
}

void SettingsBackend::hyprCommandThrottled(const QString& key, const QString& cmd) {
  if (cmd.isEmpty()) return;
  m_pendingHyprCmds[key.toStdString()] = cmd;
  if (!m_hyprThrottleTimer) {
    m_hyprThrottleTimer = new QTimer(this);
    m_hyprThrottleTimer->setSingleShot(true);
    m_hyprThrottleTimer->setInterval(50);
    connect(m_hyprThrottleTimer, &QTimer::timeout, this, [this]() {
      auto cmds = std::move(m_pendingHyprCmds);
      m_pendingHyprCmds.clear();
      for (const auto& [k, c] : cmds) {
        hyprCommand(c);
      }
    });
  }
  if (!m_hyprThrottleTimer->isActive()) m_hyprThrottleTimer->start();
}

void SettingsBackend::applyMonitorConfig(const MonitorInfo& m, int width, int height, double refreshHz, double scale, int transform) {
  if (m.name.isEmpty()) return;

  const auto luaEscape = [](QString s) {
    s.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    s.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return s;
  };

  const double effScale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
  const QString modeStr = QStringLiteral("%1x%2@%3")
                              .arg(width)
                              .arg(height)
                              .arg(refreshHz, 0, 'f', 2);
  const QString posStr = QStringLiteral("%1x%2").arg(m.x).arg(m.y);
  const QString scaleStr = QString::number(effScale, 'g', 7);

  const QString luaCmd =
      QStringLiteral("eval hl.monitor({ output = \"%1\", mode = \"%2\", position = \"%3\", scale = %4, transform = %5 })")
          .arg(luaEscape(m.name), luaEscape(modeStr), luaEscape(posStr), scaleStr)
          .arg(std::clamp(transform, 0, 7));

  const QString sock = hyprSocketPath();
  if (!sock.isEmpty()) {
    m_monApplyReqId = hypr()->requestAsync(sock, luaCmd);
  }

  QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
  if (stateHome.isEmpty()) stateHome = QDir::homePath() + QStringLiteral("/.local/state");
  const QString stateDirPath = stateHome + QStringLiteral("/lerp");
  QDir().mkpath(stateDirPath);
  const QString dispPath = stateDirPath + QStringLiteral("/displays.json");

  QJsonObject root;
  {
    QFile f(dispPath);
    if (f.open(QIODevice::ReadOnly)) {
      const QJsonDocument prev = QJsonDocument::fromJson(f.readAll());
      if (prev.isObject()) root = prev.object();
    }
  }
  if (!root.contains(QStringLiteral("primary"))) {
    root.insert(QStringLiteral("primary"), QString());
  }
  QJsonObject modes = root.value(QStringLiteral("modes")).toObject();
  modes.insert(m.name, modeStr);
  root.insert(QStringLiteral("modes"), modes);

  QJsonObject geometry = root.value(QStringLiteral("geometry")).toObject();
  QJsonObject outGeom = geometry.value(m.name).toObject();
  outGeom.insert(QStringLiteral("pos"), posStr);
  outGeom.insert(QStringLiteral("scale"), effScale);
  geometry.insert(m.name, outGeom);
  root.insert(QStringLiteral("geometry"), geometry);

  QSaveFile sf(dispPath);
  if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    sf.commit();
  }
}

void SettingsBackend::refreshMonitors() {
  const QString sock = hyprSocketPath();
  if (sock.isEmpty()) return;
  m_monReqId = hypr()->requestAsync(sock, QStringLiteral("j/monitors"));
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
