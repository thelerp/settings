#include "SettingsPages.hpp"
#include "SettingsUiHelpers.hpp"

#include "PluginScanner.h"

#include <lerp/kit/UI.hpp>

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <tuple>
#include <vector>

namespace lerp::settings {
using namespace lerp::kit;
using namespace lerp::settings::ui;

namespace {

struct PluginSettingField {
  QString key;
  QString type;
  QString label;
  QString note;
  QString placeholder;
  QStringList values;
  double minVal = 0.0;
  double maxVal = 100.0;
  double step = 1.0;
  bool secret = false;
};

struct PluginEntry {
  QString id;
  QString name;
  QString version;
  QString description;
  QString dir;
  QString runtime;
  QString error;
  QStringList kinds;
  bool builtin = false;
  bool required = false;
  bool enabled = false;
  bool defaultEnabled = true;
  bool unhealthy = false;
  bool hasValues = false;
  std::vector<PluginSettingField> schema;
  QVariantMap defaults;
  QVariantMap values;
  [[nodiscard]] bool onByDefault() const noexcept { return builtin && defaultEnabled; }
};

QStringList toStringList(const QVariant& value) {
  if (value.typeId() == QMetaType::QStringList) return value.toStringList();
  QStringList out;
  for (const QVariant& item : value.toList()) {
    if (const QString s = item.toString().trimmed(); !s.isEmpty()) out.append(s);
  }
  return out;
}

QString inferRuntime(const QVariantMap& row, const QVariantMap& manifest, bool builtin,
                     const QString& err) {
  const QString rt = row.value(QStringLiteral("runtime"), manifest.value(QStringLiteral("runtime")))
                         .toString()
                         .trimmed()
                         .toLower();
  if (rt == QLatin1String("builtin") || rt == QLatin1String("native") ||
      rt == QLatin1String("legacy-qml") || rt == QLatin1String("invalid")) {
    return rt;
  }
  if (!err.isEmpty()) return QStringLiteral("invalid");
  if (builtin) return QStringLiteral("builtin");
  if (!manifest.value(QStringLiteral("library")).toString().trimmed().isEmpty() ||
      !manifest.value(QStringLiteral("nativeLibrary")).toString().trimmed().isEmpty()) {
    return QStringLiteral("native");
  }
  for (const QVariant& v : manifest.value(QStringLiteral("entryPoints")).toMap()) {
    const QString ep = v.toString().trimmed().toLower();
    if (ep.endsWith(QLatin1String(".so"))) return QStringLiteral("native");
    if (ep.endsWith(QLatin1String(".qml"))) return QStringLiteral("legacy-qml");
  }
  return {};
}

PluginEntry parsePluginRow(const QVariantMap& row, bool online,
                           const QStringList& enabledCfg = {},
                           const QStringList& disabledCfg = {}) {
  const QVariantMap mf = row.value(QStringLiteral("manifest")).toMap();
  auto field = [&](const QString& k) { return row.value(k, mf.value(k)).toString().trimmed(); };
  PluginEntry e;
  e.dir = row.value(QStringLiteral("dir")).toString().trimmed();
  e.id = field(QStringLiteral("id"));
  if (e.id.isEmpty()) e.id = QFileInfo(e.dir).fileName().trimmed();
  e.name = field(QStringLiteral("name"));
  if (e.name.isEmpty()) e.name = e.id;
  e.version = field(QStringLiteral("version"));
  e.description = field(QStringLiteral("description"));
  e.error = row.value(QStringLiteral("error")).toString().trimmed();
  e.builtin = row.value(QStringLiteral("builtin")).toBool();
  e.required = row.value(QStringLiteral("required")).toBool() || mf.value(QStringLiteral("required")).toBool();
  e.unhealthy = row.value(QStringLiteral("unhealthy")).toBool();
  e.defaultEnabled = row.value(QStringLiteral("defaultEnabled"), mf.value(QStringLiteral("defaultEnabled"), true)).toBool();
  e.kinds = toStringList(row.contains(QStringLiteral("kinds"))
                             ? row.value(QStringLiteral("kinds"))
                             : mf.value(QStringLiteral("kinds")));
  e.runtime = inferRuntime(row, mf, e.builtin, e.error);

  const QVariantMap sm = mf.contains(QStringLiteral("settings"))
      ? mf.value(QStringLiteral("settings")).toMap()
      : row.value(QStringLiteral("settings")).toMap();
  e.defaults = sm.value(QStringLiteral("defaults")).toMap();
  for (const QVariant& item : sm.value(QStringLiteral("schema")).toList()) {
    const QVariantMap f = item.toMap();
    const QString key = f.value(QStringLiteral("key")).toString().trimmed();
    if (key.isEmpty()) continue;
    const QString type = f.value(QStringLiteral("type"), QStringLiteral("string")).toString().trimmed().toLower();
    const QString lbl = f.value(QStringLiteral("label")).toString().trimmed();
    const QString note = f.value(QStringLiteral("description"), f.value(QStringLiteral("note"))).toString().trimmed();
    e.schema.push_back({
        key,
        type,
        lbl.isEmpty() ? key : lbl,
        note,
        f.value(QStringLiteral("placeholder")).toString(),
        toStringList(f.value(QStringLiteral("values"))),
        f.value(QStringLiteral("min"), 0.0).toDouble(),
        f.value(QStringLiteral("max"), 100.0).toDouble(),
        f.value(QStringLiteral("step"), type == QLatin1String("int") ? 1.0 : 0.1).toDouble(),
        f.value(QStringLiteral("secret"), false).toBool(),
    });
  }
  if (row.contains(QStringLiteral("values"))) {
    e.values = e.defaults;
    const QVariantMap live = row.value(QStringLiteral("values")).toMap();
    for (auto it = live.cbegin(); it != live.cend(); ++it) e.values.insert(it.key(), it.value());
    e.hasValues = true;
  }
  if (online) e.enabled = row.value(QStringLiteral("enabled")).toBool();
  else if (!e.error.isEmpty()) e.enabled = false;
  else if (e.required) e.enabled = true;
  else e.enabled = e.onByDefault() ? !disabledCfg.contains(e.id) : enabledCfg.contains(e.id);
  return e;
}

struct JsonReadResult {
  enum class Status { Ok, Missing, ReadError, ParseError };
  Status status = Status::Missing;
  QJsonObject object;
  QString error;
};

JsonReadResult readJsonObjectStrict(const QString& path) {
  if (!QFileInfo::exists(path)) {
    return {JsonReadResult::Status::Missing, {}, {}};
  }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    return {JsonReadResult::Status::ReadError, {}, f.errorString()};
  }
  const QByteArray raw = f.readAll();
  if (f.error() != QFileDevice::NoError) {
    return {JsonReadResult::Status::ReadError, {}, f.errorString()};
  }
  if (raw.trimmed().isEmpty()) {
    return {JsonReadResult::Status::ParseError, {}, QStringLiteral("Configuration file is empty")};
  }
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject()) {
    return {
        JsonReadResult::Status::ParseError,
        {},
        err.error != QJsonParseError::NoError
            ? err.errorString()
            : QStringLiteral("Configuration root must be a JSON object"),
    };
  }
  return {JsonReadResult::Status::Ok, doc.object(), {}};
}

struct PluginConfigReadResult {
  QVariantMap values;
  bool valid = true;
  QString error;
};

PluginConfigReadResult readPluginConfigFile(const QString& path, const QVariantMap& defaults) {
  PluginConfigReadResult res;
  res.values = defaults;
  const JsonReadResult disk = readJsonObjectStrict(path);
  if (disk.status == JsonReadResult::Status::ReadError ||
      disk.status == JsonReadResult::Status::ParseError) {
    res.valid = false;
    res.error = QStringLiteral("Could not load %1: %2").arg(QFileInfo(path).fileName(), disk.error);
    return res;
  }
  if (disk.status == JsonReadResult::Status::Ok) {
    const QVariantMap map = disk.object.toVariantMap();
    for (auto it = map.cbegin(); it != map.cend(); ++it) res.values.insert(it.key(), it.value());
  }
  return res;
}

struct ConfigWriteResult {
  bool ok = false;
  QString error;
};

ConfigWriteResult writePluginConfigAtomic(const QString& path, const QString& key,
                                          const QVariant& value) {
  const JsonReadResult existing = readJsonObjectStrict(path);
  if (existing.status == JsonReadResult::Status::ReadError ||
      existing.status == JsonReadResult::Status::ParseError) {
    return {
        false,
        QStringLiteral("Refusing to overwrite %1: %2").arg(QFileInfo(path).fileName(), existing.error),
    };
  }
  const QDir dir = QFileInfo(path).dir();
  if (!dir.exists()) {
    if (!dir.mkpath(QStringLiteral("."))) {
      return {false, QStringLiteral("Could not create plugin configuration directory")};
    }
    QFile::setPermissions(dir.absolutePath(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  }
  QJsonObject obj = existing.object;
  obj.insert(key, QJsonValue::fromVariant(value));
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) {
    return {false, out.errorString()};
  }
  const QByteArray data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
  if (out.write(data) != data.size()) {
    out.cancelWriting();
    return {false, QStringLiteral("Incomplete write while saving plugin configuration")};
  }
  if (!out.commit()) {
    return {false, out.errorString()};
  }
  return {true, {}};
}

QString formatSettingCliArg(const QVariant& v) {
  if (v.typeId() == QMetaType::Double || v.typeId() == QMetaType::Float) {
    return QString::number(v.toDouble(), 'g', 12);
  }
  return v.toString();
}

void writePluginSetting(QPointer<SettingsBackend> be, bool shellOnline, const QString& id,
                        const QString& cfgPath, const QString& key, const QVariant& val,
                        const std::function<void(const QString&)>& onError) {
  if (!shellOnline || !be) {
    const ConfigWriteResult wr = writePluginConfigAtomic(cfgPath, key, val);
    if (!wr.ok && onError) onError(wr.error);
    return;
  }
  SettingsBackend::shellIpcAsync(
      be.data(),
      {QStringLiteral("plugins"), QStringLiteral("set"), id, key, formatSettingCliArg(val)},
      [cfgPath, key, val, onError](ShellIpcStatus st, const QString& data) {
        if (st == ShellIpcStatus::Ok && data != QLatin1String("false")) return;
        if (st == ShellIpcStatus::Rejected || (st == ShellIpcStatus::Ok && data == QLatin1String("false"))) {
          if (onError) {
            onError(data.isEmpty() || data == QLatin1String("false")
                        ? QStringLiteral("Plugin rejected setting %1").arg(key)
                        : QStringLiteral("Setting rejected: %1").arg(data));
          }
          return;
        }
        if (st == ShellIpcStatus::Ambiguous) {
          if (onError) {
            onError(QStringLiteral("Shell IPC interrupted while saving %1; skipped direct overwrite to prevent data loss.")
                        .arg(key));
          }
          return;
        }
        // Only fall back to direct disk write when the shell socket is genuinely unavailable.
        const ConfigWriteResult wr = writePluginConfigAtomic(cfgPath, key, val);
        if (!wr.ok && onError) onError(wr.error);
      });
}

std::tuple<QString, ColorRole, ColorRole> pluginStatusBadge(const PluginEntry& e) {
  if (!e.error.isEmpty()) return {QStringLiteral("Error"), ColorRole::DangerSoft, ColorRole::Danger};
  if (e.unhealthy) return {QStringLiteral("Unhealthy"), ColorRole::DangerSoft, ColorRole::Danger};
  if (e.required) return {QStringLiteral("Required"), ColorRole::SurfaceHigh, ColorRole::TextMuted};
  if (e.builtin || e.runtime == QLatin1String("builtin")) {
    return {QStringLiteral("Built-in"), ColorRole::SurfaceHigh, ColorRole::TextMuted};
  }
  if (e.runtime == QLatin1String("native")) {
    return {QStringLiteral("Native"), ColorRole::SurfaceHigh, ColorRole::TextSecondary};
  }
  if (e.runtime == QLatin1String("legacy-qml")) {
    return {QStringLiteral("Legacy QML"), ColorRole::SurfaceHigh, ColorRole::Warning};
  }
  return {QStringLiteral("User"), ColorRole::SurfaceHigh, ColorRole::TextMuted};
}

QString pluginSubtitle(const PluginEntry& e) {
  QStringList parts;
  if (!e.version.isEmpty()) parts.append(QStringLiteral("v%1").arg(e.version));
  if (!e.error.isEmpty()) parts.append(e.error);
  else if (e.unhealthy) parts.append(QStringLiteral("Disabled after repeated runtime errors"));
  else if (!e.description.isEmpty()) parts.append(e.description);
  else if (!e.id.isEmpty()) parts.append(e.id);
  return parts.join(QStringLiteral(" · "));
}

void addSchemaFieldRow(ExpanderRow* expander, const PluginSettingField& f,
                       const QVariant& curVal, const QVariant& defVal,
                       const std::function<void(const QString&, const QVariant&)>& writeSetting) {
  if (f.type == QLatin1String("bool")) {
    auto* row = lerp::kit::ui::SwitchRow(f.label)
                    .checked(curVal.toBool())
                    .onToggled([writeSetting, key = f.key](bool on) { writeSetting(key, on); })
                    .also([&](SwitchRow* r) {
                      if (!f.note.isEmpty()) r->setSubtitle(f.note);
                    })
                    .get();
    expander->addRow(row);
  } else if (f.type == QLatin1String("enum")) {
    std::vector<QString> opts(f.values.cbegin(), f.values.cend());
    const QString cur = curVal.toString();
    if (opts.empty() && !cur.isEmpty()) opts.push_back(cur);
    const auto it = std::find(opts.begin(), opts.end(), cur);
    auto* row = lerp::kit::ui::ComboRow(f.label)
                    .options(opts)
                    .selectedIndex(it == opts.end() ? 0 : static_cast<int>(it - opts.begin()))
                    .onChanged([writeSetting, key = f.key, opts](int i) {
                      if (i >= 0 && i < static_cast<int>(opts.size())) writeSetting(key, opts[static_cast<std::size_t>(i)]);
                    })
                    .also([&](ComboRow* r) {
                      if (!f.note.isEmpty()) r->setSubtitle(f.note);
                    })
                    .get();
    expander->addRow(row);
  } else if (f.type == QLatin1String("int") || f.type == QLatin1String("real") ||
             f.type == QLatin1String("float") || f.type == QLatin1String("double") ||
             f.type == QLatin1String("number")) {
    const bool isInt = (f.type == QLatin1String("int"));
    const double minV = f.minVal;
    const double maxV = f.maxVal > minV ? f.maxVal : (minV + (isInt ? 100.0 : 1.0));
    const double stepV = f.step > 0.0 ? f.step : (isInt ? 1.0 : 0.05);
    const double initV = std::clamp(curVal.isValid() ? curVal.toDouble() : minV, minV, maxV);
    auto* row = lerp::kit::ui::SliderRow(f.label)
                    .range(minV, maxV)
                    .step(stepV)
                    .decimals(isInt ? 0 : (stepV >= 0.1 ? 1 : 2))
                    .value(isInt ? std::round(initV) : initV)
                    .also([&](SliderRow* r) {
                      if (!f.note.isEmpty()) r->setSubtitle(f.note);
                    })
                    .get();

    auto* debounce = new QTimer(row);
    debounce->setSingleShot(true);
    debounce->setInterval(150);
    auto pending = std::make_shared<QVariant>();
    auto flush = [writeSetting, key = f.key, pending]() {
      if (!pending->isValid()) return;
      const QVariant v = *pending;
      pending->clear();
      writeSetting(key, v);
    };
    QObject::connect(debounce, &QTimer::timeout, row, flush);
    QObject::connect(row, &QObject::destroyed, flush);
    row->setOnValueChanged([debounce, pending, isInt](double v) {
      *pending = isInt ? QVariant(static_cast<qlonglong>(std::llround(v))) : QVariant(v);
      debounce->start();
    });
    expander->addRow(row);
  } else if (f.type == QLatin1String("color")) {
    std::vector<QColor> swatches;
    auto push = [&swatches](const QColor& c) {
      if (!c.isValid()) return;
      if (std::none_of(swatches.begin(), swatches.end(), [&](const QColor& s) { return s.rgb() == c.rgb(); })) {
        swatches.push_back(c);
      }
    };
    if (!f.values.isEmpty()) {
      for (const QString& raw : f.values) push(QColor(raw.trimmed()));
    } else {
      for (const char* hex : {"#3B82F6", "#6366F1", "#A855F7", "#EC4899",
                              "#EF4444", "#F97316", "#22C55E", "#14B8A6"}) {
        push(QColor(QLatin1String(hex)));
      }
    }
    const QColor curColor(curVal.toString().trimmed());
    push(QColor(defVal.toString().trimmed()));
    push(curColor);
    int selIdx = 0;
    for (std::size_t i = 0; i < swatches.size(); ++i) {
      if (curColor.isValid() && swatches[i].rgb() == curColor.rgb()) {
        selIdx = static_cast<int>(i);
        break;
      }
    }
    const QString hex0 = swatches.empty() ? QString()
                                          : swatches[static_cast<std::size_t>(selIdx)].name(QColor::HexRgb);
    auto* row = lerp::kit::ui::ColorRow(f.label)
                    .subtitle(f.note.isEmpty() ? hex0 : QStringLiteral("%1 · %2").arg(hex0, f.note))
                    .colors(swatches)
                    .selectedIndex(selIdx)
                    .also([writeSetting, key = f.key, note = f.note](ColorRow* cr) {
                      cr->setOnSelected([writeSetting, key, note, cr](int, const QColor& col) {
                        const QString hex = col.name(QColor::HexRgb);
                        cr->setSubtitle(note.isEmpty() ? hex : QStringLiteral("%1 · %2").arg(hex, note));
                        writeSetting(key, hex);
                      });
                    })
                    .get();
    expander->addRow(row);
  } else {
    auto* row = lerp::kit::ui::EntryRow(
                    f.note.isEmpty() ? f.label : QStringLiteral("%1 — %2").arg(f.label, f.note))
                    .text(curVal.toString())
                    .showApply(true)
                    .onApply([writeSetting, key = f.key](const QString& text) { writeSetting(key, text); })
                    .also([&](EntryRow* r) {
                      if (!f.placeholder.isEmpty()) r->setPlaceholder(f.placeholder);
                      if (f.secret) r->setPasswordMode(true);
                    })
                    .get();
    expander->addRow(row);
  }
}

} // namespace

// Plugins Page
void buildPluginsPage(FlexItem* root, PageContext& ctx) {
  auto* be = ctx.backend;
  auto* scanner = be->pluginScanner();
  const QString userPluginRoot = be->configDirectory() + QStringLiteral("/plugins");

  struct State {
    quint64 generation = 0;
    quint64 scanGeneration = 0;
    bool shellOnline = false;
    bool syncingTheme = false;
    QVariantList scannedRows;
    std::vector<PluginEntry> entries;
    std::vector<QString> themeIds;
    QPointer<ActionRow> reloadRow;
    SpinnerActionHandle reloadAction;
    QPointer<ComboRow> themeRow;
    QPointer<InlineMessage> offlineMsg;
    QPointer<InlineMessage> errorMsg;
    QPointer<PreferencesGroup> builtinGroup;
    QPointer<PreferencesGroup> userGroup;
    QPointer<Card> emptyCard;
  };
  auto state = std::make_shared<State>();

  auto* errorMsg = lerp::kit::ui::InlineMessage()
                       .tone(MessageTone::Danger)
                       .title(QStringLiteral("Plugin Configuration Error"))
                       .also([](InlineMessage* m) {
                         m->relayout(true);
                         m->setRevealed(false);
                       })
                       .get();
  root->addChild(errorMsg, 0.0);
  state->errorMsg = errorMsg;

  auto reportError = [state, toast = ctx.showToast](const QString& msg) {
    if (state->errorMsg && !msg.isEmpty()) {
      state->errorMsg->setText(msg);
      state->errorMsg->setRevealed(true);
    }
    if (toast && !msg.isEmpty()) toast(msg);
  };

  auto* offlineMsg = lerp::kit::ui::InlineMessage(
                         QStringLiteral("lerp-shell is not running. Showing locally discovered plugins; changes are saved to configuration and applied when the shell starts."))
                         .tone(MessageTone::Info)
                         .title(QStringLiteral("Shell Offline"))
                         .also([](InlineMessage* m) {
                           m->relayout(true);
                           m->setRevealed(false);
                         })
                         .get();
  root->addChild(offlineMsg, 0.0);
  state->offlineMsg = offlineMsg;

  auto* overviewGroup = makeGroup(root, QStringLiteral("Overview"));
  state->reloadAction = makeSpinnerAction(QStringLiteral("Reload"));
  state->reloadRow = addActionRow(overviewGroup, QStringLiteral("Reload Plugins"),
                                  QStringLiteral("Scanning installed and built-in plugins…"),
                                  state->reloadAction.container, IconId::Refresh);
  state->themeRow = addComboRow(
      overviewGroup, QStringLiteral("Theme Plugin"),
      QStringLiteral("Override interface tokens with an enabled theme plugin"),
      {QStringLiteral("Default (None)")}, 0,
      [be, state, toast = ctx.showToast](int idx) {
        if (state->syncingTheme) return;
        const QString id = (idx > 0 && idx - 1 < static_cast<int>(state->themeIds.size()))
            ? state->themeIds[static_cast<std::size_t>(idx - 1)]
            : QString();
        be->settings().plugins().theme.set(id);
        if (toast) {
          toast(id.isEmpty() ? QStringLiteral("Restored default shell theme")
                             : QStringLiteral("Applied theme plugin %1").arg(id));
        }
      },
      IconId::Palette);

  state->builtinGroup = makeGroup(root, QStringLiteral("Built-in Plugins"));
  addLoadingRow(state->builtinGroup, QStringLiteral("Loading built-in plugins…"));
  state->userGroup = makeGroup(root, QStringLiteral("User Plugins"));
  addLoadingRow(state->userGroup, QStringLiteral("Scanning ~/.config/lerp/plugins…"));
  state->emptyCard = makeStatusCard(
      root, IconId::Plugins, QStringLiteral("No Plugins Found"),
      QStringLiteral("Drop plugin folders containing manifest.json into ~/.config/lerp/plugins."));
  state->emptyCard->setVisibleInLayout(false);

  auto syncThemeCombo = [be, state]() {
    if (!state->themeRow) return;
    state->themeIds.clear();
    std::vector<QString> labels{QStringLiteral("Default (None)")};
    for (const PluginEntry& e : state->entries) {
      const bool isTheme = std::any_of(e.kinds.cbegin(), e.kinds.cend(), [](const QString& k) {
        return k.compare(QLatin1String("theme"), Qt::CaseInsensitive) == 0;
      });
      if (!e.enabled || !e.error.isEmpty() || !isTheme) continue;
      state->themeIds.push_back(e.id);
      labels.push_back(QStringLiteral("%1 (%2)").arg(e.name, e.id));
    }
    const QString cfg = be->settings().plugins().theme.get().trimmed();
    const auto it = std::find(state->themeIds.begin(), state->themeIds.end(), cfg);
    state->syncingTheme = true;
    state->themeRow->setOptions(labels);
    state->themeRow->setSelectedIndex(
        it == state->themeIds.end() ? 0 : static_cast<int>(it - state->themeIds.begin()) + 1);
    const bool hasThemes = !state->themeIds.empty() || !cfg.isEmpty();
    state->themeRow->setEnabled(hasThemes);
    state->themeRow->comboBox()->setEnabled(hasThemes);
    state->themeRow->setSubtitle(
        state->themeIds.empty()
            ? QStringLiteral("Enable a theme plugin below to override interface tokens")
            : QStringLiteral("Override interface tokens with an enabled theme plugin"));
    state->syncingTheme = false;
  };

  auto addRows = [be, state, userPluginRoot, syncThemeCombo, reportError, toast = ctx.showToast](
                     PreferencesGroup* group, const std::vector<std::size_t>& indices) {
    for (const std::size_t idx : indices) {
      const PluginEntry& entry = state->entries[idx];
      const QString id = entry.id;
      const auto [bText, bBg, bFg] = pluginStatusBadge(entry);
      auto* swRow = lerp::kit::ui::SwitchRow(entry.name)
                        .icon(IconId::Plugins, ColorRole::TextMuted)
                        .subtitle(pluginSubtitle(entry))
                        .checked(entry.required ? true : entry.enabled)
                        .suffix(makeStatusPill(bText, bBg, bFg))
                        .get();

      if (entry.required || !entry.error.isEmpty()) {
        swRow->toggleSwitch()->setEnabled(false);
        swRow->setActivatable(false);
        swRow->setOnActivated({});
        if (entry.required) swRow->setEnabled(false);
      } else {
        swRow->setOnToggled([be, state, idx, id, onByDefault = entry.onByDefault(), syncThemeCombo,
                             toast](bool on) {
          if (idx < state->entries.size() && state->entries[idx].id == id) {
            state->entries[idx].enabled = on;
            syncThemeCombo();
          }
          auto& pl = be->settings().plugins();
          QStringList en = pl.enabled.get();
          QStringList dis = pl.disabled.get();
          en.removeAll(id);
          dis.removeAll(id);
          if (onByDefault) {
            if (!on) dis.append(id);
          } else if (on) {
            en.append(id);
          }
          be->patch(QStringLiteral("plugins"),
                    {{QStringLiteral("enabled"), en}, {QStringLiteral("disabled"), dis}});
          if (!state->shellOnline && toast) {
            toast((on ? QStringLiteral("Enabled %1 (applies on shell start)")
                      : QStringLiteral("Disabled %1 (applies on shell start)"))
                      .arg(id));
          }
        });
      }
      group->addRow(swRow);

      if (!entry.schema.empty() && entry.error.isEmpty()) {
        const QString cfgPath = userPluginRoot + QLatin1Char('/') + id + QStringLiteral("/config.json");
        PluginConfigReadResult readRes;
        if (entry.hasValues) {
          readRes.values = entry.values;
          readRes.valid = true;
        } else {
          readRes = readPluginConfigFile(cfgPath, entry.defaults);
        }
        auto values = std::make_shared<QVariantMap>(readRes.values);
        auto writeSetting = [beGuard = QPointer<SettingsBackend>(be), state, id, cfgPath, values,
                             reportError](const QString& key, const QVariant& val) {
          values->insert(key, val);
          writePluginSetting(beGuard, state->shellOnline, id, cfgPath, key, val, reportError);
        };
        auto* exp = lerp::kit::ui::ExpanderRow(QStringLiteral("Settings"))
                        .icon(IconId::Sliders, ColorRole::TextMuted)
                        .subtitle(entry.schema.size() == 1
                                      ? QStringLiteral("1 option")
                                      : QStringLiteral("%1 options").arg(entry.schema.size()))
                        .also([&readRes](ExpanderRow* e) {
                          if (!readRes.valid) {
                            e->addRow(lerp::kit::ui::InlineMessage(
                                          QStringLiteral("%1 — fix or remove the file before editing.")
                                              .arg(readRes.error))
                                          .tone(MessageTone::Danger)
                                          .title(QStringLiteral("Malformed Plugin Configuration"))
                                          .also([](InlineMessage* m) { m->relayout(true); })
                                          .get());
                          }
                        })
                        .get();
        for (const PluginSettingField& f : entry.schema) {
          addSchemaFieldRow(exp, f, values->value(f.key), entry.defaults.value(f.key), writeSetting);
        }
        group->addRow(exp);
      }
    }
  };

  auto renderPlugins = [state, syncThemeCombo, addRows, win = QPointer<Window>(ctx.win)](
                           std::vector<PluginEntry> entries) {
    if (!state->builtinGroup || !state->userGroup || !state->emptyCard) return;
    std::sort(entries.begin(), entries.end(), [](const PluginEntry& a, const PluginEntry& b) {
      return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    state->entries = std::move(entries);
    std::vector<std::size_t> builtinIdx;
    std::vector<std::size_t> userIdx;
    for (std::size_t i = 0; i < state->entries.size(); ++i) {
      (state->entries[i].builtin ? builtinIdx : userIdx).push_back(i);
    }

    state->reloadAction.setBusy(false, QStringLiteral("Reloading…"), QStringLiteral("Reload"));
    if (state->reloadRow) {
      state->reloadRow->setSubtitle(
          state->shellOnline
              ? QStringLiteral("Connected to lerp-shell · %1 built-in, %2 user")
                    .arg(builtinIdx.size())
                    .arg(userIdx.size())
              : QStringLiteral("Shell offline · %1 plugin%2 found on disk")
                    .arg(state->entries.size())
                    .arg(state->entries.size() == 1 ? QString() : QStringLiteral("s")));
    }
    if (state->offlineMsg) state->offlineMsg->setRevealed(!state->shellOnline);
    syncThemeCombo();

    state->builtinGroup->clearRows();
    state->userGroup->clearRows();
    const bool empty = builtinIdx.empty() && userIdx.empty();
    state->emptyCard->setVisibleInLayout(empty);
    state->builtinGroup->setVisibleInLayout(!builtinIdx.empty());
    state->userGroup->setVisibleInLayout(!empty);
    if (!builtinIdx.empty()) addRows(state->builtinGroup, builtinIdx);
    if (!empty) {
      if (userIdx.empty()) {
        addEmptyStatusRow(state->userGroup, IconId::Plugins, QStringLiteral("No User Plugins Installed"),
                          QStringLiteral("Drop plugin folders containing manifest.json into ~/.config/lerp/plugins."));
      } else {
        addRows(state->userGroup, userIdx);
      }
    }
    if (win) win->relayoutIfDirty(false);
  };

  auto startRefresh = [scanner, state, userPluginRoot, scope = ctx.pageScope, renderPlugins]() {
    const quint64 gen = ++state->generation;
    state->shellOnline = false;
    state->scanGeneration = 0;
    state->scannedRows.clear();
    if (state->errorMsg) state->errorMsg->setRevealed(false);
    state->reloadAction.setBusy(true, QStringLiteral("Reloading…"), QStringLiteral("Reload"));

    SettingsBackend::shellIpcAsync(
        scope,
        {QStringLiteral("plugins"), QStringLiteral("settingsList")},
        [scanner, state, gen, userPluginRoot, renderPlugins](ShellIpcStatus st, const QString& out) {
          if (gen != state->generation) return;
          if (st == ShellIpcStatus::Ok) {
            if (const QJsonDocument doc = QJsonDocument::fromJson(out.toUtf8()); doc.isArray()) {
              state->shellOnline = true;
              std::vector<PluginEntry> entries;
              for (const QJsonValue& v : doc.array()) {
                if (v.isObject()) {
                  if (PluginEntry e = parsePluginRow(v.toObject().toVariantMap(), true); !e.id.isEmpty()) {
                    entries.push_back(std::move(e));
                  }
                }
              }
              renderPlugins(std::move(entries));
              return;
            }
          }
          state->scanGeneration = gen;
          state->scannedRows.clear();
          scanner->scan(userPluginRoot, QString());
        });
  };

  QObject::connect(scanner, &PluginScanner::entry, ctx.pageScope, [state](const QString& json) {
    if (state->scanGeneration != state->generation) return;
    if (const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8()); doc.isObject()) {
      state->scannedRows.append(doc.object().toVariantMap());
    }
  });
  QObject::connect(scanner, &PluginScanner::finished, ctx.pageScope, [be, state, renderPlugins]() {
    if (state->scanGeneration != state->generation) return;
    auto& pl = be->settings().plugins();
    const QStringList enCfg = pl.enabled.get();
    const QStringList disCfg = pl.disabled.get();
    std::vector<PluginEntry> entries;
    for (const QVariant& v : state->scannedRows) {
      if (PluginEntry e = parsePluginRow(v.toMap(), false, enCfg, disCfg); !e.id.isEmpty()) {
        entries.push_back(std::move(e));
      }
    }
    renderPlugins(std::move(entries));
  });

  state->reloadAction.button->setOnClick([state, scope = ctx.pageScope, startRefresh, toast = ctx.showToast]() {
    state->reloadAction.setBusy(true, QStringLiteral("Reloading…"), QStringLiteral("Reload"));
    SettingsBackend::shellIpcAsync(
        scope,
        {QStringLiteral("plugins"), QStringLiteral("reload")},
        [startRefresh, toast](ShellIpcStatus st, const QString&) {
          startRefresh();
          if (toast) {
            toast(st == ShellIpcStatus::Ok ? QStringLiteral("Plugins reloaded")
                                           : QStringLiteral("Rescanned local plugin directory"));
          }
        });
  });

  startRefresh();
}

} // namespace lerp::settings
