#pragma once

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace lerp::settings {

struct LerpReleaseInfo {
  bool hasLedger = false;
  QString version;
  QString channel;
  QString previousVersion;
  QString prefix;

  bool hasCurrentLink = false;
  QString currentTargetLabel;

  QString previousTargetLabel;
  bool rollbackAvailable = false;

  QString lerpUpPath;

  [[nodiscard]] bool hasLerpUp() const noexcept { return !lerpUpPath.isEmpty(); }
};

enum class DoctorStatus {
  Unknown,
  Healthy,
  Degraded,
  Broken,
};

enum class DoctorCheckStatus {
  Pass,
  Warn,
  Fail,
};

struct DoctorCheckItem {
  DoctorCheckStatus status = DoctorCheckStatus::Pass;
  QString name;
  QString detail;
};

struct DoctorReport {
  DoctorStatus status = DoctorStatus::Unknown;
  int passCount = 0;
  int warnCount = 0;
  int failCount = 0;
  QString summaryLine;
  QString rawOutput;
  std::vector<DoctorCheckItem> checks;

  [[nodiscard]] bool hasIssues() const noexcept {
    return warnCount > 0 || failCount > 0 || status == DoctorStatus::Degraded ||
           status == DoctorStatus::Broken;
  }
};

struct ReleaseOpOutcome {
  bool ok = false;
  QString headline;
};

class LerpReleaseManager final : public QObject {
  Q_OBJECT
public:
  static constexpr QLatin1StringView kDefaultPrefix{"/opt/lerp"};

  explicit LerpReleaseManager(QObject* parent = nullptr);
  ~LerpReleaseManager() override;

  [[nodiscard]] static QString findLerpUpExecutable();
  [[nodiscard]] static QString defaultLedgerPath();
  [[nodiscard]] static QString formatReleaseTarget(const QString& targetPath, const QString& prefix);
  [[nodiscard]] static LerpReleaseInfo inspectRelease(
      const QString& ledgerPath = {},
      const QString& defaultPrefix = QString(kDefaultPrefix),
      const std::optional<QString>& lerpUpOverride = std::nullopt);
  [[nodiscard]] static DoctorReport parseDoctorOutput(const QString& stdoutText,
                                                      const QString& stderrText,
                                                      int exitCode);
  [[nodiscard]] static QString extractUpdateVersion(const QString& stdoutText);
  [[nodiscard]] static QString extractRollbackVersion(const QString& stdoutText);
  [[nodiscard]] static QString extractErrorSummary(const QString& stderrText,
                                                   const QString& stdoutText,
                                                   const QString& fallback);

  // Override paths in unit tests without touching ~/.local/state or /opt/lerp.
  void setTestOverrides(const QString& ledgerPath, const QString& defaultPrefix,
                        const QString& lerpUpOverride);

  void refreshInfo();
  void startUpdate();
  void startRollback();
  void startDoctor();

  [[nodiscard]] const LerpReleaseInfo& info() const noexcept { return m_info; }
  [[nodiscard]] bool isUpdateRunning() const noexcept { return !m_updateProc.isNull(); }
  [[nodiscard]] bool isRollbackRunning() const noexcept { return !m_rollbackProc.isNull(); }
  [[nodiscard]] bool isDoctorRunning() const noexcept { return !m_doctorProc.isNull(); }
  [[nodiscard]] bool isMutating() const noexcept { return isUpdateRunning() || isRollbackRunning(); }

  [[nodiscard]] const std::optional<ReleaseOpOutcome>& lastUpdateOutcome() const noexcept {
    return m_updateOutcome;
  }
  [[nodiscard]] const std::optional<ReleaseOpOutcome>& lastRollbackOutcome() const noexcept {
    return m_rollbackOutcome;
  }
  [[nodiscard]] const std::optional<DoctorReport>& lastDoctorReport() const noexcept {
    return m_doctorReport;
  }

signals:
  void stateChanged();
  void updateFinished(bool ok, const QString& message);
  void rollbackFinished(bool ok, const QString& message);
  void doctorFinished(const DoctorReport& report);

private:
  struct ProcessSpec {
    QPointer<QProcess> LerpReleaseManager::* slot = nullptr;
    QStringList args;
    bool detachOnDestroy = false;
    bool preferPkexec = false;
    int timeoutMs = 60'000;
    QString timeoutMessage;
  };

  struct ProcessResult {
    int exitCode = -1;
    QProcess::ExitStatus exitStatus = QProcess::CrashExit;
    QString stdoutText;
    QString stderrText;
    QString errorString;
    bool timedOut = false;
    bool failedToStart = false;

    [[nodiscard]] bool ok() const noexcept {
      return !timedOut && !failedToStart && exitStatus == QProcess::NormalExit && exitCode == 0;
    }
  };

  void reloadInfo();
  void runLerpUp(const ProcessSpec& spec, std::function<void(const ProcessResult&)> onDone);

  LerpReleaseInfo m_info;

  QString m_testLedgerPath;
  QString m_testDefaultPrefix;
  QString m_testLerpUpPath;
  bool m_useTestOverrides = false;

  QPointer<QProcess> m_updateProc;
  QPointer<QProcess> m_rollbackProc;
  QPointer<QProcess> m_doctorProc;

  std::optional<ReleaseOpOutcome> m_updateOutcome;
  std::optional<ReleaseOpOutcome> m_rollbackOutcome;
  std::optional<DoctorReport> m_doctorReport;
};

} // namespace lerp::settings
