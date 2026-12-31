#include "SettingsBackend.hpp"
#include "lerp/kit/LerpKit.hpp"

#include <lerp/core/A11yBridge.h>
#include <lerp/core/AccountsBridge.h>
#include <lerp/core/AudioBridge.h>
#include <lerp/core/GSettingsBridge.h>
#include <lerp/core/NetworkBridge.h>
#include <lerp/core/PrintersBridge.h>
#include <lerp/core/SecurityBridge.h>

#include <QClipboard>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextStream>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <pty.h>
#include <set>
#include <signal.h>
#include <string>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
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

bool hasControlChars(const QString& s) {
  for (const QChar c : s) {
    if (c.unicode() < 0x20 || c.unicode() == 0x7f) return true;
  }
  return false;
}

bool isSafeIdentifier(const QString& s) {
  if (s.isEmpty() || s.size() > 128) return false;
  for (const QChar c : s) {
    if (!(c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_') || c == QLatin1Char('.'))) {
      return false;
    }
  }
  return true;
}

QString findSystemExecutable(const QString& name) {
  QString path = QStandardPaths::findExecutable(name);
  if (!path.isEmpty()) return path;
  static const QStringList kSbinDirs = {
      QStringLiteral("/usr/sbin"),
      QStringLiteral("/sbin"),
      QStringLiteral("/usr/local/sbin"),
  };
  return QStandardPaths::findExecutable(name, kSbinDirs);
}

void appendUserScopeArgs(QStringList& args, bool canModifySystem, const QString& userPerm,
                         bool prependSeparator = false) {
  if (!canModifySystem && !userPerm.isEmpty()) {
    if (prependSeparator) args << QStringLiteral("--");
    args << QStringLiteral("connection.permissions") << userPerm;
  }
}

void clearConnection(QMetaObject::Connection& conn) {
  if (conn) {
    QObject::disconnect(conn);
    conn = {};
  }
}

struct ProcessResult {
  bool started = false;
  bool finished = false;
  int exitCode = -1;
  QString stdoutText;
  QString stderrText;

  bool ok() const noexcept { return started && finished && exitCode == 0; }

  QString errorSummary(const QString& fallback) const {
    if (!started) return fallback;
    if (!finished) return QStringLiteral("Operation timed out");
    const QString err = stderrText.trimmed();
    if (!err.isEmpty()) return err;
    const QString out = stdoutText.trimmed();
    if (!out.isEmpty()) return out;
    return fallback;
  }
};

ProcessResult runProcessSync(const QString& program, const QStringList& args, int timeoutMs = 15000,
                             const QByteArray* stdinData = nullptr) {
  ProcessResult res;
  const QString exe = QFileInfo(program).isAbsolute()
      ? (QFileInfo(program).isExecutable() ? program : QString())
      : QStandardPaths::findExecutable(program);
  if (exe.isEmpty()) {
    res.stderrText = QStringLiteral("Command not found: %1").arg(program);
    return res;
  }
  QProcess p;
  p.start(exe, args);
  if (!p.waitForStarted(2000)) {
    res.stderrText = p.errorString();
    return res;
  }
  res.started = true;
  if (stdinData != nullptr) {
    if (!stdinData->isEmpty()) {
      p.write(*stdinData);
      p.waitForBytesWritten(3000);
    }
    p.closeWriteChannel();
  }
  if (!p.waitForFinished(timeoutMs)) {
    p.kill();
    p.waitForFinished(500);
    return res;
  }
  res.finished = true;
  res.exitCode = (p.exitStatus() == QProcess::NormalExit) ? p.exitCode() : -1;
  res.stdoutText = QString::fromUtf8(p.readAllStandardOutput());
  res.stderrText = QString::fromUtf8(p.readAllStandardError());
  return res;
}

bool writeAtomicBytes(const QString& path, const QByteArray& data) {
  QSaveFile save(path);
  if (!save.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  if (save.write(data) != data.size()) {
    save.cancelWriting();
    return false;
  }
  return save.commit();
}

QString extractUuid(const QString& text) {
  static const QRegularExpression kUuidRe(
      QStringLiteral("[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"));
  const QRegularExpressionMatch m = kUuidRe.match(text);
  return m.hasMatch() ? m.captured(0) : QString();
}

void scrubBytes(QByteArray& buf) {
  if (!buf.isEmpty()) {
    ::explicit_bzero(buf.data(), static_cast<std::size_t>(buf.size()));
    buf.clear();
  }
}

void scrubString(QString& s) {
  if (!s.isEmpty()) {
    s.fill(QChar(0));
    s.clear();
  }
}

struct ScopedByteScrubber {
  QByteArray& ref;
  ~ScopedByteScrubber() { scrubBytes(ref); }
};

struct ScopedStringScrubber {
  QString& ref;
  ~ScopedStringScrubber() { scrubString(ref); }
};

bool writeAllPty(int fd, const QByteArray& data) {
  qsizetype offset = 0;
  QElapsedTimer timer;
  timer.start();
  while (offset < data.size()) {
    const ssize_t n = ::write(fd, data.constData() + offset, static_cast<std::size_t>(data.size() - offset));
    if (n > 0) {
      offset += static_cast<qsizetype>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && errno == EAGAIN) {
      if (timer.elapsed() >= 2000) return false;
      struct pollfd pfd{};
      pfd.fd = fd;
      pfd.events = POLLOUT;
      if (::poll(&pfd, 1, 200) < 0 && errno != EINTR) return false;
      continue;
    }
    return false;
  }
  return true;
}

bool runPasswdViaPty(const QString& currentPw, const QString& newPw, QString& errOut) {
  QString passwdExe = QStringLiteral("/usr/bin/passwd");
  if (!QFileInfo(passwdExe).isExecutable()) {
    passwdExe = QStandardPaths::findExecutable(QStringLiteral("passwd"));
  }
  if (passwdExe.isEmpty()) {
    errOut = QStringLiteral("passwd command is not available");
    return false;
  }

  QByteArray curLine = currentPw.toUtf8();
  curLine.append('\n');
  ScopedByteScrubber curGuard{curLine};

  QByteArray newLine = newPw.toUtf8();
  newLine.append('\n');
  ScopedByteScrubber newGuard{newLine};

  const QByteArray exeNative = QFile::encodeName(passwdExe);

  int masterFd = -1;
  const pid_t pid = ::forkpty(&masterFd, nullptr, nullptr, nullptr);
  if (pid < 0) {
    errOut = QStringLiteral("Could not allocate terminal for password change");
    return false;
  }
  if (pid == 0) {
    char arg0[] = "passwd";
    char* argv[] = {arg0, nullptr};
    char envLc[] = "LC_ALL=C";
    char envLang[] = "LANG=C";
    char envTerm[] = "TERM=dumb";
    char envPath[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin";
    char* envp[] = {envLc, envLang, envTerm, envPath, nullptr};
    ::execve(exeNative.constData(), argv, envp);
    ::_exit(127);
  }

  const int flags = ::fcntl(masterFd, F_GETFL, 0);
  if (flags >= 0) ::fcntl(masterFd, F_SETFL, flags | O_NONBLOCK);
  const int fdFlags = ::fcntl(masterFd, F_GETFD, 0);
  if (fdFlags >= 0) ::fcntl(masterFd, F_SETFD, fdFlags | FD_CLOEXEC);

  enum class Stage { WaitCurrent, WaitNew, WaitRetype, Done };
  Stage stage = Stage::WaitCurrent;

  QElapsedTimer deadline;
  deadline.start();
  constexpr qint64 kTimeoutMs = 15000;

  QString transcript;
  QString window;
  bool aborted = false;
  bool reaped = false;
  int status = 0;

  while (deadline.elapsed() < kTimeoutMs) {
    struct pollfd pfd{};
    pfd.fd = masterFd;
    pfd.events = POLLIN;
    const int remMs = static_cast<int>(std::max<qint64>(1, kTimeoutMs - deadline.elapsed()));
    const int pr = ::poll(&pfd, 1, std::min(remMs, 250));
    if (pr < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (pr == 0) {
      if (::waitpid(pid, &status, WNOHANG) == pid) {
        reaped = true;
        break;
      }
      continue;
    }

    bool eof = false;
    if (pfd.revents & POLLIN) {
      char buf[512];
      while (true) {
        const ssize_t n = ::read(masterFd, buf, sizeof(buf));
        if (n > 0) {
          const QString chunk = QString::fromUtf8(buf, static_cast<qsizetype>(n));
          transcript.append(chunk);
          window.append(chunk);
          continue;
        }
        if (n == 0 || (n < 0 && errno == EIO)) {
          eof = true;
          break;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
      }

      const QString lower = window.toLower();
      if (stage == Stage::WaitCurrent) {
        if (lower.contains(QLatin1String("current")) && lower.contains(QLatin1String("password")) &&
            lower.contains(QLatin1Char(':'))) {
          if (!writeAllPty(masterFd, curLine)) {
            aborted = true;
            break;
          }
          window.clear();
          stage = Stage::WaitNew;
        }
      } else if (stage == Stage::WaitNew) {
        if ((lower.contains(QLatin1String("new password")) || lower.contains(QLatin1String("enter new"))) &&
            lower.contains(QLatin1Char(':')) && !lower.contains(QLatin1String("retype"))) {
          if (!writeAllPty(masterFd, newLine)) {
            aborted = true;
            break;
          }
          window.clear();
          stage = Stage::WaitRetype;
        } else if (lower.contains(QLatin1String("current")) && lower.contains(QLatin1String("password")) &&
                   lower.contains(QLatin1Char(':'))) {
          aborted = true;
          break;
        }
      } else if (stage == Stage::WaitRetype) {
        if ((lower.contains(QLatin1String("retype")) || lower.contains(QLatin1String("confirm")) ||
             lower.contains(QLatin1String("again"))) &&
            lower.contains(QLatin1Char(':'))) {
          if (!writeAllPty(masterFd, newLine)) {
            aborted = true;
            break;
          }
          window.clear();
          stage = Stage::Done;
        } else if (lower.contains(QLatin1String("new password:"))) {
          aborted = true;
          break;
        }
      } else if (stage == Stage::Done) {
        if (lower.contains(QLatin1String("new password:")) ||
            lower.contains(QLatin1String("retype new password:"))) {
          aborted = true;
          break;
        }
      }
    }

    if (eof || (pfd.revents & (POLLHUP | POLLERR)) != 0) break;
  }

  ::close(masterFd);

  if (!reaped) {
    if (aborted || deadline.elapsed() >= kTimeoutMs) {
      ::kill(pid, SIGTERM);
    }
    QElapsedTimer reapTimer;
    reapTimer.start();
    while (reapTimer.elapsed() < 1500) {
      const pid_t r = ::waitpid(pid, &status, WNOHANG);
      if (r == pid) {
        reaped = true;
        break;
      }
      if (r < 0 && errno != EINTR) break;
      QThread::msleep(30);
    }
    if (!reaped) {
      ::kill(pid, SIGKILL);
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
  }

  if (!aborted && WIFEXITED(status) && WEXITSTATUS(status) == 0 && stage == Stage::Done) {
    return true;
  }

  QString reason;
  const QStringList lines = transcript.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
  for (const QString& raw : lines) {
    const QString line = raw.trimmed();
    const QString low = line.toLower();
    if (line.isEmpty() || low.startsWith(QLatin1String("changing password")) ||
        low.startsWith(QLatin1String("current password")) ||
        low.startsWith(QLatin1String("(current) unix password")) ||
        low.startsWith(QLatin1String("new password")) ||
        low.startsWith(QLatin1String("retype new password"))) {
      continue;
    }
    reason = line;
  }
  errOut = reason.isEmpty()
      ? QStringLiteral("Current password is incorrect or new password was rejected")
      : reason;
  return false;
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
    if (sock->isOpen()) buf->append(sock->readAll());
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
  const bool allowBoost = settings().system().overamplification.get();
  const int maxPct = allowBoost ? 150 : 100;
  m_pendingOutVol = std::clamp(pct, 0, maxPct);
  if (!m_outVolTimer) {
    m_outVolTimer = new QTimer(this);
    m_outVolTimer->setSingleShot(true);
    m_outVolTimer->setInterval(45);
    connect(m_outVolTimer, &QTimer::timeout, this, [this]() {
      if (m_pendingOutVol < 0) return;
      const int v = std::exchange(m_pendingOutVol, -1);
      QStringList args = {QStringLiteral("set-volume")};
      if (v > 100) {
        args << QStringLiteral("-l") << QStringLiteral("1.5");
      }
      args << QStringLiteral("@DEFAULT_AUDIO_SINK@")
           << (QString::number(v) + QLatin1Char('%'));
      QProcess::startDetached(QStringLiteral("wpctl"), args);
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
  const QString cleanNode = nodeName.trimmed();
  if (cleanNode.isEmpty() || cleanNode.startsWith(QLatin1Char('-')) ||
      !AudioBridge::isValidPulseSinkName(cleanNode)) {
    return;
  }
  QProcess::startDetached(QStringLiteral("pactl"),
                          {isSource ? QStringLiteral("set-default-source") : QStringLiteral("set-default-sink"),
                           cleanNode});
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
      QThreadPool::globalInstance()->start([disp, b]() {
        std::lock_guard<std::mutex> lk(audioBridgeMutex());
        if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
        AudioBridge tmp;
        tmp.setSinkBalance(b);
      });
    });
  }
  if (!m_balanceTimer->isActive()) m_balanceTimer->start();
}

void SettingsBackend::setMonoAudioAsync(bool enabled) {
  auto disp = m_disp;
  QThreadPool::globalInstance()->start([disp, enabled]() {
    std::lock_guard<std::mutex> lk(audioBridgeMutex());
    if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
    AudioBridge tmp;
    tmp.setMonoAudio(enabled);
  });
}

void SettingsBackend::setAppStreamVolumeAsync(quint32 index, bool isInput, int pct) {
  const bool allowBoost = !isInput && settings().system().overamplification.get();
  const int maxPct = allowBoost ? 150 : 100;
  const double vol = static_cast<double>(std::clamp(pct, 0, maxPct)) / 100.0;
  const quint64 key = (static_cast<quint64>(index) << 1) | (isInput ? 1ULL : 0ULL);
  m_pendingAppStreamVols.insert(key, vol);
  if (!m_appStreamVolTimer) {
    m_appStreamVolTimer = new QTimer(this);
    m_appStreamVolTimer->setSingleShot(true);
    m_appStreamVolTimer->setInterval(45);
    connect(m_appStreamVolTimer, &QTimer::timeout, this, [this]() {
      if (m_pendingAppStreamVols.isEmpty()) return;
      auto pending = std::exchange(m_pendingAppStreamVols, {});
      auto disp = m_disp;
      QThreadPool::globalInstance()->start([disp, pending = std::move(pending)]() {
        std::lock_guard<std::mutex> lk(audioBridgeMutex());
        if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
        AudioBridge tmp;
        for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
          const quint32 streamIdx = static_cast<quint32>(it.key() >> 1);
          const bool streamInput = (it.key() & 1ULL) != 0ULL;
          tmp.setAppStreamVolume(streamIdx, streamInput, it.value());
        }
      });
    });
  }
  if (!m_appStreamVolTimer->isActive()) m_appStreamVolTimer->start();
}

void SettingsBackend::setAppStreamMutedAsync(quint32 index, bool isInput, bool muted) {
  auto disp = m_disp;
  QThreadPool::globalInstance()->start([disp, index, isInput, muted]() {
    std::lock_guard<std::mutex> lk(audioBridgeMutex());
    if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
    AudioBridge tmp;
    tmp.setAppStreamMuted(index, isInput, muted);
  });
}

void SettingsBackend::playTestSound(const QString& channel) {
  audio()->playTestSound(channel);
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
      QThreadPool::globalInstance()->start([disp, z]() {
        std::lock_guard<std::mutex> lk(a11yBridgeMutex());
        if (!disp || !disp->alive.load(std::memory_order_acquire)) return;
        A11yBridge tmp;
        tmp.setZoom(z);
      });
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

  runAsync(
      [dirs = std::move(dirs), wpDir, fallbackPics]() mutable {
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
        return out;
      },
      [](SettingsBackend* self, std::vector<WallpaperItem> out) {
        bool same = (self->m_wallpapers.size() == out.size());
        for (std::size_t i = 0; same && i < out.size(); ++i) {
          if (self->m_wallpapers[i].path != out[i].path) same = false;
        }
        if (same) return;
        self->m_wallpapers = std::move(out);
        emit self->wallpapersReady();
      });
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

  // Prefer lerp-shell IPC so wallpaper state, light/dark pairs, and shell chrome stay in sync.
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

        // Shell socket unavailable: run standalone fallbacks off the GUI thread.
        const QString setwallScript =
            QDir::homePath() + QStringLiteral("/.config/hypr-lerp/scripts/lerp-setwall.sh");
        self->runAsync(
            [path, setwallScript]() {
              bool applied = false;

              if (QFileInfo(setwallScript).isExecutable()) {
                applied = runProcessSync(setwallScript, {path}, 8000).ok();
              }

              // Direct daemon fallbacks: awww -> swww -> hyprpaper.
              if (!applied) {
                const QString awwwExe = QStandardPaths::findExecutable(QStringLiteral("awww"));
                if (!awwwExe.isEmpty()) {
                  if (!runProcessSync(awwwExe, {QStringLiteral("query")}, 1500).ok()) {
                    const QString daemonExe = QStandardPaths::findExecutable(QStringLiteral("awww-daemon"));
                    if (!daemonExe.isEmpty()) {
                      QProcess::startDetached(daemonExe, {});
                      for (int i = 0; i < 12; ++i) {
                        QThread::msleep(200);
                        if (runProcessSync(awwwExe, {QStringLiteral("query")}, 1000).ok()) break;
                      }
                    }
                  }
                  applied = runProcessSync(
                                awwwExe,
                                {QStringLiteral("img"), path, QStringLiteral("--transition-type"),
                                 QStringLiteral("fade"), QStringLiteral("--transition-duration"),
                                 QStringLiteral("0.7")},
                                6000)
                                .ok();
                }
              }
              if (!applied) {
                const QString swwwExe = QStandardPaths::findExecutable(QStringLiteral("swww"));
                if (!swwwExe.isEmpty()) {
                  applied = runProcessSync(
                                swwwExe,
                                {QStringLiteral("img"), path, QStringLiteral("--transition-type"),
                                 QStringLiteral("fade"), QStringLiteral("--transition-duration"),
                                 QStringLiteral("0.7")},
                                6000)
                                .ok();
                }
              }
              if (!applied) {
                const QString hyprctlExe = QStandardPaths::findExecutable(QStringLiteral("hyprctl"));
                if (!hyprctlExe.isEmpty()) {
                  runProcessSync(hyprctlExe, {QStringLiteral("hyprpaper"), QStringLiteral("preload"), path}, 3000);
                  applied = runProcessSync(
                                hyprctlExe,
                                {QStringLiteral("hyprpaper"), QStringLiteral("wallpaper"),
                                 QStringLiteral(",") + path},
                                3000)
                                .ok();
                }
              }
              return applied;
            },
            [path](SettingsBackend* inner, bool applied) {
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
  runAsync(
      [awwwExe]() -> QString {
        const ProcessResult res = runProcessSync(awwwExe, {QStringLiteral("query")}, 2000);
        if (!res.ok()) return {};
        const QStringList lines = res.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString& line : lines) {
          const int idx = line.indexOf(QStringLiteral("image: "));
          if (idx >= 0) {
            const QString wp = line.mid(idx + 7).trimmed();
            if (!wp.isEmpty() && QFileInfo::exists(wp)) return wp;
          }
        }
        return {};
      },
      [](SettingsBackend* self, const QString& wp) {
        if (!wp.isEmpty()) emit self->activeDesktopWallpaperReady(wp);
      });
}

// External DDC/CI Monitor Brightness
bool SettingsBackend::ddcAvailable() const {
  static const bool s_hasDdc = !QStandardPaths::findExecutable(QStringLiteral("ddcutil")).isEmpty();
  return s_hasDdc;
}

void SettingsBackend::refreshDdcBrightness() {
  if (!ddcAvailable() || m_ddcProbeStarted) return;
  m_ddcProbeStarted = true;
  runAsync(
      []() -> int {
        const ProcessResult res = runProcessSync(
            QStringLiteral("ddcutil"),
            {QStringLiteral("--terse"), QStringLiteral("getvcp"), QStringLiteral("10")},
            3500);
        if (!res.ok()) return -1;
        const QStringList parts = res.stdoutText.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (parts.size() >= 5) {
          bool ok1 = false, ok2 = false;
          const int cur = parts[3].toInt(&ok1);
          const int maxV = parts[4].toInt(&ok2);
          if (ok1 && ok2 && maxV > 0) {
            return std::clamp(static_cast<int>(std::lround(100.0 * cur / maxV)), 5, 100);
          }
        }
        return -1;
      },
      [](SettingsBackend* self, int pct) {
        if (pct >= 0) {
          self->m_ddcPercent = pct;
          emit self->ddcBrightnessReady(pct);
        } else {
          self->m_ddcProbeStarted = false;
        }
      });
}

void SettingsBackend::pumpDdcWrite() {
  if (m_ddcWriting || m_pendingDdcPct < 0) return;
  const int pct = std::exchange(m_pendingDdcPct, -1);
  m_ddcWriting = true;
  runAsync(
      [pct]() {
        runProcessSync(
            QStringLiteral("ddcutil"),
            {QStringLiteral("--noverify"), QStringLiteral("setvcp"), QStringLiteral("10"), QString::number(pct)},
            4000);
      },
      [](SettingsBackend* self) {
        self->m_ddcWriting = false;
        self->pumpDdcWrite();
      });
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

namespace {

QString xdgDataHome() {
  const QString env = qEnvironmentVariable("XDG_DATA_HOME").trimmed();
  return env.isEmpty() ? (QDir::homePath() + QStringLiteral("/.local/share")) : env;
}

QString xdgCacheHome() {
  const QString env = qEnvironmentVariable("XDG_CACHE_HOME").trimmed();
  return env.isEmpty() ? (QDir::homePath() + QStringLiteral("/.cache")) : env;
}

QString autostartDirPath() {
  return SettingsBackend::xdgConfigHome() + QStringLiteral("/autostart");
}

struct DesktopEntryRaw {
  QString type;
  QString name;
  QString comment;
  QString icon;
  QString exec;
  QStringList categories;
  QStringList mimeTypes;
  bool noDisplay = false;
  bool hidden = false;
  bool hasGnomeAutostart = false;
  bool gnomeAutostartEnabled = true;
};

bool parseDesktopFile(const QString& path, DesktopEntryRaw& out) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  QTextStream in(&f);
  bool inDesktopEntry = false;
  bool foundSection = false;
  while (!in.atEnd()) {
    const QString line = in.readLine().trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      inDesktopEntry = (line == QLatin1String("[Desktop Entry]"));
      if (inDesktopEntry) foundSection = true;
      continue;
    }
    if (!inDesktopEntry) continue;
    const int eq = line.indexOf(QLatin1Char('='));
    if (eq <= 0) continue;
    const QString key = line.left(eq).trimmed();
    const QString val = line.mid(eq + 1).trimmed();
    if (key == QLatin1String("Type")) out.type = val;
    else if (key == QLatin1String("Name")) out.name = val;
    else if (key == QLatin1String("Comment")) out.comment = val;
    else if (key == QLatin1String("Icon")) out.icon = val;
    else if (key == QLatin1String("Exec")) out.exec = val;
    else if (key == QLatin1String("Categories")) out.categories = val.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    else if (key == QLatin1String("MimeType")) out.mimeTypes = val.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    else if (key == QLatin1String("NoDisplay")) out.noDisplay = (val.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
    else if (key == QLatin1String("Hidden")) out.hidden = (val.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
    else if (key == QLatin1String("X-GNOME-Autostart-enabled")) {
      out.hasGnomeAutostart = true;
      out.gnomeAutostartEnabled = (val.compare(QLatin1String("false"), Qt::CaseInsensitive) != 0);
    }
  }
  return foundSection;
}

QStringList mimeTypesForCategory(const QString& category) {
  const QString c = category.trimmed().toLower();
  if (c == QLatin1String("web")) {
    return {
        QStringLiteral("x-scheme-handler/http"),
        QStringLiteral("x-scheme-handler/https"),
        QStringLiteral("text/html"),
        QStringLiteral("application/xhtml+xml"),
    };
  }
  if (c == QLatin1String("mail")) {
    return {
        QStringLiteral("x-scheme-handler/mailto"),
        QStringLiteral("message/rfc822"),
    };
  }
  if (c == QLatin1String("calendar")) {
    return {
        QStringLiteral("text/calendar"),
        QStringLiteral("application/ics"),
    };
  }
  if (c == QLatin1String("music")) {
    return {
        QStringLiteral("audio/mpeg"),
        QStringLiteral("audio/flac"),
        QStringLiteral("audio/ogg"),
        QStringLiteral("audio/mp4"),
        QStringLiteral("audio/wav"),
        QStringLiteral("audio/x-vorbis+ogg"),
    };
  }
  if (c == QLatin1String("video")) {
    return {
        QStringLiteral("video/mp4"),
        QStringLiteral("video/x-matroska"),
        QStringLiteral("video/webm"),
        QStringLiteral("video/mpeg"),
        QStringLiteral("video/quicktime"),
    };
  }
  if (c == QLatin1String("photos")) {
    return {
        QStringLiteral("image/jpeg"),
        QStringLiteral("image/png"),
        QStringLiteral("image/webp"),
        QStringLiteral("image/gif"),
        QStringLiteral("image/svg+xml"),
    };
  }
  if (c == QLatin1String("files")) {
    return {QStringLiteral("inode/directory")};
  }
  if (c == QLatin1String("terminal")) {
    return {QStringLiteral("x-scheme-handler/terminal")};
  }
  return {};
}

QString readMimeDefaultFromList(const QString& listPath, const QString& mime) {
  const QString val = readIniKey(listPath, QStringLiteral("Default Applications"), mime);
  if (val.isEmpty()) return {};
  const QStringList parts = val.split(QLatin1Char(';'), Qt::SkipEmptyParts);
  return parts.isEmpty() ? QString() : parts.first().trimmed();
}

QString rewriteDesktopAutostartFlags(const QString& content, bool enabled) {
  const QString hiddenLine = QStringLiteral("Hidden=%1").arg(enabled ? QStringLiteral("false") : QStringLiteral("true"));
  const QString gnomeLine =
      QStringLiteral("X-GNOME-Autostart-enabled=%1").arg(enabled ? QStringLiteral("true") : QStringLiteral("false"));

  QStringList lines = content.split(QLatin1Char('\n'));
  bool inDesktopEntry = false;
  bool seenDesktopEntry = false;
  bool wroteHidden = false;
  bool wroteGnome = false;
  QStringList out;
  out.reserve(lines.size() + 3);

  auto flushMissing = [&]() {
    if (!wroteHidden) {
      out.append(hiddenLine);
      wroteHidden = true;
    }
    if (!wroteGnome) {
      out.append(gnomeLine);
      wroteGnome = true;
    }
  };

  for (const QString& rawLine : lines) {
    const QString trimmed = rawLine.trimmed();
    if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))) {
      if (inDesktopEntry) flushMissing();
      inDesktopEntry = (trimmed == QLatin1String("[Desktop Entry]"));
      if (inDesktopEntry) seenDesktopEntry = true;
      out.append(rawLine);
      continue;
    }
    if (inDesktopEntry) {
      const int eq = trimmed.indexOf(QLatin1Char('='));
      if (eq > 0) {
        const QString key = trimmed.left(eq).trimmed();
        if (key == QLatin1String("Hidden")) {
          if (!wroteHidden) {
            out.append(hiddenLine);
            wroteHidden = true;
          }
          continue;
        }
        if (key == QLatin1String("X-GNOME-Autostart-enabled")) {
          if (!wroteGnome) {
            out.append(gnomeLine);
            wroteGnome = true;
          }
          continue;
        }
      }
    }
    out.append(rawLine);
  }
  if (inDesktopEntry) {
    flushMissing();
  } else if (!seenDesktopEntry) {
    out.prepend(gnomeLine);
    out.prepend(hiddenLine);
    out.prepend(QStringLiteral("[Desktop Entry]"));
  }
  return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

bool isPathInsideDirectory(const QString& filePath, const QString& dirPath) {
  if (filePath.isEmpty() || dirPath.isEmpty()) return false;
  const QFileInfo dirInfo(dirPath);
  const QString canonDir = dirInfo.canonicalFilePath();
  if (canonDir.isEmpty()) return false;

  const QFileInfo fi(filePath);
  const QString parentCanon = QFileInfo(fi.absolutePath()).canonicalFilePath();
  if (parentCanon.isEmpty()) return false;
  if (parentCanon != canonDir && !parentCanon.startsWith(canonDir + QLatin1Char('/'))) return false;
  const QString name = fi.fileName();
  return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..");
}

qint64 directorySizeNoFollow(const QString& path) {
  QFileInfo rootFi(path);
  if (rootFi.isSymLink() || !rootFi.isDir()) {
    return rootFi.isSymLink() ? 0 : rootFi.size();
  }
  qint64 total = 0;
  QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    it.next();
    const QFileInfo fi = it.fileInfo();
    if (!fi.isSymLink()) total += fi.size();
  }
  return total;
}

bool clearDirectoryEntries(const QString& dirPath, int* removedOut = nullptr) {
  QDir dir(dirPath);
  if (!dir.exists()) return true;
  bool allOk = true;
  const QFileInfoList entries =
      dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
  for (const QFileInfo& fi : entries) {
    bool ok = false;
    if (fi.isSymLink() || !fi.isDir()) {
      ok = QFile::remove(fi.absoluteFilePath());
      if (ok && removedOut) ++(*removedOut);
    } else {
      QDir sub(fi.absoluteFilePath());
      if (removedOut) {
        QDirIterator it(fi.absoluteFilePath(), QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
          it.next();
          ++(*removedOut);
        }
      }
      ok = sub.removeRecursively();
    }
    if (!ok) allOk = false;
  }
  return allOk;
}

QString readDmiFile(const QString& fileName) {
  QFile f(QStringLiteral("/sys/devices/virtual/dmi/id/") + fileName);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  const QString raw = QString::fromUtf8(f.read(256)).trimmed();
  if (raw.isEmpty()) return {};
  static const QStringList kJunk = {
      QStringLiteral("to be filled by o.e.m."),
      QStringLiteral("default string"),
      QStringLiteral("system product name"),
      QStringLiteral("system manufacturer"),
      QStringLiteral("base board product name"),
      QStringLiteral("not applicable"),
      QStringLiteral("not specified"),
      QStringLiteral("none"),
      QStringLiteral("unknown"),
      QStringLiteral("o.e.m."),
      QStringLiteral("tbd"),
      QStringLiteral("n/a"),
      QStringLiteral("invalid"),
  };
  const QString lower = raw.toLower();
  for (const QString& junk : kJunk) {
    if (lower == junk) return {};
  }
  return raw;
}

QString friendlyPrinterNameFromUri(const QString& uri) {
  const QUrl url(uri);
  if (url.isValid() && !url.host().isEmpty()) {
    QString host = url.host();
    QString path = url.path();
    if (!path.isEmpty() && path != QLatin1String("/")) {
      const QString tail = QUrl::fromPercentEncoding(path.section(QLatin1Char('/'), -1).toUtf8()).trimmed();
      if (!tail.isEmpty()) return QStringLiteral("%1 (%2)").arg(tail, host);
    }
    return QStringLiteral("%1 (%2)").arg(host, url.scheme().toUpper());
  }
  return uri;
}

QString resolveDefaultAppForCategory(const QString& category, const QString& cfgHome, const QString& dataHome,
                                     const QString& terminalPref,
                                     const std::vector<InstalledAppInfo>& terminalApps) {
  const QString c = category.trimmed().toLower();
  const QStringList mimes = mimeTypesForCategory(c);
  if (mimes.isEmpty()) return {};

  const QStringList mimeLists = {
      cfgHome + QStringLiteral("/mimeapps.list"),
      dataHome + QStringLiteral("/applications/mimeapps.list"),
      QStringLiteral("/etc/xdg/mimeapps.list"),
      QStringLiteral("/usr/share/applications/mimeapps.list"),
  };
  for (const QString& mime : mimes) {
    for (const QString& listPath : mimeLists) {
      const QString found = readMimeDefaultFromList(listPath, mime);
      if (!found.isEmpty()) return found;
    }
  }

  const ProcessResult res =
      runProcessSync(QStringLiteral("xdg-mime"), {QStringLiteral("query"), QStringLiteral("default"), mimes.first()}, 1500);
  if (res.ok()) {
    const QString out = res.stdoutText.trimmed();
    if (!out.isEmpty()) return out;
  }

  if (c == QLatin1String("terminal") && !terminalPref.isEmpty()) {
    for (const auto& app : terminalApps) {
      if (app.desktopId.contains(terminalPref, Qt::CaseInsensitive) ||
          app.exec.startsWith(terminalPref, Qt::CaseInsensitive)) {
        return app.desktopId;
      }
    }
  }
  return {};
}

QVariantMap computePrivacyStorageSummary(const QString& dataHome, const QString& cacheHome) {
  int recentCount = 0;
  {
    QFile xbel(dataHome + QStringLiteral("/recently-used.xbel"));
    if (xbel.open(QIODevice::ReadOnly)) {
      const QByteArray raw = xbel.readAll();
      qsizetype pos = 0;
      while ((pos = raw.indexOf("<bookmark ", pos)) >= 0) {
        ++recentCount;
        pos += 10;
      }
    }
  }

  int trashCount = 0;
  qint64 trashBytes = 0;
  {
    const QString trashFiles = dataHome + QStringLiteral("/Trash/files");
    QDir td(trashFiles);
    if (td.exists()) {
      const QFileInfoList entries =
          td.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
      trashCount = static_cast<int>(entries.size());
      for (const QFileInfo& fi : entries) {
        trashBytes += directorySizeNoFollow(fi.absoluteFilePath());
      }
    }
  }

  int tempCount = 0;
  {
    const QString thumbsDir = cacheHome + QStringLiteral("/thumbnails");
    if (QDir(thumbsDir).exists()) {
      QDirIterator it(thumbsDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
      while (it.hasNext()) {
        it.next();
        ++tempCount;
      }
    }
  }

  return {
      {QStringLiteral("recentCount"), recentCount},
      {QStringLiteral("trashCount"), trashCount},
      {QStringLiteral("trashBytes"), trashBytes},
      {QStringLiteral("tempCount"), tempCount},
  };
}

bool isCupsAuthError(const QString& stderrText) {
  const QString low = stderrText.toLower();
  return low.contains(QLatin1String("forbidden")) ||
         low.contains(QLatin1String("permission")) ||
         low.contains(QLatin1String("unauthorized")) ||
         low.contains(QLatin1String("denied")) ||
         low.contains(QLatin1String("not authorized"));
}

bool isAllowedPrinterUri(const QString& uri) {
  if (uri.isEmpty() || uri.startsWith(QLatin1Char('-')) || hasControlChars(uri)) return false;
  const qsizetype sep = uri.indexOf(QStringLiteral("://"));
  if (sep <= 0 || uri.size() <= sep + 3) return false;
  const QString scheme = uri.left(sep).toLower();
  static const QStringList kSchemes = {
      QStringLiteral("ipp"),    QStringLiteral("ipps"), QStringLiteral("http"),
      QStringLiteral("https"),  QStringLiteral("socket"), QStringLiteral("lpd"),
      QStringLiteral("usb"),    QStringLiteral("dnssd"), QStringLiteral("smb"),
  };
  return kSchemes.contains(scheme);
}

bool isAllowedPrinterDriver(const QString& driver) {
  if (driver.isEmpty() || driver.startsWith(QLatin1Char('-')) || driver.size() > 256) return false;
  static const QRegularExpression kDriverRe(QStringLiteral("^[A-Za-z0-9._:/+-]+$"));
  return kDriverRe.match(driver).hasMatch();
}

bool isAllowedVpnType(const QString& type) {
  static const QStringList kTypes = {
      QStringLiteral("wireguard"), QStringLiteral("openvpn"),     QStringLiteral("vpnc"),
      QStringLiteral("openconnect"), QStringLiteral("l2tp"),      QStringLiteral("pptp"),
      QStringLiteral("strongswan"),
  };
  return kTypes.contains(type);
}

} // namespace

// Apps & Default Apps
void SettingsBackend::invalidateInstalledAppsCache() {
  m_appsScanned = false;
  m_cachedApps.clear();
  m_appsCacheTimer.invalidate();
}

std::vector<InstalledAppInfo> SettingsBackend::installedApps() const {
  constexpr qint64 kAppsCacheTtlMs = 30'000;
  if (m_appsScanned && m_appsCacheTimer.isValid() && m_appsCacheTimer.elapsed() < kAppsCacheTtlMs) {
    return m_cachedApps;
  }

  const QStringList roots = {
      xdgDataHome() + QStringLiteral("/applications"),
      QStringLiteral("/usr/share/applications"),
  };

  std::set<std::string> seenIds;
  std::vector<InstalledAppInfo> apps;

  for (const QString& root : roots) {
    QDir rootDir(root);
    if (!rootDir.exists()) continue;
    QDirIterator it(root, {QStringLiteral("*.desktop")}, QDir::Files | QDir::Readable,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString filePath = it.next();
      QString rel = rootDir.relativeFilePath(filePath);
      rel.replace(QLatin1Char('/'), QLatin1Char('-'));
      const std::string idKey = rel.toStdString();
      if (!seenIds.insert(idKey).second) continue;

      DesktopEntryRaw raw;
      if (!parseDesktopFile(filePath, raw)) continue;
      if (raw.noDisplay || raw.hidden) continue;
      if (!raw.type.isEmpty() && raw.type != QLatin1String("Application")) continue;
      if (raw.name.isEmpty() || raw.exec.isEmpty()) continue;

      InstalledAppInfo info;
      info.desktopId = rel;
      info.name = raw.name;
      info.comment = raw.comment;
      info.icon = raw.icon;
      info.exec = raw.exec;
      info.categories = raw.categories;
      info.mimeTypes = raw.mimeTypes;
      info.desktopPath = filePath;
      apps.push_back(std::move(info));
    }
  }

  std::sort(apps.begin(), apps.end(), [](const InstalledAppInfo& a, const InstalledAppInfo& b) {
    const int cmp = QString::compare(a.name, b.name, Qt::CaseInsensitive);
    if (cmp != 0) return cmp < 0;
    return QString::compare(a.desktopId, b.desktopId, Qt::CaseInsensitive) < 0;
  });

  m_cachedApps = std::move(apps);
  m_appsScanned = true;
  m_appsCacheTimer.restart();
  return m_cachedApps;
}

std::vector<InstalledAppInfo> SettingsBackend::appsForCategory(const QString& category) const {
  const QString c = category.trimmed().toLower();
  const QStringList wantMimes = mimeTypesForCategory(c);
  if (wantMimes.isEmpty() && c != QLatin1String("terminal")) return {};

  const auto all = installedApps();
  std::vector<InstalledAppInfo> matched;
  for (const auto& app : all) {
    bool hit = false;
    for (const QString& m : app.mimeTypes) {
      if (wantMimes.contains(m, Qt::CaseInsensitive)) {
        hit = true;
        break;
      }
      if (c == QLatin1String("music") && m.startsWith(QLatin1String("audio/"), Qt::CaseInsensitive)) {
        hit = true;
        break;
      }
      if (c == QLatin1String("video") && m.startsWith(QLatin1String("video/"), Qt::CaseInsensitive)) {
        hit = true;
        break;
      }
      if (c == QLatin1String("photos") && m.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)) {
        hit = true;
        break;
      }
    }
    if (!hit && c == QLatin1String("terminal")) {
      if (app.categories.contains(QStringLiteral("TerminalEmulator"), Qt::CaseInsensitive)) {
        hit = true;
      }
    }
    if (hit) matched.push_back(app);
  }
  return matched;
}

QString SettingsBackend::defaultAppForCategory(const QString& category) const {
  const QString c = category.trimmed().toLower();
  const QString termPref =
      (c == QLatin1String("terminal")) ? settings().system().terminal.get().trimmed() : QString();
  const std::vector<InstalledAppInfo> termApps =
      (c == QLatin1String("terminal") && !termPref.isEmpty()) ? appsForCategory(c) : std::vector<InstalledAppInfo>{};
  return resolveDefaultAppForCategory(c, xdgConfigHome(), xdgDataHome(), termPref, termApps);
}

void SettingsBackend::defaultAppsForCategoriesAsync(
    const QStringList& categories, std::function<void(const QHash<QString, QString>&)> onReady) {
  const QString cfgHome = xdgConfigHome();
  const QString dataHome = xdgDataHome();
  const bool wantTerminal = categories.contains(QStringLiteral("terminal"), Qt::CaseInsensitive);
  const QString termPref = wantTerminal ? settings().system().terminal.get().trimmed() : QString();
  const std::vector<InstalledAppInfo> termApps =
      (wantTerminal && !termPref.isEmpty()) ? appsForCategory(QStringLiteral("terminal"))
                                            : std::vector<InstalledAppInfo>{};

  runAsync(
      [categories, cfgHome, dataHome, termPref, termApps]() {
        QHash<QString, QString> defaults;
        for (const QString& rawCat : categories) {
          const QString c = rawCat.trimmed().toLower();
          if (c.isEmpty()) continue;
          defaults.insert(c, resolveDefaultAppForCategory(c, cfgHome, dataHome, termPref, termApps));
        }
        return defaults;
      },
      [onReady = std::move(onReady)](SettingsBackend*, const QHash<QString, QString>& defaults) {
        if (onReady) onReady(defaults);
      });
}

void SettingsBackend::setDefaultAppAsync(const QString& category, const QString& desktopId,
                                         std::function<void(bool ok)> cb) {
  const QString c = category.trimmed().toLower();
  const QString id = desktopId.trimmed();
  const QStringList mimes = mimeTypesForCategory(c);
  if (mimes.isEmpty() || id.isEmpty() || id.startsWith(QLatin1Char('-')) ||
      !id.endsWith(QLatin1String(".desktop")) || hasControlChars(id) ||
      id.contains(QLatin1Char('/')) || id.contains(QStringLiteral(".."))) {
    if (cb) cb(false);
    return;
  }

  QString resolvedTerminalBin;
  if (c == QLatin1String("terminal")) {
    for (const auto& app : appsForCategory(c)) {
      if (app.desktopId == id) {
        const QStringList parts = QProcess::splitCommand(app.exec);
        if (!parts.isEmpty()) {
          resolvedTerminalBin = QFileInfo(parts.first()).fileName();
        }
        break;
      }
    }
  }

  runAsync(
      [id, mimes]() {
        bool allOk = true;
        for (const QString& mime : mimes) {
          const ProcessResult res =
              runProcessSync(QStringLiteral("xdg-mime"), {QStringLiteral("default"), id, mime}, 4000);
          if (!res.ok()) allOk = false;
        }
        return allOk;
      },
      [c, resolvedTerminalBin, cb = std::move(cb)](SettingsBackend* self, bool allOk) {
        if (allOk && c == QLatin1String("terminal") && !resolvedTerminalBin.isEmpty()) {
          self->settings().system().terminal.set(resolvedTerminalBin);
        }
        if (cb) cb(allOk);
      });
}

// Dock Pinned Apps
QStringList SettingsBackend::pinnedDockApps() const {
  QStringList out;
  QFile file(configDirectory() + QStringLiteral("/dock-pins.json"));
  if (!file.open(QIODevice::ReadOnly)) return out;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  if (!doc.isArray()) return out;
  for (const QJsonValue& val : doc.array()) {
    const QString raw = val.toString().trimmed();
    if (!raw.isEmpty()) out.append(raw);
  }
  return out;
}

bool SettingsBackend::setPinnedDockApps(const QStringList& appIds) {
  QStringList canonical;
  std::set<std::string> seen;
  for (const QString& raw : appIds) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || hasControlChars(trimmed)) continue;
    if (seen.insert(trimmed.toLower().toStdString()).second) {
      canonical.append(trimmed);
    }
  }

  const QString pinsPath = configDirectory() + QStringLiteral("/dock-pins.json");
  QDir().mkpath(QFileInfo(pinsPath).absolutePath());
  QJsonArray arr;
  for (const QString& id : canonical) arr.push_back(id);
  const QByteArray payload = QJsonDocument(arr).toJson(QJsonDocument::Indented);
  return writeAtomicBytes(pinsPath, payload);
}

// Autostart / Login Items
std::vector<AutostartEntry> SettingsBackend::autostartEntries() const {
  std::vector<AutostartEntry> entries;
  const QDir dir(autostartDirPath());
  if (!dir.exists()) return entries;

  const QFileInfoList files =
      dir.entryInfoList({QStringLiteral("*.desktop")}, QDir::Files | QDir::Readable, QDir::Name);
  for (const QFileInfo& fi : files) {
    DesktopEntryRaw raw;
    if (!parseDesktopFile(fi.absoluteFilePath(), raw)) continue;
    AutostartEntry e;
    e.filePath = fi.absoluteFilePath();
    e.desktopId = fi.fileName();
    e.name = raw.name.isEmpty() ? fi.completeBaseName() : raw.name;
    e.comment = raw.comment;
    e.exec = raw.exec;
    e.enabled = !raw.hidden && (!raw.hasGnomeAutostart || raw.gnomeAutostartEnabled);
    entries.push_back(std::move(e));
  }

  std::sort(entries.begin(), entries.end(), [](const AutostartEntry& a, const AutostartEntry& b) {
    return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
  });
  return entries;
}

bool SettingsBackend::setAutostartEnabled(const QString& filePath, bool enabled) {
  const QString dirPath = autostartDirPath();
  if (!filePath.endsWith(QLatin1String(".desktop")) || !isPathInsideDirectory(filePath, dirPath)) {
    return false;
  }
  const QFileInfo fi(filePath);
  if (fi.isSymLink() || !fi.exists() || !fi.isFile()) return false;
  const QString canonDir = QFileInfo(dirPath).canonicalFilePath();
  const QString canonFile = fi.canonicalFilePath();
  if (canonDir.isEmpty() || canonFile.isEmpty() ||
      !canonFile.startsWith(canonDir + QLatin1Char('/'))) {
    return false;
  }

  QFile inFile(canonFile);
  if (!inFile.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  const QString content = QString::fromUtf8(inFile.readAll());
  inFile.close();

  const QByteArray updated = rewriteDesktopAutostartFlags(content, enabled).toUtf8();
  return writeAtomicBytes(canonFile, updated);
}

bool SettingsBackend::addAutostartApp(const InstalledAppInfo& app) {
  const QString dirPath = autostartDirPath();
  if (!QDir().mkpath(dirPath)) return false;

  QString safeId = QFileInfo(app.desktopId).fileName().trimmed();
  if (safeId.isEmpty() || hasControlChars(safeId) || safeId.contains(QStringLiteral(".."))) {
    QString fallback = QFileInfo(app.name).fileName().trimmed().toLower();
    fallback.replace(QLatin1Char(' '), QLatin1Char('-'));
    safeId = fallback;
  }
  if (safeId.isEmpty() || safeId == QLatin1String(".") || safeId == QLatin1String("..") ||
      safeId.contains(QStringLiteral("..")) || safeId.contains(QLatin1Char('/')) ||
      hasControlChars(safeId)) {
    return false;
  }
  if (!safeId.endsWith(QLatin1String(".desktop"))) safeId += QStringLiteral(".desktop");

  const QString dstPath = dirPath + QLatin1Char('/') + safeId;
  if (!isPathInsideDirectory(dstPath, dirPath)) return false;

  QString content;
  if (!app.desktopPath.isEmpty() && QFileInfo::exists(app.desktopPath)) {
    QFile src(app.desktopPath);
    if (src.open(QIODevice::ReadOnly | QIODevice::Text)) {
      content = QString::fromUtf8(src.readAll());
    }
  }
  if (content.isEmpty()) {
    if (app.name.isEmpty() || app.exec.isEmpty() || hasControlChars(app.name) ||
        hasControlChars(app.exec) || hasControlChars(app.comment) || hasControlChars(app.icon)) {
      return false;
    }
    QStringList lines;
    lines << QStringLiteral("[Desktop Entry]")
          << QStringLiteral("Type=Application")
          << QStringLiteral("Name=%1").arg(app.name)
          << QStringLiteral("Exec=%1").arg(app.exec);
    if (!app.comment.isEmpty()) lines << QStringLiteral("Comment=%1").arg(app.comment);
    if (!app.icon.isEmpty()) lines << QStringLiteral("Icon=%1").arg(app.icon);
    content = lines.join(QLatin1Char('\n'));
  }

  const QByteArray payload = rewriteDesktopAutostartFlags(content, true).toUtf8();
  return writeAtomicBytes(dstPath, payload);
}

bool SettingsBackend::removeAutostartEntry(const QString& filePath) {
  if (!filePath.endsWith(QLatin1String(".desktop")) || !isPathInsideDirectory(filePath, autostartDirPath())) {
    return false;
  }
  return QFile::remove(filePath);
}

// Network / VPN / Proxy / Hidden Wi-Fi
void SettingsBackend::connectHiddenWifiAsync(const QString& ssid, const QString& password,
                                             std::function<void(bool ok, const QString& err)> cb) {
  const QString cleanSsid = ssid.trimmed();
  if (!NetworkBridge::isValidWifiSsid(cleanSsid) || cleanSsid.startsWith(QLatin1Char('-')) ||
      hasControlChars(password)) {
    if (cb) cb(false, QStringLiteral("Invalid Wi-Fi network name or password"));
    return;
  }

  const bool canModifySystem = network()->canModifySystemConnections();
  const QString userPerm = NetworkBridge::currentUserPermission();

  runAsync(
      [cleanSsid, pw = password, canModifySystem, userPerm]() mutable -> std::pair<bool, QString> {
        ScopedStringScrubber pwGuard{pw};

        QStringList addArgs = {QStringLiteral("-g"), QStringLiteral("uuid"), QStringLiteral("--"),
                               QStringLiteral("connection"), QStringLiteral("add"),
                               QStringLiteral("type"), QStringLiteral("wifi"),
                               QStringLiteral("con-name"), cleanSsid,
                               QStringLiteral("ssid"), cleanSsid,
                               QStringLiteral("--"), QStringLiteral("wifi.hidden"), QStringLiteral("yes")};
        appendUserScopeArgs(addArgs, canModifySystem, userPerm);
        if (!pw.isEmpty()) {
          addArgs << QStringLiteral("wifi-sec.key-mgmt") << QStringLiteral("wpa-psk");
        }
        const ProcessResult addRes = runProcessSync(QStringLiteral("nmcli"), addArgs, 15000);
        if (!addRes.ok()) {
          return {false, addRes.errorSummary(QStringLiteral("Could not create hidden Wi-Fi profile"))};
        }

        const QString uuid = extractUuid(addRes.stdoutText);
        if (uuid.isEmpty()) {
          return {false, QStringLiteral("Could not identify created Wi-Fi profile")};
        }

        QStringList upArgs = {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("up"),
                              QStringLiteral("uuid"), uuid};
        QTemporaryFile passwdFile(QDir::tempPath() + QStringLiteral("/lerp-nm-XXXXXX.psk"));
        passwdFile.setAutoRemove(true);
        if (!pw.isEmpty()) {
          if (!passwdFile.open()) {
            runProcessSync(QStringLiteral("nmcli"),
                           {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("delete"),
                            QStringLiteral("uuid"), uuid},
                           10000);
            return {false, QStringLiteral("Could not create temporary credentials file")};
          }
          passwdFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
          QByteArray line = QByteArrayLiteral("802-11-wireless-security.psk:") + pw.toUtf8() + '\n';
          ScopedByteScrubber lineGuard{line};
          const bool wrote = (passwdFile.write(line) == line.size()) && passwdFile.flush();
          passwdFile.close();
          if (!wrote) {
            runProcessSync(QStringLiteral("nmcli"),
                           {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("delete"),
                            QStringLiteral("uuid"), uuid},
                           10000);
            return {false, QStringLiteral("Could not write temporary credentials file")};
          }
          upArgs << QStringLiteral("passwd-file") << passwdFile.fileName();
        }

        const ProcessResult upRes = runProcessSync(QStringLiteral("nmcli"), upArgs, 25000);
        if (!upRes.ok()) {
          runProcessSync(QStringLiteral("nmcli"),
                         {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("delete"),
                          QStringLiteral("uuid"), uuid},
                         10000);
          return {false, upRes.errorSummary(QStringLiteral("Could not connect to hidden Wi-Fi network"))};
        }
        return {true, QString()};
      },
      [cb = std::move(cb)](SettingsBackend* self, const std::pair<bool, QString>& res) {
        if (res.first) {
          self->network()->refreshWifiState();
          self->network()->refreshWifiAccessPoints();
        }
        if (cb) cb(res.first, res.second);
      });
}

void SettingsBackend::importVpnFileAsync(const QString& type, const QString& filePath,
                                         std::function<void(bool ok, const QString& err)> cb) {
  const QString cleanType = type.trimmed().toLower();
  const QString cleanPath = filePath.trimmed();
  const QFileInfo fi(cleanPath);
  const QString canonPath = fi.canonicalFilePath();
  if (!isAllowedVpnType(cleanType) || cleanPath.isEmpty() || hasControlChars(cleanPath) ||
      !fi.exists() || !fi.isFile() || canonPath.isEmpty() ||
      canonPath.startsWith(QLatin1Char('-')) || hasControlChars(canonPath)) {
    if (cb) cb(false, QStringLiteral("Invalid VPN type or configuration file"));
    return;
  }

  const QStringList args = {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("import"),
                            QStringLiteral("type"), cleanType, QStringLiteral("file"), canonPath};
  const QString userPerm = NetworkBridge::currentUserPermission();

  runAsync(
      [args, userPerm]() -> std::pair<bool, QString> {
        const ProcessResult res = runProcessSync(QStringLiteral("nmcli"), args, 60000);
        if (!res.ok()) {
          return {false, res.errorSummary(QStringLiteral("Could not import VPN profile"))};
        }
        const QString uuid = extractUuid(res.stdoutText);
        if (!uuid.isEmpty()) {
          QStringList modArgs = {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("modify"),
                                 QStringLiteral("uuid"), uuid, QStringLiteral("connection.autoconnect"),
                                 QStringLiteral("no")};
          if (!userPerm.isEmpty()) {
            modArgs << QStringLiteral("connection.permissions") << userPerm;
          }
          runProcessSync(QStringLiteral("nmcli"), modArgs, 15000);
        }
        return {true, QString()};
      },
      [cb = std::move(cb)](SettingsBackend* self, const std::pair<bool, QString>& res) {
        if (res.first) {
          self->network()->refreshVpnList();
          self->network()->refreshServices();
        }
        if (cb) cb(res.first, res.second);
      });
}

void SettingsBackend::addWiredProfileAsync(const QString& name, const QString& ifname,
                                           const QVariantMap& details,
                                           std::function<void(bool ok, const QString& err)> cb) {
  const QString cleanName = name.trimmed();
  const QString cleanIf = ifname.trimmed();
  if (cleanName.isEmpty() || cleanName.startsWith(QLatin1Char('-')) || hasControlChars(cleanName)) {
    if (cb) cb(false, QStringLiteral("Invalid profile name"));
    return;
  }
  if (!cleanIf.isEmpty() && !NetworkBridge::isValidIfname(cleanIf)) {
    if (cb) cb(false, QStringLiteral("Invalid Ethernet interface name"));
    return;
  }

  QStringList modArgs;
  if (details.contains(QStringLiteral("autoconnect"))) {
    modArgs << QStringLiteral("connection.autoconnect")
            << (details.value(QStringLiteral("autoconnect")).toBool() ? QStringLiteral("yes") : QStringLiteral("no"));
  }
  const QString ipv4Method = details.value(QStringLiteral("ipv4Method"),
                                           details.value(QStringLiteral("ipv4_method"))).toString().trimmed().toLower();
  if (ipv4Method == QLatin1String("auto") || ipv4Method == QLatin1String("manual") ||
      ipv4Method == QLatin1String("link-local") || ipv4Method == QLatin1String("shared") ||
      ipv4Method == QLatin1String("disabled")) {
    modArgs << QStringLiteral("ipv4.method") << ipv4Method;
  }

  const QString ip = details.value(QStringLiteral("ipv4Address"),
                                   details.value(QStringLiteral("ip"))).toString().trimmed();
  if (!ip.isEmpty()) {
    QString hostPart = ip;
    int prefix = details.value(QStringLiteral("ipv4Prefix"), 24).toInt();
    if (details.contains(QStringLiteral("ipv4Mask"))) {
      bool okMask = false;
      const int p = NetworkBridge::maskToPrefix(details.value(QStringLiteral("ipv4Mask")).toString().trimmed(), &okMask);
      if (okMask) prefix = p;
    }
    const qsizetype slash = ip.indexOf(QLatin1Char('/'));
    if (slash >= 0) {
      hostPart = ip.left(slash).trimmed();
      bool okPref = false;
      prefix = ip.mid(slash + 1).trimmed().toInt(&okPref);
      if (!okPref || prefix < 1 || prefix > 32) {
        if (cb) cb(false, QStringLiteral("Invalid IPv4 prefix length"));
        return;
      }
    }
    QHostAddress parsedIp;
    if (!parsedIp.setAddress(hostPart) || parsedIp.protocol() != QAbstractSocket::IPv4Protocol) {
      if (cb) cb(false, QStringLiteral("Invalid IPv4 address"));
      return;
    }
    prefix = std::clamp(prefix, 1, 32);
    modArgs << QStringLiteral("ipv4.addresses")
            << QStringLiteral("%1/%2").arg(parsedIp.toString()).arg(prefix);
  }

  const QString gw = details.value(QStringLiteral("ipv4Gateway"),
                                   details.value(QStringLiteral("gateway"))).toString().trimmed();
  if (!gw.isEmpty()) {
    QHostAddress parsedGw;
    if (!parsedGw.setAddress(gw) || parsedGw.protocol() != QAbstractSocket::IPv4Protocol) {
      if (cb) cb(false, QStringLiteral("Invalid IPv4 gateway address"));
      return;
    }
    modArgs << QStringLiteral("ipv4.gateway") << parsedGw.toString();
  }

  if (details.contains(QStringLiteral("dns"))) {
    QStringList rawDns;
    const QVariant dv = details.value(QStringLiteral("dns"));
    if (dv.typeId() == QMetaType::QStringList) {
      rawDns = dv.toStringList();
    } else {
      rawDns = dv.toString().split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
    }
    QStringList validDns;
    for (const QString& entry : rawDns) {
      const QString trimmed = entry.trimmed();
      if (trimmed.isEmpty()) continue;
      QHostAddress parsedDns;
      if (!parsedDns.setAddress(trimmed) || parsedDns.protocol() != QAbstractSocket::IPv4Protocol) {
        if (cb) cb(false, QStringLiteral("Invalid DNS server address: %1").arg(trimmed));
        return;
      }
      validDns.append(parsedDns.toString());
    }
    if (!validDns.isEmpty()) {
      modArgs << QStringLiteral("ipv4.dns") << validDns.join(QLatin1Char(','));
    }
  }

  if (details.contains(QStringLiteral("ignoreAutoDns"))) {
    modArgs << QStringLiteral("ipv4.ignore-auto-dns")
            << (details.value(QStringLiteral("ignoreAutoDns")).toBool() ? QStringLiteral("yes") : QStringLiteral("no"));
  }
  const QString ipv6Method = details.value(QStringLiteral("ipv6Method"),
                                           details.value(QStringLiteral("ipv6_method"))).toString().trimmed().toLower();
  if (ipv6Method == QLatin1String("auto") || ipv6Method == QLatin1String("dhcp") ||
      ipv6Method == QLatin1String("manual") || ipv6Method == QLatin1String("link-local") ||
      ipv6Method == QLatin1String("ignore") || ipv6Method == QLatin1String("disabled") ||
      ipv6Method == QLatin1String("shared")) {
    modArgs << QStringLiteral("ipv6.method") << ipv6Method;
  }
  if (details.contains(QStringLiteral("mtu"))) {
    const int mtu = details.value(QStringLiteral("mtu")).toInt();
    if (mtu == 0 || (mtu >= 68 && mtu <= 9000)) {
      modArgs << QStringLiteral("802-3-ethernet.mtu") << QString::number(mtu);
    }
  }

  const bool canModifySystem = network()->canModifySystemConnections();
  const QString userPerm = NetworkBridge::currentUserPermission();

  runAsync(
      [cleanName, cleanIf, modArgs, canModifySystem, userPerm]() -> std::pair<bool, QString> {
        QStringList addArgs = {QStringLiteral("-g"), QStringLiteral("uuid"), QStringLiteral("--"),
                               QStringLiteral("connection"), QStringLiteral("add"),
                               QStringLiteral("type"), QStringLiteral("ethernet"),
                               QStringLiteral("con-name"), cleanName};
        if (!cleanIf.isEmpty()) {
          addArgs << QStringLiteral("ifname") << cleanIf;
        }
        appendUserScopeArgs(addArgs, canModifySystem, userPerm, true);
        const ProcessResult addRes = runProcessSync(QStringLiteral("nmcli"), addArgs, 15000);
        if (!addRes.ok()) {
          return {false, addRes.errorSummary(QStringLiteral("Could not create wired profile"))};
        }

        const QString uuid = extractUuid(addRes.stdoutText);
        if (!modArgs.isEmpty()) {
          if (uuid.isEmpty()) {
            return {false, QStringLiteral("Created profile but could not read its UUID to apply details")};
          }
          QStringList fullMod = {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("modify"),
                                 QStringLiteral("uuid"), uuid};
          fullMod.append(modArgs);
          const ProcessResult modRes = runProcessSync(QStringLiteral("nmcli"), fullMod, 15000);
          if (!modRes.ok()) {
            runProcessSync(QStringLiteral("nmcli"),
                           {QStringLiteral("--"), QStringLiteral("connection"), QStringLiteral("delete"),
                            QStringLiteral("uuid"), uuid},
                           10000);
            return {false, modRes.errorSummary(QStringLiteral("Could not apply wired profile details"))};
          }
        }
        return {true, QString()};
      },
      [cb = std::move(cb)](SettingsBackend* self, const std::pair<bool, QString>& res) {
        if (res.first) {
          self->network()->refreshServices();
        }
        if (cb) cb(res.first, res.second);
      });
}

QVariantMap SettingsBackend::globalProxyStatus() const {
  const bool available = GSettingsBridge::isGioAvailable();
  const QString mode = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy"),
                                                QStringLiteral("mode"),
                                                QStringLiteral("none")).toString();
  const QString pacUrl = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy"),
                                                  QStringLiteral("autoconfig-url"),
                                                  QString()).toString();
  const QStringList ignoreHosts = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy"),
                                                           QStringLiteral("ignore-hosts"),
                                                           QStringList()).toStringList();
  const QString httpHost = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy.http"),
                                                    QStringLiteral("host"),
                                                    QString()).toString();
  const int httpPort = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy.http"),
                                                QStringLiteral("port"), 8080).toInt();
  const QString httpsHost = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy.https"),
                                                     QStringLiteral("host"),
                                                     QString()).toString();
  const int httpsPort = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy.https"),
                                                 QStringLiteral("port"), 0).toInt();
  const QString socksHost = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy.socks"),
                                                     QStringLiteral("host"),
                                                     QString()).toString();
  const int socksPort = GSettingsBridge::readKey(QStringLiteral("org.gnome.system.proxy.socks"),
                                                 QStringLiteral("port"), 0).toInt();
  return {
      {QStringLiteral("available"), available},
      {QStringLiteral("enabled"), mode != QLatin1String("none")},
      {QStringLiteral("mode"), mode},
      {QStringLiteral("pacUrl"), pacUrl},
      {QStringLiteral("ignoreHosts"), ignoreHosts},
      {QStringLiteral("httpHost"), httpHost},
      {QStringLiteral("httpPort"), httpPort},
      {QStringLiteral("httpsHost"), httpsHost},
      {QStringLiteral("httpsPort"), httpsPort},
      {QStringLiteral("socksHost"), socksHost},
      {QStringLiteral("socksPort"), socksPort},
  };
}

void SettingsBackend::applyGlobalProxyAsync(bool enabled, const QString& mode, const QString& pacUrl,
                                            const QString& httpHost, int httpPort,
                                            const QString& httpsHost, int httpsPort,
                                            const QString& socksHost, int socksPort,
                                            std::function<void(bool ok, const QString& err)> cb) {
  QString effMode = enabled ? mode.trimmed().toLower() : QStringLiteral("none");
  if (effMode != QLatin1String("none") && effMode != QLatin1String("manual") && effMode != QLatin1String("auto")) {
    effMode = QStringLiteral("none");
  }
  const QString cleanPac = pacUrl.trimmed();
  if (effMode == QLatin1String("auto") && !cleanPac.isEmpty() && !NetworkBridge::isValidPacUrl(cleanPac)) {
    if (cb) cb(false, QStringLiteral("Invalid PAC autoconfiguration URL"));
    return;
  }

  const QString cHttpHost = httpHost.trimmed();
  const QString cHttpsHost = httpsHost.trimmed();
  const QString cSocksHost = socksHost.trimmed();
  const int cHttpPort = std::clamp(httpPort, 0, 65535);
  const int cHttpsPort = std::clamp(httpsPort, 0, 65535);
  const int cSocksPort = std::clamp(socksPort, 0, 65535);

  runAsync(
      [effMode, cleanPac, cHttpHost, cHttpPort, cHttpsHost, cHttpsPort, cSocksHost, cSocksPort]() -> std::pair<bool, QString> {
        if (!GSettingsBridge::isGioAvailable()) {
          return {false, QStringLiteral("GSettings (GIO) is unavailable on this system")};
        }

        bool ok = GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy"), QStringLiteral("mode"), effMode);
        if (ok && effMode == QLatin1String("auto")) {
          ok = GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy"),
                                         QStringLiteral("autoconfig-url"), cleanPac);
        } else if (ok && effMode == QLatin1String("manual")) {
          ok = GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy.http"), QStringLiteral("host"), cHttpHost) &&
               GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy.http"), QStringLiteral("port"), cHttpPort) &&
               GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy.https"), QStringLiteral("host"), cHttpsHost) &&
               GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy.https"), QStringLiteral("port"), cHttpsPort) &&
               GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy.socks"), QStringLiteral("host"), cSocksHost) &&
               GSettingsBridge::writeKey(QStringLiteral("org.gnome.system.proxy.socks"), QStringLiteral("port"), cSocksPort);
        }

        return {ok, ok ? QString() : QStringLiteral("Failed to write system proxy settings")};
      },
      [cb = std::move(cb)](SettingsBackend*, const std::pair<bool, QString>& res) {
        if (cb) cb(res.first, res.second);
      });
}

// Privacy & Cleanup
QVariantMap SettingsBackend::privacyStorageSummary() const {
  return computePrivacyStorageSummary(xdgDataHome(), xdgCacheHome());
}

void SettingsBackend::privacyStorageSummaryAsync(std::function<void(const QVariantMap&)> onReady) {
  const QString dataHome = xdgDataHome();
  const QString cacheHome = xdgCacheHome();
  runAsync(
      [dataHome, cacheHome]() { return computePrivacyStorageSummary(dataHome, cacheHome); },
      [onReady = std::move(onReady)](SettingsBackend*, const QVariantMap& summary) {
        if (onReady) onReady(summary);
      });
}

void SettingsBackend::clearFileHistoryAsync(std::function<void(bool ok)> cb) {
  const QString path = xdgDataHome() + QStringLiteral("/recently-used.xbel");
  runAsync(
      [path]() {
        QDir().mkpath(QFileInfo(path).absolutePath());
        static const QByteArray kEmptyXbel =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<xbel version=\"1.0\"\n"
            "      xmlns:bookmark=\"http://www.freedesktop.org/standards/desktop-bookmarks\"\n"
            "      xmlns:mime=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
            "</xbel>\n";
        return writeAtomicBytes(path, kEmptyXbel);
      },
      [cb = std::move(cb)](SettingsBackend*, bool ok) {
        if (cb) cb(ok);
      });
}

void SettingsBackend::emptyTrashAsync(std::function<void(bool ok)> cb) {
  const QString filesDir = xdgDataHome() + QStringLiteral("/Trash/files");
  const QString infoDir = xdgDataHome() + QStringLiteral("/Trash/info");
  runAsync(
      [filesDir, infoDir]() {
        const bool okFiles = clearDirectoryEntries(filesDir);
        const bool okInfo = clearDirectoryEntries(infoDir);
        return okFiles && okInfo;
      },
      [cb = std::move(cb)](SettingsBackend*, bool ok) {
        if (cb) cb(ok);
      });
}

void SettingsBackend::deleteTempFilesAsync(std::function<void(bool ok, int removedCount)> cb) {
  const QString thumbsDir = xdgCacheHome() + QStringLiteral("/thumbnails");
  runAsync(
      [thumbsDir]() -> std::pair<bool, int> {
        int removed = 0;
        const bool ok = clearDirectoryEntries(thumbsDir, &removed);
        return {ok, removed};
      },
      [cb = std::move(cb)](SettingsBackend*, const std::pair<bool, int>& res) {
        if (cb) cb(res.first, res.second);
      });
}

// Users (Password & Fingerprint Enrollment)
void SettingsBackend::changePasswordAsync(const QString& currentPw, const QString& newPw,
                                          std::function<void(bool ok, const QString& err)> cb) {
  auto hasInvalidPwChar = [](const QString& s) {
    return s.contains(QLatin1Char('\n')) || s.contains(QLatin1Char('\r')) || s.contains(QLatin1Char('\0'));
  };
  if (newPw.isEmpty() || hasInvalidPwChar(newPw) || hasInvalidPwChar(currentPw)) {
    if (cb) cb(false, QStringLiteral("Invalid password"));
    return;
  }

  const QString user = currentUserName().trimmed();
  if (!isSafeIdentifier(user)) {
    if (cb) cb(false, QStringLiteral("Could not determine current user"));
    return;
  }

  // Own password change with current password uses PTY passwd (passwordless, updates keyring/audit).
  if (!currentPw.isEmpty()) {
    runAsync(
        [curPw = currentPw, nextPw = newPw]() mutable -> std::pair<bool, QString> {
          ScopedStringScrubber curGuard{curPw};
          ScopedStringScrubber nextGuard{nextPw};
          QString err;
          const bool ok = runPasswdViaPty(curPw, nextPw, err);
          return {ok, ok ? QString() : err};
        },
        [cb = std::move(cb)](SettingsBackend*, const std::pair<bool, QString>& res) {
          if (cb) cb(res.first, res.second);
        });
    return;
  }

  // Admin password change: prefer AccountsService D-Bus SetPassword (matches GNOME), falling back
  // to pkexec chpasswd (checking /usr/sbin and /sbin) if AccountsService is unavailable.
  auto* acc = accounts();
  if (acc && acc->usersInfo().value(QStringLiteral("accountsServiceAvailable")).toBool()) {
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(acc, &AccountsBridge::operationFinished, this,
                    [conn, cb = std::move(cb)](const QString& op, bool ok, const QString& err) mutable {
                      if (op != QLatin1String("setPassword")) return;
                      QObject::disconnect(*conn);
                      if (cb) cb(ok, err);
                    });
    acc->setPassword(static_cast<qint64>(::getuid()), newPw);
    return;
  }

  runAsync(
      [user, nextPw = newPw]() mutable -> std::pair<bool, QString> {
        ScopedStringScrubber nextGuard{nextPw};
        const QString pkexecExe = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
        const QString chpasswdExe = findSystemExecutable(QStringLiteral("chpasswd"));
        if (pkexecExe.isEmpty() || chpasswdExe.isEmpty()) {
          return {false, QStringLiteral("Password change requires AccountsService or pkexec + chpasswd")};
        }

        QByteArray stdinPayload = (user + QLatin1Char(':') + nextPw + QLatin1Char('\n')).toUtf8();
        ScopedByteScrubber payloadGuard{stdinPayload};
        const ProcessResult res = runProcessSync(pkexecExe, {chpasswdExe}, 60000, &stdinPayload);
        const bool ok = res.ok();
        return {ok, ok ? QString() : QStringLiteral("Password change failed or was cancelled")};
      },
      [cb = std::move(cb)](SettingsBackend*, const std::pair<bool, QString>& res) {
        if (cb) cb(res.first, res.second);
      });
}

void SettingsBackend::cancelFingerprintEnroll() {
  clearConnection(m_fprintProgConn);
  clearConnection(m_fprintDoneConn);
  if (m_security) m_security->cancelFingerprintEnroll();
}

void SettingsBackend::enrollFingerprintAsync(const QString& user, const QString& finger,
                                             std::function<void(const QString& line)> onProgress,
                                             std::function<void(bool ok, const QString& err)> onDone) {
  const QString cleanFinger = finger.trimmed().isEmpty() ? QStringLiteral("right-index-finger") : finger.trimmed();
  const QString cleanUser = user.trimmed();
  if (!isSafeIdentifier(cleanFinger) || (!cleanUser.isEmpty() && !isSafeIdentifier(cleanUser))) {
    if (onDone) onDone(false, QStringLiteral("Invalid fingerprint enrollment arguments"));
    return;
  }

  cancelFingerprintEnroll();

  auto* sec = security();
  if (!sec) {
    if (onDone) onDone(false, QStringLiteral("Fingerprint service is unavailable"));
    return;
  }

  auto doneFlag = std::make_shared<bool>(false);
  m_fprintProgConn = connect(sec, &SecurityBridge::fingerprintEnrollProgress, this,
                             [onProgress = std::move(onProgress)](const QString& stage, bool) {
                               if (!stage.isEmpty() && onProgress) onProgress(stage);
                             });
  m_fprintDoneConn = connect(sec, &SecurityBridge::operationFinished, this,
                             [this, doneFlag, onDone = std::move(onDone)](const QString& op, bool ok,
                                                                          const QString& err) mutable {
                               if (op != QLatin1String("enrollFingerprint") || *doneFlag) return;
                               *doneFlag = true;
                               clearConnection(m_fprintProgConn);
                               clearConnection(m_fprintDoneConn);
                               if (onDone) onDone(ok, err);
                             });

  sec->enrollFingerprint(cleanUser, cleanFinger);
}

// Printers
void SettingsBackend::discoverPrintersAsync(std::function<void(const QVariantList& devices)> cb) {
  runAsync(
      []() {
        QVariantList devices;
        const QString lpinfoExe = findSystemExecutable(QStringLiteral("lpinfo"));
        if (lpinfoExe.isEmpty()) return devices;
        const ProcessResult res = runProcessSync(lpinfoExe, {QStringLiteral("-v")}, 15000);
        if (res.ok()) {
          const QStringList lines = res.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
          std::set<std::string> seenUris;
          for (const QString& raw : lines) {
            const QString line = raw.trimmed();
            const int sp = line.indexOf(QLatin1Char(' '));
            if (sp <= 0) continue;
            const QString cls = line.left(sp).trimmed();
            const QString uri = line.mid(sp + 1).trimmed();
            if (!uri.contains(QStringLiteral("://"))) continue;
            if (!seenUris.insert(uri.toStdString()).second) continue;
            devices.append(QVariantMap{
                {QStringLiteral("deviceClass"), cls},
                {QStringLiteral("uri"), uri},
                {QStringLiteral("name"), friendlyPrinterNameFromUri(uri)},
            });
          }
        }
        return devices;
      },
      [cb = std::move(cb)](SettingsBackend*, const QVariantList& devices) {
        if (cb) cb(devices);
      });
}

void SettingsBackend::addPrinterAsync(const QString& name, const QString& uri, const QString& driver,
                                      std::function<void(bool ok, const QString& err)> cb) {
  const QString cleanName = name.trimmed();
  const QString cleanUri = uri.trimmed();
  const QString cleanDriver = driver.trimmed().isEmpty() ? QStringLiteral("everywhere") : driver.trimmed();
  if (!PrintersBridge::isValidQueueName(cleanName) || !isAllowedPrinterUri(cleanUri) ||
      !isAllowedPrinterDriver(cleanDriver)) {
    if (cb) cb(false, QStringLiteral("Invalid printer name, URI, or driver"));
    return;
  }

  runAsync(
      [cleanName, cleanUri, cleanDriver]() -> std::pair<bool, QString> {
        // Prefer cups-pk-helper D-Bus (private bus connection for thread safety).
        static std::atomic<quint64> busSeq{1};
        const QString busName =
            QStringLiteral("lerp-cups-pk-%1").arg(busSeq.fetch_add(1, std::memory_order_relaxed));
        QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SystemBus, busName);
        struct BusCloser {
          QString name;
          ~BusCloser() { QDBusConnection::disconnectFromBus(name); }
        } closeBus{busName};

        auto callCupsPkHelper = [&bus](const QString& method, const QVariantList& args,
                                       QDBusMessage* replyOut) -> bool {
          if (!bus.isConnected()) return false;
          QDBusMessage msg = QDBusMessage::createMethodCall(
              QStringLiteral("org.opensuse.CupsPkHelper.Mechanism"), QStringLiteral("/"),
              QStringLiteral("org.opensuse.CupsPkHelper.Mechanism"), method);
          msg.setInteractiveAuthorizationAllowed(true);
          msg.setArguments(args);
          const QDBusMessage reply = bus.call(msg, QDBus::Block, 60000);
          if (replyOut) *replyOut = reply;
          return reply.type() == QDBusMessage::ReplyMessage;
        };

        QDBusMessage addReply;
        if (callCupsPkHelper(QStringLiteral("PrinterAdd"),
                             {cleanName, cleanUri, cleanDriver, QString(), QString()}, &addReply)) {
          const QString errStr = addReply.arguments().value(0).toString().trimmed();
          if (errStr.isEmpty()) {
            callCupsPkHelper(QStringLiteral("PrinterSetAcceptJobs"), {cleanName, true, QString()}, nullptr);
            callCupsPkHelper(QStringLiteral("PrinterSetEnabled"), {cleanName, true}, nullptr);
            return {true, QString()};
          }
          return {false, errStr};
        }

        const QString dbusErr = addReply.errorName();
        const bool helperUnavailable = dbusErr.isEmpty() ||
                                       dbusErr == QLatin1String("org.freedesktop.DBus.Error.ServiceUnknown") ||
                                       dbusErr == QLatin1String("org.freedesktop.DBus.Error.NameHasNoOwner") ||
                                       dbusErr == QLatin1String("org.freedesktop.DBus.Error.UnknownMethod");
        if (!helperUnavailable) {
          const QString msg = addReply.errorMessage().trimmed();
          return {false, msg.isEmpty() ? QStringLiteral("Could not add printer") : msg};
        }

        // Fallback when cups-pk-helper is not installed (e.g. Arch): use lpadmin (/usr/sbin or /sbin).
        const QString lpadminExe = findSystemExecutable(QStringLiteral("lpadmin"));
        if (lpadminExe.isEmpty()) {
          return {false, QStringLiteral("Printer setup requires cups-pk-helper or lpadmin")};
        }
        const QStringList args = {QStringLiteral("-p"), cleanName, QStringLiteral("-E"),
                                  QStringLiteral("-v"), cleanUri, QStringLiteral("-m"), cleanDriver};
        ProcessResult res = runProcessSync(lpadminExe, args, 15000);
        if (!res.ok() && isCupsAuthError(res.stderrText)) {
          const QString pkexecExe = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
          if (!pkexecExe.isEmpty()) {
            QStringList pkArgs = {lpadminExe};
            pkArgs.append(args);
            res = runProcessSync(pkexecExe, pkArgs, 45000);
          }
        }
        const bool ok = res.ok();
        return {ok, ok ? QString() : res.errorSummary(QStringLiteral("Could not add printer"))};
      },
      [cb = std::move(cb)](SettingsBackend* self, const std::pair<bool, QString>& res) {
        if (res.first) {
          self->printers()->refreshStatus();
        }
        if (cb) cb(res.first, res.second);
      });
}

void SettingsBackend::printTestPageAsync(const QString& queueName,
                                         std::function<void(bool ok, const QString& err)> cb) {
  const QString cleanQueue = queueName.trimmed();
  if (!PrintersBridge::isValidQueueName(cleanQueue)) {
    if (cb) cb(false, QStringLiteral("Invalid printer queue name"));
    return;
  }

  runAsync(
      [cleanQueue]() -> std::pair<bool, QString> {
        static const QStringList kTestFiles = {
            QStringLiteral("/usr/share/cups/data/testprint"),
            QStringLiteral("/usr/share/cups/data/default-testpage.pdf"),
        };
        QString testFile;
        for (const QString& candidate : kTestFiles) {
          if (QFileInfo::exists(candidate)) {
            testFile = candidate;
            break;
          }
        }

        ProcessResult res;
        if (!testFile.isEmpty()) {
          res = runProcessSync(QStringLiteral("lp"), {QStringLiteral("-d"), cleanQueue, testFile}, 15000);
        } else {
          const QByteArray textPage = "Printer Test Page\n";
          res = runProcessSync(QStringLiteral("lp"),
                               {QStringLiteral("-d"), cleanQueue, QStringLiteral("-t"), QStringLiteral("Test Page")},
                               15000, &textPage);
        }
        const bool ok = res.ok();
        return {ok, ok ? QString() : res.errorSummary(QStringLiteral("Failed to queue test page"))};
      },
      [cb = std::move(cb)](SettingsBackend*, const std::pair<bool, QString>& res) {
        if (cb) cb(res.first, res.second);
      });
}

// Color Management
void SettingsBackend::refreshColorDevicesAsync(std::function<void(const std::vector<ColorDeviceInfo>& devices)> cb) {
  runAsync(
      []() {
        std::vector<ColorDeviceInfo> devices;
        const ProcessResult res = runProcessSync(QStringLiteral("colormgr"), {QStringLiteral("get-devices")}, 10000);
        if (res.ok()) {
          ColorDeviceInfo cur;
          bool hasCur = false;
          QString curVendor;
          QString curObjectPath;
          bool inProfile = false;
          QString curProfileId;
          QString curProfileTitle;

          auto flushProfile = [&]() {
            if (!inProfile) return;
            const QString label = !curProfileTitle.isEmpty() ? curProfileTitle : curProfileId;
            if (!label.isEmpty()) {
              if (cur.activeProfile.isEmpty()) cur.activeProfile = label;
              cur.profiles.append(label);
            }
            inProfile = false;
            curProfileId.clear();
            curProfileTitle.clear();
          };

          auto flushDevice = [&]() {
            if (!hasCur) return;
            flushProfile();
            if (cur.id.isEmpty()) cur.id = curObjectPath;
            if (cur.model.isEmpty()) cur.model = curVendor.isEmpty() ? cur.id : curVendor;
            else if (!curVendor.isEmpty() && !cur.model.startsWith(curVendor, Qt::CaseInsensitive)) {
              cur.model = curVendor + QLatin1Char(' ') + cur.model;
            }
            if (!cur.id.isEmpty()) devices.push_back(std::move(cur));
            cur = ColorDeviceInfo{};
            hasCur = false;
            curVendor.clear();
            curObjectPath.clear();
          };

          const QStringList lines = res.stdoutText.split(QLatin1Char('\n'));
          for (const QString& rawLine : lines) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty()) continue;
            if (line.startsWith(QLatin1String("Object Path:"))) {
              flushDevice();
              hasCur = true;
              curObjectPath = line.mid(12).trimmed();
              continue;
            }
            if (!hasCur) continue;
            if (line.startsWith(QLatin1String("Profile ")) && line.endsWith(QLatin1Char(':'))) {
              flushProfile();
              inProfile = true;
              continue;
            }
            const int colon = line.indexOf(QLatin1Char(':'));
            if (colon <= 0) continue;
            const QString key = line.left(colon).trimmed();
            const QString val = line.mid(colon + 1).trimmed();
            if (inProfile) {
              if (key == QLatin1String("Profile ID")) curProfileId = val;
              else if (key == QLatin1String("Title")) curProfileTitle = val;
            } else {
              if (key == QLatin1String("Device ID")) cur.id = val;
              else if (key == QLatin1String("Model")) cur.model = val;
              else if (key == QLatin1String("Vendor")) curVendor = val;
              else if (key == QLatin1String("Type")) cur.kind = val;
              else if (key == QLatin1String("Enabled")) {
                cur.enabled = (val.compare(QLatin1String("no"), Qt::CaseInsensitive) != 0 &&
                               val.compare(QLatin1String("false"), Qt::CaseInsensitive) != 0);
              }
            }
          }
          flushDevice();
        }
        return devices;
      },
      [cb = std::move(cb)](SettingsBackend*, const std::vector<ColorDeviceInfo>& devices) {
        if (cb) cb(devices);
      });
}

void SettingsBackend::setColorDeviceEnabledAsync(const QString& deviceId, bool enabled,
                                                 std::function<void(bool ok)> cb) {
  const QString cleanId = deviceId.trimmed();
  if (cleanId.isEmpty() || cleanId.startsWith(QLatin1Char('-')) || hasControlChars(cleanId)) {
    if (cb) cb(false);
    return;
  }

  runAsync(
      [cleanId, enabled]() {
        const ProcessResult res = runProcessSync(
            QStringLiteral("colormgr"),
            {QStringLiteral("device-set-enabled"), cleanId, enabled ? QStringLiteral("true") : QStringLiteral("false")},
            10000);
        return res.ok();
      },
      [cb = std::move(cb)](SettingsBackend*, bool ok) {
        if (cb) cb(ok);
      });
}

// System About & Wallpaper Extras
QString SettingsBackend::systemHardwareModel() const {
  QString vendor = readDmiFile(QStringLiteral("sys_vendor"));
  QString product = readDmiFile(QStringLiteral("product_name"));
  if (vendor.isEmpty() && product.isEmpty()) {
    vendor = readDmiFile(QStringLiteral("board_vendor"));
    product = readDmiFile(QStringLiteral("board_name"));
  }
  if (!vendor.isEmpty() && !product.isEmpty()) {
    if (product.startsWith(vendor, Qt::CaseInsensitive)) return product;
    return vendor + QLatin1Char(' ') + product;
  }
  return !product.isEmpty() ? product : vendor;
}

QString SettingsBackend::systemFirmwareVersion() const {
  return readDmiFile(QStringLiteral("bios_version"));
}

void SettingsBackend::copyTextToClipboard(const QString& text) {
  if (QClipboard* cb = QGuiApplication::clipboard()) {
    cb->setText(text);
  }
}

void SettingsBackend::setCustomWallpaperDir(const QString& dirPath) {
  const QString trimmed = dirPath.trimmed();
  settings().bar().wallpaperDir.set(trimmed);
  scanWallpapersAsync();
}

} // namespace lerp::settings
