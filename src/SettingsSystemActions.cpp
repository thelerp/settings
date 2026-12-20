#include "SettingsBackend.hpp"
#include "lerp/kit/LerpKit.hpp"

#include "A11yBridge.h"
#include "AudioBridge.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lerp::settings {

namespace {

std::mutex& configIoMutex() {
  static std::mutex mu;
  return mu;
}

std::mutex& audioBridgeMutex() {
  static std::mutex mu;
  return mu;
}

std::mutex& a11yBridgeMutex() {
  static std::mutex mu;
  return mu;
}

QString xmlEscape(QString s) {
  s.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
  s.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
  s.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
  s.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
  return s;
}

QString readIniKeyUnlocked(const QString& path, const QString& section, const QString& key) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  QTextStream in(&f);
  const QString wantSec = QLatin1Char('[') + section + QLatin1Char(']');
  bool inSec = section.isEmpty();
  while (!in.atEnd()) {
    const QString line = in.readLine().trimmed();
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      inSec = (line.compare(wantSec, Qt::CaseInsensitive) == 0);
      continue;
    }
    if (!inSec || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';'))) continue;
    const int eq = line.indexOf(QLatin1Char('='));
    if (eq > 0 && line.left(eq).trimmed() == key) {
      QString val = line.mid(eq + 1).trimmed();
      if (val.size() >= 2 && ((val.startsWith(QLatin1Char('"')) && val.endsWith(QLatin1Char('"'))) ||
                              (val.startsWith(QLatin1Char('\'')) && val.endsWith(QLatin1Char('\''))))) {
        val = val.mid(1, val.size() - 2);
      }
      return val;
    }
  }
  return {};
}

QString readIniKey(const QString& path, const QString& section, const QString& key) {
  std::lock_guard<std::mutex> lk(configIoMutex());
  return readIniKeyUnlocked(path, section, key);
}

bool updateIniKeysUnlocked(const QString& path, const QString& section,
                           const std::vector<std::pair<QString, QString>>& updates) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QStringList lines;
  {
    QFile f(path);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      QTextStream in(&f);
      while (!in.atEnd()) lines.append(in.readLine());
    }
  }

  const QString secHdr = QLatin1Char('[') + section + QLatin1Char(']');
  int secStart = -1;
  int secEnd = static_cast<int>(lines.size());
  for (int i = 0; i < lines.size(); ++i) {
    const QString t = lines[i].trimmed();
    if (t.startsWith(QLatin1Char('[')) && t.endsWith(QLatin1Char(']'))) {
      if (secStart >= 0) {
        secEnd = i;
        break;
      }
      if (t.compare(secHdr, Qt::CaseInsensitive) == 0) secStart = i;
    }
  }

  if (secStart < 0) {
    if (!lines.isEmpty() && !lines.last().trimmed().isEmpty()) lines.append(QString());
    secStart = static_cast<int>(lines.size());
    lines.append(secHdr);
    secEnd = static_cast<int>(lines.size());
  }

  for (const auto& [key, val] : updates) {
    bool replaced = false;
    for (int i = secStart + 1; i < secEnd; ++i) {
      const QString t = lines[i].trimmed();
      const int eq = t.indexOf(QLatin1Char('='));
      if (eq > 0 && t.left(eq).trimmed() == key) {
        lines[i] = key + QLatin1Char('=') + val;
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      lines.insert(secEnd, key + QLatin1Char('=') + val);
      ++secEnd;
    }
  }

  QSaveFile sf(path);
  if (!sf.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
  QTextStream out(&sf);
  for (const QString& l : lines) out << l << '\n';
  return sf.commit();
}

void writeFontconfigDefaultsUnlocked(const QString& sans, const QString& serif, const QString& mono) {
  const QString cfgHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME")
      ? qEnvironmentVariable("XDG_CONFIG_HOME")
      : (QDir::homePath() + QStringLiteral("/.config"));
  const QString confPath = cfgHome + QStringLiteral("/fontconfig/conf.d/56-lerp-fonts.conf");
  QDir().mkpath(QFileInfo(confPath).absolutePath());

  QString xml = QStringLiteral(
      "<?xml version=\"1.0\"?>\n"
      "<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n"
      "<!-- Managed by Lerp Settings (priority 56: overrides 55-generic-defaults, preserves 60+ script/emoji rules). -->\n"
      "<fontconfig>\n");

  auto addBind = [&xml](const char* generic, const QString& family) {
    if (family.isEmpty()) return;
    xml += QStringLiteral(
               "  <match target=\"pattern\">\n"
               "    <test name=\"family\" compare=\"eq\"><string>%1</string></test>\n"
               "    <edit name=\"family\" mode=\"prepend\" binding=\"strong\"><string>%2</string></edit>\n"
               "  </match>\n")
               .arg(QString::fromLatin1(generic), xmlEscape(family));
  };

  addBind("sans-serif", sans);
  addBind("system-ui", sans);
  addBind("ui-sans-serif", sans);
  addBind("ui-rounded", sans);
  addBind("serif", serif);
  addBind("ui-serif", serif);
  addBind("monospace", mono);
  addBind("ui-monospace", mono);
  xml += QStringLiteral("</fontconfig>\n");

  QSaveFile sf(confPath);
  if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
    sf.write(xml.toUtf8());
    sf.commit();
  }
}

void runDetachedTool(const QString& exe, const QStringList& args) {
  const QString bin = QStandardPaths::findExecutable(exe);
  if (!bin.isEmpty()) QProcess::startDetached(bin, args);
}

QString extractGtkFontSize(const QString& gtkFontSpec, const QString& fallbackSize) {
  const QString trimmed = gtkFontSpec.trimmed();
  const int sp = trimmed.lastIndexOf(QLatin1Char(' '));
  if (sp > 0) {
    bool ok = false;
    const int sz = trimmed.mid(sp + 1).toInt(&ok);
    if (ok && sz >= 6 && sz <= 48) return QString::number(sz);
  }
  return fallbackSize;
}

} // namespace

// Native BlueZ D-Bus Adapter & Devices
void SettingsBackend::refreshBluetooth() {
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"),
      QStringLiteral("/"),
      QStringLiteral("org.freedesktop.DBus.ObjectManager"),
      QStringLiteral("GetManagedObjects"));
  auto* w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 2500), this);
  connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
    watcher->deleteLater();
    BluetoothState next;
    const QDBusMessage reply = watcher->reply();
    if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
      const QDBusArgument arg = reply.arguments().at(0).value<QDBusArgument>();
      std::unordered_map<std::string, int> batteryByPath;

      arg.beginMap();
      while (!arg.atEnd()) {
        QDBusObjectPath objPath;
        arg.beginMapEntry();
        arg >> objPath;
        arg.beginMap();
        while (!arg.atEnd()) {
          QString iface;
          QVariantMap props;
          arg.beginMapEntry();
          arg >> iface >> props;
          arg.endMapEntry();

          if (iface == QLatin1String("org.bluez.Adapter1") && next.adapterPath.isEmpty()) {
            next.available = true;
            next.adapterPath = objPath.path();
            next.adapterName = props.value(QStringLiteral("Alias"), props.value(QStringLiteral("Name"))).toString();
            next.powered = props.value(QStringLiteral("Powered")).toBool();
            next.discovering = props.value(QStringLiteral("Discovering")).toBool();
          } else if (iface == QLatin1String("org.bluez.Device1")) {
            BluetoothDeviceInfo d;
            d.objectPath = objPath.path();
            d.address = props.value(QStringLiteral("Address")).toString();
            d.name = props.value(QStringLiteral("Alias"), props.value(QStringLiteral("Name"))).toString();
            if (d.name.isEmpty()) d.name = d.address;
            d.icon = props.value(QStringLiteral("Icon")).toString();
            d.paired = props.value(QStringLiteral("Paired")).toBool();
            d.connected = props.value(QStringLiteral("Connected")).toBool();
            d.trusted = props.value(QStringLiteral("Trusted")).toBool();
            next.devices.push_back(std::move(d));
          } else if (iface == QLatin1String("org.bluez.Battery1")) {
            batteryByPath[objPath.path().toStdString()] = props.value(QStringLiteral("Percentage"), -1).toInt();
          }
        }
        arg.endMap();
        arg.endMapEntry();
      }
      arg.endMap();

      for (auto& d : next.devices) {
        if (auto it = batteryByPath.find(d.objectPath.toStdString()); it != batteryByPath.end()) {
          d.batteryPercent = it->second;
        }
      }
      std::sort(next.devices.begin(), next.devices.end(),
                [](const BluetoothDeviceInfo& a, const BluetoothDeviceInfo& b) {
                  if (a.connected != b.connected) return a.connected;
                  if (a.paired != b.paired) return a.paired;
                  return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
                });
    }
    m_btState = std::move(next);
    emit bluetoothReady();
  });
}

void SettingsBackend::setBluetoothPowered(bool on) {
  if (m_btState.adapterPath.isEmpty()) return;
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"),
      m_btState.adapterPath,
      QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("Set"));
  msg << QStringLiteral("org.bluez.Adapter1")
      << QStringLiteral("Powered")
      << QVariant::fromValue(QDBusVariant(on));
  auto* w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 2500), this);
  connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
    watcher->deleteLater();
    refreshBluetooth();
  });
}

void SettingsBackend::setBluetoothDiscovering(bool on) {
  if (m_btState.adapterPath.isEmpty()) return;
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"),
      m_btState.adapterPath,
      QStringLiteral("org.bluez.Adapter1"),
      on ? QStringLiteral("StartDiscovery") : QStringLiteral("StopDiscovery"));
  auto* w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 3000), this);
  connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
    watcher->deleteLater();
    refreshBluetooth();
  });
}

void SettingsBackend::connectBluetoothDevice(const QString& objPath, bool connectNow) {
  if (objPath.isEmpty()) return;
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"),
      objPath,
      QStringLiteral("org.bluez.Device1"),
      connectNow ? QStringLiteral("Connect") : QStringLiteral("Disconnect"));
  auto* w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 12000), this);
  connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
    watcher->deleteLater();
    refreshBluetooth();
  });
}

void SettingsBackend::pairBluetoothDevice(const QString& objPath) {
  if (objPath.isEmpty()) return;
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"),
      objPath,
      QStringLiteral("org.bluez.Device1"),
      QStringLiteral("Pair"));
  auto* w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 15000), this);
  connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
    watcher->deleteLater();
    refreshBluetooth();
  });
}

void SettingsBackend::removeBluetoothDevice(const QString& objPath) {
  if (m_btState.adapterPath.isEmpty() || objPath.isEmpty()) return;
  QDBusMessage msg = QDBusMessage::createMethodCall(
      QStringLiteral("org.bluez"),
      m_btState.adapterPath,
      QStringLiteral("org.bluez.Adapter1"),
      QStringLiteral("RemoveDevice"));
  msg << QVariant::fromValue(QDBusObjectPath(objPath));
  auto* w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 5000), this);
  connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
    watcher->deleteLater();
    refreshBluetooth();
  });
}

// PipeWire / WirePlumber Audio Helpers
void SettingsBackend::refreshAudioDevices() {
  if (m_audioRefreshing) return;
  m_audioRefreshing = true;
  auto disp = m_disp;
  std::thread([disp]() {
    auto runCap = [](const QString& prog, const QStringList& args) -> QByteArray {
      QProcess p;
      p.start(prog, args);
      if (!p.waitForStarted(1000)) return {};
      if (!p.waitForFinished(2500)) {
        p.kill();
        p.waitForFinished(300);
        return {};
      }
      return p.exitCode() == 0 ? p.readAllStandardOutput() : QByteArray{};
    };

    const QString defSink = QString::fromUtf8(runCap(QStringLiteral("pactl"), {QStringLiteral("get-default-sink")})).trimmed();
    const QString defSrc = QString::fromUtf8(runCap(QStringLiteral("pactl"), {QStringLiteral("get-default-source")})).trimmed();

    auto parseNodes = [](const QByteArray& raw, const QString& defName, bool skipMonitors) {
      std::vector<AudioDeviceInfo> out;
      const QJsonDocument doc = QJsonDocument::fromJson(raw);
      if (!doc.isArray()) return out;
      for (const QJsonValue& v : doc.array()) {
        const QJsonObject o = v.toObject();
        const QString name = o.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;
        if (skipMonitors && name.endsWith(QLatin1String(".monitor"))) continue;
        AudioDeviceInfo d;
        d.name = name;
        d.description = o.value(QStringLiteral("description")).toString(name);
        d.muted = o.value(QStringLiteral("mute")).toBool(false);
        d.isDefault = (!defName.isEmpty() && name == defName);
        const QJsonObject volObj = o.value(QStringLiteral("volume")).toObject();
        if (!volObj.isEmpty()) {
          const QJsonObject firstCh = volObj.begin().value().toObject();
          QString pctStr = firstCh.value(QStringLiteral("value_percent")).toString();
          pctStr.remove(QLatin1Char('%'));
          bool ok = false;
          const int pv = pctStr.trimmed().toInt(&ok);
          if (ok) d.volumePercent = std::clamp(pv, 0, 150);
        }
        out.push_back(std::move(d));
      }
      return out;
    };

    AudioSnapshot snap;
    snap.sinks = parseNodes(runCap(QStringLiteral("pactl"), {QStringLiteral("-f"), QStringLiteral("json"), QStringLiteral("list"), QStringLiteral("sinks")}), defSink, false);
    snap.sources = parseNodes(runCap(QStringLiteral("pactl"), {QStringLiteral("-f"), QStringLiteral("json"), QStringLiteral("list"), QStringLiteral("sources")}), defSrc, true);

    lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp, snap = std::move(snap)]() mutable {
      SettingsBackend* self = disp->owner.data();
      if (!self) return;
      self->m_audioRefreshing = false;
      self->m_audioSnap = std::move(snap);
      emit self->audioDevicesReady();
    });
  }).detach();
}

void SettingsBackend::setOutputVolumePercent(int pct) {
  m_pendingOutVol = std::clamp(pct, 0, 150);
  if (!m_outVolTimer) {
    m_outVolTimer = new QTimer(this);
    m_outVolTimer->setSingleShot(true);
    m_outVolTimer->setInterval(45);
    connect(m_outVolTimer, &QTimer::timeout, this, [this]() {
      if (m_pendingOutVol < 0) return;
      const int v = std::exchange(m_pendingOutVol, -1);
      QProcess::startDetached(QStringLiteral("wpctl"),
                              {QStringLiteral("set-volume"), QStringLiteral("@DEFAULT_AUDIO_SINK@"),
                               QString::number(v) + QLatin1Char('%')});
    });
  }
  if (!m_outVolTimer->isActive()) m_outVolTimer->start();
}

void SettingsBackend::setInputVolumePercent(int pct) {
  m_pendingInVol = std::clamp(pct, 0, 150);
  if (!m_inVolTimer) {
    m_inVolTimer = new QTimer(this);
    m_inVolTimer->setSingleShot(true);
    m_inVolTimer->setInterval(45);
    connect(m_inVolTimer, &QTimer::timeout, this, [this]() {
      if (m_pendingInVol < 0) return;
      const int v = std::exchange(m_pendingInVol, -1);
      QProcess::startDetached(QStringLiteral("wpctl"),
                              {QStringLiteral("set-volume"), QStringLiteral("@DEFAULT_AUDIO_SOURCE@"),
                               QString::number(v) + QLatin1Char('%')});
    });
  }
  if (!m_inVolTimer->isActive()) m_inVolTimer->start();
}

void SettingsBackend::setOutputMuted(bool muted) {
  QProcess::startDetached(QStringLiteral("wpctl"),
                          {QStringLiteral("set-mute"), QStringLiteral("@DEFAULT_AUDIO_SINK@"),
                           muted ? QStringLiteral("1") : QStringLiteral("0")});
}

void SettingsBackend::setDefaultAudioNodeAsync(const QString& nodeName, bool isSource) {
  if (nodeName.isEmpty()) return;
  QProcess::startDetached(QStringLiteral("pactl"),
                          {isSource ? QStringLiteral("set-default-source") : QStringLiteral("set-default-sink"),
                           nodeName});
}

void SettingsBackend::setSinkBalanceAsync(double balance) {
  m_pendingBalance = std::clamp(balance, -1.0, 1.0);
  if (!m_balanceTimer) {
    m_balanceTimer = new QTimer(this);
    m_balanceTimer->setSingleShot(true);
    m_balanceTimer->setInterval(75);
    connect(m_balanceTimer, &QTimer::timeout, this, [this]() {
      const double b = m_pendingBalance;
      auto disp = m_disp;
      std::thread([disp, b]() {
        std::lock_guard<std::mutex> lk(audioBridgeMutex());
        if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
        AudioBridge tmp;
        tmp.setSinkBalance(b);
      }).detach();
    });
  }
  if (!m_balanceTimer->isActive()) m_balanceTimer->start();
}

void SettingsBackend::setMonoAudioAsync(bool enabled) {
  auto disp = m_disp;
  std::thread([disp, enabled]() {
    std::lock_guard<std::mutex> lk(audioBridgeMutex());
    if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
    AudioBridge tmp;
    tmp.setMonoAudio(enabled);
  }).detach();
}

void SettingsBackend::setA11yCursorSizeAsync(int px) {
  m_pendingCursorSize = std::clamp(px, 16, 64);
  if (!m_cursorTimer) {
    m_cursorTimer = new QTimer(this);
    m_cursorTimer->setSingleShot(true);
    m_cursorTimer->setInterval(80);
    connect(m_cursorTimer, &QTimer::timeout, this, [this]() {
      const int sz = m_pendingCursorSize;
      auto disp = m_disp;
      std::thread([disp, sz]() {
        std::lock_guard<std::mutex> lk(a11yBridgeMutex());
        if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
        A11yBridge tmp;
        tmp.setCursorSize(sz);
      }).detach();
    });
  }
  if (!m_cursorTimer->isActive()) m_cursorTimer->start();
}

void SettingsBackend::setA11yZoomAsync(double zoom) {
  m_pendingZoom = std::clamp(zoom, 1.0, 4.0);
  if (!m_zoomTimer) {
    m_zoomTimer = new QTimer(this);
    m_zoomTimer->setSingleShot(true);
    m_zoomTimer->setInterval(65);
    connect(m_zoomTimer, &QTimer::timeout, this, [this]() {
      const double z = m_pendingZoom;
      auto disp = m_disp;
      std::thread([disp, z]() {
        std::lock_guard<std::mutex> lk(a11yBridgeMutex());
        if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
        A11yBridge tmp;
        tmp.setZoom(z);
      }).detach();
    });
  }
  if (!m_zoomTimer->isActive()) m_zoomTimer->start();
}

// Wallpapers & Sandboxed Thumbnail Decoding
void SettingsBackend::scanWallpapersAsync() {
  const QString customDir = getString(QStringLiteral("bar"), QStringLiteral("wallpaperDir"));
  const QString home = QDir::homePath();
  QStringList dirs;
  if (!customDir.isEmpty()) dirs << customDir;
  const QString wpDir = home + QStringLiteral("/Pictures/Wallpapers");
  dirs << wpDir
       << (home + QStringLiteral("/.local/share/lerp/wallpapers"))
       << QStringLiteral("/usr/share/backgrounds")
       << QStringLiteral("/usr/share/wallpapers");
  const QString fallbackPics = home + QStringLiteral("/Pictures");

  auto disp = m_disp;
  std::thread([disp, dirs = std::move(dirs), wpDir, fallbackPics]() mutable {
    if (!QDir(wpDir).exists() || QDir(wpDir).entryList(QDir::Files).isEmpty()) {
      dirs << fallbackPics;
    }
    static const QStringList kExts = {
        QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.png"),
        QStringLiteral("*.webp"), QStringLiteral("*.avif"), QStringLiteral("*.jxl"),
    };
    std::vector<WallpaperItem> out;
    std::set<std::string> seen;
    for (const QString& dPath : dirs) {
      QDir d(dPath);
      if (!d.exists()) continue;
      const QFileInfoList files = d.entryInfoList(kExts, QDir::Files | QDir::Readable, QDir::Name);
      for (const QFileInfo& fi : files) {
        const QString abs = fi.absoluteFilePath();
        if (seen.insert(abs.toStdString()).second) {
          out.push_back(WallpaperItem{abs, fi.completeBaseName()});
          if (out.size() >= 64) break;
        }
      }
      if (out.size() >= 64) break;
    }
    lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp, out = std::move(out)]() mutable {
      SettingsBackend* self = disp->owner.data();
      if (!self) return;
      bool same = (self->m_wallpapers.size() == out.size());
      for (std::size_t i = 0; same && i < out.size(); ++i) {
        if (self->m_wallpapers[i].path != out[i].path) same = false;
      }
      if (same) return;
      self->m_wallpapers = std::move(out);
      emit self->wallpapersReady();
    });
  }).detach();
}

bool SettingsBackend::tryGetWallpaperThumb(const QString& path, QImage& out, int maxDim) const {
  return lerp::kit::ThumbnailPool::instance().tryGet(path, std::min(maxDim, 256), out);
}

void SettingsBackend::cancelPendingThumbs() {
  lerp::kit::ThumbnailPool::instance().cancelFor(this);
}

void SettingsBackend::requestWallpaperThumb(const QString& path, int maxDim, bool priority) {
  QPointer<SettingsBackend> self(this);
  lerp::kit::ThumbnailPool::instance().request(
      this, path, maxDim, priority, [self, path](const QImage& img) {
        if (self && !img.isNull()) emit self->wallpaperThumbReady(path);
      });
}

void SettingsBackend::applyWallpaper(const QString& path) {
  if (path.isEmpty() || !QFileInfo::exists(path)) return;
  set(QStringLiteral("bar"), QStringLiteral("wallpaperPath"), path);
  m_pendingWallpaper = path;
  pumpWallpaperApply();
}

void SettingsBackend::pumpWallpaperApply() {
  if (m_applyingWallpaper || m_pendingWallpaper.isEmpty()) return;
  const QString path = std::exchange(m_pendingWallpaper, QString{});
  m_applyingWallpaper = true;

  bool shellActive = false;
  if (auto* iface = QDBusConnection::sessionBus().interface()) {
    shellActive = iface->isServiceRegistered(QStringLiteral("org.lerp.Settings"));
  }
  const QString setwallScript =
      QDir::homePath() + QStringLiteral("/.config/hypr-lerp/scripts/lerp-setwall.sh");

  auto disp = m_disp;
  std::thread([disp, path, shellActive, setwallScript]() {
    auto runOk = [](const QString& prog, const QStringList& args, int timeoutMs) -> bool {
      QProcess p;
      p.start(prog, args);
      if (!p.waitForStarted(1500)) return false;
      if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(300);
        return false;
      }
      return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };

    bool applied = false;
    bool viaShell = false;

    // 1. Primary: Lerp desktop shell WallpaperService IPC (updates awww/mpvpaper,
    //    light/dark pair state, restorePath, BarGlass, Dock & Overview in sync).
    const QString qsExe = QStandardPaths::findExecutable(QStringLiteral("qs"));
    if (shellActive && !qsExe.isEmpty()) {
      if (runOk(qsExe,
                {QStringLiteral("-c"), QStringLiteral("Lerp"), QStringLiteral("ipc"),
                 QStringLiteral("call"), QStringLiteral("wallpapers"), QStringLiteral("set"),
                 path},
                4000)) {
        applied = true;
        viaShell = true;
      }
    }

    // 2. Standalone fallback: Lerp setwall helper script.
    if (!applied && QFileInfo(setwallScript).isExecutable()) {
      applied = runOk(setwallScript, {path}, 8000);
    }

    // 3. Direct daemon fallbacks: awww -> swww -> hyprpaper.
    if (!applied) {
      const QString awwwExe = QStandardPaths::findExecutable(QStringLiteral("awww"));
      if (!awwwExe.isEmpty()) {
        if (!runOk(awwwExe, {QStringLiteral("query")}, 1500)) {
          const QString daemonExe = QStandardPaths::findExecutable(QStringLiteral("awww-daemon"));
          if (!daemonExe.isEmpty()) {
            QProcess::startDetached(daemonExe, {});
            for (int i = 0; i < 12; ++i) {
              std::this_thread::sleep_for(std::chrono::milliseconds(200));
              if (runOk(awwwExe, {QStringLiteral("query")}, 1000)) break;
            }
          }
        }
        applied = runOk(awwwExe,
                        {QStringLiteral("img"), path, QStringLiteral("--transition-type"),
                         QStringLiteral("fade"), QStringLiteral("--transition-duration"),
                         QStringLiteral("0.7")},
                        6000);
      }
    }
    if (!applied) {
      const QString swwwExe = QStandardPaths::findExecutable(QStringLiteral("swww"));
      if (!swwwExe.isEmpty()) {
        applied = runOk(swwwExe,
                        {QStringLiteral("img"), path, QStringLiteral("--transition-type"),
                         QStringLiteral("fade"), QStringLiteral("--transition-duration"),
                         QStringLiteral("0.7")},
                        6000);
      }
    }
    if (!applied) {
      const QString hyprctlExe = QStandardPaths::findExecutable(QStringLiteral("hyprctl"));
      if (!hyprctlExe.isEmpty()) {
        runOk(hyprctlExe, {QStringLiteral("hyprpaper"), QStringLiteral("preload"), path}, 3000);
        applied = runOk(hyprctlExe,
                        {QStringLiteral("hyprpaper"), QStringLiteral("wallpaper"),
                         QStringLiteral(",") + path},
                        3000);
      }
    }

    lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp, path, applied, viaShell]() {
      SettingsBackend* self = disp->owner.data();
      if (!self) return;
      self->m_applyingWallpaper = false;
      if (applied) {
        if (!viaShell) {
          QVariantMap p;
          p.insert(QStringLiteral("wallpaperPath"), path);
          p.insert(QStringLiteral("wpRestorePath"), path);
          self->patch(QStringLiteral("bar"), p);
        }
        emit self->toastMessage(QStringLiteral("Wallpaper updated"));
      } else {
        emit self->toastMessage(QStringLiteral("Could not apply wallpaper"));
      }
      if (!self->m_pendingWallpaper.isEmpty()) {
        self->pumpWallpaperApply();
      }
    });
  }).detach();
}

void SettingsBackend::setWallpaperAppearance(const QString& mode) {
  if (mode.isEmpty()) return;
  set(QStringLiteral("bar"), QStringLiteral("wallpaperAppearance"), mode);
  const QString qsExe = QStandardPaths::findExecutable(QStringLiteral("qs"));
  if (!qsExe.isEmpty()) {
    QProcess::startDetached(qsExe, {QStringLiteral("-c"), QStringLiteral("Lerp"),
                                    QStringLiteral("ipc"), QStringLiteral("call"),
                                    QStringLiteral("wallpapers"), QStringLiteral("appearance"),
                                    mode});
  }
}

void SettingsBackend::queryActiveDesktopWallpaperAsync() {
  const QString awwwExe = QStandardPaths::findExecutable(QStringLiteral("awww"));
  if (awwwExe.isEmpty()) return;
  auto disp = m_disp;
  std::thread([disp, awwwExe]() {
    QProcess p;
    p.start(awwwExe, {QStringLiteral("query")});
    if (!p.waitForStarted(1000) || !p.waitForFinished(2000)) {
      p.kill();
      p.waitForFinished(200);
      return;
    }
    if (p.exitCode() != 0) return;
    const QString out = QString::fromUtf8(p.readAllStandardOutput());
    const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
      const int idx = line.indexOf(QStringLiteral("image: "));
      if (idx >= 0) {
        const QString wp = line.mid(idx + 7).trimmed();
        if (!wp.isEmpty() && QFileInfo::exists(wp)) {
          lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp, wp]() {
            if (auto* self = disp->owner.data()) emit self->activeDesktopWallpaperReady(wp);
          });
          return;
        }
      }
    }
  }).detach();
}

// External DDC/CI Monitor Brightness
bool SettingsBackend::ddcAvailable() const {
  static const bool s_hasDdc = !QStandardPaths::findExecutable(QStringLiteral("ddcutil")).isEmpty();
  return s_hasDdc;
}

void SettingsBackend::refreshDdcBrightness() {
  if (!ddcAvailable() || m_ddcProbeStarted) return;
  m_ddcProbeStarted = true;
  auto disp = m_disp;
  std::thread([disp]() {
    QProcess p;
    p.start(QStringLiteral("ddcutil"), {QStringLiteral("--terse"), QStringLiteral("getvcp"), QStringLiteral("10")});
    if (!p.waitForStarted(1000) || !p.waitForFinished(3500)) {
      p.kill();
      p.waitForFinished(300);
      lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp]() {
        if (auto* self = disp->owner.data()) self->m_ddcProbeStarted = false;
      });
      return;
    }
    const QString out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
    const QStringList parts = out.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() >= 5) {
      bool ok1 = false, ok2 = false;
      const int cur = parts[3].toInt(&ok1);
      const int maxV = parts[4].toInt(&ok2);
      if (ok1 && ok2 && maxV > 0) {
        const int pct = std::clamp(static_cast<int>(std::lround(100.0 * cur / maxV)), 5, 100);
        lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp, pct]() {
          SettingsBackend* self = disp->owner.data();
          if (!self) return;
          self->m_ddcPercent = pct;
          emit self->ddcBrightnessReady(pct);
        });
        return;
      }
    }
    lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp]() {
      if (auto* self = disp->owner.data()) self->m_ddcProbeStarted = false;
    });
  }).detach();
}

void SettingsBackend::pumpDdcWrite() {
  if (m_ddcWriting || m_pendingDdcPct < 0) return;
  const int pct = std::exchange(m_pendingDdcPct, -1);
  m_ddcWriting = true;
  auto disp = m_disp;
  std::thread([disp, pct]() {
    QProcess p;
    p.start(QStringLiteral("ddcutil"),
            {QStringLiteral("--noverify"), QStringLiteral("setvcp"), QStringLiteral("10"), QString::number(pct)});
    if (!p.waitForStarted(1000) || !p.waitForFinished(4000)) {
      p.kill();
      p.waitForFinished(300);
    }
    lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp]() {
      SettingsBackend* self = disp->owner.data();
      if (!self) return;
      self->m_ddcWriting = false;
      self->pumpDdcWrite();
    });
  }).detach();
}

void SettingsBackend::setDdcBrightness(int pct) {
  if (!ddcAvailable()) return;
  const int clamped = std::clamp(pct, 5, 100);
  m_ddcPercent = clamped;
  m_pendingDdcPct = clamped;
  if (!m_ddcTimer) {
    m_ddcTimer = new QTimer(this);
    m_ddcTimer->setSingleShot(true);
    m_ddcTimer->setInterval(180);
    connect(m_ddcTimer, &QTimer::timeout, this, &SettingsBackend::pumpDdcWrite);
  }
  if (!m_ddcTimer->isActive()) m_ddcTimer->start();
}

// Global Desktop Appearance (Fonts, Icon Pack, Cursor Theme & Size)
QStringList SettingsBackend::installedFonts(bool monoOnly) const {
  QStringList raw = QFontDatabase::families();
  QStringList out;
  out.reserve(raw.size());
  for (const QString& fam : raw) {
    const QString t = fam.trimmed();
    if (t.isEmpty() || t.startsWith(QLatin1Char('@'))) continue;
    if (monoOnly) {
      const bool fixed = QFontDatabase::isFixedPitch(t) ||
                         t.contains(QStringLiteral("Mono"), Qt::CaseInsensitive) ||
                         t.contains(QStringLiteral("Code"), Qt::CaseInsensitive) ||
                         t.contains(QStringLiteral("Console"), Qt::CaseInsensitive) ||
                         t.contains(QStringLiteral("Nerd Font"), Qt::CaseInsensitive);
      if (!fixed) continue;
    }
    out.append(t);
  }
  out.removeDuplicates();
  std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) {
    return QString::compare(a, b, Qt::CaseInsensitive) < 0;
  });
  return out;
}

QStringList SettingsBackend::installedIconThemes() const {
  const QString home = QDir::homePath();
  const QStringList roots = {
      home + QStringLiteral("/.local/share/icons"),
      home + QStringLiteral("/.icons"),
      QStringLiteral("/usr/share/icons"),
  };
  QStringList found;
  for (const QString& root : roots) {
    const QDir d(root);
    if (!d.exists()) continue;
    for (const QString& name : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      if (name == QLatin1String("default") || name == QLatin1String("hicolor") || name == QLatin1String("locolor")) {
        continue;
      }
      QFile idx(d.filePath(name + QStringLiteral("/index.theme")));
      if (!idx.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
      const QByteArray head = idx.read(4096);
      if (head.contains("Directories=")) found.append(name);
    }
  }
  found.removeDuplicates();
  std::sort(found.begin(), found.end(), [](const QString& a, const QString& b) {
    return QString::compare(a, b, Qt::CaseInsensitive) < 0;
  });
  return found;
}

QStringList SettingsBackend::installedCursorThemes() const {
  const QString home = QDir::homePath();
  const QStringList roots = {
      home + QStringLiteral("/.local/share/icons"),
      home + QStringLiteral("/.icons"),
      QStringLiteral("/usr/share/icons"),
  };
  QStringList found;
  for (const QString& root : roots) {
    const QDir d(root);
    if (!d.exists()) continue;
    for (const QString& name : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      if (name == QLatin1String("default")) continue;
      const QString base = d.filePath(name);
      if (QDir(base + QStringLiteral("/cursors")).exists() ||
          QDir(base + QStringLiteral("/hyprcursors")).exists()) {
        found.append(name);
      }
    }
  }
  found.removeDuplicates();
  std::sort(found.begin(), found.end(), [](const QString& a, const QString& b) {
    return QString::compare(a, b, Qt::CaseInsensitive) < 0;
  });
  return found;
}

QString SettingsBackend::currentSansFont() {
  QString f = getString(QStringLiteral("bar"), QStringLiteral("fontFamily")).trimmed();
  if (f.isEmpty()) f = lerp::kit::Theme::instance().fontFamily();
  return f.isEmpty() ? QStringLiteral("Inter") : f;
}

QString SettingsBackend::currentSerifFont() {
  QString f = getString(QStringLiteral("bar"), QStringLiteral("serifFontFamily")).trimmed();
  if (f.isEmpty()) f = lerp::kit::Theme::instance().serifFontFamily();
  return f.isEmpty() ? QStringLiteral("Noto Serif") : f;
}

QString SettingsBackend::currentMonoFont() {
  QString f = getString(QStringLiteral("bar"), QStringLiteral("monoFontFamily")).trimmed();
  if (f.isEmpty()) f = lerp::kit::Theme::instance().monoFontFamily();
  return f.isEmpty() ? QStringLiteral("JetBrainsMono Nerd Font") : f;
}

QString SettingsBackend::currentIconTheme() {
  QString t = getString(QStringLiteral("bar"), QStringLiteral("iconTheme")).trimmed();
  const QString home = QDir::homePath();
  if (t.isEmpty()) t = readIniKey(home + QStringLiteral("/.config/gtk-4.0/settings.ini"), QStringLiteral("Settings"), QStringLiteral("gtk-icon-theme-name"));
  if (t.isEmpty()) t = readIniKey(home + QStringLiteral("/.config/gtk-3.0/settings.ini"), QStringLiteral("Settings"), QStringLiteral("gtk-icon-theme-name"));
  if (t.isEmpty()) t = qEnvironmentVariable("QS_ICON_THEME").trimmed();
  if (t.isEmpty()) {
    const QStringList avail = installedIconThemes();
    return avail.isEmpty() ? QStringLiteral("hicolor") : avail.first();
  }
  return t;
}

QString SettingsBackend::currentCursorTheme() {
  QString t = getString(QStringLiteral("bar"), QStringLiteral("cursorTheme")).trimmed();
  const QString home = QDir::homePath();
  if (t.isEmpty()) t = readIniKey(home + QStringLiteral("/.config/gtk-4.0/settings.ini"), QStringLiteral("Settings"), QStringLiteral("gtk-cursor-theme-name"));
  if (t.isEmpty()) t = readIniKey(home + QStringLiteral("/.config/gtk-3.0/settings.ini"), QStringLiteral("Settings"), QStringLiteral("gtk-cursor-theme-name"));
  if (t.isEmpty()) t = readIniKey(home + QStringLiteral("/.icons/default/index.theme"), QStringLiteral("Icon Theme"), QStringLiteral("Inherits"));
  if (t.isEmpty()) t = qEnvironmentVariable("HYPRCURSOR_THEME").trimmed();
  if (t.isEmpty()) t = qEnvironmentVariable("XCURSOR_THEME").trimmed();
  if (t.isEmpty() || t == QLatin1String("default")) {
    const QStringList avail = installedCursorThemes();
    if (!avail.isEmpty()) return avail.first();
    return QStringLiteral("default");
  }
  return t;
}

int SettingsBackend::currentCursorSize() {
  int sz = getInt(QStringLiteral("bar"), QStringLiteral("cursorSize"), 0);
  if (sz < 16 || sz > 96) {
    const QString home = QDir::homePath();
    bool ok = false;
    sz = readIniKey(home + QStringLiteral("/.config/gtk-4.0/settings.ini"), QStringLiteral("Settings"), QStringLiteral("gtk-cursor-theme-size")).toInt(&ok);
    if (!ok || sz < 16 || sz > 96) sz = 24;
  }
  return sz;
}

void SettingsBackend::applyGlobalFonts(const QString& sans, const QString& serif, const QString& mono) {
  const QString sSans = sans.trimmed();
  const QString sSerif = serif.trimmed();
  const QString sMono = mono.trimmed();
  if (sSans.isEmpty() || sSerif.isEmpty() || sMono.isEmpty()) return;

  QVariantMap p;
  p.insert(QStringLiteral("fontFamily"), sSans);
  p.insert(QStringLiteral("serifFontFamily"), sSerif);
  p.insert(QStringLiteral("monoFontFamily"), sMono);
  patch(QStringLiteral("bar"), p);

  lerp::kit::Theme::instance().setFontFamily(sSans);
  lerp::kit::Theme::instance().setSerifFontFamily(sSerif);
  lerp::kit::Theme::instance().setMonoFontFamily(sMono);

  // Apply Fontconfig, GTK3/4, and GSettings off the GUI thread (serialized via configIoMutex).
  const QString home = QDir::homePath();
  std::thread([home, sSans, sSerif, sMono]() {
    QString gtkFontVal;
    {
      std::lock_guard<std::mutex> lk(configIoMutex());
      writeFontconfigDefaultsUnlocked(sSans, sSerif, sMono);

      const QString gtk3 = home + QStringLiteral("/.config/gtk-3.0/settings.ini");
      const QString gtk4 = home + QStringLiteral("/.config/gtk-4.0/settings.ini");
      const QString gtkSz = extractGtkFontSize(readIniKeyUnlocked(gtk4, QStringLiteral("Settings"), QStringLiteral("gtk-font-name")), QStringLiteral("10"));
      gtkFontVal = sSans + QLatin1Char(' ') + gtkSz;
      updateIniKeysUnlocked(gtk3, QStringLiteral("Settings"), {{QStringLiteral("gtk-font-name"), gtkFontVal}});
      updateIniKeysUnlocked(gtk4, QStringLiteral("Settings"), {{QStringLiteral("gtk-font-name"), gtkFontVal}});
    }

    runDetachedTool(QStringLiteral("gsettings"), {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("font-name"), gtkFontVal});
    runDetachedTool(QStringLiteral("gsettings"), {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("document-font-name"), sSerif + QStringLiteral(" 11")});
    runDetachedTool(QStringLiteral("gsettings"), {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("monospace-font-name"), sMono + QStringLiteral(" 10")});
  }).detach();

  // Live-update Hyprlerp titlebar font if running.
  hyprCommand(QStringLiteral("keyword plugin:lerp_titlebar:font_family %1").arg(sSans));
}

void SettingsBackend::applyGlobalIconTheme(const QString& theme) {
  const QString t = theme.trimmed();
  if (t.isEmpty()) return;

  set(QStringLiteral("bar"), QStringLiteral("iconTheme"), t);
  lerp::kit::Theme::instance().setIconTheme(t);

  const QString home = QDir::homePath();
  std::thread([home, t]() {
    {
      std::lock_guard<std::mutex> lk(configIoMutex());
      updateIniKeysUnlocked(home + QStringLiteral("/.config/gtk-3.0/settings.ini"), QStringLiteral("Settings"),
                            {{QStringLiteral("gtk-icon-theme-name"), t}});
      updateIniKeysUnlocked(home + QStringLiteral("/.config/gtk-4.0/settings.ini"), QStringLiteral("Settings"),
                            {{QStringLiteral("gtk-icon-theme-name"), t}});
      updateIniKeysUnlocked(home + QStringLiteral("/.config/kdeglobals"), QStringLiteral("Icons"),
                            {{QStringLiteral("Theme"), t}});
      if (QFileInfo::exists(home + QStringLiteral("/.config/qt6ct/qt6ct.conf"))) {
        updateIniKeysUnlocked(home + QStringLiteral("/.config/qt6ct/qt6ct.conf"), QStringLiteral("Appearance"),
                              {{QStringLiteral("icon_theme"), t}});
      }
    }
    runDetachedTool(QStringLiteral("gsettings"), {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("icon-theme"), t});
    runDetachedTool(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("set-environment"), QStringLiteral("QS_ICON_THEME=") + t});
    runDetachedTool(QStringLiteral("dbus-update-activation-environment"), {QStringLiteral("--systemd"), QStringLiteral("QS_ICON_THEME=") + t});
  }).detach();
}

void SettingsBackend::applyGlobalCursor(const QString& theme, int size) {
  const QString t = theme.trimmed();
  const int sz = std::clamp(size, 16, 96);
  if (t.isEmpty()) return;

  QVariantMap p;
  p.insert(QStringLiteral("cursorTheme"), t);
  p.insert(QStringLiteral("cursorSize"), sz);
  patch(QStringLiteral("bar"), p);

  // Instant live Wayland compositor cursor update!
  hyprCommand(QStringLiteral("setcursor %1 %2").arg(t).arg(sz));

  const QString home = QDir::homePath();
  const QString szStr = QString::number(sz);
  std::thread([home, t, szStr]() {
    {
      std::lock_guard<std::mutex> lk(configIoMutex());
      updateIniKeysUnlocked(home + QStringLiteral("/.config/gtk-3.0/settings.ini"), QStringLiteral("Settings"), {
          {QStringLiteral("gtk-cursor-theme-name"), t},
          {QStringLiteral("gtk-cursor-theme-size"), szStr},
      });
      updateIniKeysUnlocked(home + QStringLiteral("/.config/gtk-4.0/settings.ini"), QStringLiteral("Settings"), {
          {QStringLiteral("gtk-cursor-theme-name"), t},
          {QStringLiteral("gtk-cursor-theme-size"), szStr},
      });
      updateIniKeysUnlocked(home + QStringLiteral("/.icons/default/index.theme"), QStringLiteral("Icon Theme"),
                            {{QStringLiteral("Inherits"), t}});
      updateIniKeysUnlocked(home + QStringLiteral("/.local/share/icons/default/index.theme"), QStringLiteral("Icon Theme"),
                            {{QStringLiteral("Inherits"), t}});
    }

    runDetachedTool(QStringLiteral("gsettings"), {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("cursor-theme"), t});
    runDetachedTool(QStringLiteral("gsettings"), {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), QStringLiteral("cursor-size"), szStr});
    runDetachedTool(QStringLiteral("systemctl"), {
        QStringLiteral("--user"), QStringLiteral("set-environment"),
        QStringLiteral("XCURSOR_THEME=") + t,
        QStringLiteral("HYPRCURSOR_THEME=") + t,
        QStringLiteral("HYPRCURSOR_SIZE=") + szStr,
    });
    runDetachedTool(QStringLiteral("dbus-update-activation-environment"), {
        QStringLiteral("--systemd"),
        QStringLiteral("XCURSOR_THEME=") + t,
        QStringLiteral("HYPRCURSOR_THEME=") + t,
        QStringLiteral("HYPRCURSOR_SIZE=") + szStr,
    });
  }).detach();
}

} // namespace lerp::settings
