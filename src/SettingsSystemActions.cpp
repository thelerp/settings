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
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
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

std::mutex& audioBridgeMutex() {
  static std::mutex mu;
  return mu;
}

std::mutex& a11yBridgeMutex() {
  static std::mutex mu;
  return mu;
}

QString readIniKey(const QString& path, const QString& section, const QString& key) {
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

QString quoteShellArg(const QString& arg) {
  const bool needs = arg.isEmpty() || std::any_of(arg.cbegin(), arg.cend(), [](QChar c) {
    return c.isSpace() || c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('\\');
  });
  if (!needs) return arg;
  QString out(QLatin1Char('"'));
  for (const QChar c : arg) {
    if (c == QLatin1Char('"') || c == QLatin1Char('\\')) out.append(QLatin1Char('\\'));
    out.append(c);
  }
  return out + QLatin1Char('"');
}

} // namespace

// lerp-shell IPC helpers
QString SettingsBackend::shellSocketPath() {
  if (const QString p = qEnvironmentVariable("LERP_SHELL_SOCKET").trimmed(); !p.isEmpty()) return p;
  const QString rt = qEnvironmentVariable("XDG_RUNTIME_DIR").trimmed();
  return rt.isEmpty() ? QStringLiteral("/tmp/lerp-shell.sock") : rt + QStringLiteral("/lerp-shell.sock");
}

void SettingsBackend::shellIpcAsync(
    QObject* scope, const QStringList& args,
    std::function<void(ShellIpcStatus status, const QString& data)> cb) {
  auto* sock = new QLocalSocket(scope);
  auto* timer = new QTimer(sock);
  timer->setSingleShot(true);
  timer->setInterval(2500);
  auto buf = std::make_shared<QByteArray>();
  auto done = std::make_shared<bool>(false);
  auto connected = std::make_shared<bool>(false);
  auto wrote = std::make_shared<bool>(false);

  QStringList quoted;
  quoted.reserve(args.size());
  for (const QString& a : args) quoted.push_back(quoteShellArg(a));
  const QByteArray wire = quoted.join(QLatin1Char(' ')).toUtf8() + '\n';

  auto finish = [sock, timer, done, cb = std::move(cb)](ShellIpcStatus st, const QString& data) mutable {
    if (*done) return;
    *done = true;
    timer->stop();
    sock->abort();
    sock->deleteLater();
    if (cb) cb(st, data);
  };
  auto tryParse = [buf, finish](bool eof) mutable {
    const qsizetype nl = buf->indexOf('\n');
    if (nl < 0 && (!eof || buf->isEmpty())) return false;
    const QString line = QString::fromUtf8(nl >= 0 ? buf->left(nl) : *buf).trimmed();
    if (line == QLatin1String("OK")) finish(ShellIpcStatus::Ok, {});
    else if (line.startsWith(QLatin1String("OK "))) finish(ShellIpcStatus::Ok, line.sliced(3));
    else if (line.startsWith(QLatin1String("ERR "))) finish(ShellIpcStatus::Rejected, line.sliced(4));
    else finish(ShellIpcStatus::Ambiguous, QStringLiteral("malformed shell reply"));
    return true;
  };

  QObject::connect(timer, &QTimer::timeout, sock, [connected, wrote, finish]() mutable {
    const ShellIpcStatus st = (*connected || *wrote) ? ShellIpcStatus::Ambiguous : ShellIpcStatus::Unavailable;
    finish(st, QStringLiteral("shell IPC timed out"));
  });
  QObject::connect(sock, &QLocalSocket::connected, sock, [sock, wire, connected, wrote]() {
    *connected = true;
    if (sock->write(wire) > 0) *wrote = true;
  });
  QObject::connect(sock, &QLocalSocket::readyRead, sock, [sock, buf, tryParse]() mutable {
    buf->append(sock->readAll());
    tryParse(false);
  });
  auto onEnd = [sock, buf, connected, wrote, tryParse, finish]() mutable {
    buf->append(sock->readAll());
    if (!tryParse(true)) {
      const ShellIpcStatus st = (*connected || *wrote) ? ShellIpcStatus::Ambiguous : ShellIpcStatus::Unavailable;
      finish(st, sock->errorString());
    }
  };
  QObject::connect(sock, &QLocalSocket::disconnected, sock, onEnd);
  QObject::connect(sock, &QLocalSocket::errorOccurred, sock,
                   [onEnd](QLocalSocket::LocalSocketError) mutable { onEnd(); });
  timer->start();
  sock->connectToServer(shellSocketPath());
}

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
            lerp::core::BluetoothDeviceInfo d;
            d.available = true;
            d.found = true;
            d.path = objPath.path();
            d.mac = props.value(QStringLiteral("Address")).toString();
            d.name = props.value(QStringLiteral("Alias"), props.value(QStringLiteral("Name"))).toString();
            if (d.name.isEmpty()) d.name = d.mac;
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
        if (auto it = batteryByPath.find(d.path.toStdString()); it != batteryByPath.end()) {
          d.battery = it->second;
        }
      }
      std::sort(next.devices.begin(), next.devices.end(),
                [](const lerp::core::BluetoothDeviceInfo& a, const lerp::core::BluetoothDeviceInfo& b) {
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
  const QString customDir = settings().bar().wallpaperDir.get();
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
  settings().bar().wallpaperPath.set(path);
  m_pendingWallpaper = path;
  pumpWallpaperApply();
}

void SettingsBackend::pumpWallpaperApply() {
  if (m_applyingWallpaper || m_pendingWallpaper.isEmpty()) return;
  const QString path = std::exchange(m_pendingWallpaper, QString{});
  m_applyingWallpaper = true;

  // 1. Primary: native lerp-shell IPC (updates awww/mpvpaper, light/dark pair state,
  //    restorePath, BarGlass, Dock & Overview in sync).
  auto disp = m_disp;
  shellIpcAsync(
      this, {QStringLiteral("wallpaper"), QStringLiteral("set"), path},
      [disp, path](ShellIpcStatus status, const QString& reply) {
        SettingsBackend* self = disp->owner.data();
        if (!self) return;
        if (status == ShellIpcStatus::Ok) {
          self->m_applyingWallpaper = false;
          emit self->toastMessage(QStringLiteral("Wallpaper updated"));
          if (!self->m_pendingWallpaper.isEmpty()) self->pumpWallpaperApply();
          return;
        }
        if (status == ShellIpcStatus::Rejected || status == ShellIpcStatus::Ambiguous) {
          self->m_applyingWallpaper = false;
          const QString msg = (status == ShellIpcStatus::Ambiguous)
              ? QStringLiteral("Wallpaper IPC reply interrupted")
              : (reply.isEmpty() ? QStringLiteral("Could not apply wallpaper") : reply);
          emit self->toastMessage(msg);
          if (!self->m_pendingWallpaper.isEmpty()) self->pumpWallpaperApply();
          return;
        }

        // Shell socket genuinely unavailable: run standalone fallbacks off the GUI thread.
        const QString setwallScript =
            QDir::homePath() + QStringLiteral("/.config/hypr-lerp/scripts/lerp-setwall.sh");
        std::thread([disp, path, setwallScript]() {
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

          // 2. Standalone fallback: Lerp setwall helper script.
          if (QFileInfo(setwallScript).isExecutable()) {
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

          lerp::kit::UiDispatcher<SettingsBackend>::post(disp, [disp, path, applied]() {
            SettingsBackend* inner = disp->owner.data();
            if (!inner) return;
            inner->m_applyingWallpaper = false;
            if (applied) {
              const bool cfgOk = inner->settings().bar().wallpaperPath.set(path);
              const bool stateOk = inner->patchState(QJsonObject{{QStringLiteral("wpRestorePath"), path}});
              if (cfgOk && stateOk)
                emit inner->toastMessage(QStringLiteral("Wallpaper updated"));
            } else {
              emit inner->toastMessage(QStringLiteral("Could not apply wallpaper"));
            }
            if (!inner->m_pendingWallpaper.isEmpty()) {
              inner->pumpWallpaperApply();
            }
          });
        }).detach();
      });
}

void SettingsBackend::setWallpaperAppearance(const QString& mode) {
  if (mode.isEmpty()) return;
  settings().bar().wallpaperAppearance.set(mode);
  shellIpcAsync(this, {QStringLiteral("wallpaper"), QStringLiteral("appearance"), mode}, {});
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
  QString f = settings().appearance().fontFamily.get().trimmed();
  if (f.isEmpty()) f = lerp::kit::Theme::instance().fontFamily();
  return f.isEmpty() ? QStringLiteral("Inter") : f;
}

QString SettingsBackend::currentSerifFont() {
  QString f = settings().appearance().serifFontFamily.get().trimmed();
  if (f.isEmpty()) f = lerp::kit::Theme::instance().serifFontFamily();
  return f.isEmpty() ? QStringLiteral("Noto Serif") : f;
}

QString SettingsBackend::currentMonoFont() {
  QString f = settings().appearance().monoFontFamily.get().trimmed();
  if (f.isEmpty()) f = lerp::kit::Theme::instance().monoFontFamily();
  return f.isEmpty() ? QStringLiteral("JetBrains Mono") : f;
}

QString SettingsBackend::currentIconTheme() {
  QString t = settings().appearance().iconTheme.get().trimmed();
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
  QString t = settings().appearance().cursorTheme.get().trimmed();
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
  int sz = settings().appearance().cursorSize.get();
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
  patch(QStringLiteral("appearance"), p);
}

void SettingsBackend::applyGlobalIconTheme(const QString& theme) {
  const QString t = theme.trimmed();
  if (t.isEmpty()) return;

  settings().appearance().iconTheme.set(t);
}

void SettingsBackend::applyGlobalCursor(const QString& theme, int size) {
  const QString t = theme.trimmed();
  const int sz = std::clamp(size, 16, 96);
  if (t.isEmpty()) return;

  QVariantMap p;
  p.insert(QStringLiteral("cursorTheme"), t);
  p.insert(QStringLiteral("cursorSize"), sz);
  if (!patch(QStringLiteral("appearance"), p)) return;
}

} // namespace lerp::settings
