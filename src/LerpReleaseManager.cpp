#include "LerpReleaseManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#include <memory>
#include <utility>

namespace lerp::settings {

namespace {

constexpr int kMutatingTimeoutMs = 10 * 60 * 1000;
constexpr int kDoctorTimeoutMs = 60 * 1000;
constexpr int kKillGraceMs = 2000;

QString missingUpdaterMessage() {
  return QStringLiteral("Release updater not installed");
}

bool isExecutableFile(const QString& path) {
  if (path.isEmpty()) return false;
  const QFileInfo fi(path);
  return fi.exists() && fi.isFile() && fi.isExecutable();
}

bool isValidReleaseVersion(const QString& version) {
  if (version.isEmpty() || version == QLatin1String(".") || version == QLatin1String("..")) {
    return false;
  }
  return !version.contains(QLatin1Char('/')) && !version.contains(QLatin1Char('\\')) &&
         !version.contains(QChar(0));
}

QString firstNonEmptyLine(const QString& text) {
  const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (const QString& raw : lines) {
    const QString t = raw.trimmed();
    if (!t.isEmpty()) return t;
  }
  return {};
}

QString lastNonEmptyLine(const QString& text) {
  const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
    const QString t = it->trimmed();
    if (!t.isEmpty()) return t;
  }
  return {};
}

QString stripErrorPrefix(QString line) {
  line = line.trimmed();
  if (line.startsWith(QStringLiteral("error:"), Qt::CaseInsensitive)) {
    line = line.mid(6).trimmed();
  }
  return line;
}

} // namespace

LerpReleaseManager::LerpReleaseManager(QObject* parent) : QObject(parent) {
  reloadInfo();
}

LerpReleaseManager::~LerpReleaseManager() {
  if (m_doctorProc) {
    m_doctorProc->disconnect(this);
    if (m_doctorProc->state() != QProcess::NotRunning) {
      m_doctorProc->terminate();
      if (!m_doctorProc->waitForFinished(250)) {
        m_doctorProc->kill();
        m_doctorProc->waitForFinished(150);
      }
    }
  }
  // Mutating processes are unparented so closing Settings never interrupts an in-flight update or rollback.
  if (m_updateProc) m_updateProc->disconnect(this);
  if (m_rollbackProc) m_rollbackProc->disconnect(this);
}

QString LerpReleaseManager::findLerpUpExecutable() {
  const QStringList candidates = {
      QDir::homePath() + QStringLiteral("/.local/bin/lerp-up"),
      QStringLiteral("/usr/local/bin/lerp-up"),
      QString(kDefaultPrefix) + QStringLiteral("/current/bin/lerp-up"),
  };
  for (const QString& path : candidates) {
    if (isExecutableFile(path)) return path;
  }
  const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("lerp-up"));
  return isExecutableFile(fromPath) ? fromPath : QString{};
}

QString LerpReleaseManager::defaultLedgerPath() {
  const QString xdgState = qEnvironmentVariable("XDG_STATE_HOME").trimmed();
  const QString base = xdgState.isEmpty()
                           ? (QDir::homePath() + QStringLiteral("/.local/state"))
                           : xdgState;
  return base + QStringLiteral("/lerp/ledger.json");
}

QString LerpReleaseManager::formatReleaseTarget(const QString& targetPath, const QString& prefix) {
  if (targetPath.isEmpty()) return {};
  const QString cleanTarget = QDir::cleanPath(targetPath);
  const QString cleanPrefix =
      QDir::cleanPath(prefix.isEmpty() ? QString(kDefaultPrefix) : prefix);

  QString rel = cleanTarget;
  const QString prefixSlash = cleanPrefix.endsWith(QLatin1Char('/'))
                                  ? cleanPrefix
                                  : (cleanPrefix + QLatin1Char('/'));
  if (rel.startsWith(prefixSlash)) {
    rel = rel.mid(prefixSlash.size());
  }

  static const QString kReleases = QStringLiteral("releases/");
  if (rel.startsWith(kReleases)) {
    const QString after = rel.mid(kReleases.size());
    if (!after.isEmpty() && !after.contains(QLatin1Char('/'))) {
      return after;
    }
    return rel;
  }

  const QString baseName = QFileInfo(cleanTarget).fileName();
  return baseName.isEmpty() ? cleanTarget : baseName;
}

LerpReleaseInfo LerpReleaseManager::inspectRelease(const QString& ledgerPath,
                                                   const QString& defaultPrefix,
                                                   const std::optional<QString>& lerpUpOverride) {
  LerpReleaseInfo info;
  const QString effLedgerPath = ledgerPath.isEmpty() ? defaultLedgerPath() : ledgerPath;
  const QString effDefaultPrefix =
      defaultPrefix.isEmpty() ? QString(kDefaultPrefix) : defaultPrefix;
  info.prefix = effDefaultPrefix;
  info.lerpUpPath = lerpUpOverride.has_value() ? *lerpUpOverride : findLerpUpExecutable();

  QFile f(effLedgerPath);
  if (f.exists() && f.open(QIODevice::ReadOnly)) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonObject obj = doc.object();
      const QString ver = obj.value(QStringLiteral("version")).toString().trimmed();
      if (!ver.isEmpty()) {
        info.hasLedger = true;
        info.version = ver;
        const QString ch = obj.value(QStringLiteral("channel")).toString().trimmed().toLower();
        info.channel = ch.isEmpty() ? QStringLiteral("stable") : ch;
        const QString prevVer = obj.value(QStringLiteral("previous_version")).toString().trimmed();
        if (isValidReleaseVersion(prevVer)) info.previousVersion = prevVer;
        const QString pref = obj.value(QStringLiteral("prefix")).toString().trimmed();
        if (!pref.isEmpty()) info.prefix = QDir::cleanPath(pref);
      }
    }
  }

  const QDir prefixDir(info.prefix);
  const QFileInfo curFi(prefixDir.filePath(QStringLiteral("current")));
  if (curFi.isSymLink() || curFi.exists()) {
    QString currentTarget = curFi.isSymLink() ? curFi.symLinkTarget() : curFi.canonicalFilePath();
    if (currentTarget.isEmpty() && !curFi.isSymLink()) currentTarget = curFi.absoluteFilePath();
    if (!currentTarget.isEmpty() && QFileInfo::exists(currentTarget)) {
      info.hasCurrentLink = true;
      info.currentTargetLabel = formatReleaseTarget(currentTarget, info.prefix);
    }
  }

  if (info.hasLedger && isValidReleaseVersion(info.previousVersion)) {
    const QString prevRelRoot =
        prefixDir.filePath(QStringLiteral("releases/") + info.previousVersion);
    const QString prevRuntime = prevRelRoot + QStringLiteral("/runtime");
    if (QFileInfo(prevRuntime).isDir()) {
      info.previousTargetLabel = QStringLiteral("releases/%1/runtime").arg(info.previousVersion);
      info.rollbackAvailable = true;
    } else if (QFileInfo(prevRelRoot).isDir()) {
      info.previousTargetLabel = info.previousVersion;
      info.rollbackAvailable = true;
    }
  }

  return info;
}

DoctorReport LerpReleaseManager::parseDoctorOutput(const QString& stdoutText,
                                                   const QString& stderrText,
                                                   int exitCode) {
  DoctorReport rep;

  QString combined = stdoutText.trimmed();
  const QString errTrim = stderrText.trimmed();
  if (!errTrim.isEmpty()) {
    if (!combined.isEmpty()) combined += QLatin1Char('\n');
    combined += errTrim;
  }
  rep.rawOutput = combined;

  DoctorStatus explicitStatus = DoctorStatus::Unknown;
  const QStringList lines = combined.split(QLatin1Char('\n'));
  for (const QString& raw : lines) {
    const QString line = raw.trimmed();
    if (line.isEmpty()) continue;

    std::optional<DoctorCheckStatus> checkStatus;
    QString rest;
    if (line.startsWith(QStringLiteral("[PASS]"))) {
      checkStatus = DoctorCheckStatus::Pass;
      rest = line.mid(6).trimmed();
      ++rep.passCount;
    } else if (line.startsWith(QStringLiteral("[WARN]"))) {
      checkStatus = DoctorCheckStatus::Warn;
      rest = line.mid(6).trimmed();
      ++rep.warnCount;
    } else if (line.startsWith(QStringLiteral("[FAIL]"))) {
      checkStatus = DoctorCheckStatus::Fail;
      rest = line.mid(6).trimmed();
      ++rep.failCount;
    }

    if (checkStatus.has_value()) {
      const int colon = rest.indexOf(QStringLiteral(": "));
      DoctorCheckItem item;
      item.status = *checkStatus;
      if (colon > 0) {
        item.name = rest.left(colon).trimmed();
        item.detail = rest.mid(colon + 2).trimmed();
      } else {
        item.name = rest;
      }
      rep.checks.push_back(std::move(item));
      continue;
    }

    if (line.startsWith(QStringLiteral("Doctor result:"), Qt::CaseInsensitive)) {
      rep.summaryLine = line;
      const QString tail = line.mid(14).trimmed().toUpper();
      if (tail.contains(QStringLiteral("BROKEN")) ||
          tail.contains(QStringLiteral("CRITICAL")) ||
          tail.contains(QStringLiteral("FAIL"))) {
        explicitStatus = DoctorStatus::Broken;
      } else if (tail.contains(QStringLiteral("DEGRADED")) ||
                 tail.contains(QStringLiteral("WARN"))) {
        explicitStatus = DoctorStatus::Degraded;
      } else if (tail.contains(QStringLiteral("HEALTHY"))) {
        explicitStatus = DoctorStatus::Healthy;
      }
    }
  }

  if (rep.failCount > 0 || explicitStatus == DoctorStatus::Broken || exitCode != 0) {
    rep.status = DoctorStatus::Broken;
  } else if (rep.warnCount > 0 || explicitStatus == DoctorStatus::Degraded) {
    rep.status = DoctorStatus::Degraded;
  } else if (rep.passCount > 0 || explicitStatus == DoctorStatus::Healthy) {
    rep.status = DoctorStatus::Healthy;
  } else {
    rep.status = DoctorStatus::Unknown;
  }

  if (rep.summaryLine.isEmpty()) {
    switch (rep.status) {
      case DoctorStatus::Healthy:
        rep.summaryLine = QStringLiteral("All health checks passed");
        break;
      case DoctorStatus::Degraded:
        rep.summaryLine = QStringLiteral("Completed with warnings");
        break;
      case DoctorStatus::Broken: {
        const QString errLine = stripErrorPrefix(firstNonEmptyLine(errTrim));
        rep.summaryLine = errLine.isEmpty() ? QStringLiteral("Health check failed") : errLine;
        break;
      }
      case DoctorStatus::Unknown:
        rep.summaryLine = QStringLiteral("No health check output");
        break;
    }
  }

  return rep;
}

QString LerpReleaseManager::extractUpdateVersion(const QString& stdoutText) {
  static const QRegularExpression kUpdatedRe(
      QStringLiteral(R"(Updated\s+Lerp\s+\S+\s*->\s*(\S+))"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch m = kUpdatedRe.match(stdoutText);
  return m.hasMatch() ? m.captured(1).trimmed() : QString{};
}

QString LerpReleaseManager::extractRollbackVersion(const QString& stdoutText) {
  static const QRegularExpression kRolledRe(
      QStringLiteral(R"(Rolled\s+back\s+Lerp\s+to\s+(\S+))"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch m = kRolledRe.match(stdoutText);
  return m.hasMatch() ? m.captured(1).trimmed() : QString{};
}

QString LerpReleaseManager::extractErrorSummary(const QString& stderrText,
                                                const QString& stdoutText,
                                                const QString& fallback) {
  if (const QString errLine = stripErrorPrefix(lastNonEmptyLine(stderrText)); !errLine.isEmpty()) {
    return errLine;
  }
  if (const QString outLine = stripErrorPrefix(lastNonEmptyLine(stdoutText)); !outLine.isEmpty()) {
    return outLine;
  }
  return fallback;
}

void LerpReleaseManager::setTestOverrides(const QString& ledgerPath,
                                          const QString& defaultPrefix,
                                          const QString& lerpUpOverride) {
  m_useTestOverrides = true;
  m_testLedgerPath = ledgerPath;
  m_testDefaultPrefix = defaultPrefix;
  m_testLerpUpPath = lerpUpOverride;
  refreshInfo();
}

void LerpReleaseManager::reloadInfo() {
  if (m_useTestOverrides) {
    m_info = inspectRelease(m_testLedgerPath, m_testDefaultPrefix, m_testLerpUpPath);
  } else {
    m_info = inspectRelease();
  }
}

void LerpReleaseManager::refreshInfo() {
  reloadInfo();
  emit stateChanged();
}

void LerpReleaseManager::runLerpUp(const ProcessSpec& spec,
                                   std::function<void(const ProcessResult&)> onDone) {
  auto* proc = new QProcess(spec.detachOnDestroy ? nullptr : this);
  this->*(spec.slot) = proc;

  if (spec.preferPkexec) {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LERP_UP_PREFER_PKEXEC"), QStringLiteral("1"));
    proc->setProcessEnvironment(env);
  }

  // Own cleanup on the process itself so unparented mutating processes still
  // deleteLater() cleanly even if LerpReleaseManager is destroyed mid-flight.
  connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), proc,
          &QObject::deleteLater);
  connect(proc, &QProcess::errorOccurred, proc, [proc](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart) proc->deleteLater();
  });

  auto* watchdog = new QTimer(proc);
  watchdog->setSingleShot(true);

  auto handled = std::make_shared<bool>(false);
  QPointer<LerpReleaseManager> self(this);
  QPointer<QProcess> safeProc(proc);
  QPointer<QTimer> safeWatchdog(watchdog);

  auto complete = [self, safeWatchdog, handled, slot = spec.slot,
                   onDone = std::move(onDone)](const ProcessResult& res) {
    if (*handled) return;
    *handled = true;
    if (QTimer* w = safeWatchdog.data()) w->stop();
    LerpReleaseManager* mgr = self.data();
    if (!mgr) return;
    (mgr->*slot).clear();
    onDone(res);
  };

  connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
          [safeProc, complete](int exitCode, QProcess::ExitStatus exitStatus) {
            QProcess* p = safeProc.data();
            ProcessResult res;
            res.exitCode = exitCode;
            res.exitStatus = exitStatus;
            if (p) {
              res.stdoutText = QString::fromUtf8(p->readAllStandardOutput());
              res.stderrText = QString::fromUtf8(p->readAllStandardError());
              if (exitStatus != QProcess::NormalExit) {
                res.errorString = p->errorString();
              }
            }
            complete(res);
          });

  connect(proc, &QProcess::errorOccurred, this,
          [safeProc, complete](QProcess::ProcessError error) {
            // Only FailedToStart skips finished(); let finished() deliver CrashExit with full output.
            if (error != QProcess::FailedToStart) return;
            QProcess* p = safeProc.data();
            ProcessResult res;
            res.failedToStart = true;
            res.errorString = p ? p->errorString() : QStringLiteral("Failed to start release updater");
            complete(res);
          });

  connect(watchdog, &QTimer::timeout, this,
          [safeProc, complete, msg = spec.timeoutMessage]() {
            ProcessResult res;
            res.timedOut = true;
            res.errorString = msg;
            if (QProcess* p = safeProc.data()) {
              res.stdoutText = QString::fromUtf8(p->readAllStandardOutput());
              res.stderrText = QString::fromUtf8(p->readAllStandardError());
              if (p->state() != QProcess::NotRunning) {
                p->terminate();
                QTimer::singleShot(kKillGraceMs, p, [safeProc]() {
                  if (QProcess* live = safeProc.data();
                      live && live->state() != QProcess::NotRunning) {
                    live->kill();
                  }
                });
              }
            }
            complete(res);
          });

  emit stateChanged();
  proc->start(m_info.lerpUpPath, spec.args);
  proc->closeWriteChannel();
  if (!*handled && proc->state() != QProcess::NotRunning) {
    watchdog->start(spec.timeoutMs);
  }
}

void LerpReleaseManager::startUpdate() {
  if (isMutating()) return;
  reloadInfo();
  if (!m_info.hasLerpUp()) {
    m_updateOutcome = ReleaseOpOutcome{false, missingUpdaterMessage()};
    emit updateFinished(false, m_updateOutcome->headline);
    emit stateChanged();
    return;
  }

  m_updateOutcome.reset();
  runLerpUp(
      {
          .slot = &LerpReleaseManager::m_updateProc,
          .args = {QStringLiteral("update"), QStringLiteral("--yes")},
          .detachOnDestroy = true,
          .preferPkexec = true,
          .timeoutMs = kMutatingTimeoutMs,
          .timeoutMessage = QStringLiteral("Update timed out"),
      },
      [this](const ProcessResult& res) {
        reloadInfo();

        ReleaseOpOutcome out;
        out.ok = res.ok();
        if (out.ok) {
          QString ver = m_info.hasLedger ? m_info.version : QString{};
          if (ver.isEmpty()) ver = extractUpdateVersion(res.stdoutText);
          out.headline = ver.isEmpty()
                             ? QStringLiteral("Update complete — log out or reboot to apply")
                             : QStringLiteral("Updated to %1 — log out or reboot to apply").arg(ver);
        } else if (res.timedOut || res.failedToStart) {
          out.headline = res.errorString;
        } else {
          const QString fallback = res.errorString.isEmpty()
                                       ? QStringLiteral("Update failed (exit code %1)").arg(res.exitCode)
                                       : res.errorString;
          out.headline = extractErrorSummary(res.stderrText, res.stdoutText, fallback);
        }

        m_updateOutcome = out;
        emit updateFinished(out.ok, out.headline);
        emit stateChanged();
      });
}

void LerpReleaseManager::startRollback() {
  if (isMutating()) return;
  reloadInfo();
  if (!m_info.hasLerpUp()) {
    m_rollbackOutcome = ReleaseOpOutcome{false, missingUpdaterMessage()};
    emit rollbackFinished(false, m_rollbackOutcome->headline);
    emit stateChanged();
    return;
  }

  const QString requestedTarget = m_info.previousTargetLabel;
  m_rollbackOutcome.reset();
  runLerpUp(
      {
          .slot = &LerpReleaseManager::m_rollbackProc,
          .args = {QStringLiteral("rollback"), QStringLiteral("--yes")},
          .detachOnDestroy = true,
          .preferPkexec = true,
          .timeoutMs = kMutatingTimeoutMs,
          .timeoutMessage = QStringLiteral("Rollback timed out"),
      },
      [this, requestedTarget](const ProcessResult& res) {
        reloadInfo();

        ReleaseOpOutcome out;
        out.ok = res.ok();
        if (out.ok) {
          QString ver = m_info.hasLedger ? m_info.version : QString{};
          if (ver.isEmpty()) ver = extractRollbackVersion(res.stdoutText);
          if (ver.isEmpty()) ver = requestedTarget;
          out.headline = ver.isEmpty()
                             ? QStringLiteral("Rolled back — log out or reboot to apply")
                             : QStringLiteral("Rolled back to %1 — log out or reboot to apply").arg(ver);
        } else if (res.timedOut || res.failedToStart) {
          out.headline = res.errorString;
        } else {
          const QString fallback = res.errorString.isEmpty()
                                       ? QStringLiteral("Rollback failed (exit code %1)").arg(res.exitCode)
                                       : res.errorString;
          out.headline = extractErrorSummary(res.stderrText, res.stdoutText, fallback);
        }

        m_rollbackOutcome = out;
        emit rollbackFinished(out.ok, out.headline);
        emit stateChanged();
      });
}

void LerpReleaseManager::startDoctor() {
  if (isDoctorRunning()) return;
  reloadInfo();
  if (!m_info.hasLerpUp()) {
    DoctorReport rep;
    rep.status = DoctorStatus::Broken;
    rep.summaryLine = missingUpdaterMessage();
    rep.rawOutput = QStringLiteral("Install lerp-up in ~/.local/bin or /usr/local/bin to run health checks.");
    m_doctorReport = rep;
    emit doctorFinished(rep);
    emit stateChanged();
    return;
  }

  runLerpUp(
      {
          .slot = &LerpReleaseManager::m_doctorProc,
          .args = {QStringLiteral("doctor")},
          .detachOnDestroy = false,
          .preferPkexec = false,
          .timeoutMs = kDoctorTimeoutMs,
          .timeoutMessage = QStringLiteral("Health check timed out"),
      },
      [this](const ProcessResult& res) {
        const int effCode = (res.timedOut || res.failedToStart || res.exitStatus != QProcess::NormalExit)
                                ? 1
                                : res.exitCode;
        const QString effErr = res.stderrText.isEmpty() ? res.errorString : res.stderrText;
        DoctorReport rep = parseDoctorOutput(res.stdoutText, effErr, effCode);
        if (res.timedOut) {
          rep.status = DoctorStatus::Broken;
          rep.summaryLine = res.errorString;
        }
        m_doctorReport = rep;
        emit doctorFinished(rep);
        emit stateChanged();
      });
}

} // namespace lerp::settings
