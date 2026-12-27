#include "LerpReleaseManager.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <utility>

using lerp::settings::DoctorCheckStatus;
using lerp::settings::DoctorReport;
using lerp::settings::DoctorStatus;
using lerp::settings::LerpReleaseInfo;
using lerp::settings::LerpReleaseManager;

#define CHECK(cond)                                                                                \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      std::cerr << "FAIL at " << __FILE__ << ":" << __LINE__ << ": " #cond "\n";                   \
      return 1;                                                                                    \
    }                                                                                              \
  } while (false)

namespace {

bool writeFile(const QString& path, const QByteArray& content, bool executable = false) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  if (f.write(content) != content.size()) return false;
  f.close();
  if (executable) {
    return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                           QFileDevice::ExeGroup);
  }
  return true;
}

template <typename Sender, typename Signal, typename Handler, typename Trigger>
bool waitForSignal(Sender* sender, Signal signal, Handler&& onSignal, Trigger&& trigger,
                   int timeoutMs = 5000) {
  QEventLoop loop;
  bool fired = false;
  const auto conn = QObject::connect(sender, signal, &loop, [&](auto&&... args) {
    fired = true;
    onSignal(std::forward<decltype(args)>(args)...);
    loop.quit();
  });
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(timeoutMs);
  trigger();
  if (!fired) loop.exec();
  QObject::disconnect(conn);
  return fired;
}

int testFormatReleaseTarget() {
  CHECK(LerpReleaseManager::formatReleaseTarget(
            QStringLiteral("/opt/lerp/releases/20261227-010223"), QStringLiteral("/opt/lerp")) ==
        QStringLiteral("20261227-010223"));
  CHECK(LerpReleaseManager::formatReleaseTarget(
            QStringLiteral("/opt/lerp/releases/nightly/runtime"), QStringLiteral("/opt/lerp")) ==
        QStringLiteral("releases/nightly/runtime"));
  CHECK(LerpReleaseManager::formatReleaseTarget(
            QStringLiteral("/custom/other/path"), QStringLiteral("/opt/lerp")) ==
        QStringLiteral("path"));
  return 0;
}

int testInspectLedgerAndSymlinks() {
  QTemporaryDir tmp;
  CHECK(tmp.isValid());
  const QDir root(tmp.path());
  const QString prefix = root.filePath(QStringLiteral("opt-lerp"));
  CHECK(root.mkpath(QStringLiteral("opt-lerp/releases/nightly-v2/runtime")));
  CHECK(root.mkpath(QStringLiteral("opt-lerp/releases/nightly-v1/runtime")));
  CHECK(QFile::link(prefix + QStringLiteral("/releases/nightly-v2/runtime"),
                    prefix + QStringLiteral("/current")));
  CHECK(QFile::link(prefix + QStringLiteral("/releases/nightly-v1/runtime"),
                    prefix + QStringLiteral("/previous")));

  const QString ledgerPath = root.filePath(QStringLiteral("ledger.json"));
  const QByteArray ledgerJson = QStringLiteral(R"({
    "version": "nightly-v2",
    "previous_version": "nightly-v1",
    "prefix": "%1",
    "channel": "nightly"
  })").arg(prefix).toUtf8();
  CHECK(writeFile(ledgerPath, ledgerJson));

  const LerpReleaseInfo info =
      LerpReleaseManager::inspectRelease(ledgerPath, prefix, QStringLiteral("/bin/true"));
  CHECK(info.hasLedger);
  CHECK(info.version == QStringLiteral("nightly-v2"));
  CHECK(info.channel == QStringLiteral("nightly"));
  CHECK(info.previousVersion == QStringLiteral("nightly-v1"));
  CHECK(info.hasCurrentLink);
  CHECK(info.currentTargetLabel == QStringLiteral("releases/nightly-v2/runtime"));
  CHECK(info.rollbackAvailable);
  CHECK(info.previousTargetLabel == QStringLiteral("releases/nightly-v1/runtime"));

  // Dev build without ledger: symlinks alone must not enable rollback.
  const QString devPrefix = root.filePath(QStringLiteral("dev-lerp"));
  CHECK(root.mkpath(QStringLiteral("dev-lerp/releases/20261227-010317")));
  CHECK(root.mkpath(QStringLiteral("dev-lerp/releases/20261227-010223")));
  CHECK(QFile::link(devPrefix + QStringLiteral("/releases/20261227-010317"),
                    devPrefix + QStringLiteral("/current")));
  CHECK(QFile::link(devPrefix + QStringLiteral("/releases/20261227-010223"),
                    devPrefix + QStringLiteral("/previous")));

  const LerpReleaseInfo devInfo = LerpReleaseManager::inspectRelease(
      root.filePath(QStringLiteral("nonexistent-ledger.json")), devPrefix, QString{});
  CHECK(!devInfo.hasLedger);
  CHECK(devInfo.hasCurrentLink);
  CHECK(devInfo.currentTargetLabel == QStringLiteral("20261227-010317"));
  CHECK(!devInfo.rollbackAvailable);
  CHECK(devInfo.previousTargetLabel.isEmpty());
  CHECK(!devInfo.hasLerpUp());

  // Broken current symlink must not report hasCurrentLink.
  const QString brokenPrefix = root.filePath(QStringLiteral("broken-lerp"));
  CHECK(root.mkpath(QStringLiteral("broken-lerp")));
  CHECK(QFile::link(brokenPrefix + QStringLiteral("/releases/deleted/runtime"),
                    brokenPrefix + QStringLiteral("/current")));
  const LerpReleaseInfo brokenInfo = LerpReleaseManager::inspectRelease(
      root.filePath(QStringLiteral("missing.json")), brokenPrefix, QString{});
  CHECK(!brokenInfo.hasCurrentLink);
  CHECK(brokenInfo.currentTargetLabel.isEmpty());

  // Path-traversal previous_version values must be rejected even if the outside directory exists.
  CHECK(root.mkpath(QStringLiteral("opt-lerp/outside/runtime")));
  const QStringList badVersions = {
      QStringLiteral("../outside"),
      QStringLiteral(".."),
      QStringLiteral("."),
      QStringLiteral("a/b"),
      QStringLiteral(R"(a\b)"),
  };
  for (const QString& bad : badVersions) {
    const QString badLedger = root.filePath(QStringLiteral("bad-ledger.json"));
    const QJsonObject obj{
        {QStringLiteral("version"), QStringLiteral("nightly-v2")},
        {QStringLiteral("previous_version"), bad},
        {QStringLiteral("prefix"), prefix},
        {QStringLiteral("channel"), QStringLiteral("nightly")},
    };
    CHECK(writeFile(badLedger, QJsonDocument(obj).toJson()));
    const LerpReleaseInfo badInfo =
        LerpReleaseManager::inspectRelease(badLedger, prefix, QStringLiteral("/bin/true"));
    CHECK(badInfo.hasLedger);
    CHECK(badInfo.previousVersion.isEmpty());
    CHECK(!badInfo.rollbackAvailable);
    CHECK(badInfo.previousTargetLabel.isEmpty());
  }

  // Unmanaged state (neither ledger nor current symlink).
  const LerpReleaseInfo unmanaged = LerpReleaseManager::inspectRelease(
      root.filePath(QStringLiteral("missing.json")), root.filePath(QStringLiteral("empty-prefix")),
      QString{});
  CHECK(!unmanaged.hasLedger);
  CHECK(!unmanaged.hasCurrentLink);
  CHECK(!unmanaged.rollbackAvailable);
  return 0;
}

int testDoctorParser() {
  const QString healthyOut = QStringLiteral(
      "Lerp Doctor (prefix: /opt/lerp)\n\n"
      "  [PASS] Active runtime: /opt/lerp/current -> releases/nightly/runtime\n"
      "  [PASS] ABI shims: /opt/lerp/current/abi-shims initialized\n"
      "  [PASS] Runtime ldd audit: 0 missing shared libraries\n\n"
      "Doctor result: HEALTHY\n");
  const DoctorReport healthy = LerpReleaseManager::parseDoctorOutput(healthyOut, {}, 0);
  CHECK(healthy.status == DoctorStatus::Healthy);
  CHECK(healthy.passCount == 3);
  CHECK(healthy.warnCount == 0);
  CHECK(healthy.failCount == 0);
  CHECK(!healthy.hasIssues());
  CHECK(healthy.checks.size() == 3);
  CHECK(healthy.checks[0].status == DoctorCheckStatus::Pass);

  const QString degradedOut = QStringLiteral(
      "  [PASS] Active runtime: ok\n"
      "  [WARN] Greeter: greetd not installed\n"
      "Doctor result: DEGRADED\n");
  const DoctorReport degraded = LerpReleaseManager::parseDoctorOutput(degradedOut, {}, 0);
  CHECK(degraded.status == DoctorStatus::Degraded);
  CHECK(degraded.passCount == 1);
  CHECK(degraded.warnCount == 1);
  CHECK(degraded.failCount == 0);
  CHECK(degraded.hasIssues());
  CHECK(degraded.checks[1].status == DoctorCheckStatus::Warn);

  const QString brokenOut = QStringLiteral(
      "  [PASS] Active runtime: ok\n"
      "  [WARN] Optional portal: missing\n"
      "  [FAIL] ABI shims: directory missing\n"
      "Doctor result: 1 critical issue(s) found\n");
  const DoctorReport broken = LerpReleaseManager::parseDoctorOutput(brokenOut, {}, 1);
  CHECK(broken.status == DoctorStatus::Broken);
  CHECK(broken.passCount == 1);
  CHECK(broken.warnCount == 1);
  CHECK(broken.failCount == 1);
  CHECK(broken.hasIssues());
  CHECK(broken.checks[2].status == DoctorCheckStatus::Fail);

  // Exit 0 with empty or unparseable output must be Unknown, not Healthy.
  const DoctorReport emptyOk = LerpReleaseManager::parseDoctorOutput({}, {}, 0);
  CHECK(emptyOk.status == DoctorStatus::Unknown);
  CHECK(!emptyOk.hasIssues());

  const DoctorReport garbageOk =
      LerpReleaseManager::parseDoctorOutput(QStringLiteral("unexpected output\n"), {}, 0);
  CHECK(garbageOk.status == DoctorStatus::Unknown);

  CHECK(LerpReleaseManager::extractUpdateVersion(QStringLiteral("Updated Lerp nightly -> nightly-v2\n")) ==
        QStringLiteral("nightly-v2"));
  CHECK(LerpReleaseManager::extractRollbackVersion(QStringLiteral("Rolled back Lerp to 0.1.0\n")) ==
        QStringLiteral("0.1.0"));
  CHECK(LerpReleaseManager::extractErrorSummary(QStringLiteral("error: network unreachable\n"), {},
                                                QStringLiteral("fallback")) ==
        QStringLiteral("network unreachable"));
  return 0;
}

int testAsyncProcessFlows() {
  QTemporaryDir tmp;
  CHECK(tmp.isValid());
  const QDir root(tmp.path());
  const QString prefix = root.filePath(QStringLiteral("opt"));
  CHECK(root.mkpath(QStringLiteral("opt/releases/v1/runtime")));
  CHECK(root.mkpath(QStringLiteral("opt/releases/v2/runtime")));
  CHECK(QFile::link(prefix + QStringLiteral("/releases/v1/runtime"),
                    prefix + QStringLiteral("/current")));

  const QString ledgerPath = root.filePath(QStringLiteral("ledger.json"));
  const QString mockScript = root.filePath(QStringLiteral("mock-lerp-up.sh"));
  const QByteArray scriptBody = QStringLiteral(R"(#!/usr/bin/env bash
set -euo pipefail
cmd="${1:-}"
case "$cmd" in
  update)
    if [[ "${LERP_UP_PREFER_PKEXEC:-}" != "1" ]]; then
      echo "error: missing LERP_UP_PREFER_PKEXEC" >&2
      exit 2
    fi
    echo "Updated Lerp v1 -> v2"
    ;;
  rollback)
    if [[ "${LERP_UP_PREFER_PKEXEC:-}" != "1" ]]; then
      echo "error: missing LERP_UP_PREFER_PKEXEC" >&2
      exit 2
    fi
    echo "Rolled back Lerp to v1"
    ;;
  doctor)
    if [[ -n "${LERP_UP_PREFER_PKEXEC:-}" ]]; then
      echo "error: doctor should not set LERP_UP_PREFER_PKEXEC" >&2
      exit 2
    fi
    echo "  [PASS] Active runtime: ok"
    echo "  [WARN] Greeter: optional"
    echo "Doctor result: HEALTHY"
    ;;
  *)
    echo "error: unknown command" >&2
    exit 1
    ;;
esac
)").toUtf8();
  CHECK(writeFile(mockScript, scriptBody, true));

  LerpReleaseManager mgr;
  mgr.setTestOverrides(ledgerPath, prefix, mockScript);

  {
    bool gotOk = false;
    bool startedRunning = false;
    QString gotMsg;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::updateFinished,
        [&](bool ok, const QString& msg) {
          gotOk = ok;
          gotMsg = msg;
        },
        [&]() {
          mgr.startUpdate();
          startedRunning = mgr.isUpdateRunning();
        }));
    CHECK(startedRunning);
    CHECK(!mgr.isUpdateRunning());
    CHECK(gotOk);
    CHECK(gotMsg.contains(QStringLiteral("v2")));
    CHECK(gotMsg.contains(QStringLiteral("log out or reboot")));
    CHECK(mgr.lastUpdateOutcome().has_value());
    CHECK(mgr.lastUpdateOutcome()->ok);
  }

  // Prefer structured ledger.json version over stdout regex scraping.
  CHECK(writeFile(ledgerPath,
                  QStringLiteral(R"({"version":"v3-ledger","prefix":"%1","channel":"stable"})")
                      .arg(prefix)
                      .toUtf8()));
  {
    bool gotOk = false;
    QString gotMsg;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::updateFinished,
        [&](bool ok, const QString& msg) {
          gotOk = ok;
          gotMsg = msg;
        },
        [&]() { mgr.startUpdate(); }));
    CHECK(gotOk);
    CHECK(gotMsg.contains(QStringLiteral("v3-ledger")));
  }
  CHECK(QFile::remove(ledgerPath));

  {
    bool gotOk = false;
    bool startedRunning = false;
    QString gotMsg;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::rollbackFinished,
        [&](bool ok, const QString& msg) {
          gotOk = ok;
          gotMsg = msg;
        },
        [&]() {
          mgr.startRollback();
          startedRunning = mgr.isRollbackRunning();
        }));
    CHECK(startedRunning);
    CHECK(!mgr.isRollbackRunning());
    CHECK(gotOk);
    CHECK(gotMsg.contains(QStringLiteral("v1")));
  }

  {
    DoctorReport gotRep;
    bool startedRunning = false;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::doctorFinished,
        [&](const DoctorReport& rep) { gotRep = rep; },
        [&]() {
          mgr.startDoctor();
          startedRunning = mgr.isDoctorRunning();
        }));
    CHECK(startedRunning);
    CHECK(!mgr.isDoctorRunning());
    CHECK(gotRep.status == DoctorStatus::Degraded);
    CHECK(gotRep.passCount == 1);
    CHECK(gotRep.warnCount == 1);
    CHECK(mgr.lastDoctorReport().has_value());
  }

  // Non-zero exit code handling.
  const QString failingScript = root.filePath(QStringLiteral("failing-lerp-up.sh"));
  CHECK(writeFile(failingScript,
                  QByteArray("#!/usr/bin/env bash\necho 'error: permission denied' >&2\nexit 1\n"),
                  true));
  mgr.setTestOverrides(ledgerPath, prefix, failingScript);
  {
    bool gotOk = true;
    QString gotMsg;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::updateFinished,
        [&](bool ok, const QString& msg) {
          gotOk = ok;
          gotMsg = msg;
        },
        [&]() { mgr.startUpdate(); }));
    CHECK(!mgr.isUpdateRunning());
    CHECK(!gotOk);
    CHECK(gotMsg == QStringLiteral("permission denied"));
  }
  {
    DoctorReport gotRep;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::doctorFinished,
        [&](const DoctorReport& rep) { gotRep = rep; },
        [&]() { mgr.startDoctor(); }));
    CHECK(!mgr.isDoctorRunning());
    CHECK(gotRep.status == DoctorStatus::Broken);
    CHECK(gotRep.summaryLine == QStringLiteral("permission denied"));
  }

  // Missing lerp-up executable handling.
  mgr.setTestOverrides(ledgerPath, prefix, QString{});
  CHECK(!mgr.info().hasLerpUp());
  {
    bool gotOk = true;
    QString gotMsg;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::updateFinished,
        [&](bool ok, const QString& msg) {
          gotOk = ok;
          gotMsg = msg;
        },
        [&]() { mgr.startUpdate(); }));
    CHECK(!mgr.isUpdateRunning());
    CHECK(!gotOk);
    CHECK(gotMsg == QStringLiteral("Release updater not installed"));
  }
  {
    bool gotOk = true;
    QString gotMsg;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::rollbackFinished,
        [&](bool ok, const QString& msg) {
          gotOk = ok;
          gotMsg = msg;
        },
        [&]() { mgr.startRollback(); }));
    CHECK(!mgr.isRollbackRunning());
    CHECK(!gotOk);
    CHECK(gotMsg == QStringLiteral("Release updater not installed"));
  }
  {
    DoctorReport gotRep;
    CHECK(waitForSignal(
        &mgr, &LerpReleaseManager::doctorFinished,
        [&](const DoctorReport& rep) { gotRep = rep; },
        [&]() { mgr.startDoctor(); }));
    CHECK(!mgr.isDoctorRunning());
    CHECK(gotRep.status == DoctorStatus::Broken);
    CHECK(gotRep.summaryLine == QStringLiteral("Release updater not installed"));
  }

  return 0;
}

} // namespace

int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);
  if (int rc = testFormatReleaseTarget(); rc != 0) return rc;
  if (int rc = testInspectLedgerAndSymlinks(); rc != 0) return rc;
  if (int rc = testDoctorParser(); rc != 0) return rc;
  if (int rc = testAsyncProcessFlows(); rc != 0) return rc;
  std::cout << "All LerpReleaseManager tests passed.\n";
  return 0;
}
